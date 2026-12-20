//! @file
//! @brief Residuals of common measurements, with their Jacobians, for least-squares fits.
//!
//! Each function works out a residual (the predicted value minus the measured one) and, if asked, its Jacobian
//! with respect to a step of the unknown, in the conventions of Manifold.hh. Pass a null Jacobian pointer when
//! it is not wanted. Image points are (row, col), as everywhere in Ravl2.
//!
//! @code
//! // Inside a term function, for a pose T being fitted:
//! Vector<double, 2> r;
//! Matrix<double, 2, 6> J;
//! if(reprojectionResidual(r, acc.wantsJacobian() ? &J : nullptr, camera, T, modelPoint, imagePoint))
//!   acc.add(0, r, J, sigmaPixels);
//! @endcode
//!
//! A function returns false when the residual doesn't exist (a point behind the camera): skip the term.
//! When writing a residual of your own, test its Jacobian with checkJacobian() (CheckJacobian.hh).
//!
//! These are pure functions and can be called from any thread.

#pragma once

#include "Ravl2/LeastSquares/Manifold.hh"

namespace Ravl2
{
  //! @brief The Jacobian of a transformed point x = T * X with respect to a step of T: [-[x]x, I].
  //! @param x The transformed point.
  template <typename RealT>
  [[nodiscard]] Matrix<RealT, 3, 6> transformedPointJacobian(const Vector<RealT, 3> &x)
  {
    Matrix<RealT, 3, 6> J;
    J.template leftCols<3>() = -skew(x);
    J.template rightCols<3>() = Matrix<RealT, 3, 3>::Identity();
    return J;
  }

  //! @brief Reprojection error of a model point seen by a camera, for refining the pose of the model.
  //! @param r The residual: the projection of pose * modelPoint, minus imagePoint. (row, col) pixels.
  //! @param Jpose If not null, the Jacobian of r with respect to a step of the pose.
  //! @param camera Any pinhole camera (PinholeCamera0, PinholeCamera3, ...): its own lens distortion is included.
  //! @param pose Takes model points into the camera's world frame.
  //! @param modelPoint The point in the model's frame.
  //! @param imagePoint Where it was seen, (row, col).
  //! @return False if the point is not in front of the camera; r and Jpose are then not set.
  template <typename CameraT, typename PoseRealT, typename PointT, typename ImagePointT, typename OutT>
  bool reprojectionResidual(Vector<OutT, 2> &r,
                            Matrix<OutT, 2, 6> *Jpose,
                            const CameraT &camera,
                            const Isometry3<PoseRealT> &pose,
                            const PointT &modelPoint,
                            const ImagePointT &imagePoint)
  {
    using CamRealT = typename CameraT::ValueT;
    const Vector<PoseRealT, 3> x = pose.transform(modelPoint.template cast<PoseRealT>());
    const Vector<CamRealT, 3> xc = x.template cast<CamRealT>();
    Vector<CamRealT, 2> z;
    if(!camera.projectCheck(z, xc))
      return false;
    r = (z - imagePoint.template cast<CamRealT>()).template cast<OutT>();
    if(Jpose != nullptr) {
      Matrix<CamRealT, 2, 3> Jz;
      camera.projectJacobian(Jz, xc);
      *Jpose = (Jz.template cast<double>() * transformedPointJacobian<double>(x.template cast<double>())).template cast<OutT>();
    }
    return true;
  }

  //! @brief As reprojectionResidual(), and also the Jacobian with respect to the model point.
  //! For fits that move the points as well as the pose.
  template <typename CameraT, typename PoseRealT, typename PointT, typename ImagePointT, typename OutT>
  bool reprojectionResidual(Vector<OutT, 2> &r,
                            Matrix<OutT, 2, 6> *Jpose,
                            Matrix<OutT, 2, 3> *Jpoint,
                            const CameraT &camera,
                            const Isometry3<PoseRealT> &pose,
                            const PointT &modelPoint,
                            const ImagePointT &imagePoint)
  {
    using CamRealT = typename CameraT::ValueT;
    const Vector<PoseRealT, 3> x = pose.transform(modelPoint.template cast<PoseRealT>());
    const Vector<CamRealT, 3> xc = x.template cast<CamRealT>();
    Vector<CamRealT, 2> z;
    if(!camera.projectCheck(z, xc))
      return false;
    r = (z - imagePoint.template cast<CamRealT>()).template cast<OutT>();
    if(Jpose != nullptr || Jpoint != nullptr) {
      Matrix<CamRealT, 2, 3> Jz;
      camera.projectJacobian(Jz, xc);
      const Matrix<double, 2, 3> Jzd = Jz.template cast<double>();
      if(Jpose != nullptr)
        *Jpose = (Jzd * transformedPointJacobian<double>(x.template cast<double>())).template cast<OutT>();
      if(Jpoint != nullptr)
        *Jpoint = (Jzd * pose.rotation().toMatrix().template cast<double>()).template cast<OutT>();
    }
    return true;
  }

  //! @brief Distance of a transformed point from a plane, for aligning a surface to depth readings.
  //! @param J If not null, the 1 x 6 Jacobian with respect to a step of the pose.
  //! @param pose Takes model points into the frame of the plane.
  //! @param modelPoint The point in the model's frame.
  //! @param planePoint A point on the plane.
  //! @param planeNormal The plane's unit normal.
  //! @return The residual: normal . (pose * modelPoint - planePoint).
  template <typename PoseRealT, typename OutT>
  [[nodiscard]] OutT pointToPlaneResidual(Matrix<OutT, 1, 6> *J,
                                          const Isometry3<PoseRealT> &pose,
                                          const Vector<PoseRealT, 3> &modelPoint,
                                          const Vector<PoseRealT, 3> &planePoint,
                                          const Vector<PoseRealT, 3> &planeNormal)
  {
    const Vector<PoseRealT, 3> x = pose.transform(modelPoint);
    if(J != nullptr) {
      // n^T * [-[x]x, I] = [(x cross n)^T, n^T]
      J->template leftCols<3>() = x.cross(planeNormal).transpose().template cast<OutT>();
      J->template rightCols<3>() = planeNormal.transpose().template cast<OutT>();
    }
    return static_cast<OutT>(planeNormal.dot(x - planePoint));
  }

  //! @brief Offset of a transformed point from where it should be.
  //! @param r The residual: pose * modelPoint - target.
  //! @param J If not null, the 3 x 6 Jacobian with respect to a step of the pose.
  template <typename PoseRealT, typename OutT>
  void pointToPointResidual(Vector<OutT, 3> &r,
                            Matrix<OutT, 3, 6> *J,
                            const Isometry3<PoseRealT> &pose,
                            const Vector<PoseRealT, 3> &modelPoint,
                            const Vector<PoseRealT, 3> &target)
  {
    const Vector<PoseRealT, 3> x = pose.transform(modelPoint);
    r = (x - target).template cast<OutT>();
    if(J != nullptr)
      *J = transformedPointJacobian(x).template cast<OutT>();
  }

  //! @brief Transfer error of a point pair under a homography.
  //! @param r The residual: the image of 'from' under H, minus 'to'.
  //! @param J If not null, the 2 x 9 Jacobian with respect to the elements of H, row by row. Multiply it by
  //!        UnitVector::tangentBasis() for a homography held as a UnitVector<RealT, 9>.
  //! @param H The homography: [to; 1] ~ H * [from; 1].
  //! @return False if the point maps to infinity; r and J are then not set.
  template <typename RealT>
  bool transferResidual(Vector<RealT, 2> &r,
                        Matrix<RealT, 2, 9> *J,
                        const Matrix<RealT, 3, 3> &H,
                        const Point<RealT, 2> &from,
                        const Point<RealT, 2> &to)
  {
    const Vector<RealT, 3> f {from[0], from[1], RealT(1)};
    const Vector<RealT, 3> p = H * f;
    if(std::abs(p[2]) < std::numeric_limits<RealT>::min() * RealT(16))
      return false;
    const RealT iw = RealT(1) / p[2];
    const Point<RealT, 2> q {p[0] * iw, p[1] * iw};
    r = q - to;
    if(J != nullptr) {
      J->setZero();
      J->template block<1, 3>(0, 0) = f.transpose() * iw;
      J->template block<1, 3>(1, 3) = f.transpose() * iw;
      J->template block<1, 3>(0, 6) = f.transpose() * (-q[0] * iw);
      J->template block<1, 3>(1, 6) = f.transpose() * (-q[1] * iw);
    }
    return true;
  }

  //! @brief A Gaussian prior on a vector: how far it is from where it is expected.
  //! Its Jacobian is the identity. Give the prior's standard deviation as the term's sigma.
  //! @return The residual: x - expected.
  template <typename RealT, int N>
  [[nodiscard]] Vector<RealT, N> priorResidual(const Vector<RealT, N> &x, const Vector<RealT, N> &expected)
  {
    return x - expected;
  }

  //! @brief A Gaussian prior on a pose: how far it is from where it is expected.
  //! @param r The residual: the rotation vector of R * Rexpected^-1, then t - texpected.
  //! @param J If not null, the 6 x 6 Jacobian with respect to a step of the pose.
  template <typename RealT, typename OutT>
  void priorResidual(Vector<OutT, 6> &r,
                     Matrix<OutT, 6, 6> *J,
                     const Isometry3<RealT> &pose,
                     const Isometry3<RealT> &expected)
  {
    const Vector<RealT, 3> phi = (pose.rotation() * expected.rotation().inverse()).rotationVector();
    r.template head<3>() = phi.template cast<OutT>();
    r.template tail<3>() = (pose.translation() - expected.translation()).template cast<OutT>();
    if(J != nullptr) {
      // d log(exp(w) * exp(phi)) / dw at w = 0: the inverse of the left Jacobian of SO(3).
      const Matrix<double, 3, 3> px = skew<double>(phi.template cast<double>());
      const double theta2 = static_cast<double>(phi.squaredNorm());
      double c;// 1/theta^2 - (1 + cos theta) / (2 theta sin theta)
      if(theta2 < 1e-8) {
        c = 1.0 / 12.0 + theta2 / 720.0;
      } else {
        const double theta = std::sqrt(theta2);
        c = 1.0 / theta2 - (1.0 + std::cos(theta)) / (2.0 * theta * std::sin(theta));
      }
      const Matrix<double, 3, 3> JlInv = Matrix<double, 3, 3>::Identity() - 0.5 * px + c * (px * px);
      J->setZero();
      J->template block<3, 3>(0, 0) = JlInv.template cast<OutT>();
      J->template block<3, 3>(3, 0) = (-skew<double>(pose.translation().template cast<double>())).template cast<OutT>();
      J->template block<3, 3>(3, 3) = Matrix<OutT, 3, 3>::Identity();
    }
  }

  //! @brief Turn an implicit constraint F(x, z) = 0 on a noisy measurement z into a residual of unit noise.
  //!
  //! To first order F is off by Fz * (the error of z), so its covariance is S = Fz * covZ * Fz^T. With S = L L^T
  //! the residual L^-1 F has unit covariance, and its squared length is the Sampson error. Add r and J to a
  //! solver with no sigma.
  //! @param r The whitened residual.
  //! @param J If not null, the whitened Jacobian with respect to the step. (Fz is treated as constant.)
  //! @param F The constraint's value, K elements.
  //! @param Fx Its K x N Jacobian with respect to the step of the unknowns. Not read if J is null.
  //! @param Fz Its K x Mz Jacobian with respect to the measurement.
  //! @param covZ The Mz x Mz covariance of the measurement.
  //! @return False if S is not positive definite (the measurement does not affect some part of F).
  template <int K, int N, int Mz>
  bool whitenImplicit(Vector<double, K> &r,
                      Matrix<double, K, N> *J,
                      const Vector<double, K> &F,
                      const Matrix<double, K, N> &Fx,
                      const Matrix<double, K, Mz> &Fz,
                      const Matrix<double, Mz, Mz> &covZ)
  {
    const Matrix<double, K, K> S = Fz * covZ * Fz.transpose();
    const Eigen::LLT<Matrix<double, K, K>> llt(S);
    if(llt.info() != Eigen::Success)
      return false;
    r = llt.matrixL().solve(F);
    if(J != nullptr)
      *J = llt.matrixL().solve(Fx);
    return r.allFinite();
  }

}// namespace Ravl2
