#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/SparseLM.hh"
#include "Ravl2/Threads.hh"
#include "Ravl2/LeastSquares/DenseCholesky.hh"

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
    //! Pairs of blocks wait for the effect of eliminated blocks to come off together, up to this many values of
    //! scaled links (16 MB).
    constexpr size_t kPendingValues = size_t(1) << 21;
    //! Each thread taking pairs off gets at least this many.
    constexpr size_t kPairsPerThread = 20000;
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

  namespace
  {
    //! Each pivot of a sparse factorisation over the diagonal entry it came from, by unknown (in the order before
    //! the factorisation's own); 'entry(k)' is unknown k's diagonal entry (0 for one that no term depends on).
    template <typename LLT, typename EntryT>
    void sparsePivotShares(Eigen::VectorXd &shares, const LLT &llt, Eigen::Index n, const EntryT &entry)
    {
      const auto &L = llt.matrixL().nestedExpression();
      const auto &P = llt.permutationP().indices();
      shares.resize(n);
      for(Eigen::Index k = 0; k < n; k++) {
        const Eigen::Index at = P[k];
        const double root = L.coeff(at, at);
        const double e = entry(k);
        shares[k] = e > 0 ? root * root / e : 0.0;
      }
    }
  }// namespace

  namespace
  {
    //! values -= T W^T for 6 x 3 T and W (column-major), into a 6 x 6 block whose columns are 'stride' apart,
    //! written out: Eigen's expression into a strided map was a third of a bundle adjustment's solve. The sums
    //! are in Eigen's order (k = 0, 1, 2), so the bits are the same. (Marking the pointers __restrict let it
    //! vectorise, with no gain: the time is in reaching the reduced system's memory.)
    inline void subtractProduct63(double *values, Eigen::Index stride, const double *T, const double *W)
    {
      for(Eigen::Index c = 0; c < 6; c++) {
        double *column = values + c * stride;
        const double w0 = W[c];
        const double w1 = W[6 + c];
        const double w2 = W[12 + c];
        for(Eigen::Index r = 0; r < 6; r++)
          column[r] -= T[r] * w0 + T[6 + r] * w1 + T[12 + r] * w2;
      }
    }
  }// namespace

  void SparseLM::applyPendingPairs()
  {
    if(m_pending.empty())
      return;
    using DynamicT = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, 0, Eigen::Dynamic, 3>;
    // Part 'part' of 'parts' takes the columns of the reduced blocks whose index is 'part' modulo 'parts'. Each
    // element of the reduced system is changed by one part only, in the same order as by one thread (eliminated
    // blocks in turn, then links i, then j), so the sums, and the bits, don't depend on the number of threads.
    auto run = [this](unsigned part, unsigned parts) {
      std::vector<uint32_t> owned;
      for(const uint32_t e : m_pending) {
        const int de = m_blocks[m_elimBlocks[e]].size;
        const uint32_t first = m_edgeStart[e];
        const uint32_t last = m_edgeStart[e + 1];
        owned.clear();
        for(uint32_t j = first; j < last; j++)
          if(m_edges[m_edgeOrder[j]].reducedBlock % parts == part)
            owned.push_back(j);
        if(owned.empty())
          continue;
        for(uint32_t i = first; i < last; i++) {
          const BlockInfo &a = m_blocks[m_edges[m_edgeOrder[i]].reducedBlock];
          const double *scaledA = m_edgeScaled.data() + m_scaledAt[i];
          for(const uint32_t j : owned) {
            const Edge &edgeB = m_edges[m_edgeOrder[j]];
            const BlockInfo &b = m_blocks[edgeB.reducedBlock];
            if(a.offset < b.offset)
              continue;// The matrix is symmetric: only blocks on or below the diagonal are kept.
            Eigen::Index stride = 0;
            double *values = pairValues(m_reduced, a, b, stride);
            if(a.size == 6 && b.size == 6 && de == 3) {
              subtractProduct63(values, stride, scaledA, m_edgeValues.data() + edgeB.values);
            } else {
              const Eigen::Map<const DynamicT> T(scaledA, a.size, de);
              const Eigen::Map<const DynamicT> W(m_edgeValues.data() + edgeB.values, b.size, de);
              Eigen::Map<Eigen::MatrixXd, 0, StridedT>(values, a.size, b.size, StridedT(stride)).noalias() -= T * W.transpose();
            }
          }
        }
      }
    };
    // Threads only for a dense system (its pairs' places are fixed) and enough work to share.
    unsigned parts = m_dense ? threadsFor(m_threads) : 1u;
    parts = static_cast<unsigned>(std::min<size_t>(parts, std::max<size_t>(1, m_pendingPairs / kPairsPerThread)));
    if(parts <= 1) {
      run(0, 1);
    } else {
      std::vector<std::jthread> workers;
      for(unsigned part = 1; part < parts; part++) {
        try {
          workers.emplace_back(run, part, parts);
        } catch(const std::system_error &) {
          run(part, parts);// Out of threads: done here instead, which changes no sum.
        }
      }
      run(0, parts);
    }// The workers join here.
    m_pending.clear();
    m_pendingPairs = 0;
    m_edgeScaled.clear();
  }

  bool SparseLM::eliminateAndSolve(double damping, DampingScale scale)
  {
    using ClockT = std::chrono::steady_clock;
    const ClockT::time_point started = ClockT::now();
    m_weakestEliminatedPivot = std::numeric_limits<double>::quiet_NaN();
    m_weakestEliminated = Block().index;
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
    m_stepDamping = StepDamping {scale == DampingScale::Diagonal, damping, floor, uniform};
    auto dampingOf = [&](double diagonal) { return m_stepDamping.of(diagonal); };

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
    m_pending.clear();
    m_pendingPairs = 0;
    m_edgeScaled.clear();
    m_scaledAt.resize(m_edgeOrder.size());

    using Block63T = Matrix<double, 6, 3>;
    using DynamicT = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, 0, Eigen::Dynamic, 3>;
    for(size_t e = 0; e < m_elimCount; e++) {
      const int de = m_blocks[m_elimBlocks[e]].size;
      Matrix3T H = m_elimH[e];
      for(int k = 0; k < de; k++)
        H(k, k) += dampingOf(m_elimDiag[e][k]);
      {
        // How well the block's own terms fix it: the smallest eigenvalue of its undamped matrix over the largest.
        // Unlike a pivot share it doesn't depend on which way the weak direction lies (a far point seen along
        // an axis is as weak as one seen across them), nor on the damping. Zero for a block nothing fixes.
        const auto own = m_elimH[e].topLeftCorner(de, de);
        double ratio = 0.0;
        if(de == 3) {
          Eigen::SelfAdjointEigenSolver<Matrix3T> eig;
          eig.computeDirect(m_elimH[e], Eigen::EigenvaluesOnly);
          const auto values = eig.eigenvalues();
          ratio = values[2] > 0 ? std::max(values[0], 0.0) / values[2] : 0.0;
        } else {
          const Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> eig(own, Eigen::EigenvaluesOnly);
          const auto &values = eig.eigenvalues();
          ratio = values[de - 1] > 0 ? std::max(values[0], 0.0) / values[de - 1] : 0.0;
        }
        noteEliminatedPivot(ratio, m_elimBlocks[e]);
      }
      const Eigen::LLT<Matrix3T> llt(H);
      if(llt.info() != Eigen::Success) {
        noteEliminatedPivot(0.0, m_elimBlocks[e]);// the block that couldn't be solved is the one to name
        return false;
      }
      const Matrix3T inv = llt.solve(Matrix3T::Identity());
      if(!inv.allFinite())
        return false;
      m_elimInv[e] = inv;

      const uint32_t first = m_edgeStart[e];
      const uint32_t last = m_edgeStart[e + 1];
      if(first == last)
        continue;
      // Each link's block times the inverse, kept with those of the other eliminated blocks whose pairs are
      // waiting (see applyPendingPairs()).
      if(m_edgeScaled.size() >= kPendingValues)
        applyPendingPairs();
      size_t scratch = m_edgeScaled.size();
      {
        size_t needed = scratch;
        for(uint32_t i = first; i < last; i++)
          needed += static_cast<size_t>(m_blocks[m_edges[m_edgeOrder[i]].reducedBlock].size) * static_cast<size_t>(de);
        m_edgeScaled.resize(needed);
      }
      for(uint32_t i = first; i < last; i++) {
        const Edge &edge = m_edges[m_edgeOrder[i]];
        const BlockInfo &info = m_blocks[edge.reducedBlock];
        m_scaledAt[i] = static_cast<uint32_t>(scratch);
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
             && (rowsAfter * rowsAfter * static_cast<double>(columnsAfter) > kBatchSpread * (m_batch.ownWork + own) || columnsAfter > kBatchColumns)) {
            applyPendingPairs();// the pairs of blocks before this batch come off first, as they always have
            flushEliminationBatch();
          }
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
      // Its effect comes off every pair of blocks linked to it, with those of the blocks after it, a chunk at a
      // time. A sparse system's pairs come off at once: finding their slots may grow the store.
      m_pending.push_back(static_cast<uint32_t>(e));
      m_pendingPairs += static_cast<size_t>(last - first) * static_cast<size_t>(last - first + 1) / 2;
      if(!m_dense)
        applyPendingPairs();
    }
    applyPendingPairs();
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
    if(!m_held.empty()) {
      // The diagonal left is the one the pivot shares below measure against, so a held unknown reads as 1.
      holdInReduced([&](Eigen::Index k) { return m_diag[k] > 0 ? m_diag[k] + dampingOf(m_diag[k]) : 1.0; });
    }

    if(m_n > 0) {
      if(!m_dense && m_patternChanged)
        rebuildSparsePattern();
      if(m_dense || m_factorDense) {
        // Factorised in place: the matrix is rebuilt from m_base for each solve anyway.
        if(m_factorDense)
          scatterToDense();
        Eigen::Map<Eigen::MatrixXd> S(m_dense ? m_reduced.data() : m_denseWork.data(), n, n);
        if(numericsFor(m_numerics) == NumericsMode::Fast && detail::fastCholeskyAvailable()) {
          m_delta.resize(n);
          if(!detail::choleskySolveFast(S.data(), n, m_rhs.data(), m_delta.data(), threadsFor(m_threads)))
            return false;
        } else {
          const Eigen::LLT<Eigen::Ref<Eigen::MatrixXd>> llt(S);
          if(llt.info() != Eigen::Success)
            return false;
          m_delta = llt.solve(m_rhs);
        }
        // Each pivot over the diagonal entry it came from (as damped).
        double weakest = 1.0;
        for(Eigen::Index k = 0; k < n; k++) {
          // An unknown no term depends on counts as 0, as when factorised sparsely.
          const double entry = m_diag[k] > 0 ? m_diag[k] + dampingOf(m_diag[k]) : 0.0;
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
#ifndef RAVL2_HAVE_CHOLMOD
        {
          Eigen::VectorXd shares;
          sparsePivotShares(shares, m_sparseLLT, n, [&](Eigen::Index k) { return m_diag[k] > 0 ? m_diag[k] + dampingOf(m_diag[k]) : 0.0; });
          m_weakestPivot = std::min(1.0, shares.minCoeff());
        }
#endif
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


  void SparseLM::noteEliminatedPivot(double share, uint32_t block)
  {
    if(std::isnan(m_weakestEliminatedPivot) || share < m_weakestEliminatedPivot) {
      m_weakestEliminatedPivot = share;
      m_weakestEliminated = block;
    }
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
    {
      Eigen::VectorXd shares;
      sparsePivotShares(shares, m_interiorLLT, static_cast<Eigen::Index>(m_ni), [&](Eigen::Index k) {
        return m_interiorDiag[k] > 0 ? m_interiorDiag[k] + dampingOf(m_interiorDiag[k]) : 0.0;
      });
      for(const uint32_t blockIndex : m_interiorBlocks) {
        const BlockInfo &info = m_blocks[blockIndex];
        noteEliminatedPivot(shares.segment(static_cast<Eigen::Index>(info.offset), info.size).minCoeff(), blockIndex);
      }
    }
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
    const bool aKept = !ia.eliminated && !ia.interior;
    const bool bKept = !ib.eliminated && !ib.interior;
    if(aKept && bKept) {
      if(m_dense || m_factorDense)
        return m_covariance.block(static_cast<Eigen::Index>(ia.offset), static_cast<Eigen::Index>(ib.offset), na, nb);
      Eigen::MatrixXd columns = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(m_n), nb);
      for(Eigen::Index k = 0; k < nb; k++)
        columns(static_cast<Eigen::Index>(ib.offset) + k, k) = 1.0;
      const Eigen::MatrixXd solved = m_sparseLLT.solve(columns);
      return solved.middleRows(static_cast<Eigen::Index>(ia.offset), na);
    }
    // With the normal matrix [A C; C^T B] (eliminated blocks first) and S^-1 the kept blocks' covariance, the
    // inverse is [A^-1 + A^-1 C S^-1 C^T A^-1, -A^-1 C S^-1; -S^-1 C^T A^-1, S^-1].
    if(!bKept && aKept)
      return covariance(b, a).transpose();
    Eigen::MatrixXd ownA;
    Eigen::MatrixXd linksA;
    eliminatedParts(ia, ownA, linksA);
    if(bKept) {
      if(m_n == 0)
        return Eigen::MatrixXd::Zero(na, nb);
      return -keptCovarianceTimes(linksA).middleRows(static_cast<Eigen::Index>(ib.offset), nb).transpose();
    }
    Eigen::MatrixXd ownB;
    Eigen::MatrixXd linksB;
    if(a.index == b.index) {
      ownB = ownA;
      linksB = linksA;
    } else {
      eliminatedParts(ib, ownB, linksB);
    }
    // A^-1's block between them: its own for one block; between two Eliminate::Sparse blocks, from the interior
    // factorisation; none between Schur blocks or across the two kinds (no term links them).
    Eigen::MatrixXd result;
    if(a.index == b.index) {
      result = ownA;
    } else if(ia.interior && ib.interior) {
      Eigen::MatrixXd columns = Eigen::MatrixXd::Zero(static_cast<Eigen::Index>(m_ni), nb);
      for(Eigen::Index k = 0; k < nb; k++)
        columns(static_cast<Eigen::Index>(ib.offset) + k, k) = 1.0;
      result = m_interiorLLT.solve(columns).middleRows(static_cast<Eigen::Index>(ia.offset), na);
    } else {
      result = Eigen::MatrixXd::Zero(na, nb);
    }
    if(m_n > 0)
      result.noalias() += linksA.transpose() * keptCovarianceTimes(linksB);
    return result;
  }

  void SparseLM::eliminatedParts(const BlockInfo &info, Eigen::MatrixXd &own, Eigen::MatrixXd &links) const
  {
    const auto n = static_cast<Eigen::Index>(m_n);
    const auto size = static_cast<Eigen::Index>(info.size);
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
  }

  Eigen::MatrixXd SparseLM::keptCovarianceTimes(const Eigen::MatrixXd &x) const
  {
    if(m_dense || m_factorDense)
      return m_covariance.selfadjointView<Eigen::Lower>() * x;
    return m_sparseLLT.solve(x);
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

  void SparseLM::setBounds(Block block, const Eigen::VectorXd &lower, const Eigen::VectorXd &upper)
  {
    const BlockInfo &info = m_blocks.at(block.index);
    if(info.removed)
      throw std::invalid_argument("SparseLM::setBounds: the block was removed.");
    if(!info.additive || info.eliminated || info.interior)
      throw std::invalid_argument("SparseLM::setBounds: only kept blocks of doubles (a double, Vector<double, N>, Eigen::VectorXd) can have bounds.");
    if(lower.size() != info.size || upper.size() != info.size)
      throw std::invalid_argument(fmt::format("SparseLM::setBounds: the block has {} elements; the bounds have {} and {}.", info.size, lower.size(), upper.size()));
    for(Eigen::Index i = 0; i < lower.size(); i++) {
      if(!(lower[i] <= upper[i]))
        throw std::invalid_argument(fmt::format("SparseLM::setBounds: element {} has lower bound {} above upper bound {}.", i, lower[i], upper[i]));
    }
    for(Bounds &bounds : m_bounds) {
      if(bounds.block == block.index) {
        bounds.lower = lower;
        bounds.upper = upper;
        return;
      }
    }
    m_bounds.push_back(Bounds {block.index, lower, upper});
  }

  void SparseLM::clearBounds(Block block)
  {
    std::erase_if(m_bounds, [&](const Bounds &bounds) { return bounds.block == block.index; });
    // Only this block's elements stop being held; the others' still describe the last solve.
    const BlockInfo &info = m_blocks.at(block.index);
    if(!m_layoutValid) {
      m_held.clear();
      return;
    }
    const auto first = static_cast<Eigen::Index>(info.offset);
    std::erase_if(m_held, [&](Eigen::Index k) { return k >= first && k < first + info.size; });
  }

  bool SparseLM::isHeldAtBound(Block block, int index) const
  {
    const BlockInfo &info = m_blocks.at(block.index);
    if(!m_layoutValid || info.fixed || info.removed || info.eliminated || info.interior || index < 0 || index >= info.size)
      return false;
    const auto k = static_cast<Eigen::Index>(info.offset) + index;
    return std::find(m_held.begin(), m_held.end(), k) != m_held.end();
  }

  void SparseLM::clampToBounds(bool step)
  {
    struct Cut {
      const BlockInfo *block;
      Eigen::Index k;
      double cut;
    };
    std::vector<Cut> cuts;
    for(const Bounds &bounds : m_bounds) {
      const BlockInfo &info = m_blocks[bounds.block];
      if(info.fixed)
        continue;
      auto *values = static_cast<double *>(info.state);
      for(Eigen::Index i = 0; i < info.size; i++) {
        const double was = values[i];
        const double clamped = std::clamp(was, bounds.lower[i], bounds.upper[i]);
        if(clamped == was)
          continue;
        values[i] = clamped;
        if(step) {
          const auto k = static_cast<Eigen::Index>(info.offset) + i;
          const double cut = was - clamped;
          // The fall the model promised, for the step d - c actually taken: with (H + damping) d = -g on the
          // rows not held (these among them), it is the old one less damping d.c and c^T H c / 2.
          m_predicted -= m_stepDamping.of(m_diag[k]) * m_delta[k] * cut;
          cuts.push_back(Cut {&info, k, cut});
          // The step taken is shorter by as much: it counts as that for the step tolerance.
          m_delta[k] -= cut;
        }
      }
    }
    // c^T H c over the cut unknowns, from the reduced system as the terms left it (one triangle of blocks, with
    // the diagonal blocks whole).
    double cHc = 0;
    for(const Cut &a : cuts) {
      for(const Cut &b : cuts) {
        const BlockInfo *later = a.block->offset >= b.block->offset ? a.block : b.block;
        const Cut &row = a.block == later ? a : b;
        const Cut &col = a.block == later ? b : a;
        const auto r = row.k - static_cast<Eigen::Index>(later->offset);
        const auto c = col.k - static_cast<Eigen::Index>(col.block->offset);
        const double *values = nullptr;
        Eigen::Index stride = 0;
        if(m_dense) {
          stride = static_cast<Eigen::Index>(m_n);
          values = m_base.data() + (static_cast<size_t>(col.block->offset) * m_n + later->offset);
        } else if(a.block == b.block) {
          const Slot &slot = m_slots[later->slot];
          stride = slot.rows;
          values = m_base.data() + slot.values;
        } else {
          const uint32_t found = findSlot(((static_cast<uint64_t>(later->offset) + 1) << 32) | col.block->offset);
          if(found == 0xffffffffu)
            continue;// no term links them
          const Slot &slot = m_slots[found];
          stride = slot.rows;
          values = m_base.data() + slot.values;
        }
        cHc += a.cut * b.cut * values[c * stride + r];
      }
    }
    m_predicted -= 0.5 * cHc;
  }

  void SparseLM::findHeld()
  {
    m_held.clear();
    for(const Bounds &bounds : m_bounds) {
      const BlockInfo &info = m_blocks[bounds.block];
      if(info.fixed)
        continue;
      const auto *values = static_cast<const double *>(info.state);
      for(Eigen::Index i = 0; i < info.size; i++) {
        const auto k = static_cast<Eigen::Index>(info.offset) + i;
        // The cost falls along -g: held if that leads out through the bound it is at.
        const bool low = values[i] <= bounds.lower[i] && m_g[k] > 0;
        const bool high = values[i] >= bounds.upper[i] && m_g[k] < 0;
        const bool pinned = bounds.lower[i] == bounds.upper[i];
        if(low || high || pinned)
          m_held.push_back(k);
      }
    }
    std::sort(m_held.begin(), m_held.end());
  }

  template <typename DiagonalT>
  void SparseLM::holdInReduced(const DiagonalT &diagonal)
  {
    // delta_k = 0 for each held k: its row and column are cleared, so the other unknowns are solved for as
    // though it were fixed (the Schur complement of the full system without it), and its right hand side is 0.
    if(m_dense) {
      const auto n = static_cast<Eigen::Index>(m_n);
      Eigen::Map<Eigen::MatrixXd> S(m_reduced.data(), n, n);
      for(const Eigen::Index k : m_held) {
        S.row(k).setZero();
        S.col(k).setZero();
        S(k, k) = diagonal(k);
        m_rhs[k] = 0;
      }
      return;
    }
    for(const Slot &slot : m_slots) {
      double *values = m_reduced.data() + slot.values;
      const auto rows = static_cast<Eigen::Index>(slot.rows);
      const auto cols = static_cast<Eigen::Index>(slot.cols);
      Eigen::Map<Eigen::MatrixXd> P(values, rows, cols);
      const auto rowEnd = static_cast<Eigen::Index>(slot.row) + rows;
      const auto colEnd = static_cast<Eigen::Index>(slot.col) + cols;
      for(const Eigen::Index k : m_held) {
        if(k >= slot.row && k < rowEnd)
          P.row(k - slot.row).setZero();
        if(k >= slot.col && k < colEnd)
          P.col(k - slot.col).setZero();
        if(slot.row == slot.col && k >= slot.row && k < rowEnd)
          P(k - slot.row, k - slot.col) = diagonal(k);
      }
    }
    for(const Eigen::Index k : m_held)
      m_rhs[k] = 0;
  }

  double SparseLM::gradientMax(bool free) const
  {
    double largest = 0.0;
    if(m_n > 0) {
      if(free && !m_held.empty()) {
        // Over the unknowns free to move: one held at a bound can't follow its gradient.
        size_t h = 0;
        for(Eigen::Index k = 0; k < m_g.size(); k++) {
          if(h < m_held.size() && m_held[h] == k) {
            h++;
            continue;
          }
          largest = std::max(largest, std::abs(m_g[k]));
        }
      } else {
        largest = m_g.lpNorm<Eigen::Infinity>();
      }
    }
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


  void SparseLM::collectMarginal(Marginal &marginal, double scale, const Eigen::MatrixXd &W, const Eigen::VectorXd &r, std::span<const MarginalPart> parts)
  {
    // Where each part is in the system, adding blocks met for the first time.
    std::vector<Eigen::Index> at(parts.size(), -1);
    for(size_t i = 0; i < parts.size(); i++) {
      const uint32_t index = parts[i].index;
      const BlockInfo &info = m_blocks[index];
      RavlAssertMsg(!info.removed, "A term depends on block {}, which was removed.", index);
      if(info.fixed)
        continue;
      if(marginal.offsetOf[index] < 0) {
        const Eigen::Index n = marginal.H.rows();
        marginal.offsetOf[index] = n;
        marginal.blocks.push_back(index);
        marginal.H.conservativeResize(n + info.size, n + info.size);
        marginal.H.bottomRows(info.size).setZero();
        marginal.H.rightCols(info.size).setZero();
        marginal.g.conservativeResize(n + info.size);
        marginal.g.tail(info.size).setZero();
      }
      at[i] = marginal.offsetOf[index];
    }
    const Eigen::VectorXd Wr = W * r;
    for(size_t i = 0; i < parts.size(); i++) {
      if(at[i] < 0)
        continue;
      const Eigen::MatrixXd &Ji = parts[i].J;
      marginal.g.segment(at[i], Ji.cols()) += scale * (Ji.transpose() * Wr);
      const Eigen::MatrixXd WJi = W * Ji;
      for(size_t j = 0; j < parts.size(); j++) {
        if(at[j] < 0)
          continue;
        const Eigen::MatrixXd &Jj = parts[j].J;
        marginal.H.block(at[j], at[i], Jj.cols(), Ji.cols()) += scale * (Jj.transpose() * WJi);
      }
    }
  }

  void SparseLM::priorResidual(const Prior &prior, Eigen::VectorXd &r, std::vector<Eigen::MatrixXd> *J) const
  {
    Eigen::VectorXd delta(static_cast<Eigen::Index>(prior.size));
    std::vector<uint8_t, Eigen::aligned_allocator<uint8_t>> moved;
    Eigen::VectorXd ahead;
    Eigen::VectorXd behind;
    if(J != nullptr)
      J->resize(prior.blocks.size());
    for(size_t b = 0; b < prior.blocks.size(); b++) {
      const BlockInfo &info = m_blocks[prior.blocks[b]];
      const uint8_t *anchor = prior.anchor.data() + prior.anchorAt[b];
      const Eigen::Index n = info.size;
      info.local(anchor, info.state, delta.data() + prior.start[b], info.size);
      if(J == nullptr)
        continue;
      // d delta / d step, by central differences (the identity when the block is where the prior was made).
      Eigen::MatrixXd D(n, n);
      constexpr double h = 1e-6;
      moved.resize(info.bytes);
      ahead.resize(n);
      behind.resize(n);
      for(Eigen::Index k = 0; k < n; k++) {
        Eigen::VectorXd step = Eigen::VectorXd::Zero(n);
        step[k] = h;
        std::memcpy(moved.data(), info.state, info.bytes);
        info.retract(moved.data(), step.data(), info.size);
        info.local(anchor, moved.data(), ahead.data(), info.size);
        step[k] = -h;
        std::memcpy(moved.data(), info.state, info.bytes);
        info.retract(moved.data(), step.data(), info.size);
        info.local(anchor, moved.data(), behind.data(), info.size);
        D.col(k) = (ahead - behind) / (2 * h);
      }
      (*J)[b] = prior.L.middleCols(prior.start[b], n) * D;
    }
    r = prior.r0 + prior.L * delta;
  }

  void SparseLM::addPriorTerms(Accumulator &acc)
  {
    Eigen::VectorXd r;
    std::vector<Eigen::MatrixXd> J;
    for(size_t p = 0; p < m_priors.size(); p++) {
      const Prior &prior = m_priors[p];
      if(acc.m_marginal != nullptr) {
        // marginalise(): only the priors on the blocks being removed, which are folded into the new one.
        bool touches = false;
        for(const uint32_t index : prior.blocks)
          touches = touches || acc.m_marginal->removing[index] != 0;
        if(!touches)
          continue;
        acc.m_marginal->priorUsed[p] = 1;
      }
      priorResidual(prior, r, acc.m_jacobian ? &J : nullptr);
      const double w = acc.note(prior.group, r.squaredNorm());
      if(!acc.m_jacobian || !(w > 0))
        continue;
      if(acc.m_marginal != nullptr) {
        std::vector<MarginalPart> parts;
        for(size_t b = 0; b < prior.blocks.size(); b++)
          parts.push_back({prior.blocks[b], J[b]});
        collectMarginal(*acc.m_marginal, w, Eigen::MatrixXd::Identity(r.size(), r.size()), r, parts);
        continue;
      }
      for(size_t a = 0; a < prior.blocks.size(); a++) {
        const Block blockA {prior.blocks[a]};
        if(m_blocks[blockA.index].fixed)
          continue;
        const Eigen::VectorXd g = w * (J[a].transpose() * r);
        addGradientValues(blockA, g.data());
        for(size_t b = 0; b <= a; b++) {
          const Block blockB {prior.blocks[b]};
          if(m_blocks[blockB.index].fixed)
            continue;
          const Eigen::MatrixXd P = w * (J[a].transpose() * J[b]);
          addHessianValues(blockA, blockB, P.data(), a == b);
        }
      }
    }
  }

  void SparseLM::schurComplement(Eigen::MatrixXd &Hkeep, Eigen::VectorXd &gkeep, const Eigen::MatrixXd &H, const Eigen::VectorXd &g,
                                 const std::vector<Eigen::Index> &keep, const std::vector<Eigen::Index> &out)
  {
    Hkeep = H(keep, keep);
    gkeep = g(keep);
    if(out.empty())
      return;
    // A pseudo-inverse of the part taken off: a direction of it that nothing fixed says nothing about the rest.
    const Eigen::MatrixXd Hoo = H(out, out);
    const Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> eigen(0.5 * (Hoo + Hoo.transpose()));
    const Eigen::VectorXd values = eigen.eigenvalues();
    const double largest = values.cwiseAbs().maxCoeff();
    Eigen::VectorXd inverse = Eigen::VectorXd::Zero(values.size());
    for(Eigen::Index i = 0; i < values.size(); i++)
      if(values[i] > 1e-12 * largest)
        inverse[i] = 1.0 / values[i];
    const Eigen::MatrixXd Hko = H(keep, out);
    const Eigen::MatrixXd scaled = Hko * eigen.eigenvectors();
    Hkeep -= scaled * inverse.asDiagonal() * scaled.transpose();
    gkeep -= scaled * inverse.asDiagonal() * (eigen.eigenvectors().transpose() * g(out));
    Hkeep = 0.5 * (Hkeep + Hkeep.transpose()).eval();
  }

  void SparseLM::factorPrior(Prior &prior, const Eigen::MatrixXd &H, const Eigen::VectorXd &g)
  {
    // H = V diag(l) V^T: L = diag(sqrt l) V^T and r0 = diag(1/sqrt l) V^T g, over the directions H says
    // something about, give |r0 + L delta|^2 / 2 = constant + g^T delta + delta^T H delta / 2.
    const Eigen::SelfAdjointEigenSolver<Eigen::MatrixXd> eigen(H);
    const Eigen::VectorXd values = eigen.eigenvalues();
    const double largest = values.size() > 0 ? values.cwiseAbs().maxCoeff() : 0.0;
    std::vector<Eigen::Index> used;
    for(Eigen::Index i = 0; i < values.size(); i++)
      if(values[i] > 1e-12 * largest && values[i] > 0)
        used.push_back(i);
    const auto rank = static_cast<Eigen::Index>(used.size());
    prior.L.resize(rank, H.cols());
    prior.r0.resize(rank);
    for(Eigen::Index k = 0; k < rank; k++) {
      const double root = std::sqrt(values[used[static_cast<size_t>(k)]]);
      const Eigen::VectorXd v = eigen.eigenvectors().col(used[static_cast<size_t>(k)]);
      prior.L.row(k) = root * v.transpose();
      prior.r0[k] = v.dot(g) / root;
    }
  }

  void SparseLM::removeFromPriors(uint32_t index)
  {
    for(size_t p = m_priors.size(); p-- > 0;) {
      Prior &prior = m_priors[p];
      const auto found = std::find(prior.blocks.begin(), prior.blocks.end(), index);
      if(found == prior.blocks.end())
        continue;
      const size_t which = static_cast<size_t>(found - prior.blocks.begin());
      // The prior's own system in delta, at the point it was made: H = L^T L, g = L^T r0.
      const Eigen::MatrixXd H = prior.L.transpose() * prior.L;
      const Eigen::VectorXd g = prior.L.transpose() * prior.r0;
      std::vector<Eigen::Index> keep;
      std::vector<Eigen::Index> out;
      Prior next;
      next.group = prior.group;
      for(size_t b = 0; b < prior.blocks.size(); b++) {
        const Eigen::Index n = m_blocks[prior.blocks[b]].size;
        for(Eigen::Index k = 0; k < n; k++)
          (b == which ? out : keep).push_back(prior.start[b] + k);
        if(b == which)
          continue;
        next.blocks.push_back(prior.blocks[b]);
        next.start.push_back(static_cast<uint32_t>(next.size));
        next.addAnchor(prior.anchor.data() + prior.anchorAt[b], m_blocks[prior.blocks[b]].bytes);
        next.size += static_cast<size_t>(n);
      }
      if(next.blocks.empty()) {
        m_priors.erase(m_priors.begin() + static_cast<std::ptrdiff_t>(p));
        continue;
      }
      Eigen::MatrixXd Hkeep;
      Eigen::VectorXd gkeep;
      schurComplement(Hkeep, gkeep, H, g, keep, out);
      factorPrior(next, Hkeep, gkeep);
      if(next.L.rows() > 0)
        prior = std::move(next);
      else
        m_priors.erase(m_priors.begin() + static_cast<std::ptrdiff_t>(p));
    }
  }

}// namespace Ravl2
