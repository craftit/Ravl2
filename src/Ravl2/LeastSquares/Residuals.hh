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
//! Several unknowns in one term. Where a residual has a Jacobian for the pose, and the pose is itself made of
//! unknowns, multiply on the right:
//!  - the model point is an unknown (a landmark): use the form with Jpoint;
//!  - the model point is a mesh vertex moved along its normal, X = V + offset * N: Joffset = Jpoint * N;
//!  - the pose is a product C = A * B (a rig's pose A times the pose B of the first camera): JA = Jpose and
//!    JB = Jpose * poseAdjoint(A).
//! Between two poses (a motion prior, a loop closure, a turntable's step): relativePoseResidual().
//! Joining reconstructions made at their own scale: similarityPointResidual(), similarityPoseResidual(). Fixing
//! or holding the scale of one made from pictures alone: distanceResidual(), centreDistanceResidual().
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

  //! @brief As pointToPlaneResidual(), and also the Jacobian with respect to the model point.
  //! For fits that move the points as well as the pose: landmarks, or the vertices of a mesh.
  //! @param Jpoint If not null, the 1 x 3 Jacobian with respect to the model point: normal^T * R.
  template <typename PoseRealT, typename OutT>
  [[nodiscard]] OutT pointToPlaneResidual(Matrix<OutT, 1, 6> *Jpose,
                                          Matrix<OutT, 1, 3> *Jpoint,
                                          const Isometry3<PoseRealT> &pose,
                                          const Vector<PoseRealT, 3> &modelPoint,
                                          const Vector<PoseRealT, 3> &planePoint,
                                          const Vector<PoseRealT, 3> &planeNormal)
  {
    if(Jpoint != nullptr)
      *Jpoint = (planeNormal.transpose() * pose.rotation().toMatrix()).template cast<OutT>();
    return pointToPlaneResidual(Jpose, pose, modelPoint, planePoint, planeNormal);
  }

  //! @brief Distance of a transformed point from a plane through a reading that has an unknown bias.
  //!
  //! The plane goes through planePoint - bias * biasDirection. For a depth camera that reads long or short:
  //!  - by a fixed distance: biasDirection is the unit ray from the camera's centre to the reading, and the bias
  //!    is that distance (positive if it reads long);
  //!  - in proportion to the distance: biasDirection is the reading minus the camera's centre, and the bias is
  //!    the fraction (0.01 if it reads 1% long).
  //! The plane's normal is taken as given: a bias does not turn it.
  //! @param Jpose If not null, the 1 x 6 Jacobian with respect to a step of the pose.
  //! @param Jpoint If not null, the 1 x 3 Jacobian with respect to the model point.
  //! @param Jbias If not null, the derivative with respect to the bias: normal . biasDirection.
  //! @param pose Takes model points into the frame of the plane.
  //! @param planePoint The reading: a point on the plane as it was measured.
  //! @param planeNormal The plane's unit normal.
  //! @return The residual: normal . (pose * modelPoint - planePoint + bias * biasDirection).
  template <typename PoseRealT, typename OutT>
  [[nodiscard]] OutT pointToPlaneResidual(Matrix<OutT, 1, 6> *Jpose,
                                          Matrix<OutT, 1, 3> *Jpoint,
                                          OutT *Jbias,
                                          const Isometry3<PoseRealT> &pose,
                                          const Vector<PoseRealT, 3> &modelPoint,
                                          const Vector<PoseRealT, 3> &planePoint,
                                          const Vector<PoseRealT, 3> &planeNormal,
                                          const Vector<PoseRealT, 3> &biasDirection,
                                          PoseRealT bias)
  {
    if(Jbias != nullptr)
      *Jbias = static_cast<OutT>(planeNormal.dot(biasDirection));
    const Vector<PoseRealT, 3> onPlane = planePoint - bias * biasDirection;
    return pointToPlaneResidual(Jpose, Jpoint, pose, modelPoint, onPlane, planeNormal);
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

  //! @brief As pointToPointResidual(), and also the Jacobian with respect to the model point.
  //! @param Jpoint If not null, the 3 x 3 Jacobian with respect to the model point: R.
  template <typename PoseRealT, typename OutT>
  void pointToPointResidual(Vector<OutT, 3> &r,
                            Matrix<OutT, 3, 6> *Jpose,
                            Matrix<OutT, 3, 3> *Jpoint,
                            const Isometry3<PoseRealT> &pose,
                            const Vector<PoseRealT, 3> &modelPoint,
                            const Vector<PoseRealT, 3> &target)
  {
    pointToPointResidual(r, Jpose, pose, modelPoint, target);
    if(Jpoint != nullptr)
      *Jpoint = pose.rotation().toMatrix().template cast<OutT>();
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

  //! @brief d log(exp(w) * exp(phi)) / dw at w = 0: how the rotation vector phi of a rotation moves when the
  //! rotation is stepped on the left by w. The inverse of the left Jacobian of SO(3).
  [[nodiscard]] inline Matrix<double, 3, 3> rotationLogJacobian(const Vector<double, 3> &phi)
  {
    const Matrix<double, 3, 3> px = skew<double>(phi);
    const double theta2 = phi.squaredNorm();
    double c;// 1/theta^2 - (1 + cos theta) / (2 theta sin theta)
    if(theta2 < 1e-8) {
      c = 1.0 / 12.0 + theta2 / 720.0;
    } else {
      const double theta = std::sqrt(theta2);
      c = 1.0 / theta2 - (1.0 + std::cos(theta)) / (2.0 * theta * std::sin(theta));
    }
    return Matrix<double, 3, 3>::Identity() - 0.5 * px + c * (px * px);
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
      const Matrix<double, 3, 3> JlInv = rotationLogJacobian(phi.template cast<double>());
      J->setZero();
      J->template block<3, 3>(0, 0) = JlInv.template cast<OutT>();
      J->template block<3, 3>(3, 0) = (-skew<double>(pose.translation().template cast<double>())).template cast<OutT>();
      J->template block<3, 3>(3, 3) = Matrix<OutT, 3, 3>::Identity();
    }
  }

  //! @brief How the step of a pose B moves a product: a step d of B moves C = A * B by poseAdjoint(A) * d.
  //!
  //! For a residual that depends on C and has the Jacobian Jc with respect to C's step, the Jacobians with
  //! respect to the steps of A and B are Jc and Jc * poseAdjoint(A). For a rig: with A the pose of the second
  //! camera relative to the first and B the first camera's pose,
  //! @code
  //! const Isometry3<double> C = rig * poses[view];
  //! if(reprojectionResidual(r, &Jc, &Jpoint, camera2, C, point, imagePoint)) {
  //!   const Matrix<double, 2, 6> Jpose = Jc * poseAdjoint(rig);
  //!   acc.add(0, r, sigma, acc.block(rigId, Jc), acc.block(poseIds[view], Jpose), acc.block(pointId, Jpoint));
  //! }
  //! @endcode
  //! @return [R, 0; [t]x R, R], for steps of rotation first (Manifold.hh).
  template <typename RealT>
  [[nodiscard]] Matrix<RealT, 6, 6> poseAdjoint(const Isometry3<RealT> &pose)
  {
    const Matrix<RealT, 3, 3> R = pose.rotation().toMatrix();
    Matrix<RealT, 6, 6> adjoint;
    adjoint.template block<3, 3>(0, 0) = R;
    adjoint.template block<3, 3>(0, 3).setZero();
    adjoint.template block<3, 3>(3, 0) = skew(pose.translation()) * R;
    adjoint.template block<3, 3>(3, 3) = R;
    return adjoint;
  }

  //! @brief How far the pose of one frame relative to another is from where it is expected, both being unknowns.
  //!
  //! With poseA and poseB taking one common frame (the world, or a model) into frames A and B, the relative
  //! pose D = poseB * poseA^-1 takes frame A into frame B. The residual is that of priorResidual() for D:
  //! the rotation vector of R_D * R_expected^-1 (radians), then t_D - t_expected. Use it for
  //!  - motion between keyframes: 'expected' from odometry or a motion model, or the identity for "little";
  //!  - loop closure: 'expected' from registering the two views against each other;
  //!  - a rig or a turntable of known step: 'expected' is the known pose of B relative to A.
  //! Give the six standard deviations (three in radians, three in the translation's units) with addWithSigmas(),
  //! or an information matrix with addWithInformation().
  //! @param r The residual, rotation first.
  //! @param JA If not null, the 6 x 6 Jacobian with respect to a step of poseA.
  //! @param JB If not null, the 6 x 6 Jacobian with respect to a step of poseB.
  //! @param expected Where D should be.
  template <typename RealT, typename OutT>
  void relativePoseResidual(Vector<OutT, 6> &r,
                            Matrix<OutT, 6, 6> *JA,
                            Matrix<OutT, 6, 6> *JB,
                            const Isometry3<RealT> &poseA,
                            const Isometry3<RealT> &poseB,
                            const Isometry3<RealT> &expected)
  {
    const Isometry3<RealT> D = poseB * poseA.inverse();
    if(JA == nullptr && JB == nullptr) {
      priorResidual<RealT, OutT>(r, nullptr, D, expected);
      return;
    }
    // A step of B is a step of D; a step d of A moves D by -poseAdjoint(D) * d.
    Matrix<OutT, 6, 6> Jd;
    priorResidual(r, &Jd, D, expected);
    if(JA != nullptr)
      *JA = -Jd * poseAdjoint(D).template cast<OutT>();
    if(JB != nullptr)
      *JB = Jd;
  }

  //! @brief The Jacobian of a point x = S(X) with respect to a step of the similarity S: [-[x]x, I, x].
  template <typename RealT>
  [[nodiscard]] Matrix<RealT, 3, 7> similarityPointJacobian(const Vector<RealT, 3> &x)
  {
    Matrix<RealT, 3, 7> J;
    J.template leftCols<3>() = -skew(x);
    J.template block<3, 3>(0, 3) = Matrix<RealT, 3, 3>::Identity();
    J.col(6) = x;
    return J;
  }

  //! @brief The same point in two reconstructions, joined by a similarity: S(pointA) - pointB.
  //!
  //! For joining pieces made at their own scale (video without depth): S takes A's world into B's. Any of S,
  //! pointA and pointB may be unknowns. The residual is in B's units.
  //! @param JS If not null, the 3 x 7 Jacobian with respect to a step of S (Manifold<Similarity3>).
  //! @param JA If not null, the Jacobian with respect to pointA: s R.
  //! @param JB If not null, the Jacobian with respect to pointB: -I.
  template <typename RealT, typename OutT>
  void similarityPointResidual(Vector<OutT, 3> &r,
                               Matrix<OutT, 3, 7> *JS,
                               Matrix<OutT, 3, 3> *JA,
                               Matrix<OutT, 3, 3> *JB,
                               const Similarity3<RealT> &S,
                               const Vector<RealT, 3> &pointA,
                               const Vector<RealT, 3> &pointB)
  {
    const Vector<RealT, 3> x = S(pointA);
    r = (x - pointB).template cast<OutT>();
    if(JS != nullptr)
      *JS = similarityPointJacobian(x).template cast<OutT>();
    if(JA != nullptr)
      *JA = (S.scale() * S.rotation().toMatrix()).template cast<OutT>();
    if(JB != nullptr)
      *JB = -Matrix<OutT, 3, 3>::Identity();
  }

  //! @brief The same camera in two reconstructions, joined by a similarity.
  //!
  //! poseA and poseB take worlds A and B into the camera's frame; S takes A's world into B's. Where they agree,
  //! poseInFrame(S, poseA) == poseB. The residual compares them by rotation and by camera centre:
  //! the rotation vector of R_P R_B^-1 (R_P = R_A R_S^-1, radians), then S(centre A) - centre B (B's units).
  //! Give six standard deviations with addWithSigmas(). Any of S, poseA and poseB may be unknowns.
  //! @param JS If not null, the 6 x 7 Jacobian with respect to a step of S.
  //! @param JA If not null, the 6 x 6 Jacobian with respect to a step of poseA (Manifold<Isometry3>).
  //! @param JB If not null, the 6 x 6 Jacobian with respect to a step of poseB.
  template <typename RealT, typename OutT>
  void similarityPoseResidual(Vector<OutT, 6> &r,
                              Matrix<OutT, 6, 7> *JS,
                              Matrix<OutT, 6, 6> *JA,
                              Matrix<OutT, 6, 6> *JB,
                              const Similarity3<RealT> &S,
                              const Isometry3<RealT> &poseA,
                              const Isometry3<RealT> &poseB)
  {
    const Quaternion<RealT> RP = poseA.rotation() * S.rotation().inverse();
    const Quaternion<RealT> M = RP * poseB.rotation().inverse();
    const Vector<double, 3> phi = M.rotationVector().template cast<double>();
    const Vector<RealT, 3> centreA = poseA.inverse()(Vector<RealT, 3>::Zero());
    const Vector<RealT, 3> centreB = poseB.inverse()(Vector<RealT, 3>::Zero());
    const Vector<RealT, 3> q = S(centreA);
    r.template head<3>() = phi.template cast<OutT>();
    r.template tail<3>() = (q - centreB).template cast<OutT>();
    if(JS == nullptr && JA == nullptr && JB == nullptr)
      return;
    const Matrix<double, 3, 3> JlInv = rotationLogJacobian(phi);
    // A step of a pose moves its centre by -R^T v (and not with w).
    if(JS != nullptr) {
      JS->setZero();
      JS->template block<3, 3>(0, 0) = (-JlInv * RP.toMatrix().template cast<double>()).template cast<OutT>();
      JS->template block<3, 7>(3, 0) = similarityPointJacobian(q).template cast<OutT>();
    }
    if(JA != nullptr) {
      JA->setZero();
      JA->template block<3, 3>(0, 0) = JlInv.template cast<OutT>();
      const Matrix<RealT, 3, 3> RA = poseA.rotation().toMatrix();
      JA->template block<3, 3>(3, 3) = (-S.scale() * S.rotation().toMatrix() * RA.transpose()).template cast<OutT>();
    }
    if(JB != nullptr) {
      JB->setZero();
      JB->template block<3, 3>(0, 0) = (-JlInv * M.toMatrix().template cast<double>()).template cast<OutT>();
      JB->template block<3, 3>(3, 3) = poseB.rotation().toMatrix().transpose().template cast<OutT>();
    }
  }

  //! @brief A known distance between two points: |pointA - pointB| - length.
  //!
  //! Fixes the scale of a reconstruction from pictures alone (a measured length, the size of a known object).
  //! With 'length' the current distance and a small sigma, it holds the scale where it is.
  //! @param JA If not null, the 1 x 3 Jacobian with respect to pointA (zero if the points coincide).
  //! @param JB If not null, the Jacobian with respect to pointB.
  template <typename RealT, typename OutT>
  [[nodiscard]] OutT distanceResidual(Matrix<OutT, 1, 3> *JA,
                                      Matrix<OutT, 1, 3> *JB,
                                      const Vector<RealT, 3> &pointA,
                                      const Vector<RealT, 3> &pointB,
                                      RealT length)
  {
    const Vector<RealT, 3> d = pointA - pointB;
    const RealT norm = d.norm();
    const Vector<RealT, 3> u = norm > RealT(0) ? Vector<RealT, 3>(d / norm) : Vector<RealT, 3>::Zero();
    if(JA != nullptr)
      *JA = u.transpose().template cast<OutT>();
    if(JB != nullptr)
      *JB = -u.transpose().template cast<OutT>();
    return OutT(norm - length);
  }

  //! @brief A known distance between two cameras' centres: |centre A - centre B| - length.
  //!
  //! For a baseline that was measured (two cameras of a rig, a slide of known length), or, with the current
  //! distance and a small sigma, to hold the scale of a reconstruction from pictures alone.
  //! @param JA If not null, the 1 x 6 Jacobian with respect to a step of poseA.
  //! @param JB If not null, the 1 x 6 Jacobian with respect to a step of poseB.
  template <typename RealT, typename OutT>
  [[nodiscard]] OutT centreDistanceResidual(Matrix<OutT, 1, 6> *JA,
                                            Matrix<OutT, 1, 6> *JB,
                                            const Isometry3<RealT> &poseA,
                                            const Isometry3<RealT> &poseB,
                                            RealT length)
  {
    const Vector<RealT, 3> centreA = poseA.inverse()(Vector<RealT, 3>::Zero());
    const Vector<RealT, 3> centreB = poseB.inverse()(Vector<RealT, 3>::Zero());
    Matrix<OutT, 1, 3> Ja;
    Matrix<OutT, 1, 3> Jb;
    const OutT r = distanceResidual<RealT, OutT>(&Ja, &Jb, centreA, centreB, length);
    // A step of a pose moves its centre by -R^T v.
    if(JA != nullptr) {
      JA->setZero();
      JA->template rightCols<3>() = -Ja * poseA.rotation().toMatrix().transpose().template cast<OutT>();
    }
    if(JB != nullptr) {
      JB->setZero();
      JB->template rightCols<3>() = -Jb * poseB.rotation().toMatrix().transpose().template cast<OutT>();
    }
    return r;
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
