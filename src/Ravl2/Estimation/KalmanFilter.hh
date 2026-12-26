//! @file
//! @brief A Kalman filter on a manifold: ordinary, extended or error-state, of fixed size.
//!
//! The state is any type with a Manifold (LeastSquares/Manifold.hh): a Vector<double, N> for an ordinary or
//! extended filter, or a std::tuple of parts (a Quaternion, vectors) for an error-state one. The covariance is of
//! the state's steps. The caller moves the state with its own model and gives the Jacobian and noise; the filter
//! does the covariance arithmetic.
//!
//! @code
//! // A point moving at constant velocity in the image, measured by a detector.
//! KalmanFilter<Vector<double, 4>> track(start, startCovariance);   // (row, col, row rate, col rate)
//! predictConstantVelocity<2>(track, dt, 50.0);                      // MotionModels.hh
//! const double gate = chiSquareGate(0.997, 2);                      // once
//! Vector<double, 2> r = track.state().head<2>() - detection;        // predicted - measured
//! Matrix<double, 2, 4> H = Matrix<double, 2, 4>::Zero();
//! H.leftCols<2>().setIdentity();
//! const KalmanUpdate result = track.update(r, H, Matrix<double, 2, 2>::Identity() * 4.0, gate);
//! @endcode
//!
//! Conventions are the least-squares solvers': a residual is the predicted value minus the measured one, and its
//! Jacobian is with respect to the state's step through its Manifold.
//!
//! Method: predict sets P = F P F^T + Q. An update with residual r, Jacobian H and noise R forms S = H P H^T + R
//! and the gain K = P H^T S^-1, moves the state by the step -K r through its Manifold, and sets
//! P = (I - K H) P (I - K H)^T + K R K^T (Joseph's form, which keeps P symmetric and positive in float). After a
//! step on a manifold the covariance is strictly of steps from the old state; the correction (the Jacobian of the
//! reset) is of the order of the step squared and is left out, as in most error-state filters.
//!
//! A measurement used to choose a state (a solve held near the filter's prediction by a prior from it) is not
//! independent of the filter: updating with it counts the prediction twice and makes the filter too sure. Update
//! only with measurements made without the filter's help.
//!
//! Nothing is allocated: everything is of fixed size. Thread safety: one thread at a time for a filter.

#pragma once

#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>
#include "Ravl2/LeastSquares/Manifold.hh"

namespace Ravl2
{
  namespace detail
  {
    //! A state with every number zero and every rotation the identity: Eigen's types aren't zeroed by {}.
    template <typename StateT>
    StateT zeroState()
    {
      if constexpr(requires { StateT::Zero(); }) {
        return StateT::Zero();
      } else if constexpr(requires { StateT::identity(); }) {
        return StateT::identity();
      } else if constexpr(requires { std::tuple_size<StateT>::value; }) {
        return std::apply([](auto... parts) { return StateT {zeroState<decltype(parts)>()...}; }, StateT {});
      } else {
        return StateT {};
      }
    }
  }// namespace detail

  //! @brief The gate for a measurement of 'dof' elements: the value of r^T S^-1 r that a right measurement
  //! exceeds with probability 1 - probability (the chi-square distribution's quantile).
  //! Work it out once and keep it: it takes some microseconds.
  //! @param probability In (0, 1): 0.997 keeps 99.7% of right measurements.
  //! @param dof The size of the measurement, 1 to 1000.
  [[nodiscard]] double chiSquareGate(double probability, int dof);

  //! What an update did.
  struct KalmanUpdate {
    bool accepted = false;//!< False if the gate refused it or it couldn't be used (not finite, S not positive).
    //! The normalised innovation squared, r^T S^-1 r: about the measurement's size on average when the filter
    //! and the noise are right. NaN if it couldn't be worked out.
    double nis = std::numeric_limits<double>::quiet_NaN();
  };

  //! A measurement's residual and its covariance at the predicted state, for data association.
  template <int M, typename RealT = double>
  struct KalmanInnovation {
    Vector<RealT, M> r;//!< The residual, predicted - measured.
    Matrix<RealT, M, M> S;//!< Its covariance, H P H^T + R.
    double nis = std::numeric_limits<double>::quiet_NaN();//!< r^T S^-1 r; NaN if S isn't positive definite.
  };

  //! @brief A Kalman filter whose state is on a manifold. See the top of this file.
  //! @tparam StateT Any type with a Manifold (a vector, a Quaternion, a std::tuple of parts).
  //! @tparam RealT The type of the covariance and its arithmetic: float on a small processor, double by default.
  template <FixedManifold StateT, typename RealT = double>
  class KalmanFilter
  {
  public:
    //! The degrees of freedom of the state, the size of the covariance.
    static constexpr int N = Manifold<StateT>::tangentSize;
    using CovarianceT = Matrix<RealT, N, N>;
    using StepT = Vector<RealT, N>;

    //! A filter at a zero state (numbers zero, rotations the identity) with a unit covariance; set both with reset().
    KalmanFilter()
        : m_covariance(CovarianceT::Identity())
    {}

    //! A filter at a state with its covariance.
    KalmanFilter(const StateT &state, const CovarianceT &covariance)
        : m_state(state),
          m_covariance(covariance)
    {}

    //! Start again from a state and its covariance.
    void reset(const StateT &state, const CovarianceT &covariance)
    {
      m_state = state;
      m_covariance = covariance;
    }

    //! The state.
    [[nodiscard]] const StateT &state() const
    {
      return m_state;
    }

    //! The state, for a model to move before predict().
    [[nodiscard]] StateT &state()
    {
      return m_state;
    }

    //! The covariance of the state's steps.
    [[nodiscard]] const CovarianceT &covariance() const
    {
      return m_covariance;
    }

    //! @brief The covariance of K degrees of freedom starting at Offset: for a part of the state (its attitude,
    //! a foot), to log or to judge whether it has settled.
    template <int Offset, int K>
    [[nodiscard]] Matrix<RealT, K, K> covarianceOf() const
    {
      static_assert(Offset >= 0 && K > 0 && Offset + K <= N, "The block must lie within the state.");
      return m_covariance.template block<K, K>(Offset, Offset);
    }

    //! @brief The covariance of part I of a std::tuple state.
    template <size_t I>
    [[nodiscard]] auto partCovariance() const
    {
      return covarianceOf<Manifold<StateT>::template offset<I>(), Manifold<std::tuple_element_t<I, StateT>>::tangentSize>();
    }

    //! @brief Start part of the state afresh from the rest of it and a measurement (a foot that has just landed,
    //! from the body's pose and the leg's angles).
    //! Set the part's new value in state() first; this sets its covariance and its correlations with the rest:
    //! with the part's new step g = G (step of the rest) + noise, its covariance becomes G P G^T + noise and
    //! its covariance with the rest G P. What the part was before is forgotten.
    //! @tparam Offset,K Where the part's degrees of freedom are.
    //! @param G How the new part follows the rest of the state (K x N); its columns for the part itself are
    //!        ignored.
    //! @param noise The covariance of what the measurement adds (K x K).
    template <int Offset, int K, typename GT, typename NoiseT>
    void reinitialise(const Eigen::MatrixBase<GT> &G, const Eigen::MatrixBase<NoiseT> &noise)
    {
      static_assert(Offset >= 0 && K > 0 && Offset + K <= N, "The part must lie within the state.");
      static_assert(GT::RowsAtCompileTime == K && GT::ColsAtCompileTime == N, "G must be K x N.");
      static_assert(NoiseT::RowsAtCompileTime == K && NoiseT::ColsAtCompileTime == K, "The noise must be K x K.");
      Matrix<RealT, K, N> Gr = G.template cast<RealT>();
      Gr.template middleCols<K>(Offset).setZero();
      const Matrix<RealT, K, N> GP = Gr * m_covariance;
      Matrix<RealT, K, K> own = GP * Gr.transpose();
      own += noise.template cast<RealT>();
      m_covariance.template middleRows<K>(Offset) = GP;
      m_covariance.template middleCols<K>(Offset) = GP.transpose();
      m_covariance.template block<K, K>(Offset, Offset) = RealT(0.5) * (own + own.transpose());
    }

    //! @brief Limit each variance (the covariance's diagonal) to at most this, after each predict().
    //! For directions nothing measures (a robot's position and heading), whose variance grows without end: in
    //! float it would in time lose the rest. A variance above its limit is scaled down with its row and column,
    //! keeping the correlations. Infinity (the default) for no limit.
    //! @throws std::invalid_argument if a limit isn't above 0 (NaN included).
    void setVarianceLimit(const StepT &limit)
    {
      if(!(limit.array() > RealT(0)).all())
        throw std::invalid_argument("KalmanFilter::setVarianceLimit: each limit must be above 0.");
      m_varianceLimit = limit;
    }

    //! @brief The state has been moved by the caller's model: carry the covariance with it.
    //! @param F The Jacobian of the new state's step with respect to the old one's (N x N).
    //! @param Q The noise the motion added (N x N, symmetric, positive semi-definite).
    template <typename FT, typename QT>
    void predict(const Eigen::MatrixBase<FT> &F, const Eigen::MatrixBase<QT> &Q)
    {
      static_assert(FT::RowsAtCompileTime == N && FT::ColsAtCompileTime == N, "F must be N x N.");
      static_assert(QT::RowsAtCompileTime == N && QT::ColsAtCompileTime == N, "Q must be N x N.");
      const CovarianceT Fr = F.template cast<RealT>();
      const CovarianceT FP = Fr * m_covariance;
      m_covariance.noalias() = FP * Fr.transpose();
      m_covariance += Q.template cast<RealT>();
      finishCovariance();
    }

    //! @brief The steps' coordinates change with one part of the state: each step d becomes d + D d_part, with
    //! d_part the K steps from Offset. The covariance follows: P <- (I + D S) P (I + D S)^T, S picking out the
    //! part, in O(N^2 K) rather than the O(N^3) of predict(F). For steps whose meaning depends on the estimate,
    //! when the estimate has moved (ImuModel.hh's carryCovariance()).
    //! @param D N x K; its rows for the part itself are normally zero.
    template <int Offset, int K, typename DT>
    void changeSteps(const Eigen::MatrixBase<DT> &D)
    {
      static_assert(Offset >= 0 && K > 0 && Offset + K <= N, "The part must lie within the state's steps.");
      static_assert(DT::RowsAtCompileTime == N && DT::ColsAtCompileTime == K, "D must be N x K.");
      const Matrix<RealT, N, K> Dr = D.template cast<RealT>();
      const Matrix<RealT, K, N> part = m_covariance.template middleRows<K>(Offset);
      const Matrix<RealT, K, K> own = m_covariance.template block<K, K>(Offset, Offset);
      const CovarianceT DP = Dr * part;
      m_covariance += DP + DP.transpose();
      m_covariance.noalias() += Dr * own * Dr.transpose();
      finishCovariance();
    }

    //! @brief Nothing moved but time: the covariance grows by Q (a random walk, F = I).
    template <typename QT>
    void predict(const Eigen::MatrixBase<QT> &Q)
    {
      static_assert(QT::RowsAtCompileTime == N && QT::ColsAtCompileTime == N, "Q must be N x N.");
      m_covariance += Q.template cast<RealT>();
      finishCovariance();
    }

    //! @brief A measurement's residual and its covariance at the current state, without using it.
    //! For data association: which of several detections belongs to this track.
    //! @param r The residual, predicted - measured (M elements).
    //! @param H Its Jacobian with respect to the state's step (M x N).
    //! @param R The measurement's covariance (M x M).
    template <typename ResidualT, typename JacobianT, typename NoiseT>
    [[nodiscard]] auto innovation(const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<JacobianT> &H,
                                  const Eigen::MatrixBase<NoiseT> &R) const
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      checkSizes<M, ResidualT, JacobianT, NoiseT>();
      KalmanInnovation<M, RealT> out;
      out.r = r.template cast<RealT>();
      const Matrix<RealT, M, N> Hr = H.template cast<RealT>();
      out.S.noalias() = Hr * m_covariance * Hr.transpose();
      out.S += R.template cast<RealT>();
      const Eigen::LLT<Matrix<RealT, M, M>> llt(out.S);
      if(llt.info() == Eigen::Success && out.r.allFinite())
        out.nis = static_cast<double>(out.r.dot(llt.solve(out.r)));
      return out;
    }

    //! @brief Use a measurement.
    //! @param r The residual, predicted - measured, at the current state (M elements).
    //! @param H Its Jacobian with respect to the state's step (M x N).
    //! @param R The measurement's covariance (M x M, positive definite).
    //! @param gate Refuse the measurement if r^T S^-1 r is above this (chiSquareGate()); infinity for no gate.
    //! @return Whether it was used, and its normalised innovation squared. A measurement that isn't finite, or
    //!         whose S isn't positive definite, isn't used and changes nothing.
    template <typename ResidualT, typename JacobianT, typename NoiseT>
    KalmanUpdate update(const Eigen::MatrixBase<ResidualT> &r, const Eigen::MatrixBase<JacobianT> &H, const Eigen::MatrixBase<NoiseT> &R,
                        double gate = std::numeric_limits<double>::infinity())
    {
      constexpr int M = ResidualT::RowsAtCompileTime;
      checkSizes<M, ResidualT, JacobianT, NoiseT>();
      KalmanUpdate result;
      const Vector<RealT, M> rr = r.template cast<RealT>();
      const Matrix<RealT, M, N> Hr = H.template cast<RealT>();
      const Matrix<RealT, M, M> Rr = R.template cast<RealT>();
      if(!rr.allFinite() || !Hr.allFinite() || !Rr.allFinite())
        return result;
      const Matrix<RealT, N, M> PHt = m_covariance * Hr.transpose();
      Matrix<RealT, M, M> S = Hr * PHt;
      S += Rr;
      const Eigen::LLT<Matrix<RealT, M, M>> llt(S);
      if(llt.info() != Eigen::Success)
        return result;
      result.nis = static_cast<double>(rr.dot(llt.solve(rr)));
      if(!(result.nis <= gate))
        return result;
      // K = P H^T S^-1, from S K^T = H P.
      const Matrix<RealT, N, M> K = llt.solve(PHt.transpose()).transpose();
      const StepT step = -(K * rr);
      CovarianceT IKH = CovarianceT::Identity();
      IKH.noalias() -= K * Hr;
      const CovarianceT IKHP = IKH * m_covariance;
      m_covariance.noalias() = IKHP * IKH.transpose();
      const Matrix<RealT, N, M> KR = K * Rr;
      m_covariance.noalias() += KR * K.transpose();
      m_covariance = (RealT(0.5) * (m_covariance + m_covariance.transpose())).eval();
      const Vector<double, N> delta = step.template cast<double>();
      Manifold<StateT>::retract(m_state, delta);
      result.accepted = true;
      return result;
    }

  private:
    template <int M, typename ResidualT, typename JacobianT, typename NoiseT>
    static constexpr void checkSizes()
    {
      static_assert(M > 0 && ResidualT::ColsAtCompileTime == 1, "The residual must be a fixed-size vector.");
      static_assert(JacobianT::RowsAtCompileTime == M && JacobianT::ColsAtCompileTime == N, "H must be M x N.");
      static_assert(NoiseT::RowsAtCompileTime == M && NoiseT::ColsAtCompileTime == M, "R must be M x M.");
    }

    //! Keep the covariance symmetric, and within its variance limits.
    void finishCovariance()
    {
      m_covariance = (RealT(0.5) * (m_covariance + m_covariance.transpose())).eval();
      for(int i = 0; i < N; i++) {
        const RealT v = m_covariance(i, i);
        if(v > m_varianceLimit[i]) {
          const RealT s = std::sqrt(m_varianceLimit[i] / v);
          m_covariance.row(i) *= s;
          m_covariance.col(i) *= s;
        }
      }
    }

    StateT m_state = detail::zeroState<StateT>();
    CovarianceT m_covariance;
    StepT m_varianceLimit = StepT::Constant(std::numeric_limits<RealT>::infinity());
  };

}// namespace Ravl2
