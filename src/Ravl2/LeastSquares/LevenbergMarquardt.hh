//! @file
//! @brief Levenberg-Marquardt for small problems of fixed size, for use in real time.
//!
//! A problem is a function that visits its terms. The solver calls it with an accumulator and the current
//! state; it adds each residual and its Jacobian:
//!
//! @code
//! LMWorkspace<Isometry3<double>> ws;                 // keep it between solves
//! ws.group(0).kernel = RobustKernel::huber(2.0);     // in standard deviations, as a sigma is given below
//! SolveReport report = solveLM(pose, ws, LMOptions(), [&](auto &acc, const Isometry3<double> &T) {
//!   for(const auto &m : matches) {
//!     Vector<double, 2> r;
//!     Matrix<double, 2, 6> J;
//!     if(reprojectionResidual(r, acc.wantsJacobian() ? &J : nullptr, camera, T, m.model, m.image))
//!       acc.add(0, r, J, m.sigma);
//!   }
//! });
//! @endcode
//!
//! A complete program: examples/exFitPose.cc (a robust pose fit and its covariance, several unknowns as a tuple,
//! and an unknown of the caller's own type).
//!
//! Method: the cost is half the sum over terms of weight * rho(e^2), where e is the residual divided by its
//! measurement noise and rho is the group's robust kernel. Each iteration solves the normal equations
//! (H + lambda * D) delta = -g, with H = sum w J^T J and g = sum w J^T r, w being the kernel's weight
//! (iteratively reweighted least squares), and D the diagonal of H (Marquardt) or the identity. The step is
//! applied through the state's Manifold, and kept only if the cost falls. lambda follows the ratio of the
//! actual to the predicted fall in cost (Nielsen's rule).
//!
//! Rules for the term function:
//! - A residual is the predicted value minus the measured one (the sign matters only in that the Jacobian
//!   must be the derivative of the residual with respect to the step, see Manifold.hh).
//! - Within one solve it must visit the same terms, in the same order, each time it is called: a step is
//!   judged by comparing costs. To choose terms afresh (correspondences, visibility), do it between solves and
//!   run a few iterations each time; the workspace keeps its damping from one solve to the next.
//! - When acc.wantsJacobian() is false the Jacobian argument is not read and need not be filled in.
//!
//! Nothing is allocated: everything is of fixed size, in the workspace or on the stack. Sums are in double
//! whatever the type of the residuals. The order of the add() calls is the order of summation, so a solve
//! gives the same bits each time it is run on the same build.
//!
//! Thread safety: a workspace is used by one thread at a time. Separate workspaces are independent.

#pragma once

#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include "Ravl2/Assert.hh"
#include "Ravl2/LeastSquares/Manifold.hh"
#include "Ravl2/LeastSquares/RobustKernel.hh"

namespace Ravl2
{
  //! Why a solve stopped.
  enum class StopReason : uint8_t
  {
    CostTolerance,//!< The cost stopped falling: converged.
    StepTolerance,//!< The step became too small to matter: converged.
    GradientTolerance,//!< The gradient is zero: converged.
    MaxIterations,//!< Ran out of iterations. The state is the best found.
    TimeBudget,//!< Ran out of time. The state is the best found.
    Singular,//!< The normal equations could not be solved even with heavy damping.
    NoTerms,//!< The term function added nothing.
    AllOutliers,//!< Every term was beyond its kernel's cut (Tukey), so nothing pulls on the state. Widen the cut.
    NotFinite//!< The terms at the starting state were not finite.
  };

  //! The name of a stop reason.
  [[nodiscard]] std::string_view toString(StopReason reason);

  //! @brief What multiplies the damping.
  //!
  //! Diagonal is the default. It damps each direction in proportion to how strongly the terms hold it, so the
  //! result does not depend on the units of the unknowns; but a direction the terms hold barely or not at all
  //! (sliding along a flat face seen square on) is barely damped. MeanDiagonal damps every direction alike, so
  //! such a direction is held as firmly as the rest, at the price of depending on the relative units of the
  //! unknowns. Prefer it when some directions may be left open by the data.
  //!
  //! The failure to expect from Diagonal in that case: once a step has changed the state slightly, an open
  //! direction's diagonal is tiny but not zero (1e-12 to 1e-5 of the largest), so it gets next to no damping,
  //! and its tiny gradient gives a large step. The step is kept, since moving along an open direction barely
  //! changes the cost, and over a few solves the state slides away (a pose slides along the flat face it is
  //! being fitted to until the face leaves the data). The costs say nothing is wrong, but
  //! SolveReport::weaklyConstrained() does (and toString() of the report notes it), and LMOptions::
  //! reportConditioning gives the open direction.
  enum class DampingScale : uint8_t
  {
    Diagonal,//!< The diagonal of the normal matrix (Marquardt). Does not depend on the units of the unknowns.
    Identity,//!< The identity (Levenberg). The damping is then in the units of the normal matrix.
    MeanDiagonal//!< The identity times the mean of the normal matrix's diagonal: every direction damped alike.
  };

  //! Settings of a solve.
  struct LMOptions {
    int maxIterations = 20;//!< The most steps to try, kept or not.
    double costTolerance = 1e-9;//!< Stop when a step lowers the cost by less than this share of it.
    double stepTolerance = 1e-10;//!< Stop when the length of a step is below this.
    double gradientTolerance = 1e-12;//!< Stop when every element of the gradient is below this.
    double initialDamping = 1e-3;//!< The damping of a workspace's first solve, and after reset().
    DampingScale dampingScale = DampingScale::Diagonal;
    bool reportConditioning = false;//!< Find the smallest eigenvalue of the normal matrix and its direction.
    //! Leave the workspace's normal matrix (and so covariance() and the conditioning) at the final state.
    //! Turning this off saves working out Jacobians for the last step of a solve. Do so for short solves
    //! in a loop that re-chooses its terms, where only the last solve's covariance is wanted: the matrix is
    //! then that of the state before the last step kept, and groupReport() still that of the final state.
    bool finalLinearisation = true;
    std::optional<std::chrono::nanoseconds> timeBudget;//!< Stop after this long, keeping the best state.
  };

  //! A group of terms: they share a robust kernel and a weight, and are reported together.
  struct TermGroup {
    RobustKernel kernel;
    double weight = 1.0;//!< Multiplies the cost of every term of the group.
  };

  //! What a group of terms came to at one state.
  struct GroupReport {
    size_t terms = 0;//!< How many residuals were added (a vector residual counts once).
    size_t inliers = 0;//!< How many had an error below their kernel's scale.
    double cost = 0;//!< The group's part of the cost.
    double sumSquares = 0;//!< The sum of squared errors, before the kernel.

    //! The share of terms that are inliers; 0 with no terms.
    [[nodiscard]] double inlierShare() const
    {
      return terms == 0 ? 0.0 : static_cast<double>(inliers) / static_cast<double>(terms);
    }
    //! The root mean square error of a term, before the kernel; 0 with no terms.
    [[nodiscard]] double rms() const
    {
      return terms == 0 ? 0.0 : std::sqrt(sumSquares / static_cast<double>(terms));
    }
  };

  //! The outcome of a solve. Per-group figures are in the workspace (groupReport()).
  struct SolveReport {
    StopReason reason = StopReason::MaxIterations;
    int iterations = 0;//!< Steps tried.
    int accepted = 0;//!< Steps kept.
    double initialCost = 0;
    double finalCost = 0;
    //! Smallest eigenvalue of the normal matrix at the final state (with LMOptions::reportConditioning; else NaN).
    //! Near zero means some direction of the unknowns is not fixed by the data: see weakestDirection().
    double smallestEigenvalue = std::numeric_limits<double>::quiet_NaN();
    //! Largest eigenvalue over the smallest; infinite if the smallest is not positive.
    double conditionNumber = std::numeric_limits<double>::quiet_NaN();
    //! The smallest entry of the normal matrix's diagonal over the largest, at the final state. Always found
    //! (it costs a pass over the diagonal); NaN if the solve failed before it. Near zero means the terms hardly
    //! depend on one of the unknowns. It depends on the units of the unknowns: radians beside metres, or
    //! lens distortion beside a focal length, can differ by several powers of ten in a healthy problem.
    double diagonalRatio = std::numeric_limits<double>::quiet_NaN();
    //! The smallest pivot of the normal matrix's Cholesky factorisation, each over its own diagonal entry: the
    //! share of what the terms say about an unknown that is not already explained by the unknowns before it.
    //! Near zero means some combination of unknowns is hardly fixed by the terms. It does not depend on units.
    //! A cheap estimate (the order of the unknowns affects it, and it cannot see an unknown that is weak on
    //! its own: diagonalRatio does): for the true figure and the direction use LMOptions::reportConditioning.
    //! solveLM(): always found, at the final state, undamped. SparseLM: of the kept system as last factorised,
    //! damping included, so it does not fall much below the damping (after many rejected steps, with a large
    //! damping, it reads near 1); in the natural order when factorised densely and the fill-reducing order when
    //! sparsely, so the same problem can read differently either side of the dense limit; NaN when that system
    //! was factorised sparsely by CHOLMOD.
    double weakestPivot = std::numeric_limits<double>::quiet_NaN();
    //! SparseLM: how well each eliminated block (a point, a mesh height) is fixed by its own terms with the kept
    //! blocks held, the weakest. For blocks eliminated by the Schur complement (points), the smallest eigenvalue
    //! of the block's undamped matrix over its largest: it doesn't depend on damping or on which way the weak
    //! direction lies, but it is in the block's own units (for a point, all the same). A point seen from two
    //! directions an angle a apart (far away, or a short baseline) gives about a^2 / 4; 0 for a block that
    //! couldn't be factorised. Blocks eliminated sparsely (Eliminate::Sparse) give the pivot share above, as
    //! factorised with damping (so it doesn't fall much below the damping, and it depends on their order).
    //! SparseLM::weakestEliminatedBlock() says which. Not counted by weaklyConstrained(): far points are common
    //! in a healthy reconstruction. NaN for solveLM(), or with no eliminated blocks.
    double weakestEliminatedPivot = std::numeric_limits<double>::quiet_NaN();

    //! @brief Is some direction of the unknowns hardly fixed by the terms, by the cheap estimates?
    //! With the default DampingScale::Diagonal the state can slide along such a direction from solve to solve
    //! while every report looks healthy: use DampingScale::MeanDiagonal, add a prior, or hold the unknown.
    //!
    //! weakestPivot is the figure tested against the tolerance. diagonalRatio counts only when it is below
    //! 1e-10, an unknown the terms do not touch: above that it follows the units and the data, and does not
    //! tell open from healthy (real pose fits to one flat face, which are open, ranged from 0.04 down to 1e-6;
    //! healthy synthetic ones were near 1e-3), so read it as a hint.
    //! @param tolerance A weakestPivot below this counts. The default is safe for any unknowns. For a pose
    //!        1e-6 suits: healthy pose fits measured 3e-3 to 9e-3, and fits to one flat face (open: a slide
    //!        in the face and a turn about its normal) 0 to 1e-13, on real and synthetic data. Other healthy
    //!        fits measured: a homography in pixels 1e-5, a fundamental matrix 1e-6, camera calibration 1e-3.
    //!        With SparseLM the pivot does not fall much below the damping (SparseLM::damping()).
    [[nodiscard]] bool weaklyConstrained(double tolerance = 1e-10) const
    {
      return weakestPivot < tolerance || diagonalRatio < 1e-10;
    }

    //! Did the solve reach a minimum (as opposed to running out of iterations or time, or failing)?
    [[nodiscard]] bool converged() const
    {
      return reason == StopReason::CostTolerance || reason == StopReason::StepTolerance || reason == StopReason::GradientTolerance;
    }
    //! Is the state usable: did the solve run, whether or not it finished converging?
    [[nodiscard]] bool usable() const
    {
      return reason != StopReason::Singular && reason != StopReason::NoTerms && reason != StopReason::NotFinite
             && reason != StopReason::AllOutliers;
    }
  };

  //! A one-line description of a report.
  [[nodiscard]] std::string toString(const SolveReport &report);

  namespace detail
  {
    //! The normal equations and cost of a problem at one state.
    template <int N, size_t GroupsN>
    struct Linearisation {
      Matrix<double, N, N> H = Matrix<double, N, N>::Zero();
      Vector<double, N> g = Vector<double, N>::Zero();
      double cost = 0;
      size_t terms = 0;
      bool notFinite = false;
      std::array<GroupReport, GroupsN> stats {};

      void clear()
      {
        H.setZero();
        g.setZero();
        cost = 0;
        terms = 0;
        notFinite = false;
        stats.fill(GroupReport());
      }
    };
  }// namespace detail

  //! @brief What a term function adds its residuals to.
  //! @tparam N The degrees of freedom of the state.
  //! @tparam GroupsN The number of term groups.
  template <int N, size_t GroupsN>
  class LMAccumulator
  {
  public:
    LMAccumulator(detail::Linearisation<N, GroupsN> &sums, const std::array<TermGroup, GroupsN> &groups, bool jacobian)
        : m_sums(sums),
          m_groups(groups),
          m_jacobian(jacobian)
    {}

    //! Are Jacobians wanted on this pass? When false, the Jacobian arguments of add() are not read.
    [[nodiscard]] bool wantsJacobian() const
    {
      return m_jacobian;
    }

    //! @brief Add a vector residual.
    //! @param group Which term group it belongs to.
    //! @param r The residual, a fixed-size vector of M elements (float or double).
    //! @param J Its M x N Jacobian with respect to the step.
    //! @param sigma The standard deviation of the measurement, the same for each element.
    template <typename ResidualT, typename JacobianT>
    void add(int group, const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<JacobianT> &J, double sigma = 1.0)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(JacobianT::RowsAtCompileTime == M && JacobianT::ColsAtCompileTime == N, "The Jacobian must be M x N.");
      const double inv = 1.0 / sigma;
      const Vector<double, M> rd = r.template cast<double>() * inv;
      const double w = note(group, rd.squaredNorm());
      if(m_jacobian && w > 0) {
        const Matrix<double, M, N> Jd = J.template cast<double>() * inv;
        addNormal(w, Jd, Jd, rd);
      }
    }

    //! @brief Add a scalar residual.
    //! @param r The residual.
    //! @param J Its 1 x N Jacobian with respect to the step.
    //! @param sigma The standard deviation of the measurement.
    template <std::floating_point ResidualT, typename JacobianT>
    void add(int group, ResidualT r, const Eigen::MatrixBase<JacobianT> &J, double sigma = 1.0)
    {
      static_assert(JacobianT::RowsAtCompileTime == 1 && JacobianT::ColsAtCompileTime == N, "The Jacobian must be 1 x N.");
      const double inv = 1.0 / sigma;
      const double rd = static_cast<double>(r) * inv;
      const double w = note(group, rd * rd);
      if(m_jacobian && w > 0) {
        const Vector<double, N> Jd = J.template cast<double>().transpose() * inv;
        const Vector<double, N> wJ = w * Jd;
        for(int c = 0; c < N; c++) {
          for(int row = c; row < N; row++)
            m_sums.H(row, c) += wJ[row] * Jd[c];
        }
        m_sums.g += rd * wJ;
      }
    }

    //! @brief Add a vector residual whose elements have different standard deviations.
    template <typename ResidualT, typename JacobianT, typename SigmasT>
    void addWithSigmas(int group, const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<JacobianT> &J,
                       const Eigen::MatrixBase<SigmasT> &sigmas)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(JacobianT::RowsAtCompileTime == M && JacobianT::ColsAtCompileTime == N, "The Jacobian must be M x N.");
      static_assert(SigmasT::RowsAtCompileTime == M && SigmasT::ColsAtCompileTime == 1, "One sigma an element.");
      const Vector<double, M> inv = sigmas.template cast<double>().cwiseInverse();
      const Vector<double, M> rd = r.template cast<double>().cwiseProduct(inv);
      const double w = note(group, rd.squaredNorm());
      if(m_jacobian && w > 0) {
        const Matrix<double, M, N> Jd = inv.asDiagonal() * J.template cast<double>();
        addNormal(w, Jd, Jd, rd);
      }
    }

    //! @brief Add a vector residual with a full information matrix (the inverse of its covariance).
    template <typename ResidualT, typename JacobianT, typename InformationT>
    void addWithInformation(int group, const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<JacobianT> &J,
                            const Eigen::MatrixBase<InformationT> &information)
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(JacobianT::RowsAtCompileTime == M && JacobianT::ColsAtCompileTime == N, "The Jacobian must be M x N.");
      static_assert(InformationT::RowsAtCompileTime == M && InformationT::ColsAtCompileTime == M, "The information must be M x M.");
      const Vector<double, M> rd = r.template cast<double>();
      const Vector<double, M> Wr = information.template cast<double>() * rd;
      const double w = note(group, rd.dot(Wr));
      if(m_jacobian && w > 0) {
        const Matrix<double, M, N> Jd = J.template cast<double>();
        const Matrix<double, M, N> WJ = information.template cast<double>() * Jd;
        addNormal(w, Jd, WJ, Wr);
      }
    }

  private:
    //! H += w * J^T * WJ and g += w * J^T * Wr. Only the lower triangle of H is kept up; the solver fills in
    //! the rest when the pass is over.
    template <int M>
    void addNormal(double w, const Matrix<double, M, N> &Jd, const Matrix<double, M, N> &WJ, const Vector<double, M> &Wr)
    {
      for(int c = 0; c < N; c++) {
        const Vector<double, M> wc = w * WJ.col(c);
        for(int row = c; row < N; row++)
          m_sums.H(row, c) += Jd.col(row).dot(wc);
      }
      m_sums.g.noalias() += w * (Jd.transpose() * Wr);
    }

    //! Count a term with the given squared error; returns the weight of its normal equations.
    double note(int group, double squaredError)
    {
      RavlAssertMsg(group >= 0 && static_cast<size_t>(group) < GroupsN, "Term group {} out of range, the workspace has {}.", group, GroupsN);
      if(!std::isfinite(squaredError)) {
        m_sums.notFinite = true;
        return 0.0;
      }
      const TermGroup &termGroup = m_groups[static_cast<size_t>(group)];
      GroupReport &stats = m_sums.stats[static_cast<size_t>(group)];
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

    detail::Linearisation<N, GroupsN> &m_sums;
    const std::array<TermGroup, GroupsN> &m_groups;
    bool m_jacobian = true;
  };

  //! @brief The working memory and settings of solveLM() for one kind of state.
  //! Keep one for each solve that is repeated (and one a thread): it carries the term groups' kernels, the
  //! damping from solve to solve, and the results of the last solve.
  //! @tparam StateT The unknowns: any type with a Manifold (Isometry3, a tuple of pose and bias, ...).
  //! @tparam GroupsN The number of term groups.
  template <FixedManifold StateT, size_t GroupsN = 4>
  class LMWorkspace
  {
  public:
    static constexpr int N = Manifold<StateT>::tangentSize;
    using AccumulatorT = LMAccumulator<N, GroupsN>;
    using MatrixNT = Matrix<double, N, N>;
    using VectorNT = Vector<double, N>;

    //! A term group's kernel and weight. They can be changed between solves.
    [[nodiscard]] TermGroup &group(int index)
    {
      return m_groups.at(static_cast<size_t>(index));
    }
    [[nodiscard]] const TermGroup &group(int index) const
    {
      return m_groups.at(static_cast<size_t>(index));
    }

    //! What a group came to at the final state of the last solve.
    [[nodiscard]] const GroupReport &groupReport(int index) const
    {
      return m_current.stats.at(static_cast<size_t>(index));
    }

    //! What a group came to at the starting state of the last solve.
    [[nodiscard]] const GroupReport &initialGroupReport(int index) const
    {
      return m_initialStats.at(static_cast<size_t>(index));
    }

    //! The damping the next solve starts with; 0 means LMOptions::initialDamping.
    [[nodiscard]] double damping() const
    {
      return m_damping;
    }

    //! Set the damping the next solve starts with.
    void setDamping(double damping)
    {
      m_damping = damping;
    }

    //! Forget the damping carried from earlier solves.
    void reset()
    {
      m_damping = 0;
    }

    //! The normal matrix (sum of w J^T J, without damping) at the final state of the last solve.
    [[nodiscard]] const MatrixNT &normalMatrix() const
    {
      return m_current.H;
    }

    //! @brief The covariance of the solution: the inverse of normalMatrix().
    //! It is at the final state, without damping, with the kernels' weights applied; it is in the units of
    //! the step (see Manifold.hh) and is meaningful when the terms were given their measurement noise.
    //! @return Nothing if the data does not fix every direction (see SolveReport::smallestEigenvalue).
    [[nodiscard]] std::optional<MatrixNT> covariance() const
    {
      const Eigen::LLT<MatrixNT> llt(m_current.H);
      if(llt.info() != Eigen::Success)
        return std::nullopt;
      const MatrixNT inv = llt.solve(MatrixNT::Identity());
      if(!inv.allFinite())
        return std::nullopt;
      return inv;
    }

    //! The direction of the step that the data fixes least: the eigenvector of the smallest eigenvalue of
    //! the normal matrix. Set by a solve with LMOptions::reportConditioning; zero otherwise.
    [[nodiscard]] const VectorNT &weakestDirection() const
    {
      return m_weakest;
    }

    //! @brief Work out the cost, normal matrix and group reports at a state, without changing it.
    //! covariance(), normalMatrix() and groupReport() then refer to this state.
    //! @return The cost.
    template <typename TermsT>
    double linearise(const StateT &x, TermsT &&terms)
    {
      evaluate(m_current, x, terms, true);
      m_initialStats = m_current.stats;
      return m_current.cost;
    }

    //! @brief Minimise the cost of the terms over x. See solveLM().
    template <typename TermsT>
    SolveReport solve(StateT &x, const LMOptions &options, TermsT &&terms)
    {
      using ClockT = std::chrono::steady_clock;
      constexpr double maxDamping = 1e16;
      constexpr double minDamping = 1e-12;

      SolveReport report;
      const ClockT::time_point deadline = options.timeBudget ? ClockT::now() + *options.timeBudget : ClockT::time_point();
      m_weakest.setZero();

      evaluate(m_current, x, terms, true);
      m_initialStats = m_current.stats;
      report.initialCost = m_current.cost;
      report.finalCost = m_current.cost;
      if(m_current.notFinite) {
        report.reason = StopReason::NotFinite;
        return report;
      }
      if(m_current.terms == 0) {
        report.reason = StopReason::NoTerms;
        return report;
      }
      if(m_current.H.diagonal().maxCoeff() <= 0 && m_current.cost > 0) {
        // Terms with a cost and no Jacobian at all: each has zero weight.
        report.reason = StopReason::AllOutliers;
        return report;
      }
      if(!(m_damping > 0))
        m_damping = options.initialDamping;
      double nu = 2.0;
      // After a step is kept the next one probably will be too, so its Jacobians are worked out in the same
      // pass as its cost. After one is refused, only the cost is, until a step is kept.
      bool optimistic = true;

      report.reason = StopReason::MaxIterations;
      while(report.iterations < options.maxIterations) {
        if(m_current.g.template lpNorm<Eigen::Infinity>() <= options.gradientTolerance) {
          report.reason = StopReason::GradientTolerance;
          break;
        }
        if(options.timeBudget && ClockT::now() >= deadline) {
          report.reason = StopReason::TimeBudget;
          break;
        }
        report.iterations++;

        MatrixNT A = m_current.H;
        if(options.dampingScale == DampingScale::Diagonal) {
          const double floor = std::max(m_current.H.diagonal().maxCoeff() * 1e-9, 1e-300);
          for(int i = 0; i < N; i++)
            A(i, i) += m_damping * std::max(m_current.H(i, i), floor);
        } else {
          const double each = options.dampingScale == DampingScale::MeanDiagonal ? m_damping * m_current.H.diagonal().mean() : m_damping;
          for(int i = 0; i < N; i++)
            A(i, i) += each;
        }
        const Eigen::LLT<MatrixNT> llt(A);
        VectorNT delta = VectorNT::Zero();
        bool solved = llt.info() == Eigen::Success;
        if(solved) {
          delta = llt.solve(-m_current.g);
          solved = delta.allFinite();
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

        StateT xTrial = x;
        Manifold<StateT>::retract(xTrial, delta);
        const bool lastStep = !options.finalLinearisation && report.iterations >= options.maxIterations;
        const bool withJacobian = optimistic && !lastStep;
        evaluate(m_trial, xTrial, terms, withJacobian);

        const double actual = m_current.cost - m_trial.cost;
        if(!m_trial.notFinite && m_trial.terms > 0 && actual > 0) {
          // The fall in cost the normal equations promised for this step.
          const double predicted = -m_current.g.dot(delta) - 0.5 * delta.dot(m_current.H * delta);
          const double previousCost = m_current.cost;
          x = xTrial;
          if(withJacobian) {
            std::swap(m_current, m_trial);
          } else if(lastStep) {
            // Keep the normal matrix of the state before; take the cost and reports of this one.
            m_current.cost = m_trial.cost;
            m_current.terms = m_trial.terms;
            m_current.stats = m_trial.stats;
          } else {
            evaluate(m_current, x, terms, true);
          }
          report.accepted++;
          const double gain = predicted > 0 ? actual / predicted : 1.0;
          const double f = 2.0 * gain - 1.0;
          m_damping = std::max(m_damping * std::max(1.0 / 3.0, 1.0 - f * f * f), minDamping);
          nu = 2.0;
          optimistic = true;
          if(actual <= options.costTolerance * previousCost) {
            report.reason = StopReason::CostTolerance;
            break;
          }
          if(delta.norm() <= options.stepTolerance) {
            report.reason = StopReason::StepTolerance;
            break;
          }
        } else {
          optimistic = false;
          m_damping *= nu;
          nu *= 2.0;
          // No smaller step will do better: this is the minimum to within rounding.
          if(delta.norm() <= options.stepTolerance || m_damping > maxDamping) {
            m_damping = std::min(m_damping, maxDamping);
            report.reason = StopReason::StepTolerance;
            break;
          }
        }
      }

      report.finalCost = m_current.cost;
      {
        // The cheap estimates of conditioning: the spread of the diagonal, and the pivots of an undamped
        // Cholesky factorisation over their own diagonal entries.
        const MatrixNT &H = m_current.H;
        const double largest = H.diagonal().maxCoeff();
        report.diagonalRatio = largest > 0 ? std::max(H.diagonal().minCoeff(), 0.0) / largest : 0.0;
        MatrixNT L = H;
        double weakest = 1.0;
        for(int j = 0; j < N; j++) {
          double pivot = L(j, j);
          for(int k = 0; k < j; k++)
            pivot -= L(j, k) * L(j, k);
          if(!(pivot > 0) || !(H(j, j) > 0)) {
            weakest = 0.0;
            break;
          }
          weakest = std::min(weakest, pivot / H(j, j));
          const double root = std::sqrt(pivot);
          L(j, j) = root;
          for(int i = j + 1; i < N; i++) {
            double sum = L(i, j);
            for(int k = 0; k < j; k++)
              sum -= L(i, k) * L(j, k);
            L(i, j) = sum / root;
          }
        }
        report.weakestPivot = weakest;
      }
      if(options.reportConditioning) {
        const Eigen::SelfAdjointEigenSolver<MatrixNT> eigen(m_current.H);
        if(eigen.info() == Eigen::Success) {
          const double smallest = eigen.eigenvalues()[0];
          const double largest = eigen.eigenvalues()[N - 1];
          report.smallestEigenvalue = smallest;
          report.conditionNumber = smallest > 0 ? largest / smallest : std::numeric_limits<double>::infinity();
          m_weakest = eigen.eigenvectors().col(0);
        }
      }
      return report;
    }

  private:
    template <typename TermsT>
    void evaluate(detail::Linearisation<N, GroupsN> &sums, const StateT &x, TermsT &terms, bool jacobian)
    {
      sums.clear();
      AccumulatorT acc(sums, m_groups, jacobian);
      terms(acc, x);
      // The accumulator fills the lower triangle only.
      for(int c = 1; c < N; c++) {
        for(int row = 0; row < c; row++)
          sums.H(row, c) = sums.H(c, row);
      }
    }

    std::array<TermGroup, GroupsN> m_groups {};
    detail::Linearisation<N, GroupsN> m_current;
    detail::Linearisation<N, GroupsN> m_trial;
    std::array<GroupReport, GroupsN> m_initialStats {};
    VectorNT m_weakest = VectorNT::Zero();
    double m_damping = 0;
  };

  //! @brief Minimise a sum of squared residuals over x by Levenberg-Marquardt.
  //! @param x The unknowns: the starting state on entry, the best state found on return.
  //! @param workspace Term groups, damping and results; see LMWorkspace.
  //! @param options Limits and tolerances.
  //! @param terms Called as terms(acc, state), where acc is an LMAccumulator: it adds every residual. See the
  //!        top of this file for an example and the rules.
  //! @return Why it stopped and the cost before and after. Never throws for a singular problem.
  template <FixedManifold StateT, size_t GroupsN, typename TermsT>
  SolveReport solveLM(StateT &x, LMWorkspace<StateT, GroupsN> &workspace, const LMOptions &options, TermsT &&terms)
  {
    return workspace.solve(x, options, terms);
  }

}// namespace Ravl2
