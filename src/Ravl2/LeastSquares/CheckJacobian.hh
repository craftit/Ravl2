//! @file
//! @brief Check an analytic Jacobian against numerical differences. For unit tests of residual functions.

#pragma once

#include "Ravl2/LeastSquares/Manifold.hh"

namespace Ravl2
{
  //! @brief Compare a residual's Jacobian with central differences of the residual.
  //! The differences are taken by stepping a copy of the state through its Manifold, so the check covers the
  //! step convention as well as the derivative.
  //!
  //! @code
  //! double err = checkJacobian<2>(pose, [&](Vector<double, 2> &r, Matrix<double, 2, 6> *J, const Isometry3<double> &T) {
  //!   reprojectionResidual(r, J, camera, T, modelPoint, imagePoint);
  //! });
  //! CHECK(err < 1e-6);
  //! @endcode
  //! @tparam M The size of the residual.
  //! @param x The state to check at.
  //! @param residual Called as residual(r, J, state), with r a Vector<double, M>& and J a pointer to a
  //!        Matrix<double, M, N> that is null when only r is wanted.
  //! @param step The size of the steps taken.
  //! @return The largest difference between an element of the Jacobian and its numerical value, divided by
  //!         (1 + the size of the numerical value).
  template <int M, FixedManifold StateT, typename ResidualT>
  [[nodiscard]] double checkJacobian(const StateT &x, ResidualT &&residual, double step = 1e-6)
  {
    constexpr int N = Manifold<StateT>::tangentSize;
    Vector<double, M> r0;
    Matrix<double, M, N> J;
    residual(r0, &J, x);
    double worst = 0;
    for(int i = 0; i < N; i++) {
      Vector<double, N> delta = Vector<double, N>::Zero();
      delta[i] = step;
      StateT xp = x;
      Manifold<StateT>::retract(xp, delta);
      delta[i] = -step;
      StateT xm = x;
      Manifold<StateT>::retract(xm, delta);
      Vector<double, M> rp;
      Vector<double, M> rm;
      residual(rp, static_cast<Matrix<double, M, N> *>(nullptr), xp);
      residual(rm, static_cast<Matrix<double, M, N> *>(nullptr), xm);
      const Vector<double, M> numeric = (rp - rm) / (2.0 * step);
      for(int j = 0; j < M; j++)
        worst = std::max(worst, std::abs(J(j, i) - numeric[j]) / (1.0 + std::abs(numeric[j])));
    }
    return worst;
  }

}// namespace Ravl2
