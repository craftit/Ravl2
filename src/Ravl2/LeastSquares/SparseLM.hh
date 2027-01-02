//! @file
//! @brief Levenberg-Marquardt for large sparse problems, such as bundle adjustment.
//!
//! The unknowns are blocks: objects of the caller's (poses, points, biases), each of any type with a Manifold.
//! As with solveLM(), the problem is a function that visits its terms; here each term names the blocks it
//! depends on:
//!
//! @code
//! SparseLM problem;
//! for(auto &pose : poses) poseIds.push_back(problem.addBlock(pose));
//! for(auto &point : points) pointIds.push_back(problem.addBlock(point, Eliminate::Schur));
//! problem.setFixed(poseIds[0], true);
//! problem.group(0).kernel = RobustKernel::huber(2.0);
//! SolveReport report = problem.solve(options, [&](auto &acc) {
//!   for(const auto &obs : observations) {
//!     Vector<double, 2> r;
//!     Matrix<double, 2, 6> Jpose;
//!     Matrix<double, 2, 3> Jpoint;
//!     const bool jac = acc.wantsJacobian();
//!     if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, camera, poses[obs.view], points[obs.point], obs.image))
//!       acc.add(0, r, obs.sigma, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
//!   }
//! });
//! @endcode
//!
//! A second kind of eliminated block, Eliminate::Sparse, is for unknowns that are many, linked to a few of each
//! other, and linked to many of the rest: the offsets of a mesh's vertices, beside the poses that see them.
//!
//! @code
//! for(auto &offset : offsets) offsetIds.push_back(problem.addBlock(offset, Eliminate::Sparse));   // doubles
//! const SparseLM::Block biasId = problem.addBlock(depthBias);
//! ...
//! // In the term function: a depth reading on a triangle depends on a pose, its three offsets and the bias.
//! acc.add(0, r, sigma, acc.block(poseIds[view], Jpose), acc.block(offsetIds[a], Ja), acc.block(offsetIds[b], Jb),
//!         acc.block(offsetIds[c], Jc), acc.block(biasId, Jbias));
//! @endcode
//!
//! Complete programs: examples/exBundleAdjust.cc, and test/SyntheticMesh.hh for the mesh case.
//!
//! Method. No Jacobian is stored: each term adds straight into the normal equations, which are kept in blocks.
//! Blocks marked Eliminate::Schur (the points of a bundle adjustment) are removed first: a term may depend on at
//! most one of them, so their part of the normal matrix is block diagonal and is inverted block by block. What is
//! left, the reduced system over the other blocks (poses, calibration, linked offsets), is factorised by
//! Cholesky: densely when it is small or mostly full, sparsely (with its ordering kept while the pattern of
//! blocks is unchanged) when it is large and mostly empty. Blocks marked Eliminate::Sparse are a second kind
//! of eliminated block, for unknowns that are many, linked sparsely among themselves, and linked densely to the
//! rest: their own matrix A is factorised sparsely (P A P^T = L L^T), their links C to the kept blocks become
//! Y = L^-1 P C^T, and Y^T Y is taken off the reduced system. The sparse factorisation is Eigen's SimplicialLLT,
//! or CHOLMOD's supernodal one if Ravl2 was built with RAVL2_WITH_CHOLMOD (see sparseBackend()): CHOLMOD is
//! several times faster on systems that are not very empty, so with it everything above the always-dense size
//! is factorised sparsely. The eliminated blocks are then found by back-substitution. Damping,
//! step acceptance, robust kernels and stopping are as in solveLM() (LevenbergMarquardt.hh).
//!
//! Rules for the term function are those of solveLM(): the same terms in the same order on each call within one
//! solve, and Jacobians with respect to each block's step (Manifold.hh). It reads the current state from the
//! caller's own objects, which the solver moves in place.
//!
//! The order of the add() calls and of addBlock() fixes the order of every sum: a solve gives the same bits each
//! time it is run on the same build. It is single-threaded unless setThreads() says otherwise, and the bits don't
//! depend on the thread count. (With CHOLMOD the factorisation is done by the BLAS
//! it was built on, which may use threads of its own and choose its code by processor: for the same bits each
//! run, keep the BLAS to one thread, e.g. OPENBLAS_NUM_THREADS=1.) setNumerics(NumericsMode::Fast) gives that up
//! for speed: see setNumerics().
//!
//! Thread safety: one thread at a time for a SparseLM and the objects registered with it.

#pragma once

#include <chrono>
#include <cstring>
#include <span>
#include <vector>
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/Numerics.hh"

#pragma GCC diagnostic push
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wduplicated-branches"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wnull-dereference"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#include <Eigen/SparseCholesky>
#ifdef RAVL2_HAVE_CHOLMOD
#include <Eigen/CholmodSupport>
#endif
#pragma GCC diagnostic pop

namespace Ravl2
{
  //! Whether a block is removed from the system before it is factorised.
  enum class Eliminate : uint8_t
  {
    No,//!< Kept in the reduced system (poses, calibration, anything linked to several others).
    Schur,//!< Eliminated first. A term may depend on only one such block. At most 3 degrees of freedom.
    //! Eliminated by a sparse factorisation: for many small blocks each linked to a few of the others (the
    //! offsets of a mesh's vertices, linked to their neighbours) and to the blocks that are kept. A term may
    //! depend on any number of them, but not on a Schur block as well. The blocks that are kept are then
    //! stored and factorised densely, so there should be few of them (hundreds to a few thousand unknowns):
    //! memory is 16 bytes for each kept unknown times each unknown eliminated this way.
    Sparse
  };

  //! Where the time of the last solve went, in seconds.
  struct SparseLMTimings {
    double linearise = 0;//!< Calling the term function for Jacobians and filling the normal equations.
    double cost = 0;//!< Calling the term function for costs only.
    double eliminate = 0;//!< Forming the reduced system.
    double interior = 0;//!< Part of 'eliminate': the blocks marked Eliminate::Sparse.
    double factorise = 0;//!< Factorising and solving it.
    double total = 0;
  };

  //! @brief Levenberg-Marquardt over blocks of unknowns, with Schur elimination. See the top of this file.
  class SparseLM
  {
  public:
    //! A handle on a registered block.
    struct Block {
      uint32_t index = 0xffffffffu;
    };

    //! A block together with a term's Jacobian with respect to it; made by Accumulator::block().
    template <typename JacobianT>
    struct BlockJacobian {
      Block block;
      const JacobianT &jacobian;
    };

    class Accumulator;

    SparseLM()
    {
      m_groups.resize(1);
    }

    //! @brief Register an unknown.
    //! The solver keeps a pointer to x and moves it in place: it must stay where it is until the solver is
    //! cleared or destroyed (take care with vectors that grow).
    //! @param x The unknown; any type with a Manifold that can be copied as bytes (numbers, fixed-size Eigen
    //!        vectors, Quaternion, Isometry3 and the like: no pointers or handles).
    //! @param eliminate Eliminate::Schur for blocks no term shares with another such block (points).
    template <FixedManifold StateT>
    Block addBlock(StateT &x, Eliminate eliminate = Eliminate::No)
    {
      // Fixed-size Eigen types are plain data but not formally trivially copyable, so this is the test used.
      static_assert(std::is_trivially_destructible_v<StateT>, "Blocks are saved and restored as bytes.");
      constexpr int n = Manifold<StateT>::tangentSize;
      static_assert(n <= 255, "Block too large.");
      RavlAssertMsg(eliminate != Eliminate::Schur || n <= 3, "A Schur block can have at most 3 degrees of freedom.");
      BlockInfo info;
      info.state = &x;
      info.retract = [](void *state, const double *delta, uint32_t) {
        const Vector<double, n> step = Eigen::Map<const Vector<double, n>>(delta);
        Manifold<StateT>::retract(*static_cast<StateT *>(state), step);
      };
      if constexpr(LocalManifold<StateT>) {
        info.local = [](const void *from, const void *to, double *delta, uint32_t) {
          Eigen::Map<Vector<double, n>> out(delta);
          out = Manifold<StateT>::local(*static_cast<const StateT *>(from), *static_cast<const StateT *>(to));
        };
      }
      info.size = static_cast<uint8_t>(n);
      info.bytes = static_cast<uint32_t>(sizeof(StateT));
      if constexpr(std::is_same_v<StateT, double>) {
        info.additive = true;
      } else if constexpr(requires { StateT::RowsAtCompileTime; }) {
        info.additive = std::is_same_v<StateT, Eigen::Matrix<double, StateT::RowsAtCompileTime, 1>>;
      }
      info.eliminated = eliminate == Eliminate::Schur;
      info.interior = eliminate == Eliminate::Sparse;
      return insertBlock(info);
    }

    //! @brief Register an unknown whose size is known only at run time: a vector of up to 255 numbers.
    //! A step adds to it. The vector must keep its size and stay where it is while it is registered. A term
    //! gives its Jacobian for such a block as a matrix with a run-time number of columns
    //! (Matrix<double, M, Eigen::Dynamic>), which costs more to add than a fixed-size one.
    //! @param eliminate Eliminate::No or Eliminate::Sparse.
    Block addBlock(Eigen::VectorXd &x, Eliminate eliminate = Eliminate::No)
    {
      RavlAssertMsg(x.size() > 0 && x.size() <= 255, "A run-time block has 1 to 255 elements, not {}.", x.size());
      RavlAssertMsg(eliminate != Eliminate::Schur, "A run-time block cannot be an Eliminate::Schur block.");
      BlockInfo info;
      info.state = x.data();
      info.retract = [](void *state, const double *delta, uint32_t size) {
        auto *values = static_cast<double *>(state);
        for(uint32_t i = 0; i < size; i++)
          values[i] += delta[i];
      };
      info.local = [](const void *from, const void *to, double *delta, uint32_t size) {
        const auto *a = static_cast<const double *>(from);
        const auto *b = static_cast<const double *>(to);
        for(uint32_t i = 0; i < size; i++)
          delta[i] = b[i] - a[i];
      };
      info.size = static_cast<uint8_t>(x.size());
      info.bytes = static_cast<uint32_t>(static_cast<size_t>(x.size()) * sizeof(double));
      info.additive = true;
      info.interior = eliminate == Eliminate::Sparse;
      return insertBlock(info);
    }

    //! @brief Forget one block, for problems that change a little between solves (a sliding window).
    //! Its handle must not be used again; a later addBlock() may give the same handle to a new block. The
    //! handles of the other blocks, the term groups and the damping are kept. Terms that depended on the block
    //! must no longer be added: what they said about the other blocks is lost, unless the block is removed with
    //! marginalise() instead. A prior from marginalise() that covers the block keeps what it said about the
    //! others (the block is marginalised out of it).
    void removeBlock(Block block)
    {
      BlockInfo &info = m_blocks.at(block.index);
      RavlAssertMsg(!info.removed, "SparseLM::removeBlock: block {} was already removed.", block.index);
      removeFromPriors(block.index);
      clearBounds(block);
      info = BlockInfo();
      info.removed = true;
      info.fixed = true;
      m_freeBlocks.push_back(block.index);
      invalidateLayout();
    }

    //! Hold a block where it is (true) or let it move (false). Can be changed between solves.
    void setFixed(Block block, bool fixed)
    {
      BlockInfo &info = m_blocks.at(block.index);
      RavlAssertMsg(!info.removed, "SparseLM::setFixed: block {} was removed.", block.index);
      if(info.fixed != fixed) {
        info.fixed = fixed;
        invalidateLayout();
      }
    }

    //! Is a block held fixed?
    [[nodiscard]] bool isFixed(Block block) const
    {
      return m_blocks.at(block.index).fixed;
    }

    //! @brief Keep a block within bounds: lower <= x <= upper, element by element.
    //! For unknowns that have a meaning only in a range (a lag or a friction that can't be negative, a length
    //! within a few percent of its nominal value). A block that starts outside its bounds is moved to the
    //! nearest point inside them when a solve starts.
    //!
    //! Method (projected Levenberg-Marquardt): an element at one of its bounds, with the cost falling outwards,
    //! is held there for the next step, which is solved for the other unknowns; it is freed again when the cost
    //! falls inwards. A step that would cross a bound stops at it. A minimum on a bound is found as surely as one
    //! inside; the solve converges when the gradient is small in the directions it is free to move.
    //! covariance() takes no account of the bounds: an element at its bound gets the covariance the terms give
    //! it, as though it were free.
    //!
    //! @code
    //! Eigen::VectorXd servo(4);                     // lag, delay, offset, friction
    //! const auto id = problem.addBlock(servo);
    //! Eigen::VectorXd lower = Eigen::VectorXd::Constant(4, -std::numeric_limits<double>::infinity());
    //! Eigen::VectorXd upper = Eigen::VectorXd::Constant(4, std::numeric_limits<double>::infinity());
    //! lower[0] = lower[1] = lower[3] = 0;           // lag, delay and friction aren't negative
    //! problem.setBounds(id, lower, upper);
    //! @endcode
    //! @param block A block of plain doubles moved by adding its step: a double, a Vector<double, N>, or an
    //!        Eigen::VectorXd; kept (Eliminate::No), not eliminated.
    //! @param lower,upper One value for each element of the block; -infinity or +infinity for no bound.
    //!        lower <= upper. Equal bounds hold an element still in each step (and it always counts in
    //!        heldAtBounds()), but unlike setFixed() it stays an unknown of the problem: computeCovariance() and
    //!        the pivot reports treat it as free, so one that no term depends on reads as unconstrained. To take a
    //!        whole block out, use setFixed().
    //! @throws std::invalid_argument if the block can't be bounded or the bounds are the wrong size or order.
    void setBounds(Block block, const Eigen::VectorXd &lower, const Eigen::VectorXd &upper);

    //! Bounds for a block of one number. As setBounds() above.
    void setBounds(Block block, double lower, double upper)
    {
      setBounds(block, Eigen::VectorXd::Constant(1, lower), Eigen::VectorXd::Constant(1, upper));
    }

    //! Remove a block's bounds, if it has any.
    void clearBounds(Block block);

    //! @brief How many elements were held at a bound at the final state of the last solve: at it, with the
    //! cost falling outwards (or with equal bounds). Zero when no bound is in the way of the minimum.
    //! With SolveOptions::finalLinearisation off the final state isn't linearised, so this describes the last
    //! state that was: the one before the last step.
    [[nodiscard]] size_t heldAtBounds() const
    {
      return m_held.size();
    }

    //! Was element 'index' of a block held at one of its bounds at the final state of the last solve? As
    //! heldAtBounds(), with finalLinearisation off it describes the state before the last step.
    [[nodiscard]] bool isHeldAtBound(Block block, int index) const;

    //! The number of blocks registered (not counting any removed).
    [[nodiscard]] size_t blockCount() const
    {
      return m_blocks.size() - m_freeBlocks.size();
    }

    //! Forget every block, and the priors from marginalise(). Term groups and their kernels are kept.
    void clearBlocks()
    {
      m_blocks.clear();
      m_freeBlocks.clear();
      m_priors.clear();
      m_bounds.clear();
      m_held.clear();
      invalidateLayout();
    }

    //! @brief Remove blocks, keeping what their terms said about the other blocks as a prior on those.
    //!
    //! For a sliding window: when an old pose leaves, the measurements that linked it to the poses that stay
    //! still say something about those, and dropping them throws that away (and with it, often, the gauge).
    //! This linearises the terms that depend on 'blocks' (and any earlier prior on them) at the current state,
    //! eliminates 'blocks' from them (the Schur complement), and keeps the result as a quadratic prior on the
    //! blocks they were linked to. Every later solve adds it: r = r0 + L delta, where delta is how far each of
    //! those blocks has moved since (its Manifold's local()). Then 'blocks' are removed, as removeBlock().
    //!
    //! @code
    //! // The window moves on: the oldest pose goes, and so do the points only it saw.
    //! std::vector<SparseLM::Block> leaving {poseIds.front()};
    //! for(size_t p : pointsOnlySeenBy(0)) leaving.push_back(pointIds[p]);
    //! problem.marginalise(leaving, terms, priorGroup);
    //! // ...stop adding their terms, add the new pose and its terms, solve again.
    //! @endcode
    //!
    //! The prior is fixed at the linearisation it was made at (as in any sliding-window filter): solve before
    //! marginalising, so the state it is made at is a good one.
    //! @param blocks The blocks to remove. Their terms must not be added after this.
    //! @param terms The term function, as given to solve(); only its terms on 'blocks' are used.
    //! @param group The term group the prior's cost is counted in. Its kernel applies to the prior: give the
    //!        prior a group of its own with the plain (default) kernel.
    //! @return False, changing nothing, if a block the terms link 'blocks' to is a Schur block (a point seen by
    //!         a pose that leaves: marginalise the point too, or stop adding the terms that link them first),
    //!         or has no local() in its Manifold, or a term is not finite. Blocks held fixed get no prior.
    template <typename TermsT>
    bool marginalise(std::span<const Block> blocks, TermsT &&terms, size_t group = 0);

    //! As marginalise() above, for one block.
    template <typename TermsT>
    bool marginalise(Block block, TermsT &&terms, size_t group = 0)
    {
      return marginalise(std::span<const Block>(&block, 1), std::forward<TermsT>(terms), group);
    }

    //! The number of priors marginalise() has made that are in use.
    [[nodiscard]] size_t priorCount() const
    {
      return m_priors.size();
    }

    //! Forget the priors marginalise() made.
    void clearPriors()
    {
      m_priors.clear();
      invalidateLayout();
    }

    //! Set how many term groups there are (1 to start with).
    void setGroupCount(size_t count)
    {
      m_groups.resize(count);
    }

    //! A term group's kernel and weight. They can be changed between solves.
    [[nodiscard]] TermGroup &group(size_t index)
    {
      return m_groups.at(index);
    }

    //! What a group came to at the final state of the last solve.
    [[nodiscard]] const GroupReport &groupReport(size_t index) const
    {
      return m_current.stats.at(index);
    }

    //! What a group came to at the starting state of the last solve.
    [[nodiscard]] const GroupReport &initialGroupReport(size_t index) const
    {
      return m_initialStats.at(index);
    }

    //! The damping the next solve starts with; 0 means LMOptions::initialDamping.
    [[nodiscard]] double damping() const
    {
      return m_damping;
    }
    void setDamping(double damping)
    {
      m_damping = damping;
    }

    //! @brief Set the threads that form a dense reduced system: 1 (the default) for the calling thread only,
    //! 0 for Ravl2's default (Threads.hh). The result is the same to the bit for any count: each thread takes
    //! its own columns, in the same order. The term function is still called on the calling thread, and a
    //! sparse reduced system is formed there. A thread that can't be started leaves its share to the caller.
    void setThreads(unsigned threads)
    {
      m_threads = threads;
    }
    [[nodiscard]] unsigned threads() const
    {
      return m_threads;
    }

    //! @brief Repeatable or fast arithmetic (Numerics.hh); Default (the default) follows defaultNumerics().
    //! @details Fast factorises a dense reduced system in blocks, its updates shared among threads() threads, with
    //! code built for AVX2 and FMA where the processor has them (x86-64), the baseline elsewhere, and Accelerate on
    //! Apple's systems (its own threads: VECLIB_MAXIMUM_THREADS). On x86-64 with AVX2 it is 2.6 times as fast
    //! as Repeatable on one thread and 12 times on 16 (11,172 unknowns: 16.4 s, 6.2 s, 1.4 s); on an M1 Max with
    //! Accelerate, 9 times. Its results agree with Repeatable's to rounding but not to the bit, and differ
    //! between machines; not with the thread count, Accelerate aside. For a sparse factorisation, Fast is
    //! Repeatable. See the ReadMe's "Repeatable and fast numerics".
    void setNumerics(NumericsMode mode)
    {
      m_numerics = mode;
    }
    [[nodiscard]] NumericsMode numerics() const
    {
      return m_numerics;
    }

    //! @brief Set when the reduced system is factorised densely.
    //! Up to 'always' unknowns it is always dense. Above that, it is dense if at least 'fill' of its matrix is
    //! in use and it has no more than 'atMost' unknowns; otherwise it is stored in blocks and factorised
    //! sparsely. The defaults are 1500, 0.1 and 6000; with CHOLMOD the default fill is above 1, which no
    //! system reaches, so only the first rule applies. A dense system of n unknowns takes 16 n^2 bytes (two
    //! copies), and one of up to 'atMost' unknowns starts dense until its fill has been measured.
    void setDenseLimits(size_t always, double fill = 0.1, size_t atMost = 6000)
    {
      m_denseLimit = always;
      m_denseFill = fill;
      m_denseMost = atMost;
      invalidateLayout();
    }

    //! What factorises sparse systems in this build: "CHOLMOD" or "Eigen".
    [[nodiscard]] static std::string_view sparseBackend()
    {
#ifdef RAVL2_HAVE_CHOLMOD
      return "CHOLMOD";
#else
      return "Eigen";
#endif
    }

    //! The number of unknowns in the reduced system of the last solve.
    [[nodiscard]] size_t reducedSize() const
    {
      return m_n;
    }

    //! Was the reduced system of the last solve factorised densely?
    [[nodiscard]] bool isDense() const
    {
      return m_dense || m_factorDense;
    }

    //! The share of the reduced system's matrix in use in the last solve (1 if it was too small to be worth
    //! measuring).
    [[nodiscard]] double reducedFill() const
    {
      return m_fill;
    }

    //! Where the time of the last solve went.
    [[nodiscard]] const SparseLMTimings &timings() const
    {
      return m_timings;
    }

    //! @brief Work out how well the kept blocks are known at the current state, for covariance().
    //!
    //! Calls the term function once for Jacobians and factorises the reduced system without damping. What
    //! covariance() then gives is the marginal covariance: the other blocks, eliminated ones included, are
    //! free to move, not held. It is the inverse of the sum of w J^T J, with residuals divided by their sigmas
    //! and w the kernels' weights: right when the sigmas given to add() are the measurements' real noise.
    //!
    //! @code
    //! if(problem.solve(options, terms).usable() && problem.computeCovariance(terms)) {
    //!   const Eigen::MatrixXd cov = problem.covariance(poseIds[7]);   // 6 x 6: rotation, then translation
    //!   const double positionSd = std::sqrt(cov.diagonal().tail<3>().sum());
    //! }
    //! @endcode
    //!
    //! With a dense reduced system the whole inverse is worked out here (8 bytes for each pair of kept
    //! unknowns, and about three times a factorisation in time) and covariance() is then a copy. With a
    //! sparse one each call of covariance() solves for the columns of its second block.
    //! @param terms The term function, as given to solve().
    //! @return False if the system is singular (a gauge left free, a block no term fixes) or there are no
    //!         kept blocks; covariance() must not then be called.
    template <typename TermsT>
    bool computeCovariance(TermsT &&terms);

    //! Is there a covariance to read? Set by computeCovariance(); cleared by solve() and by any change of blocks.
    [[nodiscard]] bool hasCovariance() const
    {
      return m_covarianceValid && m_layoutValid;
    }

    //! @brief The covariance of a block's step, after computeCovariance().
    //! For any block: kept, or eliminated (a point, a mesh offset). An eliminated block's covariance is worked
    //! out when asked for, from those of the kept blocks its terms link it to.
    //! @return A square matrix of the block's degrees of freedom, in the step of its Manifold. Zero for a block
    //!         that is held fixed.
    [[nodiscard]] Eigen::MatrixXd covariance(Block block) const
    {
      return covariance(block, block);
    }

    //! @brief The covariance between the steps of two blocks, after computeCovariance().
    //! Any two: kept or eliminated (a point and the pose that sees it, two points). Between kept blocks it is read
    //! from the kept blocks' covariance; with an eliminated block it is worked out when asked for, like
    //! covariance(block).
    //! @return A matrix with a row for each degree of freedom of 'a' and a column for each of 'b'. Zero if either
    //!         is held fixed.
    [[nodiscard]] Eigen::MatrixXd covariance(Block a, Block b) const;

    //! @brief The eliminated block with the report's weakestEliminatedPivot, at the last step solve() tried: for a
    //! reconstruction, the point whose depth is least well fixed; a block whose own system couldn't be
    //! factorised counts as 0. computeCovariance() leaves it as it was. None if no step was tried or nothing is
    //! eliminated.
    [[nodiscard]] std::optional<Block> weakestEliminatedBlock() const
    {
      if(m_weakestEliminated == Block().index)
        return std::nullopt;
      return Block {m_weakestEliminated};
    }

    //! @brief Minimise the cost of the terms over the registered blocks.
    //! @param options Limits and tolerances. reportConditioning is not supported here (the report's eigenvalue
    //!        and condition number stay NaN). The report's diagonalRatio is of the kept blocks at the
    //!        last state linearised, and its weakestPivot of the kept system as last factorised (after
    //!        elimination, with damping; NaN if no step was tried, or if CHOLMOD factorised it). The
    //!        eliminated blocks have their own figure, weakestEliminatedPivot (see weakestEliminatedBlock()).
    //! @param terms Called as terms(acc) with a SparseLM::Accumulator; it adds every residual.
    //! @return Why it stopped and the cost before and after.
    template <typename TermsT>
    SolveReport solve(const LMOptions &options, TermsT &&terms);

  private:
    struct BlockInfo {
      void *state = nullptr;
      void (*retract)(void *, const double *, uint32_t) = nullptr;
      //! The step from one state to another (Manifold::local), or null if the Manifold has none.
      void (*local)(const void *, const void *, double *, uint32_t) = nullptr;
      uint32_t bytes = 0;
      uint32_t offset = 0;//!< Reduced: first unknown in the reduced system. Eliminated: index among those.
      uint32_t slot = 0;//!< Reduced: the slot of its diagonal block.
      uint32_t backup = 0;//!< Where its saved bytes are.
      uint8_t size = 0;
      bool eliminated = false;//!< Eliminate::Schur
      bool interior = false;//!< Eliminate::Sparse
      bool fixed = false;
      bool removed = false;//!< Its handle is free for reuse; treated as fixed.
      bool additive = false;//!< Its state is 'size' doubles, moved by adding the step: it can have bounds.
    };

    //! Bounds on a block's elements (setBounds()).
    struct Bounds {
      uint32_t block = 0;
      Eigen::VectorXd lower;
      Eigen::VectorXd upper;
    };

    //! A block of the reduced system's matrix: rows of block 'row', columns of block 'col', row >= col.
    struct Slot {
      uint32_t row = 0;//!< Reduced offset of the row block.
      uint32_t col = 0;
      uint32_t values = 0;//!< Sparse storage: where its values start.
      uint32_t csc = 0;//!< Sparse storage: where its per-column positions start in m_cscStart.
      uint8_t rows = 0;
      uint8_t cols = 0;
    };

    //! A symmetric matrix kept as blocks, of which only those in use are stored (on and below the diagonal).
    struct BlockStore {
      std::vector<Slot> slots;
      std::vector<double> values;
      std::vector<uint64_t> keys;
      std::vector<uint32_t> slotOf;
      size_t used = 0;
      bool changed = true;//!< A block has been added since the pattern was last analysed.

      void reset();
      //! Add the diagonal block of a block of unknowns; returns its slot.
      uint32_t addDiagonal(uint32_t offset, uint8_t size);
      //! The values of the block with the given rows and columns (rows after columns), adding it if need be.
      [[nodiscard]] double *pair(uint32_t rowOffset, uint8_t rows, uint32_t colOffset, uint8_t cols);
      //! Lay the blocks out as the lower triangle of a compressed sparse matrix of n unknowns.
      void buildPattern(Eigen::SparseMatrix<double> &matrix, std::vector<uint32_t> &cscStart, size_t n);
      //! Copy the values into a matrix laid out by buildPattern().
      void fill(Eigen::SparseMatrix<double> &matrix, const std::vector<uint32_t> &cscStart) const;
    };

    struct Sums {
      double cost = 0;
      size_t terms = 0;
      bool notFinite = false;
      std::vector<GroupReport> stats;
      void clear(size_t groups)
      {
        cost = 0;
        terms = 0;
        notFinite = false;
        stats.assign(groups, GroupReport());
      }
    };

    //! A prior made by marginalise(): r = r0 + L delta, delta being how far its blocks have moved since.
    struct Prior {
      std::vector<uint32_t> blocks;//!< By index.
      std::vector<uint32_t> start;//!< Where each block's part of delta starts.
      std::vector<uint32_t> anchorAt;//!< Where each block's state at the time is in 'anchor'.
      //! The blocks' states when the prior was made, as bytes, each at a multiple of 64 (aligned for any type).
      std::vector<uint8_t, Eigen::aligned_allocator<uint8_t>> anchor;
      size_t size = 0;//!< Unknowns.
      //! Add a block's state.
      void addAnchor(const void *state, uint32_t bytes)
      {
        const size_t at = (anchor.size() + 63) / 64 * 64;
        anchorAt.push_back(static_cast<uint32_t>(at));
        anchor.resize(at + bytes);
        std::memcpy(anchor.data() + at, state, bytes);
      }
      Eigen::MatrixXd L;
      Eigen::VectorXd r0;
      size_t group = 0;
    };
    std::vector<Prior> m_priors;

    //! A term's Jacobian with respect to one block, for marginalise().
    struct MarginalPart {
      uint32_t index = 0;
      Eigen::MatrixXd J;
    };
    //! The normal equations of the terms on the blocks marginalise() removes, over every block they reach.
    struct Marginal {
      std::vector<uint8_t> removing;//!< By block index.
      std::vector<int64_t> offsetOf;//!< By block index: where it is in H, or -1.
      std::vector<uint32_t> blocks;//!< In the order they were met.
      std::vector<uint8_t> priorUsed;//!< By prior: it is on a block being removed, and is folded in.
      Eigen::MatrixXd H;
      Eigen::VectorXd g;
    };
    //! Add a term's part to a Marginal: scale J^T W J and scale J^T W r, over its blocks that are not fixed.
    void collectMarginal(Marginal &marginal, double scale, const Eigen::MatrixXd &W, const Eigen::VectorXd &r, std::span<const MarginalPart> parts);
    //! The prior's residual at the current state, and if J is given its Jacobian with respect to each block's step.
    void priorResidual(const Prior &prior, Eigen::VectorXd &r, std::vector<Eigen::MatrixXd> *J) const;
    //! Add the priors' terms (called after the term function on each pass).
    void addPriorTerms(Accumulator &acc);
    //! Marginalise a removed block out of the priors that cover it.
    void removeFromPriors(uint32_t index);
    //! Make the prior r = r0 + L delta whose cost is g^T delta + delta^T H delta / 2 (up to a constant).
    static void factorPrior(Prior &prior, const Eigen::MatrixXd &H, const Eigen::VectorXd &g);
    //! Take the unknowns 'out' off the system (H, g) over 'keep' (the Schur complement, with a pseudo-inverse).
    static void schurComplement(Eigen::MatrixXd &Hkeep, Eigen::VectorXd &gkeep, const Eigen::MatrixXd &H, const Eigen::VectorXd &g,
                                const std::vector<Eigen::Index> &keep, const std::vector<Eigen::Index> &out);

    using Matrix3T = Matrix<double, 3, 3>;
    using Vector3T = Vector<double, 3>;
    using StridedT = Eigen::OuterStride<>;

    Block insertBlock(const BlockInfo &info)
    {
      invalidateLayout();
      if(!m_freeBlocks.empty()) {
        const uint32_t index = m_freeBlocks.back();
        m_freeBlocks.pop_back();
        m_blocks[index] = info;
        return Block {index};
      }
      m_blocks.push_back(info);
      return Block {static_cast<uint32_t>(m_blocks.size() - 1)};
    }
    //! Add g (the block's size) to a block's gradient, and P (a's size by b's, by columns) to the normal
    //! matrix: the general forms, used for blocks of run-time size.
    void addGradientValues(Block a, const double *g);
    void addHessianValues(Block a, Block b, const double *P, bool same);
    //! An eliminated block's part of A^-1 ('own') and of C^T A^-1 ('links', a row for each kept unknown), where
    //! the normal matrix is [A C; C^T B] with this kind of eliminated block first.
    void eliminatedParts(const BlockInfo &info, Eigen::MatrixXd &own, Eigen::MatrixXd &links) const;
    //! S^-1 x: the kept blocks' covariance times x.
    [[nodiscard]] Eigen::MatrixXd keptCovarianceTimes(const Eigen::MatrixXd &x) const;

    void layout();
    void startLinearise();
    void finishLinearise();
    bool eliminateAndSolve(double damping, DampingScale scale);
    bool invertReduced();
    template <typename DampingT>
    bool eliminateInterior(const DampingT &dampingOf);
    //! Note an eliminated block's weakest pivot share, keeping the least.
    void noteEliminatedPivot(double share, uint32_t block);
    //! Take the batch of eliminated blocks gathered in m_batch off the dense reduced system, and empty it.
    void flushEliminationBatch();
    //! Take the eliminated blocks in m_pending off every pair of blocks they link, on m_threads threads for a
    //! dense system, and empty it.
    void applyPendingPairs();
    void rebuildSparsePattern();
    void scatterToDense();
    void measureDenseFill();
    void invalidateLayout()
    {
      m_layoutValid = false;
      m_preferSparse = false;
      m_fillMeasured = false;
    }
    void applyStep();
    void saveStates();
    void restoreStates();
    //! The largest element of the gradient; with 'free', leaving out the unknowns held at a bound.
    [[nodiscard]] double gradientMax(bool free = true) const;
    //! Move bounded blocks into their bounds. With 'step', the step just applied is shortened to match.
    void clampToBounds(bool step);
    //! Find the unknowns to hold at a bound for the next step (m_held), from the state and the gradient.
    void findHeld();
    //! Clear the held unknowns' rows and columns from the reduced system and its right hand side, leaving
    //! 'diagonal(k)' on the diagonal.
    template <typename DiagonalT>
    void holdInReduced(const DiagonalT &diagonal);
    [[nodiscard]] double stepNorm() const;

    //! Where a block of the reduced matrix is stored (in m_base, and the same place in m_reduced).
    //! @return The slot index, inserting it if need be.
    uint32_t slotFor(const BlockInfo &rowBlock, const BlockInfo &colBlock);

    //! The values of the block of the reduced matrix with the rows of one block and the columns of another
    //! (the row block being the later of the two).
    [[nodiscard]] double *pairValues(std::vector<double> &store, const BlockInfo &rowBlock, const BlockInfo &colBlock, Eigen::Index &stride)
    {
      if(m_dense) {
        stride = static_cast<Eigen::Index>(m_n);
        return store.data() + (static_cast<size_t>(colBlock.offset) * m_n + rowBlock.offset);
      }
      const uint32_t slotIndex = slotFor(rowBlock, colBlock);// May grow the store.
      const Slot &slot = m_slots[slotIndex];
      stride = slot.rows;
      return store.data() + slot.values;
    }
    [[nodiscard]] uint32_t findSlot(uint64_t key) const;
    void insertSlot(uint64_t key, uint32_t slot);
    [[nodiscard]] double *slotValues(std::vector<double> &store, const Slot &slot, Eigen::Index &stride)
    {
      if(m_dense) {
        stride = static_cast<Eigen::Index>(m_n);
        return store.data() + (static_cast<size_t>(slot.col) * m_n + slot.row);
      }
      stride = slot.rows;
      return store.data() + slot.values;
    }

    //! Add a product to a block of RowsN x ColsN stored with the given distance between its columns.
    //! (A block of one row is a row vector to Eigen, whose Map would ignore the distance between columns.)
    template <int RowsN, int ColsN, typename ProductT>
    static void addToBlock(double *values, Eigen::Index stride, const ProductT &product)
    {
      if constexpr(RowsN == 1 && ColsN > 1) {
        Eigen::Map<Matrix<double, 1, ColsN>, 0, Eigen::InnerStride<>>(values, Eigen::InnerStride<>(stride)).noalias() += product;
      } else {
        Eigen::Map<Matrix<double, RowsN, ColsN>, 0, StridedT>(values, StridedT(stride)).noalias() += product;
      }
    }

    template <typename JA, typename JB>
    void addHessian(Block a, const JA &Ja, Block b, const JB &Jb, double scale, bool same);
    template <typename JA, typename ResidualT>
    void addGradient(Block a, const JA &Ja, const ResidualT &r, double scale);

    std::vector<BlockInfo> m_blocks;
    std::vector<uint32_t> m_freeBlocks;//!< Handles of removed blocks.
    std::vector<Bounds> m_bounds;//!< In the order set.
    //! Unknowns held at a bound for the next step (offsets in the reduced system), from findHeld().
    std::vector<Eigen::Index> m_held;
    std::vector<double> m_scratch;//!< For the products of run-time blocks.
    std::vector<TermGroup> m_groups;
    Sums m_current;
    Sums m_trial;
    std::vector<GroupReport> m_initialStats;
    double m_damping = 0;
    size_t m_denseLimit = 1500;
#ifdef RAVL2_HAVE_CHOLMOD
    double m_denseFill = 2.0;
#else
    double m_denseFill = 0.1;
#endif
    size_t m_denseMost = 6000;
    SparseLMTimings m_timings;

    // Layout of the unknowns.
    bool m_layoutValid = false;
    bool m_dense = true;//!< The reduced system is stored as one dense matrix.
    bool m_factorDense = false;//!< It is stored in blocks, but full enough to factorise densely.
    double m_fill = 1.0;
    bool m_preferSparse = false;//!< The fill was measured and is low: store in blocks.
    bool m_fillMeasured = false;
    bool m_covarianceValid = false;
    Eigen::MatrixXd m_covariance;//!< The inverse of the reduced system, when that is dense.
    bool m_switchToSparse = false;//!< Set by eliminateAndSolve(): lay out again in blocks and repeat.
    size_t m_n = 0;//!< Unknowns in the reduced system.
    size_t m_elimCount = 0;
    std::vector<uint32_t> m_reducedBlocks;//!< Block indices, in order of offset.
    std::vector<uint32_t> m_elimBlocks;

    // The reduced system: m_base as the terms left it, m_reduced after damping and elimination.
    std::vector<Slot> m_slots;
    std::vector<double> m_base;
    std::vector<double> m_reduced;
    std::vector<uint64_t> m_hashKeys;
    std::vector<uint32_t> m_hashSlots;
    size_t m_hashUsed = 0;
    bool m_patternChanged = true;
    Eigen::VectorXd m_g;//!< Gradient over the reduced unknowns.
    Eigen::VectorXd m_diag;//!< What multiplies the damping, for each reduced unknown.
    double m_diagonalRatio = std::numeric_limits<double>::quiet_NaN();//!< Of the kept system as last factorised.
    double m_weakestPivot = std::numeric_limits<double>::quiet_NaN();
    double m_weakestEliminatedPivot = std::numeric_limits<double>::quiet_NaN();
    uint32_t m_weakestEliminated = 0xffffffffu;//!< Its block.
    Eigen::VectorXd m_rhs;
    Eigen::VectorXd m_delta;

    // The blocks eliminated by sparse factorisation: their own matrix, and their links to the reduced blocks.
    size_t m_ni = 0;//!< Unknowns among them.
    std::vector<uint32_t> m_interiorBlocks;
    BlockStore m_interior;
    Eigen::VectorXd m_interiorG;
    Eigen::VectorXd m_interiorDiag;
    Eigen::VectorXd m_interiorDelta;
    Eigen::VectorXd m_interiorWork;
    Eigen::MatrixXd m_links;//!< C^T: a row for each such unknown, a column for each reduced one.
    Eigen::MatrixXd m_linksSolved;//!< Y = L^-1 P C^T.
    Eigen::SparseMatrix<double> m_interiorSparse;
    std::vector<uint32_t> m_interiorCsc;
    Eigen::SimplicialLLT<Eigen::SparseMatrix<double>, Eigen::Lower> m_interiorLLT;

    // The eliminated blocks.
    std::vector<Matrix3T> m_elimH;
    std::vector<Matrix3T> m_elimInv;
    std::vector<Vector3T> m_elimG;
    std::vector<Vector3T> m_elimDiag;
    std::vector<Vector3T> m_elimDelta;

    // Links between reduced and eliminated blocks: one for each term that has both.
    struct Edge {
      uint32_t reducedBlock = 0;
      uint32_t elim = 0;
      uint32_t values = 0;
    };
    std::vector<Edge> m_edges;
    std::vector<double> m_edgeValues;
    std::vector<uint32_t> m_edgeStart;//!< For each eliminated block, where its edges start in m_edgeOrder.
    std::vector<uint32_t> m_edgeOrder;
    std::vector<uint32_t> m_cursor;//!< Scratch for grouping the links.
    std::vector<uint32_t> m_scaledAt;//!< Scratch: where each link's scaled block is in m_edgeScaled, by place in m_edgeOrder.
    std::vector<double> m_edgeScaled;//!< Scratch: an edge's block times the inverse of its eliminated block.
    std::vector<uint32_t> m_pending;//!< Scratch: eliminated blocks whose pairs are still to come off.
    size_t m_pendingPairs = 0;//!< Their pairs of links, for sharing the work.
    unsigned m_threads = 1;
    NumericsMode m_numerics = NumericsMode::Default;
    //! Scratch for eliminated blocks linked to many rows of a dense reduced system: their links, scaled by the
    //! inverse square root of the block (Y = W L^-T, so Y Y^T = W H^-1 W^T), gathered over a batch of blocks and
    //! taken off together by one symmetric rank-k update.
    struct EliminationBatch {
      struct Link {
        uint32_t block = 0; //!< The reduced block
        uint32_t values = 0;//!< Its scaled values in 'scaled', block size x de, column-major
        uint32_t column = 0;//!< First column in the panel
        uint32_t de = 0;
      };
      std::vector<Link> links;
      std::vector<double> scaled;
      std::vector<uint32_t> blocks;//!< The reduced blocks the batch reaches
      std::vector<uint32_t> rowOf; //!< By block index: 1 + its first row in the panel, or 0 if not reached
      size_t rows = 0;
      size_t columns = 0;
      double ownWork = 0;//!< Sum over the batch's eliminated blocks of (rows each reaches)^2 x its size
      Eigen::MatrixXd panel;
      Eigen::MatrixXd update;
      //! Empty it, keeping its storage.
      void clear();
    };
    EliminationBatch m_batch;
    double m_predicted = 0;//!< The fall in cost the normal equations promise for the last step solved.
    //! The damping added to the diagonal for the last step solved, for an unknown with this diagonal entry.
    struct StepDamping {
      bool byDiagonal = false;
      double damping = 0;
      double floor = 0;
      double uniform = 0;
      [[nodiscard]] double of(double diagonal) const { return byDiagonal ? damping * std::max(diagonal, floor) : uniform; }
    } m_stepDamping;

    // Factorisation.
    Eigen::MatrixXd m_denseWork;
    Eigen::SparseMatrix<double> m_sparse;
#ifdef RAVL2_HAVE_CHOLMOD
    Eigen::CholmodSupernodalLLT<Eigen::SparseMatrix<double>, Eigen::Lower> m_sparseLLT;
#else
    Eigen::SimplicialLLT<Eigen::SparseMatrix<double>, Eigen::Lower> m_sparseLLT;
#endif
    std::vector<uint32_t> m_cscStart;

    std::vector<uint8_t> m_backup;
  };

  //! @brief What a term function adds its residuals to, for SparseLM.
  class SparseLM::Accumulator
  {
  public:
    Accumulator(SparseLM &solver, Sums &sums, bool jacobian, Marginal *marginal = nullptr)
        : m_solver(solver),
          m_sums(sums),
          m_jacobian(jacobian),
          m_marginal(marginal)
    {}

    //! Are Jacobians wanted on this pass? When false, the Jacobians given to add() are not read.
    [[nodiscard]] bool wantsJacobian() const
    {
      return m_jacobian;
    }

    //! Pair a block with a term's Jacobian with respect to it, for add().
    //! @param jacobian A fixed-size M x n matrix of doubles, n being the block's degrees of freedom.
    template <typename JacobianT>
    [[nodiscard]] BlockJacobian<JacobianT> block(Block id, const JacobianT &jacobian) const
    {
      return {id, jacobian};
    }

    //! @brief Add a vector residual that depends on one or more blocks.
    //! @param group Which term group it belongs to.
    //! @param r The residual, a fixed-size vector of M doubles.
    //! @param sigma The standard deviation of the measurement.
    //! @param blocks Each block it depends on with its Jacobian, from block(). A block held fixed is skipped.
    //!        At most one may be a Schur block, and then none may be an Eliminate::Sparse block.
    template <typename ResidualT, typename... JacobianTs>
    void add(size_t group, const Eigen::MatrixBase<ResidualT> &r, double sigma, const BlockJacobian<JacobianTs> &...blocks)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(((JacobianTs::RowsAtCompileTime == M) && ...), "Each Jacobian must have a row for each element of the residual.");
      const double inv = 1.0 / sigma;
      const Vector<double, M> rd = r * inv;
      const double w = note(group, rd.squaredNorm());
      if(!m_jacobian || !(w > 0))
        return;
      if(m_marginal != nullptr) {
        collect(w * inv * inv, Matrix<double, M, M>::Identity().eval(), Vector<double, M>(r), blocks...);
        return;
      }
      (m_solver.addGradient(blocks.block, blocks.jacobian, rd, w * inv), ...);
      addPairs(w * inv * inv, blocks...);
    }

    //! @brief Add a scalar residual that depends on one or more blocks. Its Jacobians are 1 x n.
    template <std::floating_point ResidualT, typename... JacobianTs>
    void add(size_t group, ResidualT r, double sigma, const BlockJacobian<JacobianTs> &...blocks)
    {
      const Vector<double, 1> rv {static_cast<double>(r)};
      add(group, rv, sigma, blocks...);
    }

    //! @brief Add a vector residual with a full information matrix (the inverse of its covariance).
    //! For terms whose elements are in different units or are correlated: a prior on a pose, or the relative
    //! pose of two (relativePoseResidual() in Residuals.hh). The kernel sees r^T * information * r.
    //! @param information A fixed-size M x M symmetric matrix, positive definite or semi-definite: a direction
    //!        of no information (a turntable's unknown turn about a known axis) is left free.
    //! @param blocks As for add().
    template <typename ResidualT, typename InformationT, typename... JacobianTs>
    void addWithInformation(size_t group, const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<InformationT> &information,
                            const BlockJacobian<JacobianTs> &...blocks)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(InformationT::RowsAtCompileTime == M && InformationT::ColsAtCompileTime == M, "The information must be M x M.");
      static_assert(((JacobianTs::RowsAtCompileTime == M) && ...), "Each Jacobian must have a row for each element of the residual.");
      const Matrix<double, M, M> W = information;
      const Vector<double, M> rd = r;
      const Vector<double, M> Wr = W * rd;
      const double w = note(group, rd.dot(Wr));
      if(!m_jacobian || !(w > 0))
        return;
      if(m_marginal != nullptr) {
        collect(w, W, rd, blocks...);
        return;
      }
      // J^T W r and Ja^T W Jb: each Jacobian is paired with itself times W.
      (m_solver.addGradient(blocks.block, blocks.jacobian, Wr, w), ...);
      addWeightedPairs(w, W, blocks...);
    }

    //! @brief Add a vector residual whose elements have different standard deviations.
    //! @param sigmas A fixed-size vector of M standard deviations, one for each element of r.
    //! @param blocks As for add().
    template <typename ResidualT, typename SigmasT, typename... JacobianTs>
    void addWithSigmas(size_t group, const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<SigmasT> &sigmas,
                       const BlockJacobian<JacobianTs> &...blocks)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(SigmasT::RowsAtCompileTime == M && SigmasT::ColsAtCompileTime == 1, "One sigma an element.");
      const Vector<double, M> inv = sigmas.template cast<double>().cwiseInverse();
      const Matrix<double, M, M> W = inv.cwiseProduct(inv).asDiagonal();
      addWithInformation(group, r, W, blocks...);
    }

    //! @brief Add each element of a residual vector as a term of its own, all depending on one block.
    //! For residuals worked out all at once, with a Jacobian from numericJacobian() (NumericJacobian.hh): a
    //! simulation's errors against a log. Each element gets the group's kernel on its own, as add() would.
    //! @param r The residuals, any number.
    //! @param sigma The standard deviation of each (divide r and J by their own beforehand if they differ).
    //! @param id The block they depend on.
    //! @param J A row for each element of r and a column for each degree of freedom of the block; not read
    //!        when wantsJacobian() is false, so it may then be empty.
    template <typename ResidualT, typename JacobianT>
    void addElements(size_t group, const Eigen::MatrixBase<ResidualT> &r, double sigma, Block id, const Eigen::MatrixBase<JacobianT> &J)
    {
      RavlAssertMsg(!m_jacobian || J.rows() == r.size(), "addElements: the Jacobian has {} rows for {} residuals.", J.rows(), r.size());
      for(Eigen::Index i = 0; i < r.size(); i++) {
        if(m_jacobian)
          m_row = J.row(i);
        add(group, static_cast<double>(r[i]), sigma, block(id, m_row));
      }
    }

  private:
    friend class SparseLM;

    Eigen::Matrix<double, 1, Eigen::Dynamic> m_row;//!< addElements(): the row being added.

    //! marginalise(): keep the term if it is on a block being removed.
    template <int M, typename... JacobianTs>
    void collect(double scale, const Matrix<double, M, M> &W, const Vector<double, M> &r, const BlockJacobian<JacobianTs> &...blocks)
    {
      const auto removing = [this](Block b) { return b.index < m_marginal->removing.size() && m_marginal->removing[b.index] != 0; };
      if(!(removing(blocks.block) || ...))
        return;
      const std::array<MarginalPart, sizeof...(JacobianTs)> parts {MarginalPart {blocks.block.index, Eigen::MatrixXd(blocks.jacobian)}...};
      m_solver.collectMarginal(*m_marginal, scale, Eigen::MatrixXd(W), Eigen::VectorXd(r), parts);
    }

    template <typename FirstT, typename... RestTs>
    void addPairs(double scale, const BlockJacobian<FirstT> &first, const BlockJacobian<RestTs> &...rest)
    {
      m_solver.addHessian(first.block, first.jacobian, first.block, first.jacobian, scale, true);
      (m_solver.addHessian(first.block, first.jacobian, rest.block, rest.jacobian, scale, false), ...);
      if constexpr(sizeof...(RestTs) > 0)
        addPairs(scale, rest...);
    }

    //! As addPairs(), for Ja^T * W * Jb with W symmetric.
    template <int M, typename FirstT, typename... RestTs>
    void addWeightedPairs(double scale, const Matrix<double, M, M> &W, const BlockJacobian<FirstT> &first, const BlockJacobian<RestTs> &...rest)
    {
      const Matrix<double, M, FirstT::ColsAtCompileTime> WJ = W * first.jacobian;
      m_solver.addHessian(first.block, WJ, first.block, first.jacobian, scale, true);
      (m_solver.addHessian(first.block, WJ, rest.block, rest.jacobian, scale, false), ...);
      if constexpr(sizeof...(RestTs) > 0)
        addWeightedPairs(scale, W, rest...);
    }

    double note(size_t group, double squaredError)
    {
      RavlAssertMsg(group < m_sums.stats.size(), "Term group {} out of range, the solver has {}.", group, m_sums.stats.size());
      if(!std::isfinite(squaredError)) {
        m_sums.notFinite = true;
        return 0.0;
      }
      const TermGroup &termGroup = m_solver.m_groups[group];
      GroupReport &stats = m_sums.stats[group];
      const double cost = 0.5 * termGroup.weight * termGroup.kernel.rho(squaredError);
      stats.terms++;
      if(termGroup.kernel.isInlier(squaredError))
        stats.inliers++;
      stats.cost += cost;
      stats.sumSquares += squaredError;
      m_sums.cost += cost;
      m_sums.terms++;
      return termGroup.weight * termGroup.kernel.weight(squaredError);
    }

    SparseLM &m_solver;
    Sums &m_sums;
    bool m_jacobian = true;
    Marginal *m_marginal = nullptr;
  };

  template <typename JA, typename ResidualT>
  void SparseLM::addGradient(Block a, const JA &Ja, const ResidualT &r, double scale)
  {
    constexpr int na = JA::ColsAtCompileTime;
    const BlockInfo &info = m_blocks[a.index];
    RavlAssertMsg(!info.removed, "A term depends on block {}, which was removed.", a.index);
    RavlAssertMsg(info.size == Ja.cols(), "Jacobian has {} columns for a block of {} degrees of freedom.", Ja.cols(), info.size);
    if(info.fixed)
      return;
    if constexpr(na == Eigen::Dynamic) {
      if(m_scratch.size() < 255 * 255)
        m_scratch.resize(255 * 255);
      Eigen::Map<Eigen::VectorXd>(m_scratch.data(), Ja.cols()).noalias() = scale * (Ja.transpose() * r);
      addGradientValues(a, m_scratch.data());
      return;
    } else {
    if(info.eliminated)
      m_elimG[info.offset].template head<na>().noalias() += scale * (Ja.transpose() * r);
    else if(info.interior)
      m_interiorG.template segment<na>(info.offset).noalias() += scale * (Ja.transpose() * r);
    else
      m_g.template segment<na>(info.offset).noalias() += scale * (Ja.transpose() * r);
    }
  }

  template <typename JA, typename JB>
  void SparseLM::addHessian(Block a, const JA &Ja, Block b, const JB &Jb, double scale, bool same)
  {
    constexpr int na = JA::ColsAtCompileTime;
    constexpr int nb = JB::ColsAtCompileTime;
    const BlockInfo &ia = m_blocks[a.index];
    const BlockInfo &ib = m_blocks[b.index];
    if(ia.fixed || ib.fixed)
      return;
    if constexpr(na == Eigen::Dynamic || nb == Eigen::Dynamic) {
      if(m_scratch.size() < 255 * 255)
        m_scratch.resize(255 * 255);
      Eigen::Map<Eigen::MatrixXd>(m_scratch.data(), Ja.cols(), Jb.cols()).noalias() = scale * (Ja.transpose() * Jb);
      addHessianValues(a, b, m_scratch.data(), same);
      return;
    } else {
    if(ia.eliminated && ib.eliminated) {
      RavlAssertMsg(a.index == b.index, "A term may depend on only one eliminated block.");
      m_elimH[ia.offset].template topLeftCorner<na, nb>().noalias() += scale * (Ja.transpose() * Jb);
      if(!same)
        m_elimH[ia.offset].template topLeftCorner<nb, na>().noalias() += scale * (Jb.transpose() * Ja);
      return;
    }
    if(ia.interior && ib.interior) {
      if(a.index == b.index) {
        Eigen::Map<Matrix<double, na, nb>> H(m_interior.values.data() + m_interior.slots[ia.slot].values);
        H.noalias() += scale * (Ja.transpose() * Jb);
        if constexpr(na == nb) {
          if(!same)
            H.noalias() += scale * (Jb.transpose() * Ja);
        }
      } else if(ia.offset > ib.offset) {
        Eigen::Map<Matrix<double, na, nb>>(m_interior.pair(ia.offset, ia.size, ib.offset, ib.size)).noalias() += scale * (Ja.transpose() * Jb);
      } else {
        Eigen::Map<Matrix<double, nb, na>>(m_interior.pair(ib.offset, ib.size, ia.offset, ia.size)).noalias() += scale * (Jb.transpose() * Ja);
      }
      return;
    }
    if(ia.interior || ib.interior) {
      RavlAssertMsg(!ia.eliminated && !ib.eliminated, "A term may not depend on both a Schur block and an Eliminate::Sparse block.");
      // A link between an Eliminate::Sparse block (rows) and a reduced one (columns).
      if(ia.interior)
        m_links.template block<na, nb>(ia.offset, ib.offset).noalias() += scale * (Ja.transpose() * Jb);
      else
        m_links.template block<nb, na>(ib.offset, ia.offset).noalias() += scale * (Jb.transpose() * Ja);
      return;
    }
    if(ia.eliminated != ib.eliminated) {
      // A link between a reduced block (rows) and an eliminated one (columns).
      const size_t at = m_edgeValues.size();
      Edge edge;
      edge.values = static_cast<uint32_t>(at);
      if(ib.eliminated) {
        edge.reducedBlock = a.index;
        edge.elim = ib.offset;
        m_edgeValues.resize(at + static_cast<size_t>(na * nb));
        Eigen::Map<Matrix<double, na, nb>>(m_edgeValues.data() + at).noalias() = scale * (Ja.transpose() * Jb);
      } else {
        edge.reducedBlock = b.index;
        edge.elim = ia.offset;
        m_edgeValues.resize(at + static_cast<size_t>(na * nb));
        Eigen::Map<Matrix<double, nb, na>>(m_edgeValues.data() + at).noalias() = scale * (Jb.transpose() * Ja);
      }
      m_edges.push_back(edge);
      return;
    }
    // Both in the reduced system.
    Eigen::Index stride = 0;
    if(a.index == b.index) {
      const Slot &slot = m_slots[ia.slot];
      double *values = slotValues(m_base, slot, stride);
      Eigen::Map<Matrix<double, na, nb>, 0, StridedT> H(values, StridedT(stride));
      H.noalias() += scale * (Ja.transpose() * Jb);
      if constexpr(na == nb) {
        if(!same)
          H.noalias() += scale * (Jb.transpose() * Ja);
      }
    } else if(ia.offset > ib.offset) {
      double *values = pairValues(m_base, ia, ib, stride);
      addToBlock<na, nb>(values, stride, scale * (Ja.transpose() * Jb));
    } else {
      double *values = pairValues(m_base, ib, ia, stride);
      addToBlock<nb, na>(values, stride, scale * (Jb.transpose() * Ja));
    }
    }
  }

  template <typename TermsT>
  bool SparseLM::computeCovariance(TermsT &&terms)
  {
    m_covarianceValid = false;
    if(!m_layoutValid)
      layout();
    // The figures for the weakest blocks stay those of the last solve(), which its report gave.
    struct KeepWeakest {
      SparseLM &lm;
      double pivot = lm.m_weakestPivot;
      double eliminatedPivot = lm.m_weakestEliminatedPivot;
      uint32_t eliminated = lm.m_weakestEliminated;
      std::vector<Eigen::Index> held = std::move(lm.m_held);// Bounds don't hold anything here.
      ~KeepWeakest()
      {
        lm.m_held = std::move(held);
        lm.m_weakestPivot = pivot;
        lm.m_weakestEliminatedPivot = eliminatedPivot;
        lm.m_weakestEliminated = eliminated;
      }
    } keep {*this};
    // Twice at most: the first pass of a solver that has not solved yet may find the system should be sparse.
    for(int pass = 0; pass < 2; pass++) {
      startLinearise();
      m_current.clear(m_groups.size());
      {
        Accumulator acc(*this, m_current, true);
        terms(acc);
        addPriorTerms(acc);
      }
      finishLinearise();
      if(m_current.notFinite || m_current.terms == 0 || m_n == 0)
        return false;
      const bool solved = eliminateAndSolve(0.0, DampingScale::Identity);
      if(m_switchToSparse) {
        m_switchToSparse = false;
        layout();
        continue;
      }
      if(!solved)
        return false;
      return invertReduced();
    }
    return false;
  }

  template <typename TermsT>
  SolveReport SparseLM::solve(const LMOptions &options, TermsT &&terms)
  {
    m_covarianceValid = false;
    using ClockT = std::chrono::steady_clock;
    constexpr double maxDamping = 1e16;
    constexpr double minDamping = 1e-12;
    auto seconds = [](ClockT::time_point from) { return std::chrono::duration<double>(ClockT::now() - from).count(); };

    SolveReport report;
    m_diagonalRatio = std::numeric_limits<double>::quiet_NaN();
    m_weakestPivot = std::numeric_limits<double>::quiet_NaN();
    m_weakestEliminatedPivot = std::numeric_limits<double>::quiet_NaN();
    m_weakestEliminated = Block().index;
    m_timings = SparseLMTimings();
    const ClockT::time_point started = ClockT::now();
    const ClockT::time_point deadline = options.timeBudget ? started + *options.timeBudget : ClockT::time_point();
    if(!m_layoutValid)
      layout();
    m_held.clear();
    clampToBounds(false);

    auto linearise = [&]() {
      const ClockT::time_point from = ClockT::now();
      startLinearise();
      m_current.clear(m_groups.size());
      Accumulator acc(*this, m_current, true);
      terms(acc);
      addPriorTerms(acc);
      finishLinearise();
      findHeld();
      m_timings.linearise += seconds(from);
    };
    auto finish = [&]() {
      report.finalCost = m_current.cost;
      report.diagonalRatio = m_diagonalRatio;
      report.weakestPivot = m_weakestPivot;
      report.weakestEliminatedPivot = m_weakestEliminatedPivot;
      m_timings.total = seconds(started);
      return report;
    };

    linearise();
    m_initialStats = m_current.stats;
    report.initialCost = m_current.cost;
    if(m_current.notFinite) {
      report.reason = StopReason::NotFinite;
      return finish();
    }
    if(m_current.terms == 0 || (m_n == 0 && m_elimCount == 0 && m_ni == 0)) {
      report.reason = StopReason::NoTerms;
      return finish();
    }
    if(!(m_damping > 0))
      m_damping = options.initialDamping;
    double nu = 2.0;

    report.reason = StopReason::MaxIterations;
    while(report.iterations < options.maxIterations) {
      const double gradient = gradientMax();
      if(gradient <= options.gradientTolerance) {
        // Terms with a cost and nothing pulling on any block: each has zero weight.
        report.reason = (report.iterations == 0 && m_current.cost > 0 && gradientMax(false) == 0) ? StopReason::AllOutliers
                                                                                         : StopReason::GradientTolerance;
        break;
      }
      if(options.timeBudget && ClockT::now() >= deadline) {
        report.reason = StopReason::TimeBudget;
        break;
      }
      report.iterations++;

      bool solved = eliminateAndSolve(m_damping, options.dampingScale);
      if(m_switchToSparse) {
        // The reduced system turned out mostly empty: store it in blocks from here on.
        m_switchToSparse = false;
        layout();
        linearise();
        solved = eliminateAndSolve(m_damping, options.dampingScale);
      }
      if(!solved) {
        m_damping *= nu;
        nu *= 2.0;
        if(m_damping > maxDamping) {
          report.reason = StopReason::Singular;
          break;
        }
        continue;
      }

      saveStates();
      applyStep();
      clampToBounds(true);
      const ClockT::time_point costFrom = ClockT::now();
      m_trial.clear(m_groups.size());
      {
        Accumulator acc(*this, m_trial, false);
        terms(acc);
        addPriorTerms(acc);
      }
      m_timings.cost += seconds(costFrom);

      const double actual = m_current.cost - m_trial.cost;
      const double step = stepNorm();
      if(!m_trial.notFinite && m_trial.terms > 0 && actual > 0) {
        const double predicted = m_predicted;
        const double previousCost = m_current.cost;
        report.accepted++;
        const double gain = predicted > 0 ? actual / predicted : 1.0;
        const double f = 2.0 * gain - 1.0;
        m_damping = std::max(m_damping * std::max(1.0 / 3.0, 1.0 - f * f * f), minDamping);
        nu = 2.0;
        const bool converged = actual <= options.costTolerance * previousCost || step <= options.stepTolerance;
        const bool last = converged || report.iterations >= options.maxIterations;
        if(last && !options.finalLinearisation) {
          m_current.cost = m_trial.cost;
          m_current.terms = m_trial.terms;
          m_current.stats = m_trial.stats;
        } else {
          linearise();
        }
        if(actual <= options.costTolerance * previousCost) {
          report.reason = StopReason::CostTolerance;
          break;
        }
        if(step <= options.stepTolerance) {
          report.reason = StopReason::StepTolerance;
          break;
        }
      } else {
        restoreStates();
        m_damping *= nu;
        nu *= 2.0;
        if(step <= options.stepTolerance || m_damping > maxDamping) {
          m_damping = std::min(m_damping, maxDamping);
          report.reason = StopReason::StepTolerance;
          break;
        }
      }
    }
    return finish();
  }

  template <typename TermsT>
  bool SparseLM::marginalise(std::span<const Block> blocks, TermsT &&terms, size_t group)
  {
    RavlAssertMsg(group < m_groups.size(), "SparseLM::marginalise: group {} out of range.", group);
    Marginal marginal;
    marginal.removing.assign(m_blocks.size(), 0);
    marginal.offsetOf.assign(m_blocks.size(), -1);
    marginal.priorUsed.assign(m_priors.size(), 0);
    for(const Block b : blocks) {
      RavlAssertMsg(b.index < m_blocks.size() && !m_blocks[b.index].removed, "SparseLM::marginalise: block {} is not registered.", b.index);
      marginal.removing[b.index] = 1;
    }
    Sums scratch;
    scratch.clear(m_groups.size());
    {
      Accumulator acc(*this, scratch, true, &marginal);
      terms(acc);
      addPriorTerms(acc);
    }
    if(scratch.notFinite)
      return false;
    std::vector<Eigen::Index> keep;
    std::vector<Eigen::Index> out;
    std::vector<uint32_t> kept;
    for(const uint32_t index : marginal.blocks) {
      const BlockInfo &info = m_blocks[index];
      const auto at = static_cast<Eigen::Index>(marginal.offsetOf[index]);
      auto &list = marginal.removing[index] != 0 ? out : keep;
      if(marginal.removing[index] == 0) {
        if(info.eliminated || info.local == nullptr)
          return false;
        kept.push_back(index);
      }
      for(Eigen::Index k = 0; k < info.size; k++)
        list.push_back(at + k);
    }
    // Fold in the priors on the blocks that go, and make the new one.
    for(size_t p = m_priors.size(); p-- > 0;) {
      if(marginal.priorUsed[p] != 0)
        m_priors.erase(m_priors.begin() + static_cast<std::ptrdiff_t>(p));
    }
    if(!kept.empty()) {
      Eigen::MatrixXd H;
      Eigen::VectorXd g;
      schurComplement(H, g, marginal.H, marginal.g, keep, out);
      Prior prior;
      prior.group = group;
      for(const uint32_t index : kept) {
        const BlockInfo &info = m_blocks[index];
        prior.blocks.push_back(index);
        prior.start.push_back(static_cast<uint32_t>(prior.size));
        prior.addAnchor(info.state, info.bytes);
        prior.size += info.size;
      }
      factorPrior(prior, H, g);
      if(prior.L.rows() > 0)
        m_priors.push_back(std::move(prior));
    }
    for(const Block b : blocks)
      removeBlock(b);
    invalidateLayout();
    return true;
  }

}// namespace Ravl2
