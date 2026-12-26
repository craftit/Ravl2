//! @file
//! @brief Motion models for KalmanFilter: constant velocity and constant acceleration in D dimensions.
//!
//! Each moves the filter's state over a time step and carries its covariance, with the noise of a random
//! acceleration (or jerk) given as a density, so that any time step, regular or not, adds the right amount.

#pragma once

#include "Ravl2/Estimation/KalmanFilter.hh"

namespace Ravl2
{
  //! @brief Constant velocity in D dimensions: the state is D positions then their D velocities.
  //! Moves the positions by velocity * dt, and adds the noise of a white random acceleration: with density q (the
  //! acceleration's standard deviation over one second, in the positions' units per s^2 per root Hz), each axis
  //! gets q^2 [dt^3/3, dt^2/2; dt^2/2, dt].
  //! @param dt The time step, in seconds (or whatever unit the velocities are per). Not negative.
  //! @throws std::invalid_argument if dt is negative or not finite.
  //! @param accelerationDensity q for each axis.
  template <int D, typename RealT>
  void predictConstantVelocity(KalmanFilter<Vector<double, 2 * D>, RealT> &filter, double dt, const Vector<double, D> &accelerationDensity)
  {
    if(!(dt >= 0) || !std::isfinite(dt))
      throw std::invalid_argument("predictConstantVelocity: the time step must be finite and not negative.");
    auto &x = filter.state();
    x.template head<D>() += dt * x.template tail<D>();
    Matrix<double, 2 * D, 2 * D> F = Matrix<double, 2 * D, 2 * D>::Identity();
    F.template topRightCorner<D, D>().diagonal().setConstant(dt);
    Matrix<double, 2 * D, 2 * D> Q = Matrix<double, 2 * D, 2 * D>::Zero();
    for(int i = 0; i < D; i++) {
      const double q = accelerationDensity[i] * accelerationDensity[i];
      Q(i, i) = q * dt * dt * dt / 3.0;
      Q(i, D + i) = Q(D + i, i) = q * dt * dt / 2.0;
      Q(D + i, D + i) = q * dt;
    }
    filter.predict(F, Q);
  }

  //! Constant velocity with the same acceleration density on every axis.
  template <int D, typename RealT>
  void predictConstantVelocity(KalmanFilter<Vector<double, 2 * D>, RealT> &filter, double dt, double accelerationDensity)
  {
    predictConstantVelocity<D>(filter, dt, Vector<double, D>::Constant(accelerationDensity).eval());
  }

  //! @brief Constant acceleration in D dimensions: the state is D positions, D velocities, then D accelerations.
  //! The noise is a white random jerk of density q per axis: q^2 [dt^5/20, dt^4/8, dt^3/6; dt^4/8, dt^3/3, dt^2/2;
  //! dt^3/6, dt^2/2, dt].
  //! @throws std::invalid_argument if dt is negative or not finite.
  template <int D, typename RealT>
  void predictConstantAcceleration(KalmanFilter<Vector<double, 3 * D>, RealT> &filter, double dt, const Vector<double, D> &jerkDensity)
  {
    if(!(dt >= 0) || !std::isfinite(dt))
      throw std::invalid_argument("predictConstantAcceleration: the time step must be finite and not negative.");
    auto &x = filter.state();
    x.template head<D>() += dt * x.template segment<D>(D) + (0.5 * dt * dt) * x.template tail<D>();
    x.template segment<D>(D) += dt * x.template tail<D>();
    Matrix<double, 3 * D, 3 * D> F = Matrix<double, 3 * D, 3 * D>::Identity();
    for(int i = 0; i < D; i++) {
      F(i, D + i) = dt;
      F(i, 2 * D + i) = 0.5 * dt * dt;
      F(D + i, 2 * D + i) = dt;
    }
    const double t2 = dt * dt;
    const double t3 = t2 * dt;
    const double t4 = t3 * dt;
    const double t5 = t4 * dt;
    const Matrix<double, 3, 3> unit {{t5 / 20, t4 / 8, t3 / 6}, {t4 / 8, t3 / 3, t2 / 2}, {t3 / 6, t2 / 2, dt}};
    Matrix<double, 3 * D, 3 * D> Q = Matrix<double, 3 * D, 3 * D>::Zero();
    for(int i = 0; i < D; i++) {
      const double q = jerkDensity[i] * jerkDensity[i];
      for(int a = 0; a < 3; a++)
        for(int b = 0; b < 3; b++)
          Q(a * D + i, b * D + i) = q * unit(a, b);
    }
    filter.predict(F, Q);
  }

  //! Constant acceleration with the same jerk density on every axis.
  template <int D, typename RealT>
  void predictConstantAcceleration(KalmanFilter<Vector<double, 3 * D>, RealT> &filter, double dt, double jerkDensity)
  {
    predictConstantAcceleration<D>(filter, dt, Vector<double, D>::Constant(jerkDensity).eval());
  }

}// namespace Ravl2
