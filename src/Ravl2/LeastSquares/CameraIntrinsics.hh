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
  //! Specialise it to calibrate a camera type of your own: `size`, `get(camera)` and `set(camera, values)`.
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
  };

  template <typename RealT>
  struct CameraIntrinsics<PinholeCameraFisheye<RealT>> : detail::CoefficientIntrinsics<PinholeCameraFisheye<RealT>, RealT, 4> {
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
  };

  //! @brief The Jacobian of a projected point with respect to a step of the camera's intrinsics.
  //! Worked out by central differences, so it costs two projections for each parameter: meant for
  //! calibration, not for tracking.
  //! @param J A row for each of (row, col), a column for each intrinsic parameter.
  //! @param x The point in the camera's world frame.
  //! @return False if the point can't be projected.
  template <CalibratableCamera CameraT>
  bool projectIntrinsicsJacobian(Matrix<double, 2, CameraIntrinsics<CameraT>::size> &J, const CameraT &camera, const Vector<double, 3> &x)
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
