#include <algorithm>
#include <numeric>
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace Ravl2
{
  namespace
  {
    //! Eliminated blocks reaching at least this many rows of a dense reduced system are taken off in batches.
    constexpr size_t kBatchMinRows = 64;
    //! A batch grows while its update costs at most this times taking its blocks off pair by pair.
    constexpr double kBatchSpread = 4.0;
    //! The most columns (eliminated unknowns) in a batch's panel.
    constexpr size_t kBatchColumns = 128;
  }// namespace

  namespace
  {
    //! Scramble a key for the hash table.
    inline uint64_t mix(uint64_t key)
    {
      key ^= key >> 33;
      key *= 0xff51afd7ed558ccdULL;
      key ^= key >> 33;
      return key;
    }
  }// namespace

  void SparseLM::layout()
  {
    m_reducedBlocks.clear();
    m_elimBlocks.clear();
    m_interiorBlocks.clear();
    size_t interior = 0;
    size_t n = 0;
    size_t backup = 0;
    for(size_t i = 0; i < m_blocks.size(); i++) {
      BlockInfo &info = m_blocks[i];
      info.backup = static_cast<uint32_t>(backup);
      backup += info.bytes;
      if(info.fixed)
        continue;
      if(info.eliminated) {
        info.offset = static_cast<uint32_t>(m_elimBlocks.size());
        m_elimBlocks.push_back(static_cast<uint32_t>(i));
      } else if(info.interior) {
        info.offset = static_cast<uint32_t>(interior);
        interior += info.size;
        m_interiorBlocks.push_back(static_cast<uint32_t>(i));
      } else {
        info.offset = static_cast<uint32_t>(n);
        n += info.size;
        m_reducedBlocks.push_back(static_cast<uint32_t>(i));
      }
    }
    m_n = n;
    m_elimCount = m_elimBlocks.size();
    m_ni = interior;
    // A fill limit above 1 can never be met: don't start dense just to measure it.
    // Eliminating Eliminate::Sparse blocks fills the reduced system, so with them it is always dense.
    m_dense = n <= m_denseLimit || (n <= m_denseMost && !m_preferSparse && m_denseFill <= 1.0) || interior > 0;
    m_factorDense = false;
    if(!m_fillMeasured)
      m_fill = 1.0;
    m_backup.resize(backup);

    // A slot for the diagonal block of each reduced block; others are added as terms and elimination need them.
    m_slots.clear();
    size_t arena = 0;
    for(const uint32_t blockIndex : m_reducedBlocks) {
      BlockInfo &info = m_blocks[blockIndex];
      Slot slot;
      slot.row = info.offset;
      slot.col = info.offset;
      slot.rows = info.size;
      slot.cols = info.size;
      slot.values = static_cast<uint32_t>(arena);
      arena += static_cast<size_t>(info.size) * info.size;
      info.slot = static_cast<uint32_t>(m_slots.size());
      m_slots.push_back(slot);
    }
    const size_t storage = m_dense ? n * n : arena;
    m_base.assign(storage, 0.0);
    m_reduced.assign(storage, 0.0);
    m_hashKeys.assign(m_dense ? 0 : 1024, 0);
    m_hashSlots.assign(m_hashKeys.size(), 0);
    m_hashUsed = 0;
    m_patternChanged = true;

    const auto size = static_cast<Eigen::Index>(n);
    m_g.setZero(size);
    m_diag.setZero(size);
    m_rhs.setZero(size);
    m_delta.setZero(size);
    m_elimH.assign(m_elimCount, Matrix3T::Zero());
    m_elimInv.assign(m_elimCount, Matrix3T::Zero());
    m_elimG.assign(m_elimCount, Vector3T::Zero());
    m_elimDiag.assign(m_elimCount, Vector3T::Zero());
    m_elimDelta.assign(m_elimCount, Vector3T::Zero());
    m_edgeStart.assign(m_elimCount + 1, 0);

    m_interior.reset();
    for(const uint32_t blockIndex : m_interiorBlocks) {
      BlockInfo &info = m_blocks[blockIndex];
      info.slot = m_interior.addDiagonal(info.offset, info.size);
    }
    const auto ni = static_cast<Eigen::Index>(m_ni);
    m_interiorG.setZero(ni);
    m_interiorDiag.setZero(ni);
    m_interiorDelta.setZero(ni);
    m_interiorWork.setZero(ni);
    m_links.setZero(ni, m_ni > 0 ? size : 0);
    m_linksSolved.resize(ni, m_ni > 0 ? size : 0);
    m_layoutValid = true;
  }

  uint32_t SparseLM::findSlot(uint64_t key) const
  {
    const size_t mask = m_hashKeys.size() - 1;
    for(size_t at = mix(key) & mask;; at = (at + 1) & mask) {
      if(m_hashKeys[at] == key)
        return m_hashSlots[at];
      if(m_hashKeys[at] == 0)
        return 0xffffffffu;
    }
  }

  void SparseLM::insertSlot(uint64_t key, uint32_t slot)
  {
    if((m_hashUsed + 1) * 2 > m_hashKeys.size()) {
      // Grow and put everything back.
      std::vector<uint64_t> keys(m_hashKeys.size() * 2, 0);
      std::vector<uint32_t> slots(keys.size(), 0);
      const size_t mask = keys.size() - 1;
      for(size_t i = 0; i < m_hashKeys.size(); i++) {
        if(m_hashKeys[i] == 0)
          continue;
        size_t at = mix(m_hashKeys[i]) & mask;
        while(keys[at] != 0)
          at = (at + 1) & mask;
        keys[at] = m_hashKeys[i];
        slots[at] = m_hashSlots[i];
      }
      m_hashKeys.swap(keys);
      m_hashSlots.swap(slots);
    }
    const size_t mask = m_hashKeys.size() - 1;
    size_t at = mix(key) & mask;
    while(m_hashKeys[at] != 0)
      at = (at + 1) & mask;
    m_hashKeys[at] = key;
    m_hashSlots[at] = slot;
    m_hashUsed++;
  }

  uint32_t SparseLM::slotFor(const BlockInfo &rowBlock, const BlockInfo &colBlock)
  {
    if(rowBlock.offset == colBlock.offset)
      return rowBlock.slot;
    const uint64_t key = ((static_cast<uint64_t>(rowBlock.offset) + 1) << 32) | colBlock.offset;
    const uint32_t found = findSlot(key);
    if(found != 0xffffffffu)
      return found;
    Slot slot;
    slot.row = rowBlock.offset;
    slot.col = colBlock.offset;
    slot.rows = rowBlock.size;
    slot.cols = colBlock.size;
    slot.values = static_cast<uint32_t>(m_base.size());
    const size_t count = static_cast<size_t>(slot.rows) * slot.cols;
    m_base.resize(m_base.size() + count, 0.0);
    m_reduced.resize(m_reduced.size() + count, 0.0);
    const auto index = static_cast<uint32_t>(m_slots.size());
    m_slots.push_back(slot);
    insertSlot(key, index);
    m_patternChanged = true;
    return index;
  }

  void SparseLM::startLinearise()
  {
    std::fill(m_base.begin(), m_base.end(), 0.0);
    m_g.setZero();
    std::fill(m_elimH.begin(), m_elimH.end(), Matrix3T::Zero());
    std::fill(m_elimG.begin(), m_elimG.end(), Vector3T::Zero());
    m_edges.clear();
    m_edgeValues.clear();
    if(m_ni > 0) {
      std::fill(m_interior.values.begin(), m_interior.values.end(), 0.0);
      m_interiorG.setZero();
      m_links.setZero();
    }
  }

  void SparseLM::finishLinearise()
  {
    // The diagonal, which the damping multiplies.
    for(const uint32_t blockIndex : m_reducedBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      Eigen::Index stride = 0;
      const double *values = slotValues(m_base, m_slots[info.slot], stride);
      for(Eigen::Index k = 0; k < info.size; k++)
        m_diag[info.offset + k] = values[k * stride + k];
    }
    if(m_n > 0) {
      const double largestDiagonal = m_diag.maxCoeff();
      m_diagonalRatio = largestDiagonal > 0 ? std::max(m_diag.minCoeff(), 0.0) / largestDiagonal : 0.0;
    }
    for(const uint32_t blockIndex : m_interiorBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      const double *values = m_interior.values.data() + m_interior.slots[info.slot].values;
      for(size_t k = 0; k < info.size; k++)
        m_interiorDiag[static_cast<Eigen::Index>(info.offset + k)] = values[k * info.size + k];
    }
    for(size_t e = 0; e < m_elimCount; e++) {
      const int size = m_blocks[m_elimBlocks[e]].size;
      Matrix3T &H = m_elimH[e];
      for(int k = 0; k < 3; k++) {
        if(k < size) {
          m_elimDiag[e][k] = H(k, k);
        } else {
          // Unused rows of a smaller block: an identity, so the block can be inverted whole.
          m_elimDiag[e][k] = 0.0;
          H(k, k) = 1.0;
        }
      }
    }
    // Group the links by eliminated block, keeping the order they were added in.
    std::fill(m_edgeStart.begin(), m_edgeStart.end(), 0u);
    for(const Edge &edge : m_edges)
      m_edgeStart[edge.elim + 1]++;
    for(size_t e = 0; e < m_elimCount; e++)
      m_edgeStart[e + 1] += m_edgeStart[e];
    m_edgeOrder.resize(m_edges.size());
    m_cursor.assign(m_edgeStart.begin(), m_edgeStart.end() - 1);
    for(size_t i = 0; i < m_edges.size(); i++)
      m_edgeOrder[m_cursor[m_edges[i].elim]++] = static_cast<uint32_t>(i);
  }

  bool SparseLM::eliminateAndSolve(double damping, DampingScale scale)
  {
    using ClockT = std::chrono::steady_clock;
    const ClockT::time_point started = ClockT::now();
    const auto n = static_cast<Eigen::Index>(m_n);

    double largest = m_n > 0 ? m_diag.maxCoeff() : 0.0;
    for(size_t e = 0; e < m_elimCount; e++)
      largest = std::max(largest, m_elimDiag[e].maxCoeff());
    if(m_ni > 0)
      largest = std::max(largest, m_interiorDiag.maxCoeff());
    const double floor = std::max(largest * 1e-9, 1e-300);
    double uniform = damping;
    if(scale == DampingScale::MeanDiagonal) {
      // Over every unknown: kept and eliminated alike.
      double sum = m_n > 0 ? m_diag.sum() : 0.0;
      size_t count = m_n + m_ni;
      for(size_t e = 0; e < m_elimCount; e++) {
        sum += m_elimDiag[e].sum();
        count += m_blocks[m_elimBlocks[e]].size;
      }
      if(m_ni > 0)
        sum += m_interiorDiag.sum();
      uniform = count > 0 ? damping * sum / static_cast<double>(count) : damping;
    }
    auto dampingOf = [&](double diagonal) {
      return scale == DampingScale::Diagonal ? damping * std::max(diagonal, floor) : uniform;
    };

    m_reduced = m_base;
    for(const uint32_t blockIndex : m_reducedBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      Eigen::Index stride = 0;
      double *values = slotValues(m_reduced, m_slots[info.slot], stride);
      for(Eigen::Index k = 0; k < info.size; k++)
        values[k * stride + k] += dampingOf(m_diag[info.offset + k]);
    }
    m_rhs = -m_g;
    m_batch.clear();// Left over if the last call stopped part way.

    using Block63T = Matrix<double, 6, 3>;
    using Block66T = Matrix<double, 6, 6>;
    using DynamicT = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, 0, Eigen::Dynamic, 3>;
    for(size_t e = 0; e < m_elimCount; e++) {
      const int de = m_blocks[m_elimBlocks[e]].size;
      Matrix3T H = m_elimH[e];
      for(int k = 0; k < de; k++)
        H(k, k) += dampingOf(m_elimDiag[e][k]);
      const Eigen::LLT<Matrix3T> llt(H);
      if(llt.info() != Eigen::Success)
        return false;
      const Matrix3T inv = llt.solve(Matrix3T::Identity());
      if(!inv.allFinite())
        return false;
      m_elimInv[e] = inv;

      const uint32_t first = m_edgeStart[e];
      const uint32_t last = m_edgeStart[e + 1];
      if(first == last)
        continue;
      // Each link's block times the inverse.
      size_t scratch = 0;
      for(uint32_t i = first; i < last; i++)
        scratch += static_cast<size_t>(m_blocks[m_edges[m_edgeOrder[i]].reducedBlock].size) * static_cast<size_t>(de);
      m_edgeScaled.resize(scratch);
      m_scaledAt.resize(last - first);
      scratch = 0;
      for(uint32_t i = first; i < last; i++) {
        const Edge &edge = m_edges[m_edgeOrder[i]];
        const BlockInfo &info = m_blocks[edge.reducedBlock];
        m_scaledAt[i - first] = static_cast<uint32_t>(scratch);
        if(info.size == 6 && de == 3) {
          const Eigen::Map<const Block63T> W(m_edgeValues.data() + edge.values);
          Eigen::Map<Block63T> T(m_edgeScaled.data() + scratch);
          T.noalias() = W * inv;
          m_rhs.segment<6>(info.offset).noalias() += T * m_elimG[e];
        } else {
          const Eigen::Map<const DynamicT> W(m_edgeValues.data() + edge.values, info.size, de);
          Eigen::Map<DynamicT> T(m_edgeScaled.data() + scratch, info.size, de);
          T.noalias() = W * inv.topLeftCorner(de, de);
          m_rhs.segment(info.offset, info.size).noalias() += T * m_elimG[e].head(de);
        }
        scratch += static_cast<size_t>(info.size) * static_cast<size_t>(de);
      }
      // An eliminated block reaching many rows of a dense reduced system goes into a batch, taken off by one
      // symmetric rank-k update (see flushEliminationBatch()), rather than pair by pair. Not a point (3) linked
      // only to poses (6), as in bundle adjustment: its pairs have a fixed-size update that is as fast.
      if(m_dense) {
        size_t reach = 0;
        size_t added = 0;
        bool fixedSize = de == 3;
        for(uint32_t i = first; i < last; i++) {
          const uint32_t block = m_edges[m_edgeOrder[i]].reducedBlock;
          reach += static_cast<size_t>(m_blocks[block].size);
          fixedSize = fixedSize && m_blocks[block].size == 6;
          if(m_batch.rowOf.size() <= block || m_batch.rowOf[block] == 0)
            added += static_cast<size_t>(m_blocks[block].size);
        }
        if(reach >= kBatchMinRows && !fixedSize) {
          // Grow the batch only while its update, (rows reached)^2 x columns, stays close to the work of taking its
          // blocks off pair by pair, the sum of (rows each reaches)^2 x its size.
          const double own = static_cast<double>(reach) * static_cast<double>(reach) * static_cast<double>(de);
          const double rowsAfter = static_cast<double>(m_batch.rows + added);
          const auto columnsAfter = m_batch.columns + static_cast<size_t>(de);
          if(!m_batch.links.empty()
             && (rowsAfter * rowsAfter * static_cast<double>(columnsAfter) > kBatchSpread * (m_batch.ownWork + own) || columnsAfter > kBatchColumns))
            flushEliminationBatch();
          if(m_batch.rowOf.size() < m_blocks.size())
            m_batch.rowOf.resize(m_blocks.size(), 0);
          // Y = W L^-T, from H = L L^T (the damped block).
          const Matrix3T L = llt.matrixL();
          for(uint32_t i = first; i < last; i++) {
            const Edge &edge = m_edges[m_edgeOrder[i]];
            const BlockInfo &info = m_blocks[edge.reducedBlock];
            if(m_batch.rowOf[edge.reducedBlock] == 0) {
              m_batch.rowOf[edge.reducedBlock] = 1;// placed in rows when flushed
              m_batch.blocks.push_back(edge.reducedBlock);
              m_batch.rows += static_cast<size_t>(info.size);
            }
            const size_t at = m_batch.scaled.size();
            m_batch.scaled.resize(at + static_cast<size_t>(info.size) * static_cast<size_t>(de));
            const Eigen::Map<const DynamicT> W(m_edgeValues.data() + edge.values, info.size, de);
            Eigen::Map<DynamicT> Y(m_batch.scaled.data() + at, info.size, de);
            Y = W;
            L.topLeftCorner(de, de).transpose().triangularView<Eigen::Upper>().solveInPlace<Eigen::OnTheRight>(Y);
            m_batch.links.push_back({edge.reducedBlock, static_cast<uint32_t>(at), static_cast<uint32_t>(m_batch.columns), static_cast<uint32_t>(de)});
          }
          m_batch.columns += static_cast<size_t>(de);
          m_batch.ownWork += own;
          continue;
        }
      }
      // Take the eliminated block's effect off every pair of blocks linked to it.
      for(uint32_t i = first; i < last; i++) {
        const Edge &edgeA = m_edges[m_edgeOrder[i]];
        const BlockInfo &a = m_blocks[edgeA.reducedBlock];
        const double *scaledA = m_edgeScaled.data() + m_scaledAt[i - first];
        for(uint32_t j = first; j < last; j++) {
          const Edge &edgeB = m_edges[m_edgeOrder[j]];
          const BlockInfo &b = m_blocks[edgeB.reducedBlock];
          if(a.offset < b.offset)
            continue;// The matrix is symmetric: only blocks on or below the diagonal are kept.
          Eigen::Index stride = 0;
          double *values = pairValues(m_reduced, a, b, stride);
          if(a.size == 6 && b.size == 6 && de == 3) {
            const Eigen::Map<const Block63T> T(scaledA);
            const Eigen::Map<const Block63T> W(m_edgeValues.data() + edgeB.values);
            Eigen::Map<Block66T, 0, StridedT>(values, StridedT(stride)).noalias() -= T * W.transpose();
          } else {
            const Eigen::Map<const DynamicT> T(scaledA, a.size, de);
            const Eigen::Map<const DynamicT> W(m_edgeValues.data() + edgeB.values, b.size, de);
            Eigen::Map<Eigen::MatrixXd, 0, StridedT>(values, a.size, b.size, StridedT(stride)).noalias() -= T * W.transpose();
          }
        }
      }
    }
    if(!m_batch.links.empty())
      flushEliminationBatch();
    if(m_ni > 0) {
      const ClockT::time_point from = ClockT::now();
      const bool ok = eliminateInterior(dampingOf);
      m_timings.interior += std::chrono::duration<double>(ClockT::now() - from).count();
      if(!ok) {
        m_timings.eliminate += std::chrono::duration<double>(ClockT::now() - started).count();
        return false;
      }
    }
    if(m_dense && m_ni == 0 && m_n > m_denseLimit && !m_fillMeasured) {
      measureDenseFill();
      if(m_fill < m_denseFill) {
        m_preferSparse = true;
        m_switchToSparse = true;
        m_timings.eliminate += std::chrono::duration<double>(ClockT::now() - started).count();
        return false;
      }
    }
    const ClockT::time_point eliminated = ClockT::now();
    m_timings.eliminate += std::chrono::duration<double>(eliminated - started).count();

    if(m_n > 0) {
      if(!m_dense && m_patternChanged)
        rebuildSparsePattern();
      if(m_dense || m_factorDense) {
        // Factorised in place: the matrix is rebuilt from m_base for each solve anyway.
        if(m_factorDense)
          scatterToDense();
        Eigen::Map<Eigen::MatrixXd> S(m_dense ? m_reduced.data() : m_denseWork.data(), n, n);
        const Eigen::LLT<Eigen::Ref<Eigen::MatrixXd>> llt(S);
        if(llt.info() != Eigen::Success)
          return false;
        m_delta = llt.solve(m_rhs);
        // Each pivot over the diagonal entry it came from (as damped).
        double weakest = 1.0;
        for(Eigen::Index k = 0; k < n; k++) {
          const double entry = m_diag[k] + dampingOf(m_diag[k]);
          const double root = S(k, k);
          weakest = std::min(weakest, entry > 0 ? root * root / entry : 0.0);
        }
        m_weakestPivot = weakest;
      } else {
        double *out = m_sparse.valuePtr();
        for(const Slot &slot : m_slots) {
          const bool diagonal = slot.row == slot.col;
          for(uint32_t c = 0; c < slot.cols; c++) {
            const uint32_t firstRow = diagonal ? c : 0;
            std::memcpy(out + m_cscStart[slot.csc + c],
                        m_reduced.data() + slot.values + static_cast<size_t>(c) * slot.rows + firstRow,
                        (slot.rows - firstRow) * sizeof(double));
          }
        }
        m_sparseLLT.factorize(m_sparse);
        if(m_sparseLLT.info() != Eigen::Success)
          return false;
        m_delta = m_sparseLLT.solve(m_rhs);
      }
      if(!m_delta.allFinite())
        return false;
    }

    // The eliminated blocks follow from the others.
    double predicted = m_n > 0 ? -0.5 * m_g.dot(m_delta) : 0.0;
    if(m_n > 0) {
      for(Eigen::Index k = 0; k < n; k++)
        predicted += 0.5 * dampingOf(m_diag[k]) * m_delta[k] * m_delta[k];
    }
    if(m_ni > 0) {
      // delta = A^-1 (-g - C^T delta_reduced)
      m_interiorWork = -m_interiorG;
      if(m_n > 0)
        m_interiorWork.noalias() -= m_links * m_delta;
      m_interiorDelta = m_interiorLLT.solve(m_interiorWork);
      if(!m_interiorDelta.allFinite())
        return false;
      predicted -= 0.5 * m_interiorG.dot(m_interiorDelta);
      for(Eigen::Index k = 0; k < m_interiorDelta.size(); k++)
        predicted += 0.5 * dampingOf(m_interiorDiag[k]) * m_interiorDelta[k] * m_interiorDelta[k];
    }
    for(size_t e = 0; e < m_elimCount; e++) {
      const int de = m_blocks[m_elimBlocks[e]].size;
      Vector3T v = -m_elimG[e];
      for(uint32_t i = m_edgeStart[e]; i < m_edgeStart[e + 1]; i++) {
        const Edge &edge = m_edges[m_edgeOrder[i]];
        const BlockInfo &info = m_blocks[edge.reducedBlock];
        if(info.size == 6 && de == 3) {
          const Eigen::Map<const Block63T> W(m_edgeValues.data() + edge.values);
          v.noalias() -= W.transpose() * m_delta.segment<6>(info.offset);
        } else {
          const Eigen::Map<const DynamicT> W(m_edgeValues.data() + edge.values, info.size, de);
          v.head(de).noalias() -= W.transpose() * m_delta.segment(info.offset, info.size);
        }
      }
      const Vector3T delta = m_elimInv[e] * v;
      if(!delta.allFinite())
        return false;
      m_elimDelta[e] = delta;
      predicted -= 0.5 * m_elimG[e].dot(delta);
      for(int k = 0; k < de; k++)
        predicted += 0.5 * dampingOf(m_elimDiag[e][k]) * delta[k] * delta[k];
    }
    m_predicted = predicted;
    m_timings.factorise += std::chrono::duration<double>(ClockT::now() - eliminated).count();
    return true;
  }

  void SparseLM::flushEliminationBatch()
  {
    EliminationBatch &batch = m_batch;
    // The rows reached, in the reduced system's order.
    std::sort(batch.blocks.begin(), batch.blocks.end(), [&](uint32_t a, uint32_t b) { return m_blocks[a].offset < m_blocks[b].offset; });
    const auto n = static_cast<Eigen::Index>(m_n);
    Eigen::Map<Eigen::MatrixXd> S(m_reduced.data(), n, n);
    // Reaching most of the system, the panel is the system's own rows and the update goes straight onto it;
    // otherwise onto a compact matrix of the rows reached, added back block by block.
    const bool direct = 2 * batch.rows >= m_n;
    size_t row = 0;
    for(const uint32_t block : batch.blocks) {
      batch.rowOf[block] = static_cast<uint32_t>(1 + (direct ? m_blocks[block].offset : row));
      row += static_cast<size_t>(m_blocks[block].size);
    }
    const auto panelRows = static_cast<Eigen::Index>(direct ? m_n : batch.rows);
    batch.panel.setZero(panelRows, static_cast<Eigen::Index>(batch.columns));
    for(const auto &link : batch.links) {
      const BlockInfo &info = m_blocks[link.block];
      // Added: a block may be linked to the same reduced block by several terms.
      batch.panel.block(batch.rowOf[link.block] - 1, link.column, info.size, link.de) +=
        Eigen::Map<const Eigen::MatrixXd>(batch.scaled.data() + link.values, info.size, link.de);
    }
    if(direct) {
      S.selfadjointView<Eigen::Lower>().rankUpdate(batch.panel, -1.0);
    } else {
      batch.update.setZero(panelRows, panelRows);
      batch.update.selfadjointView<Eigen::Lower>().rankUpdate(batch.panel);
      // Lower triangle only, as the factorisation reads it.
      for(size_t j = 0; j < batch.blocks.size(); j++) {
        const BlockInfo &colBlock = m_blocks[batch.blocks[j]];
        const Eigen::Index uc = batch.rowOf[batch.blocks[j]] - 1;
        for(size_t i = j; i < batch.blocks.size(); i++) {
          const BlockInfo &rowBlock = m_blocks[batch.blocks[i]];
          const Eigen::Index ur = batch.rowOf[batch.blocks[i]] - 1;
          for(Eigen::Index c = 0; c < colBlock.size; c++) {
            const Eigen::Index r0 = i == j ? c : 0;
            double *out = m_reduced.data() + (static_cast<size_t>(colBlock.offset + c) * m_n + rowBlock.offset);
            const double *in = batch.update.data() + ((uc + c) * panelRows + ur);
            for(Eigen::Index r = r0; r < rowBlock.size; r++)
              out[r] -= in[r];
          }
        }
      }
    }
    batch.clear();
  }

  void SparseLM::EliminationBatch::clear()
  {
    for(const uint32_t block : blocks)
      rowOf[block] = 0;
    blocks.clear();
    links.clear();
    scaled.clear();
    rows = 0;
    columns = 0;
    ownWork = 0;
  }

  template <typename DampingT>
  bool SparseLM::eliminateInterior(const DampingT &dampingOf)
  {
    if(m_interior.changed) {
      m_interior.buildPattern(m_interiorSparse, m_interiorCsc, m_ni);
      m_interiorLLT.analyzePattern(m_interiorSparse);
    }
    m_interior.fill(m_interiorSparse, m_interiorCsc);
    // The diagonal entry is the first of each column of a diagonal block.
    double *values = m_interiorSparse.valuePtr();
    for(const uint32_t blockIndex : m_interiorBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      const Slot &slot = m_interior.slots[info.slot];
      for(uint32_t k = 0; k < info.size; k++)
        values[m_interiorCsc[slot.csc + k]] += dampingOf(m_interiorDiag[static_cast<Eigen::Index>(info.offset + k)]);
    }
    m_interiorLLT.factorize(m_interiorSparse);
    if(m_interiorLLT.info() != Eigen::Success)
      return false;
    if(m_n == 0)
      return true;
    // Y = L^-1 P C^T; the reduced system loses Y^T Y and its right-hand side gains Y^T L^-1 P g.
    m_linksSolved.noalias() = m_interiorLLT.permutationP() * m_links;
    m_interiorLLT.matrixL().solveInPlace(m_linksSolved);
    m_interiorWork.noalias() = m_interiorLLT.permutationP() * m_interiorG;
    m_interiorLLT.matrixL().solveInPlace(m_interiorWork);
    const auto n = static_cast<Eigen::Index>(m_n);
    Eigen::Map<Eigen::MatrixXd> S(m_reduced.data(), n, n);
    S.selfadjointView<Eigen::Lower>().rankUpdate(m_linksSolved.transpose(), -1.0);
    m_rhs.noalias() += m_linksSolved.transpose() * m_interiorWork;
    return true;
  }

  void SparseLM::BlockStore::reset()
  {
    slots.clear();
    values.clear();
    keys.assign(1024, 0);
    slotOf.assign(1024, 0);
    used = 0;
    changed = true;
  }

  uint32_t SparseLM::BlockStore::addDiagonal(uint32_t offset, uint8_t size)
  {
    Slot slot;
    slot.row = offset;
    slot.col = offset;
    slot.rows = size;
    slot.cols = size;
    slot.values = static_cast<uint32_t>(values.size());
    values.resize(values.size() + static_cast<size_t>(size) * size, 0.0);
    slots.push_back(slot);
    changed = true;
    return static_cast<uint32_t>(slots.size() - 1);
  }

  double *SparseLM::BlockStore::pair(uint32_t rowOffset, uint8_t rows, uint32_t colOffset, uint8_t cols)
  {
    const uint64_t key = ((static_cast<uint64_t>(rowOffset) + 1) << 32) | colOffset;
    size_t mask = keys.size() - 1;
    for(size_t at = mix(key) & mask;; at = (at + 1) & mask) {
      if(keys[at] == key)
        return values.data() + slots[slotOf[at]].values;
      if(keys[at] == 0)
        break;
    }
    if((used + 1) * 2 > keys.size()) {
      std::vector<uint64_t> newKeys(keys.size() * 2, 0);
      std::vector<uint32_t> newSlots(newKeys.size(), 0);
      mask = newKeys.size() - 1;
      for(size_t i = 0; i < keys.size(); i++) {
        if(keys[i] == 0)
          continue;
        size_t at = mix(keys[i]) & mask;
        while(newKeys[at] != 0)
          at = (at + 1) & mask;
        newKeys[at] = keys[i];
        newSlots[at] = slotOf[i];
      }
      keys.swap(newKeys);
      slotOf.swap(newSlots);
    }
    Slot slot;
    slot.row = rowOffset;
    slot.col = colOffset;
    slot.rows = rows;
    slot.cols = cols;
    slot.values = static_cast<uint32_t>(values.size());
    values.resize(values.size() + static_cast<size_t>(rows) * cols, 0.0);
    size_t at = mix(key) & mask;
    while(keys[at] != 0)
      at = (at + 1) & mask;
    keys[at] = key;
    slotOf[at] = static_cast<uint32_t>(slots.size());
    slots.push_back(slot);
    used++;
    changed = true;
    return values.data() + slot.values;
  }

  void SparseLM::BlockStore::buildPattern(Eigen::SparseMatrix<double> &matrix, std::vector<uint32_t> &cscStart, size_t unknowns)
  {
    using StorageIndexT = Eigen::SparseMatrix<double>::StorageIndex;
    std::vector<uint32_t> order(slots.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
      const Slot &sa = slots[a];
      const Slot &sb = slots[b];
      return sa.col != sb.col ? sa.col < sb.col : sa.row < sb.row;
    });
    size_t columns = 0;
    size_t nonZeros = 0;
    for(Slot &slot : slots) {
      slot.csc = static_cast<uint32_t>(columns);
      columns += slot.cols;
      const size_t count = static_cast<size_t>(slot.rows) * slot.cols;
      nonZeros += slot.row == slot.col ? (count + slot.rows) / 2 : count;
    }
    cscStart.resize(columns);
    const auto n = static_cast<Eigen::Index>(unknowns);
    matrix.resize(n, n);
    matrix.resizeNonZeros(static_cast<Eigen::Index>(nonZeros));
    auto *outer = matrix.outerIndexPtr();
    auto *inner = matrix.innerIndexPtr();
    uint32_t at = 0;
    for(size_t i = 0; i < order.size();) {
      size_t end = i;
      while(end < order.size() && slots[order[end]].col == slots[order[i]].col)
        end++;
      const Slot &head = slots[order[i]];
      for(uint32_t c = 0; c < head.cols; c++) {
        outer[head.col + c] = static_cast<StorageIndexT>(at);
        for(size_t k = i; k < end; k++) {
          const Slot &slot = slots[order[k]];
          cscStart[slot.csc + c] = at;
          const uint32_t firstRow = slot.row == slot.col ? c : 0;
          for(uint32_t r = firstRow; r < slot.rows; r++)
            inner[at++] = static_cast<StorageIndexT>(slot.row + r);
        }
      }
      i = end;
    }
    outer[n] = static_cast<StorageIndexT>(at);
    std::fill(matrix.valuePtr(), matrix.valuePtr() + nonZeros, 0.0);
    changed = false;
  }

  void SparseLM::BlockStore::fill(Eigen::SparseMatrix<double> &matrix, const std::vector<uint32_t> &cscStart) const
  {
    double *out = matrix.valuePtr();
    for(const Slot &slot : slots) {
      const bool diagonal = slot.row == slot.col;
      for(uint32_t c = 0; c < slot.cols; c++) {
        const uint32_t firstRow = diagonal ? c : 0;
        std::memcpy(out + cscStart[slot.csc + c], values.data() + slot.values + static_cast<size_t>(c) * slot.rows + firstRow,
                    (slot.rows - firstRow) * sizeof(double));
      }
    }
  }

  bool SparseLM::invertReduced()
  {
    // eliminateAndSolve() has just factorised the reduced system without damping.
    if(m_dense || m_factorDense) {
      const auto n = static_cast<Eigen::Index>(m_n);
      const Eigen::Map<const Eigen::MatrixXd> L(m_dense ? m_reduced.data() : m_denseWork.data(), n, n);
      m_covariance.setIdentity(n, n);
      L.triangularView<Eigen::Lower>().solveInPlace(m_covariance);
      L.transpose().triangularView<Eigen::Upper>().solveInPlace(m_covariance);
      if(!m_covariance.allFinite())
        return false;
    }
    m_covarianceValid = true;
    return true;
  }

  Eigen::MatrixXd SparseLM::covariance(Block a, Block b) const
  {
    RavlAssertMsg(hasCovariance(), "SparseLM::covariance: call computeCovariance() first, and check what it returns.");
    const BlockInfo &ia = m_blocks[a.index];
    const BlockInfo &ib = m_blocks[b.index];
    RavlAssertMsg(!ia.removed && !ib.removed, "SparseLM::covariance: the block was removed.");
    const auto na = static_cast<Eigen::Index>(ia.size);
    const auto nb = static_cast<Eigen::Index>(ib.size);
    if(ia.fixed || ib.fixed || !hasCovariance())
      return Eigen::MatrixXd::Zero(na, nb);
    if(ia.eliminated || ia.interior || ib.eliminated || ib.interior) {
      RavlAssertMsg(a.index == b.index, "SparseLM::covariance: between two blocks only if both are kept (Eliminate::No).");
      return eliminatedCovariance(ia);
    }
    if(m_dense || m_factorDense)
      return m_covariance.block(static_cast<Eigen::Index>(ia.offset), static_cast<Eigen::Index>(ib.offset), na, nb);
    Eigen::MatrixXd columns = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(m_n), nb);
    for(Eigen::Index k = 0; k < nb; k++)
      columns(static_cast<Eigen::Index>(ib.offset) + k, k) = 1.0;
    const Eigen::MatrixXd solved = m_sparseLLT.solve(columns);
    return solved.middleRows(static_cast<Eigen::Index>(ia.offset), na);
  }

  Eigen::MatrixXd SparseLM::eliminatedCovariance(const BlockInfo &info) const
  {
    const auto n = static_cast<Eigen::Index>(m_n);
    const auto size = static_cast<Eigen::Index>(info.size);
    // With the unknowns ordered (this kind, kept) the normal matrix is [A C; C^T B], and the covariance of the
    // first part is A^-1 + (A^-1 C) S^-1 (A^-1 C)^T, S^-1 being the covariance of the kept blocks.
    Eigen::MatrixXd own;//!< The block's part of A^-1.
    Eigen::MatrixXd links;//!< Its part of C^T A^-1: a row for each kept unknown.
    if(info.eliminated) {
      const size_t e = info.offset;
      own = m_elimInv[e].topLeftCorner(size, size);
      links = Eigen::MatrixXd::Zero(n, size);
      for(uint32_t i = m_edgeStart[e]; i < m_edgeStart[e + 1]; i++) {
        const Edge &edge = m_edges[m_edgeOrder[i]];
        const BlockInfo &kept = m_blocks[edge.reducedBlock];
        const Eigen::Map<const Eigen::MatrixXd> W(m_edgeValues.data() + edge.values, kept.size, size);
        links.middleRows(static_cast<Eigen::Index>(kept.offset), kept.size).noalias() += W * own;
      }
    } else {
      Eigen::MatrixXd columns = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(m_ni), size);
      for(Eigen::Index k = 0; k < size; k++)
        columns(static_cast<Eigen::Index>(info.offset) + k, k) = 1.0;
      const Eigen::MatrixXd solved = m_interiorLLT.solve(columns);
      own = solved.middleRows(static_cast<Eigen::Index>(info.offset), size);
      links = m_links.transpose() * solved;
    }
    if(m_n == 0)
      return own;
    Eigen::MatrixXd spread;
    if(m_dense || m_factorDense)
      spread = m_covariance.selfadjointView<Eigen::Lower>() * links;
    else
      spread = m_sparseLLT.solve(links);
    return own + links.transpose() * spread;
  }

  void SparseLM::addGradientValues(Block a, const double *g)
  {
    const BlockInfo &info = m_blocks[a.index];
    const Eigen::Map<const Eigen::VectorXd> values(g, info.size);
    if(info.eliminated)
      m_elimG[info.offset].head(info.size) += values;
    else if(info.interior)
      m_interiorG.segment(info.offset, info.size) += values;
    else
      m_g.segment(info.offset, info.size) += values;
  }

  void SparseLM::addHessianValues(Block a, Block b, const double *P, bool same)
  {
    const BlockInfo &ia = m_blocks[a.index];
    const BlockInfo &ib = m_blocks[b.index];
    const Eigen::Index na = ia.size;
    const Eigen::Index nb = ib.size;
    const Eigen::Map<const Eigen::MatrixXd> M(P, na, nb);
    if(ia.eliminated && ib.eliminated) {
      RavlAssertMsg(a.index == b.index, "A term may depend on only one eliminated block.");
      m_elimH[ia.offset].topLeftCorner(na, nb) += M;
      if(!same)
        m_elimH[ia.offset].topLeftCorner(nb, na) += M.transpose();
      return;
    }
    if(ia.interior && ib.interior) {
      if(a.index == b.index) {
        Eigen::Map<Eigen::MatrixXd> H(m_interior.values.data() + m_interior.slots[ia.slot].values, na, nb);
        H += M;
        if(!same)
          H += M.transpose();
      } else if(ia.offset > ib.offset) {
        Eigen::Map<Eigen::MatrixXd>(m_interior.pair(ia.offset, ia.size, ib.offset, ib.size), na, nb) += M;
      } else {
        Eigen::Map<Eigen::MatrixXd>(m_interior.pair(ib.offset, ib.size, ia.offset, ia.size), nb, na) += M.transpose();
      }
      return;
    }
    if(ia.interior || ib.interior) {
      RavlAssertMsg(!ia.eliminated && !ib.eliminated, "A term may not depend on both a Schur block and an Eliminate::Sparse block.");
      if(ia.interior)
        m_links.block(ia.offset, ib.offset, na, nb) += M;
      else
        m_links.block(ib.offset, ia.offset, nb, na) += M.transpose();
      return;
    }
    if(ia.eliminated != ib.eliminated) {
      const size_t at = m_edgeValues.size();
      Edge edge;
      edge.values = static_cast<uint32_t>(at);
      m_edgeValues.resize(at + static_cast<size_t>(na * nb));
      if(ib.eliminated) {
        edge.reducedBlock = a.index;
        edge.elim = ib.offset;
        Eigen::Map<Eigen::MatrixXd>(m_edgeValues.data() + at, na, nb) = M;
      } else {
        edge.reducedBlock = b.index;
        edge.elim = ia.offset;
        Eigen::Map<Eigen::MatrixXd>(m_edgeValues.data() + at, nb, na) = M.transpose();
      }
      m_edges.push_back(edge);
      return;
    }
    Eigen::Index stride = 0;
    if(a.index == b.index) {
      double *values = slotValues(m_base, m_slots[ia.slot], stride);
      Eigen::Map<Eigen::MatrixXd, 0, StridedT> H(values, na, nb, StridedT(stride));
      H += M;
      if(!same)
        H += M.transpose();
    } else if(ia.offset > ib.offset) {
      double *values = pairValues(m_base, ia, ib, stride);
      Eigen::Map<Eigen::MatrixXd, 0, StridedT>(values, na, nb, StridedT(stride)) += M;
    } else {
      double *values = pairValues(m_base, ib, ia, stride);
      Eigen::Map<Eigen::MatrixXd, 0, StridedT>(values, nb, na, StridedT(stride)) += M.transpose();
    }
  }

  void SparseLM::rebuildSparsePattern()
  {
    // Slots in the order of the matrix: by column block, then row block.
    std::vector<uint32_t> order(m_slots.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
      const Slot &sa = m_slots[a];
      const Slot &sb = m_slots[b];
      return sa.col != sb.col ? sa.col < sb.col : sa.row < sb.row;
    });
    size_t columns = 0;
    size_t nonZeros = 0;
    for(Slot &slot : m_slots) {
      slot.csc = static_cast<uint32_t>(columns);
      columns += slot.cols;
      const size_t count = static_cast<size_t>(slot.rows) * slot.cols;
      nonZeros += slot.row == slot.col ? (count + slot.rows) / 2 : count;
    }
    m_fill = static_cast<double>(nonZeros) / (0.5 * static_cast<double>(m_n) * static_cast<double>(m_n + 1));
    m_fillMeasured = true;
    m_factorDense = m_fill >= m_denseFill && m_n <= m_denseMost;
    m_patternChanged = false;
    if(m_factorDense) {
      m_denseWork.resize(static_cast<Eigen::Index>(m_n), static_cast<Eigen::Index>(m_n));
      return;
    }
    m_denseWork.resize(0, 0);
    m_cscStart.resize(columns);
    const auto n = static_cast<Eigen::Index>(m_n);
    m_sparse.resize(n, n);
    m_sparse.resizeNonZeros(static_cast<Eigen::Index>(nonZeros));
    auto *outer = m_sparse.outerIndexPtr();
    auto *inner = m_sparse.innerIndexPtr();
    uint32_t at = 0;
    for(size_t i = 0; i < order.size();) {
      // All the slots of one column block.
      size_t end = i;
      while(end < order.size() && m_slots[order[end]].col == m_slots[order[i]].col)
        end++;
      const Slot &head = m_slots[order[i]];
      for(uint32_t c = 0; c < head.cols; c++) {
        outer[head.col + c] = static_cast<Eigen::SparseMatrix<double>::StorageIndex>(at);
        for(size_t k = i; k < end; k++) {
          const Slot &slot = m_slots[order[k]];
          m_cscStart[slot.csc + c] = at;
          const uint32_t firstRow = slot.row == slot.col ? c : 0;
          for(uint32_t r = firstRow; r < slot.rows; r++)
            inner[at++] = static_cast<Eigen::SparseMatrix<double>::StorageIndex>(slot.row + r);
        }
      }
      i = end;
    }
    outer[n] = static_cast<Eigen::SparseMatrix<double>::StorageIndex>(at);
    std::fill(m_sparse.valuePtr(), m_sparse.valuePtr() + nonZeros, 0.0);
    m_sparseLLT.analyzePattern(m_sparse);
  }

  void SparseLM::measureDenseFill()
  {
    // How much of the lower triangle is in blocks that hold anything.
    const size_t n = m_n;
    size_t used = 0;
    for(size_t i = 0; i < m_reducedBlocks.size(); i++) {
      const BlockInfo &row = m_blocks[m_reducedBlocks[i]];
      for(size_t j = 0; j <= i; j++) {
        const BlockInfo &col = m_blocks[m_reducedBlocks[j]];
        bool any = false;
        for(size_t c = 0; c < col.size && !any; c++) {
          const double *values = m_reduced.data() + (static_cast<size_t>(col.offset) + c) * n + row.offset;
          for(size_t r = 0; r < row.size; r++) {
            if(values[r] != 0.0) {
              any = true;
              break;
            }
          }
        }
        if(any)
          used += i == j ? (static_cast<size_t>(row.size) * (row.size + 1u)) / 2 : static_cast<size_t>(row.size) * col.size;
      }
    }
    m_fill = static_cast<double>(used) / (0.5 * static_cast<double>(n) * static_cast<double>(n + 1));
    m_fillMeasured = true;
  }

  void SparseLM::scatterToDense()
  {
    m_denseWork.setZero();
    const size_t n = m_n;
    double *out = m_denseWork.data();
    for(const Slot &slot : m_slots) {
      for(uint32_t c = 0; c < slot.cols; c++) {
        std::memcpy(out + (static_cast<size_t>(slot.col) + c) * n + slot.row,
                    m_reduced.data() + slot.values + static_cast<size_t>(c) * slot.rows,
                    slot.rows * sizeof(double));
      }
    }
  }

  void SparseLM::saveStates()
  {
    for(const BlockInfo &info : m_blocks) {
      if(!info.fixed)
        std::memcpy(m_backup.data() + info.backup, info.state, info.bytes);
    }
  }

  void SparseLM::restoreStates()
  {
    for(const BlockInfo &info : m_blocks) {
      if(!info.fixed)
        std::memcpy(info.state, m_backup.data() + info.backup, info.bytes);
    }
  }

  void SparseLM::applyStep()
  {
    for(const uint32_t blockIndex : m_reducedBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      info.retract(info.state, m_delta.data() + info.offset, info.size);
    }
    for(size_t e = 0; e < m_elimCount; e++) {
      const BlockInfo &info = m_blocks[m_elimBlocks[e]];
      info.retract(info.state, m_elimDelta[e].data(), info.size);
    }
    for(const uint32_t blockIndex : m_interiorBlocks) {
      const BlockInfo &info = m_blocks[blockIndex];
      info.retract(info.state, m_interiorDelta.data() + info.offset, info.size);
    }
  }

  double SparseLM::gradientMax() const
  {
    double largest = m_n > 0 ? m_g.lpNorm<Eigen::Infinity>() : 0.0;
    for(const Vector3T &g : m_elimG)
      largest = std::max(largest, g.lpNorm<Eigen::Infinity>());
    if(m_ni > 0)
      largest = std::max(largest, m_interiorG.lpNorm<Eigen::Infinity>());
    return largest;
  }

  double SparseLM::stepNorm() const
  {
    double sum = m_n > 0 ? m_delta.squaredNorm() : 0.0;
    for(const Vector3T &delta : m_elimDelta)
      sum += delta.squaredNorm();
    if(m_ni > 0)
      sum += m_interiorDelta.squaredNorm();
    return std::sqrt(sum);
  }

}// namespace Ravl2
