//! @file
//! @brief Camera intrinsics as unknowns of a least-squares fit, for calibration.
//!
//! Including this makes the pinhole cameras usable as unknowns (Manifold): a step adds to the camera's
//! intrinsic parameters, in the order intrinsics() gives them. The camera's own pose (its R and t) is not
//! part of the step: give each view its pose as a separate unknown.
//!
//! | Camera | Parameters, in order |
//! |---|---|
//! | PinholeCamera0 | fx, fy, cx, cy |
//! | PinholeCamera1 | fx, fy, cx, cy, k1 |
//! | PinholeCamera2 | fx, fy, cx, cy, k3 (fx sx)^2, k5 (fx sx)^4 |
//! | PinholeCamera3 | fx, fy, cx, cy, k1, k2 |
//! | PinholeCamera4 | fx, fy, cx, cy, k1, k2, p1, p2, k3 (OpenCV's model) |
//! | PinholeCameraFisheye | fx, fy, cx, cy, k1, k2, k3, k4 |
//!
//! (fx and cx are along rows, fy and cy along columns, as in the cameras themselves.)
//!
//! PinholeCamera2's k3 and k5 are per square and fourth power of a (scaled) pixel offset, about 1e-7 and 1e-13
//! for an ordinary lens: as unknowns they are scaled to the normalised image plane (multiplied by (fx sx)^2 and
//! (fx sx)^4, which makes them about 0.1, like OpenCV's), so that their steps and columns are of a size with the
//! others. Its pixel sizes sx and sy only rescale k3 and k5, and are held.
//!
//! Calibration from views of a chart, with SparseLM:
//!
//! @code
//! SparseLM problem;
//! const SparseLM::Block cameraId = problem.addBlock(camera);          // a PinholeCamera4<double>
//! for(auto &pose : poses) poseIds.push_back(problem.addBlock(pose));  // chart to camera, a view each
//! problem.solve(options, [&](auto &acc) {
//!   const bool jac = acc.wantsJacobian();
//!   for(const auto &obs : corners) {
//!     Vector<double, 2> r;
//!     Matrix<double, 2, 6> Jpose;
//!     Matrix<double, 2, 9> Jcamera;
//!     if(reprojectionResidual(r, jac ? &Jpose : nullptr, nullptr, jac ? &Jcamera : nullptr, camera, poses[obs.view], chart[obs.corner], obs.image))
//!       acc.add(0, r, sigma, acc.block(poseIds[obs.view], Jpose), acc.block(cameraId, Jcamera));
//!   }
//! });
//! @endcode
//!
//! To hold some parameters (a principal point at the image centre, k3 at zero), add a prior on them with a
//! small sigma: a term whose residual is the parameter minus its value and whose Jacobian has a 1 in its column.
//!
//! The focal lengths are hundreds of pixels and the distortion coefficients fractions: keep the solver's
//! default damping (DampingScale::Diagonal), which does not depend on the units.

#pragma once

#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/3D/PinholeCamera1.hh"
#include "Ravl2/3D/PinholeCamera2.hh"
#include "Ravl2/3D/PinholeCamera3.hh"
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/3D/PinholeCameraFisheye.hh"
#include "Ravl2/LeastSquares/Manifold.hh"
#include "Ravl2/LeastSquares/Residuals.hh"

namespace Ravl2
{
  //! @brief The intrinsic parameters of a camera type as a vector: how many, reading and setting them.
  //! Specialise it to calibrate a camera type of your own: `size`, `get(camera)` and `set(camera, values)`, and
  //! optionally `jacobian(J, camera, Q)`, the 2 x size derivative of the projected (row, col) for the camera-frame
  //! point Q (without it, projectIntrinsicsJacobian() uses central differences).
  template <typename CameraT>
  struct CameraIntrinsics;

  template <typename RealT>
  struct CameraIntrinsics<PinholeCamera0<RealT>> {
    static constexpr int size = 4;
    [[nodiscard]] static Vector<double, 4> get(const PinholeCamera0<RealT> &camera)
    {
      return {static_cast<double>(camera.fx()), static_cast<double>(camera.fy()), static_cast<double>(camera.cx()), static_cast<double>(camera.cy())};
    }
    static void set(PinholeCamera0<RealT> &camera, const Vector<double, 4> &values)
    {
      camera.fx() = static_cast<RealT>(values[0]);
      camera.fy() = static_cast<RealT>(values[1]);
      camera.cx() = static_cast<RealT>(values[2]);
      camera.cy() = static_cast<RealT>(values[3]);
    }
    //! d (row, col) / d intrinsics for the camera-frame point Q, z = c + f n with n = (Q0, Q1) / Q2.
    static void jacobian(Matrix<double, 2, 4> &J, const PinholeCamera0<RealT> & /*camera*/, const Vector<double, 3> &Q)
    {
      J << Q[0] / Q[2], 0, 1, 0, 0, Q[1] / Q[2], 0, 1;
    }
  };

  template <typename RealT>
  struct CameraIntrinsics<PinholeCamera1<RealT>> {
    static constexpr int size = 5;
    [[nodiscard]] static Vector<double, 5> get(const PinholeCamera1<RealT> &camera)
    {
      Vector<double, 5> values;
      values << CameraIntrinsics<PinholeCamera0<RealT>>::get(camera), static_cast<double>(camera.k1());
      return values;
    }
    static void set(PinholeCamera1<RealT> &camera, const Vector<double, 5> &values)
    {
      CameraIntrinsics<PinholeCamera0<RealT>>::set(camera, values.template head<4>());
      camera.k1() = static_cast<RealT>(values[4]);
    }
    //! z = c + d (1 + k1 |d|), d = f n.
    static void jacobian(Matrix<double, 2, 5> &J, const PinholeCamera1<RealT> &camera, const Vector<double, 3> &Q)
    {
      const double k1 = static_cast<double>(camera.k1());
      const Vector<double, 2> n(Q[0] / Q[2], Q[1] / Q[2]);
      const Vector<double, 2> d(static_cast<double>(camera.fx()) * n[0], static_cast<double>(camera.fy()) * n[1]);
      const double r = d.norm();
      const double scale = 1 + k1 * r;
      // d r / d fx = d0 n0 / r (none at the centre).
      const double drFx = r > 0 ? d[0] * n[0] / r : 0.0;
      const double drFy = r > 0 ? d[1] * n[1] / r : 0.0;
      J.setZero();
      J.col(0) = Vector<double, 2>(n[0] * scale, 0) + d * (k1 * drFx);
      J.col(1) = Vector<double, 2>(0, n[1] * scale) + d * (k1 * drFy);
      J(0, 2) = 1;
      J(1, 3) = 1;
      J.col(4) = d * r;
    }
  };

  template <typename RealT>
  struct CameraIntrinsics<PinholeCamera3<RealT>> {
    static constexpr int size = 6;
    [[nodiscard]] static Vector<double, 6> get(const PinholeCamera3<RealT> &camera)
    {
      Vector<double, 6> values;
      values << CameraIntrinsics<PinholeCamera0<RealT>>::get(camera), static_cast<double>(camera.k1()), static_cast<double>(camera.k2());
      return values;
    }
    static void set(PinholeCamera3<RealT> &camera, const Vector<double, 6> &values)
    {
      PinholeCamera0<RealT> base = camera;
      CameraIntrinsics<PinholeCamera0<RealT>>::set(base, values.template head<4>());
      camera = PinholeCamera3<RealT>(base, static_cast<RealT>(values[4]), static_cast<RealT>(values[5]));
    }
    //! z = c + f n scale, scale = 1 + k1 q + k2 q^2, q = |n|^2.
    static void jacobian(Matrix<double, 2, 6> &J, const PinholeCamera3<RealT> &camera, const Vector<double, 3> &Q)
    {
      const Vector<double, 2> n(Q[0] / Q[2], Q[1] / Q[2]);
      const double q = n.squaredNorm();
      const double scale = 1 + static_cast<double>(camera.k1()) * q + static_cast<double>(camera.k2()) * q * q;
      const Vector<double, 2> fn(static_cast<double>(camera.fx()) * n[0], static_cast<double>(camera.fy()) * n[1]);
      J << n[0] * scale, 0, 1, 0, fn[0] * q, fn[0] * q * q, 0, n[1] * scale, 0, 1, fn[1] * q, fn[1] * q * q;
    }
  };

  template <typename RealT>
  struct CameraIntrinsics<PinholeCamera2<RealT>> {
    static constexpr int size = 6;
    [[nodiscard]] static Vector<double, 6> get(const PinholeCamera2<RealT> &camera)
    {
      const double s2 = sqr(static_cast<double>(camera.fx()) * static_cast<double>(camera.sizeX()));
      Vector<double, 6> values;
      values << CameraIntrinsics<PinholeCamera0<RealT>>::get(camera), static_cast<double>(camera.k3()) * s2, static_cast<double>(camera.k5()) * s2 * s2;
      return values;
    }
    static void set(PinholeCamera2<RealT> &camera, const Vector<double, 6> &values)
    {
      PinholeCamera0<RealT> base = camera;
      CameraIntrinsics<PinholeCamera0<RealT>>::set(base, values.template head<4>());
      const double s2 = sqr(values[0] * static_cast<double>(camera.sizeX()));
      camera = PinholeCamera2<RealT>(base, camera.sizeX(), camera.sizeY(), static_cast<RealT>(values[4] / s2), static_cast<RealT>(values[5] / (s2 * s2)));
    }
    //! z = distort(p), p = c + f n, where distort() inverts U(z) = c + S^-1 h scale(|h|^2), h = S (z - c),
    //! scale(q) = 1 + k3 q + k5 q^2: so dz = -(dU/dz)^-1 (dU - dp), by the implicit function theorem.
    static void jacobian(Matrix<double, 2, 6> &J, const PinholeCamera2<RealT> &camera, const Vector<double, 3> &Q)
    {
      const double fx = static_cast<double>(camera.fx());
      const double fy = static_cast<double>(camera.fy());
      const Vector<double, 2> c(static_cast<double>(camera.cx()), static_cast<double>(camera.cy()));
      const Vector<double, 2> s(static_cast<double>(camera.sizeX()), static_cast<double>(camera.sizeY()));
      const double k3 = static_cast<double>(camera.k3());
      const double k5 = static_cast<double>(camera.k5());
      const Vector<double, 2> n(Q[0] / Q[2], Q[1] / Q[2]);
      const Vector<double, 2> p(c[0] + fx * n[0], c[1] + fy * n[1]);
      // The camera's own distorted point. It leaves p as it is more than a frame's size outside the frame, whatever
      // k3 and k5 are, and where its iteration fails: there z = p and only p's derivative counts. Elsewhere z
      // moves with k3 and k5 even when they are zero.
      const auto &frame = camera.range();
      const bool inRegion = p[0] > double(frame.min(0) - frame.range(0).size()) && p[0] < double(frame.max(0) + frame.range(0).size())
                            && p[1] > double(frame.min(1) - frame.range(1).size()) && p[1] < double(frame.max(1) + frame.range(1).size());
      const Vector<RealT, 2> distorted = camera.distort(p.template cast<RealT>().eval());
      const Vector<double, 2> z = distorted.template cast<double>();
      const Vector<double, 2> h = s.cwiseProduct(z - c);
      const double q = h.squaredNorm();
      const double scale = 1 + k3 * q + k5 * q * q;
      const Vector<double, 2> U = c + (h * scale).cwiseQuotient(s);
      const bool distorting = inRegion && (U - p).norm() <= 1e-6 * (1 + p.norm());
      // dU/dk3 and dU/dk5 at z; k3 = kappa3 / (fx sx)^2, k5 = kappa5 / (fx sx)^4.
      const Vector<double, 2> dUk3 = (h * q).cwiseQuotient(s);
      const Vector<double, 2> dUk5 = (h * (q * q)).cwiseQuotient(s);
      const double fs2 = sqr(fx * s[0]);
      // dU - dp for each parameter, kappa held when fx moves (so k3 and k5 move with it).
      Matrix<double, 2, 6> B = Matrix<double, 2, 6>::Zero();
      B.col(0) = Vector<double, 2>(-n[0], 0);
      B.col(1) = Vector<double, 2>(0, -n[1]);
      if(!distorting) {
        J = -B;
        J(0, 2) = 1;
        J(1, 3) = 1;
        // Where the camera doesn't distort, its distortion makes no difference.
        return;
      }
      B.col(0) += dUk3 * (-2 * k3 / fx) + dUk5 * (-4 * k5 / fx);
      B.col(4) = dUk3 / fs2;
      B.col(5) = dUk5 / (fs2 * fs2);
      // dU/dz = S^-1 (scale I + 2 scale' h h^T) S.
      const Matrix<double, 2, 2> A = scale * Matrix<double, 2, 2>::Identity() + 2 * (k3 + 2 * k5 * q) * h * h.transpose();
      const Matrix<double, 2, 2> Uz = s.cwiseInverse().asDiagonal() * A * s.asDiagonal();
      J = -Uz.inverse() * B;
      // Moving the centre moves z with it (U - p is unchanged by it).
      J.col(2) = Vector<double, 2>(1, 0);
      J.col(3) = Vector<double, 2>(0, 1);
    }
  };

  namespace detail
  {
    //! For cameras that are a PinholeCamera0 plus an array of coefficients.
    template <typename CameraT, typename RealT, int CoefficientsN>
    struct CoefficientIntrinsics {
      static constexpr int size = 4 + CoefficientsN;
      [[nodiscard]] static Vector<double, size> get(const CameraT &camera)
      {
        Vector<double, size> values;
        values.template head<4>() = CameraIntrinsics<PinholeCamera0<RealT>>::get(camera);
        for(int i = 0; i < CoefficientsN; i++)
          values[4 + i] = static_cast<double>(camera.coefficients()[static_cast<size_t>(i)]);
        return values;
      }
      static void set(CameraT &camera, const Vector<double, size> &values)
      {
        PinholeCamera0<RealT> base = camera;
        CameraIntrinsics<PinholeCamera0<RealT>>::set(base, values.template head<4>());
        typename CameraT::CoefficientsT coefficients;
        for(int i = 0; i < CoefficientsN; i++)
          coefficients[static_cast<size_t>(i)] = static_cast<RealT>(values[4 + i]);
        camera = CameraT(base, coefficients);
      }
    };
  }// namespace detail

  template <typename RealT>
  struct CameraIntrinsics<PinholeCamera4<RealT>> : detail::CoefficientIntrinsics<PinholeCamera4<RealT>, RealT, 5> {
    //! z = c + f d, d = n radial + tangential, as PinholeCamera4::distort0() (u is along rows, v along columns).
    static void jacobian(Matrix<double, 2, 9> &J, const PinholeCamera4<RealT> &camera, const Vector<double, 3> &Q)
    {
      const auto &k = camera.coefficients();
      const double k1 = static_cast<double>(k[0]);
      const double k2 = static_cast<double>(k[1]);
      const double p1 = static_cast<double>(k[2]);
      const double p2 = static_cast<double>(k[3]);
      const double k3 = static_cast<double>(k[4]);
      const double u = Q[0] / Q[2];
      const double v = Q[1] / Q[2];
      const double r2 = u * u + v * v;
      const double radial = 1 + r2 * (k1 + r2 * (k2 + r2 * k3));
      const Vector<double, 2> d(u * radial + p1 * (r2 + 2 * u * u) + 2 * p2 * u * v, v * radial + 2 * p1 * u * v + p2 * (r2 + 2 * v * v));
      const Vector<double, 2> f(static_cast<double>(camera.fx()), static_cast<double>(camera.fy()));
      const Vector<double, 2> fn(f[0] * u, f[1] * v);
      J.setZero();
      J(0, 0) = d[0];
      J(1, 1) = d[1];
      J(0, 2) = 1;
      J(1, 3) = 1;
      J.col(4) = fn * r2;
      J.col(5) = fn * (r2 * r2);
      J.col(6) = f.cwiseProduct(Vector<double, 2>(r2 + 2 * u * u, 2 * u * v));
      J.col(7) = f.cwiseProduct(Vector<double, 2>(2 * u * v, r2 + 2 * v * v));
      J.col(8) = fn * (r2 * r2 * r2);
    }
  };

  template <typename RealT>
  struct CameraIntrinsics<PinholeCameraFisheye<RealT>> : detail::CoefficientIntrinsics<PinholeCameraFisheye<RealT>, RealT, 4> {
    //! z = c + f d, d = e theta_d, e the unit direction of (Q0, Q1), theta its angle from the axis and
    //! theta_d = theta (1 + k1 theta^2 + k2 theta^4 + k3 theta^6 + k4 theta^8).
    static void jacobian(Matrix<double, 2, 8> &J, const PinholeCameraFisheye<RealT> &camera, const Vector<double, 3> &Q)
    {
      const auto &k = camera.coefficients();
      const double rho = std::hypot(Q[0], Q[1]);
      J.setZero();
      J(0, 2) = 1;
      J(1, 3) = 1;
      if(rho == 0)
        return;// on the axis: d = 0 whatever the focal lengths and coefficients
      const Vector<double, 2> e(Q[0] / rho, Q[1] / rho);
      const double theta = std::atan2(rho, Q[2]);
      const double t2 = theta * theta;
      const double thetaD = theta * (1 + t2 * (static_cast<double>(k[0]) + t2 * (static_cast<double>(k[1]) + t2 * (static_cast<double>(k[2]) + t2 * static_cast<double>(k[3])))));
      const Vector<double, 2> fe(static_cast<double>(camera.fx()) * e[0], static_cast<double>(camera.fy()) * e[1]);
      J(0, 0) = e[0] * thetaD;
      J(1, 1) = e[1] * thetaD;
      double power = theta * t2;
      for(int i = 0; i < 4; i++, power *= t2)
        J.col(4 + i) = fe * power;
    }
  };

  //! A camera type whose intrinsics can be read and set as a vector.
  template <typename CameraT>
  concept CalibratableCamera = requires(CameraT &camera, const CameraT &constCamera) {
    { CameraIntrinsics<CameraT>::size } -> std::convertible_to<int>;
    { CameraIntrinsics<CameraT>::get(constCamera) };
  };

  //! The intrinsic parameters of a camera, in the order given at the top of this file.
  template <CalibratableCamera CameraT>
  [[nodiscard]] auto intrinsics(const CameraT &camera)
  {
    return CameraIntrinsics<CameraT>::get(camera);
  }

  //! A camera as an unknown: a step adds to its intrinsic parameters.
  template <CalibratableCamera CameraT>
  struct Manifold<CameraT, void> {
    static constexpr int tangentSize = CameraIntrinsics<CameraT>::size;
    static void retract(CameraT &x, const Vector<double, tangentSize> &delta)
    {
      CameraIntrinsics<CameraT>::set(x, (CameraIntrinsics<CameraT>::get(x) + delta).eval());
    }
    static Vector<double, tangentSize> local(const CameraT &from, const CameraT &to)
    {
      return CameraIntrinsics<CameraT>::get(to) - CameraIntrinsics<CameraT>::get(from);
    }
  };

  //! @brief The Jacobian of a projected point with respect to a step of the camera's intrinsics, by central
  //! differences: two projections for each parameter. For camera types of your own without an analytic
  //! jacobian() in their CameraIntrinsics, and to check one.
  //! @param J A row for each of (row, col), a column for each intrinsic parameter.
  //! @param x The point in the camera's world frame.
  //! @return False if the point can't be projected.
  template <CalibratableCamera CameraT>
  bool projectIntrinsicsJacobianNumerical(Matrix<double, 2, CameraIntrinsics<CameraT>::size> &J, const CameraT &camera, const Vector<double, 3> &x)
  {
    constexpr int N = CameraIntrinsics<CameraT>::size;
    using RealT = typename CameraT::ValueT;
    const Vector<double, N> values = CameraIntrinsics<CameraT>::get(camera);
    const Vector<RealT, 3> xc = x.template cast<RealT>();
    const double relative = std::is_same_v<RealT, float> ? 1e-3 : 1e-6;
    for(int i = 0; i < N; i++) {
      const double step = relative * std::max(1.0, std::abs(values[i]));
      Vector<RealT, 2> ahead;
      Vector<RealT, 2> behind;
      CameraT moved = camera;
      Vector<double, N> at = values;
      at[i] = values[i] + step;
      CameraIntrinsics<CameraT>::set(moved, at);
      if(!moved.projectCheck(ahead, xc))
        return false;
      at[i] = values[i] - step;
      CameraIntrinsics<CameraT>::set(moved, at);
      if(!moved.projectCheck(behind, xc))
        return false;
      J.col(i) = (ahead - behind).template cast<double>() / (2.0 * step);
    }
    return true;
  }

  //! @brief The Jacobian of a projected point with respect to a step of the camera's intrinsics.
  //! Analytic for the cameras here (one projection's work); by central differences
  //! (projectIntrinsicsJacobianNumerical()) for a camera type whose CameraIntrinsics has no jacobian().
  //! @param J A row for each of (row, col), a column for each intrinsic parameter.
  //! @param x The point in the camera's world frame.
  //! @return False if the point can't be projected (as the camera's projectCheck() says).
  template <CalibratableCamera CameraT>
  bool projectIntrinsicsJacobian(Matrix<double, 2, CameraIntrinsics<CameraT>::size> &J, const CameraT &camera, const Vector<double, 3> &x)
  {
    if constexpr(requires(const CameraT &c, const Vector<double, 3> &Q) { CameraIntrinsics<CameraT>::jacobian(J, c, Q); }) {
      using RealT = typename CameraT::ValueT;
      Vector<RealT, 2> z;
      if(!camera.projectCheck(z, x.template cast<RealT>().eval()))
        return false;
      const Vector<double, 3> Q = camera.R().template cast<double>() * x + camera.t().template cast<double>();
      CameraIntrinsics<CameraT>::jacobian(J, camera, Q);
      return true;
    } else {
      return projectIntrinsicsJacobianNumerical(J, camera, x);
    }
  }

  //! @brief Reprojection error of a point, for fits that move the camera's intrinsics as well as the pose and
  //! perhaps the point. As reprojectionResidual() in Residuals.hh, with one more Jacobian.
  //! @param Jpose If not null, the Jacobian with respect to a step of the pose.
  //! @param Jpoint If not null, the Jacobian with respect to the model point.
  //! @param Jcamera If not null, the Jacobian with respect to a step of the camera's intrinsics.
  //! @return False if the point can't be projected: skip the term.
  template <CalibratableCamera CameraT, typename PoseRealT, typename PointT, typename ImagePointT>
  bool reprojectionResidual(Vector<double, 2> &r,
                            Matrix<double, 2, 6> *Jpose,
                            Matrix<double, 2, 3> *Jpoint,
                            Matrix<double, 2, CameraIntrinsics<CameraT>::size> *Jcamera,
                            const CameraT &camera,
                            const Isometry3<PoseRealT> &pose,
                            const PointT &modelPoint,
                            const ImagePointT &imagePoint)
  {
    if(Jpoint != nullptr) {
      if(!reprojectionResidual(r, Jpose, Jpoint, camera, pose, modelPoint, imagePoint))
        return false;
    } else if(!reprojectionResidual(r, Jpose, camera, pose, modelPoint, imagePoint)) {
      return false;
    }
    if(Jcamera != nullptr) {
      const Vector<double, 3> x = pose.transform(modelPoint.template cast<PoseRealT>().eval()).template cast<double>();
      return projectIntrinsicsJacobian(*Jcamera, camera, x);
    }
    return true;
  }

}// namespace Ravl2
