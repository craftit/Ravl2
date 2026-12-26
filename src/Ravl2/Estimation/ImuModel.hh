//! @file
//! @brief An error-state Kalman filter for a body with an IMU: strapdown prediction, and measurements of the
//! direction of gravity, of feet relative to the body, and of the body's velocity. For legged robots.
//!
//! The state is ImuState<Extras...>: the attitude (a Quaternion turning body to world), the velocity and position
//! in the world, the gyro's bias and the accelerometer's bias, then any extra parts (the world positions of feet,
//! as Vector<double, 3>). Its steps are 15 numbers, then the extras': the attitude's step is a turn in the world
//! frame (q <- exp(dθ) q, as Manifold<Quaternion> steps), so a turn about the vertical (heading, which nothing
//! here measures) stays apart from tilt.
//!
//! @code
//! using Robot = ImuState<Vector<double, 3>, Vector<double, 3>, Vector<double, 3>, Vector<double, 3>>;   // 4 feet
//! KalmanFilter<Robot> filter(start, startCovariance);
//! ImuSettings imu;                                     // noise densities of the IMU, gravity
//! // Each IMU sample: gyro (rad/s) and accelerometer (m/s^2) in the body frame, held over dt.
//! Vector<double, 12> footWalk = Vector<double, 12>::Constant(0.03);   // m per root Hz: real feet roll and slip
//! if(!imuPredict(filter, gyro, accel, dt, imu, footWalk)) { ... a gap: start again ... }
//! // Each foot in contact: its position in the body frame from the leg's angles.
//! updateFootPosition<0>(filter, footInBody, footCovariance);
//! // A foot that has just landed: start it from where the body says it is.
//! resetFootPosition<2>(filter, footInBody, footCovariance);
//! // The direction of gravity: from the accelerometer while still, or from an IMU's own roll and pitch.
//! updateUpDirection(filter, upInBody, 0.02, imu);
//! @endcode
//!
//! Noise of measurements, a note. A reading rounded to steps of d (a servo's encoder) has an error of variance at
//! least d^2 / 12, and while the robot stands still that error is the same reading after reading, not white: the
//! filter will believe repeated readings more than it should. Give such measurements a generous noise. An IMU's
//! own attitude is worked out from the same accelerometer: use it or the raw acceleration's direction, not both,
//! or give both a generous noise.
//!
//! Method: the "global error" error-state filter (Solà, "Quaternion kinematics for the error-state Kalman filter",
//! 2017, section 7). Prediction integrates the IMU over the step with the rates and accelerations held, and the
//! state's Jacobian F to first order in the step (second order for the position). After each measurement the
//! covariance is carried to the new estimate (detail::carryCovariance()), which makes it the invariant filter's
//! to first order: without that the filter gained information on its heading that nothing measured.

#pragma once

#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>
#include "Ravl2/Estimation/KalmanFilter.hh"
#include "Ravl2/Geometry/Quaternion.hh"

namespace Ravl2
{
  //! The state of a body with an IMU: attitude (body to world), velocity, position, gyro bias, accelerometer
  //! bias, then extras (feet: Vector<double, 3> world positions).
  template <typename... ExtraTs>
  using ImuState = std::tuple<Quaternion<double>, Vector<double, 3>, Vector<double, 3>, Vector<double, 3>, Vector<double, 3>, ExtraTs...>;

  //! Where each part's steps start in an ImuState's step.
  namespace ImuStep
  {
    constexpr int attitude = 0;
    constexpr int velocity = 3;
    constexpr int position = 6;
    constexpr int gyroBias = 9;
    constexpr int accelBias = 12;
    constexpr int extras = 15;
  }// namespace ImuStep

  //! The IMU's noise, and the world's gravity. Densities, so the noise added follows the time step.
  struct ImuSettings {
    Vector<double, 3> gravity {0.0, 0.0, -9.81};//!< In the world frame, m/s^2: tilt it to model a slope.
    double gyroDensity = 1e-3;//!< Gyro noise, rad/s per root Hz.
    double accelDensity = 1e-2;//!< Accelerometer noise, m/s^2 per root Hz.
    double gyroBiasWalk = 1e-5;//!< How the gyro's bias wanders, rad/s^2 per root Hz.
    double accelBiasWalk = 1e-4;//!< How the accelerometer's bias wanders, m/s^3 per root Hz.
    double maxStep = 0.1;//!< imuPredict() refuses a longer time step (a gap in the data), in seconds.
  };

  namespace detail
  {
    template <typename... ExtraTs>
    constexpr int extraSize()
    {
      return (0 + ... + Manifold<ExtraTs>::tangentSize);
    }

    //! Move each extra part of an ImuState by its own step, taken from 'steps' in order.
    template <typename StateT, int E, size_t... Is>
    void moveExtras(StateT &x, const Vector<double, E> &steps, std::index_sequence<Is...>)
    {
      int at = 0;
      auto movePart = [&](auto &part) {
        using PartT = std::remove_reference_t<decltype(part)>;
        constexpr int n = Manifold<PartT>::tangentSize;
        const Vector<double, n> d = steps.template segment<n>(at);
        Manifold<PartT>::retract(part, d);
        at += n;
      };
      (movePart(std::get<5 + Is>(x)), ...);
    }

    //! The world positions in an ImuState's extras (feet, Vector<double, 3>), their step's rows: each one's
    //! -[change]x in D, the attitude column of M (see carryCovariance()).
    template <typename StateT, typename DT, size_t... Is>
    void carryExtras(DT &D, const StateT &before, const StateT &after, std::index_sequence<Is...>)
    {
      auto carry = [&](auto index) {
        constexpr size_t I = decltype(index)::value;
        if constexpr(std::is_same_v<std::tuple_element_t<5 + I, StateT>, Vector<double, 3>>) {
          constexpr int at = Manifold<StateT>::template offset<5 + I>();
          D.template middleRows<3>(at) = -skew((std::get<5 + I>(after) - std::get<5 + I>(before)).eval());
        }
      };
      (carry(std::integral_constant<size_t, Is> {}), ...);
    }

    //! @brief After an update has moved the state from 'before', carry the covariance with it.
    //! The steps of velocity, position and feet are in the world frame, beside the attitude's world-frame turn:
    //! their meaning depends on where they are taken (a turn dθ about the vertical moves a velocity v by
    //! dθ x v). The covariance describes the steps at the estimate it was worked out at; when an update moves
    //! the estimate, the directions nothing measures (a turn of everything about the vertical, a shift of the
    //! body and feet) must move with it, or the filter gains information on its heading that no measurement
    //! gave (Huang, Mourikis and Roumeliotis on EKF SLAM's consistency). The change of coordinates is
    //! M = T(after) T(before)^-1, with T the map from the invariant filter's right-invariant errors (Barrau and
    //! Bonnabel; Hartley et al. 2020, for legged robots) to these steps: an identity with -[change]x in the
    //! attitude column for velocity, position and each foot. With it, this filter's covariance is the invariant
    //! filter's, seen in these coordinates, to first order; prediction and the measurements' Jacobians already
    //! keep those directions.
    template <typename RealT, typename... ExtraTs>
    void carryCovariance(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const ImuState<ExtraTs...> &before)
    {
      using StateT = ImuState<ExtraTs...>;
      constexpr int N = 15 + extraSize<ExtraTs...>();
      const StateT &after = filter.state();
      // M is the identity but for its attitude column, I + D S: so the work is O(N^2), not O(N^3).
      Matrix<double, N, 3> D = Matrix<double, N, 3>::Zero();
      D.template middleRows<3>(ImuStep::velocity) = -skew((std::get<1>(after) - std::get<1>(before)).eval());
      D.template middleRows<3>(ImuStep::position) = -skew((std::get<2>(after) - std::get<2>(before)).eval());
      carryExtras(D, before, after, std::index_sequence_for<ExtraTs...> {});
      if(D.isZero(0.0))
        return;// nothing moved (a measurement refused by its gate)
      filter.template changeSteps<ImuStep::attitude, 3>(D);
    }
  }// namespace detail

  //! @brief Move an ImuState over a time step, with its Jacobian F and noise Q, without a filter.
  //! For imuPredict(), and for checking or replaying. The gyro and the accelerometer are held over the step.
  //! @param extraWalk The random walk of each extra degree of freedom, per root Hz (a foot's slip and roll).
  //! @param extraVelocity A known rate for each extra degree of freedom, applied over the step (a ball foot rolling
  //!        in the world frame, from the leg's angular velocity); zero for none.
  //! @return False, changing nothing, if dt isn't in (0, maxStep] or a reading, walk or velocity isn't finite.
  template <typename... ExtraTs>
  bool imuStep(ImuState<ExtraTs...> &x, Matrix<double, 15 + detail::extraSize<ExtraTs...>(), 15 + detail::extraSize<ExtraTs...>()> &F,
               Matrix<double, 15 + detail::extraSize<ExtraTs...>(), 15 + detail::extraSize<ExtraTs...>()> &Q, const Vector<double, 3> &gyro,
               const Vector<double, 3> &accel, double dt, const ImuSettings &settings,
               const Vector<double, detail::extraSize<ExtraTs...>()> &extraWalk,
               const Vector<double, detail::extraSize<ExtraTs...>()> &extraVelocity)
  {
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    if(!(dt > 0 && dt <= settings.maxStep) || !gyro.allFinite() || !accel.allFinite() || !extraVelocity.allFinite() || !extraWalk.allFinite())
      return false;
    if constexpr(sizeof...(ExtraTs) > 0) {
      if(!extraVelocity.isZero(0.0))
        detail::moveExtras(x, (extraVelocity * dt).eval(), std::index_sequence_for<ExtraTs...> {});
    }
    const Vector<double, 3> w = gyro - std::get<3>(x);
    const Vector<double, 3> a = accel - std::get<4>(x);
    const Matrix<double, 3, 3> R = std::get<0>(x).toMatrix();
    const Vector<double, 3> Ra = R * a;
    const Vector<double, 3> aWorld = Ra + settings.gravity;
    std::get<2>(x) += std::get<1>(x) * dt + 0.5 * dt * dt * aWorld;
    std::get<1>(x) += aWorld * dt;
    std::get<0>(x) = std::get<0>(x) * Quaternion<double>::fromRotationVector((w * dt).eval());
    std::get<0>(x).normalise();
    const Matrix<double, 3, 3> Rnew = std::get<0>(x).toMatrix();

    using namespace ImuStep;
    const Matrix<double, 3, 3> I3 = Matrix<double, 3, 3>::Identity();
    const Matrix<double, 3, 3> RaX = skew(Ra);
    F.setIdentity();
    F.template block<3, 3>(attitude, gyroBias) = -Rnew * dt;
    F.template block<3, 3>(velocity, attitude) = -RaX * dt;
    F.template block<3, 3>(velocity, accelBias) = -R * dt;
    F.template block<3, 3>(position, velocity) = I3 * dt;
    F.template block<3, 3>(position, attitude) = -0.5 * dt * dt * RaX;
    F.template block<3, 3>(position, accelBias) = -0.5 * dt * dt * R;

    const double sg = settings.gyroDensity * settings.gyroDensity;
    const double sa = settings.accelDensity * settings.accelDensity;
    Q.setZero();
    Q.template block<3, 3>(attitude, attitude) = I3 * (sg * dt);
    Q.template block<3, 3>(velocity, velocity) = I3 * (sa * dt);
    Q.template block<3, 3>(position, position) = I3 * (sa * dt * dt * dt / 3.0);
    Q.template block<3, 3>(position, velocity) = I3 * (sa * dt * dt / 2.0);
    Q.template block<3, 3>(velocity, position) = I3 * (sa * dt * dt / 2.0);
    Q.template block<3, 3>(gyroBias, gyroBias) = I3 * (settings.gyroBiasWalk * settings.gyroBiasWalk * dt);
    Q.template block<3, 3>(accelBias, accelBias) = I3 * (settings.accelBiasWalk * settings.accelBiasWalk * dt);
    for(int i = extras; i < N; i++)
      Q(i, i) = extraWalk[i - extras] * extraWalk[i - extras] * dt;
    return true;
  }

  //! @brief Predict with one IMU sample: the gyro (rad/s) and accelerometer (m/s^2, specific force: it reads
  //! +9.81 up when still), in the body frame, held over dt seconds.
  //! @param extraWalk The random walk of each extra degree of freedom per root Hz. Required when there are
  //!        extras: a foot in contact is never quite still. EnkiKinematics measured, on simulated DogBot gaits
  //!        with ball feet of 28 mm radius, that a walk of zero made the filter badly overconfident (tilt off by 3.5 to 6.7
  //!        degrees, its NEES over 100). With 0.03 m per root Hz and the ball's roll put in (2026-12-26, since the
  //!        covariance is carried with each update), tilt and heading were consistent on a trot and a learned
  //!        walk, and position on the trot only (NEES 1.3 per degree of freedom; the learned walk 10.6).
  //! @param extraVelocity A known rate for each extra degree of freedom over the step: the roll of a ball foot,
  //!        (w_shin x r_up) in the world frame. Putting the roll in roughly halved the velocity error that a
  //!        walk alone left (EnkiKinematics). Zero if left out.
  //! @return False, changing nothing, if dt isn't in (0, settings.maxStep] or a reading isn't finite: after a
  //!         gap, start the filter again rather than integrate across it.
  template <typename RealT, typename... ExtraTs>
  bool imuPredict(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &gyro, const Vector<double, 3> &accel, double dt,
                  const ImuSettings &settings, const Vector<double, detail::extraSize<ExtraTs...>()> &extraWalk,
                  const Vector<double, detail::extraSize<ExtraTs...>()> &extraVelocity = Vector<double, detail::extraSize<ExtraTs...>()>::Zero())
  {
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    Matrix<double, N, N> F;
    Matrix<double, N, N> Q;
    if(!imuStep(filter.state(), F, Q, gyro, accel, dt, settings, extraWalk, extraVelocity))
      return false;
    filter.predict(F, Q);
    return true;
  }

  //! @brief Predict with one IMU sample, for a state with no extras (no feet).
  template <typename RealT>
  bool imuPredict(KalmanFilter<ImuState<>, RealT> &filter, const Vector<double, 3> &gyro, const Vector<double, 3> &accel, double dt,
                  const ImuSettings &settings)
  {
    return imuPredict(filter, gyro, accel, dt, settings, Vector<double, 0>(), Vector<double, 0>());
  }

  //! @brief The direction of gravity, measured in the body frame: which way is up.
  //! From the accelerometer while the body is still or moving steadily (accel / |accel|), or from an IMU's own
  //! roll and pitch (its attitude's R^T (0, 0, 1)). Its yaw is left out, so a heading the IMU made up does not
  //! enter the filter.
  //! @param upInBody A unit vector.
  //! @param sigma Its noise in each direction (radians, near enough).
  //! @param gate A limit on the NIS. A direction has 2 degrees of freedom (the residual along it is second order),
  //!        so the NIS averages 2, not 3: gate with chiSquareGate(p, 2).
  template <typename RealT, typename... ExtraTs>
  KalmanUpdate updateUpDirection(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &upInBody, double sigma,
                                 const ImuSettings &settings, double gate = std::numeric_limits<double>::infinity())
  {
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    const Vector<double, 3> up = -settings.gravity.normalized();
    const Matrix<double, 3, 3> Rt = std::get<0>(filter.state()).toMatrix().transpose();
    const Vector<double, 3> r = Rt * up - upInBody;
    Matrix<double, 3, N> H = Matrix<double, 3, N>::Zero();
    H.template block<3, 3>(0, ImuStep::attitude) = Rt * skew(up);
    const ImuState<ExtraTs...> before = filter.state();
    const KalmanUpdate result = filter.update(r, H, (Matrix<double, 3, 3>::Identity() * (sigma * sigma)).eval(), gate);
    detail::carryCovariance(filter, before);
    return result;
  }

  //! @brief A foot's position relative to the body, in the body frame (from the leg's angles), for foot I, the
  //! I'th extra part of the state (a Vector<double, 3> world position). For a foot in contact.
  //! @param covariance Its covariance in the body frame (m^2): at least each angle's rounding, d^2 / 12, carried
  //!        through the leg.
  template <size_t I, typename RealT, typename... ExtraTs>
  KalmanUpdate updateFootPosition(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &footInBody,
                                  const Matrix<double, 3, 3> &covariance, double gate = std::numeric_limits<double>::infinity())
  {
    using StateT = ImuState<ExtraTs...>;
    static_assert(std::is_same_v<std::tuple_element_t<5 + I, StateT>, Vector<double, 3>>, "Foot I must be a Vector<double, 3>.");
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    constexpr int foot = Manifold<StateT>::template offset<5 + I>();
    const auto &x = filter.state();
    const Matrix<double, 3, 3> Rt = std::get<0>(x).toMatrix().transpose();
    const Vector<double, 3> d = std::get<5 + I>(x) - std::get<2>(x);
    const Vector<double, 3> r = Rt * d - footInBody;
    Matrix<double, 3, N> H = Matrix<double, 3, N>::Zero();
    H.template block<3, 3>(0, ImuStep::attitude) = Rt * skew(d);
    H.template block<3, 3>(0, ImuStep::position) = -Rt;
    H.template block<3, 3>(0, foot) = Rt;
    const ImuState<ExtraTs...> before = filter.state();
    const KalmanUpdate result = filter.update(r, H, covariance, gate);
    detail::carryCovariance(filter, before);
    return result;
  }

  //! @brief Start foot I afresh where the body says it is: for a foot that has just landed.
  //! Its world position becomes position + R footInBody, and its covariance and correlations follow from the
  //! body's (KalmanFilter::reinitialise()): what it was while swinging is forgotten.
  template <size_t I, typename RealT, typename... ExtraTs>
  void resetFootPosition(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &footInBody, const Matrix<double, 3, 3> &covariance)
  {
    using StateT = ImuState<ExtraTs...>;
    static_assert(std::is_same_v<std::tuple_element_t<5 + I, StateT>, Vector<double, 3>>, "Foot I must be a Vector<double, 3>.");
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    constexpr int foot = Manifold<StateT>::template offset<5 + I>();
    auto &x = filter.state();
    const Matrix<double, 3, 3> R = std::get<0>(x).toMatrix();
    const Vector<double, 3> offset = R * footInBody;
    std::get<5 + I>(x) = std::get<2>(x) + offset;
    Matrix<double, 3, N> G = Matrix<double, 3, N>::Zero();
    G.template block<3, 3>(0, ImuStep::attitude) = -skew(offset);
    G.template block<3, 3>(0, ImuStep::position).setIdentity();
    filter.template reinitialise<foot, 3>(G, (R * covariance * R.transpose()).eval());
  }

  //! @brief The body's velocity, measured in the body frame.
  template <typename RealT, typename... ExtraTs>
  KalmanUpdate updateBodyVelocity(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &velocityInBody,
                                  const Matrix<double, 3, 3> &covariance, double gate = std::numeric_limits<double>::infinity())
  {
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    const auto &x = filter.state();
    const Matrix<double, 3, 3> Rt = std::get<0>(x).toMatrix().transpose();
    const Vector<double, 3> r = Rt * std::get<1>(x) - velocityInBody;
    Matrix<double, 3, N> H = Matrix<double, 3, N>::Zero();
    H.template block<3, 3>(0, ImuStep::attitude) = Rt * skew(std::get<1>(x));
    H.template block<3, 3>(0, ImuStep::velocity) = Rt;
    const ImuState<ExtraTs...> before = filter.state();
    const KalmanUpdate result = filter.update(r, H, covariance, gate);
    detail::carryCovariance(filter, before);
    return result;
  }

  //! @brief The body's velocity from a foot standing still: v_body = -(J qdot + w x foot), with w the gyro's
  //! rate less its bias (so the bias is measured too).
  //! @param legVelocity J qdot: the foot's velocity relative to the body from the joints' speeds, body frame.
  //! @param gyro The gyro's reading (rad/s, body frame) at the same time.
  //! @param footInBody The foot's position in the body frame.
  //! @param covariance Of the velocity so found. The gyro's own noise is in it as well as in the prediction, so
  //!        make it generous.
  template <typename RealT, typename... ExtraTs>
  KalmanUpdate updateBodyVelocityFromFoot(KalmanFilter<ImuState<ExtraTs...>, RealT> &filter, const Vector<double, 3> &legVelocity,
                                          const Vector<double, 3> &gyro, const Vector<double, 3> &footInBody,
                                          const Matrix<double, 3, 3> &covariance, double gate = std::numeric_limits<double>::infinity())
  {
    constexpr int N = 15 + detail::extraSize<ExtraTs...>();
    const auto &x = filter.state();
    const Matrix<double, 3, 3> Rt = std::get<0>(x).toMatrix().transpose();
    const Vector<double, 3> w = gyro - std::get<3>(x);
    const Vector<double, 3> r = Rt * std::get<1>(x) + legVelocity + w.cross(footInBody);
    Matrix<double, 3, N> H = Matrix<double, 3, N>::Zero();
    H.template block<3, 3>(0, ImuStep::attitude) = Rt * skew(std::get<1>(x));
    H.template block<3, 3>(0, ImuStep::velocity) = Rt;
    H.template block<3, 3>(0, ImuStep::gyroBias) = skew(footInBody);
    const ImuState<ExtraTs...> before = filter.state();
    const KalmanUpdate result = filter.update(r, H, covariance, gate);
    detail::carryCovariance(filter, before);
    return result;
  }

}// namespace Ravl2
