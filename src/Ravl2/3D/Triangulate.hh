//! Triangulating a point from its rays in two or more views.
//!
//! The point is first the one nearest all the rays (least squares in distance), then refined to minimise the
//! error at right angles to each ray, divided by the depth along it: the image error, over the focal length, of
//! a camera looking straight along the ray. (For a ray on a camera's optical axis that is its normalised image
//! error; off the axis the two differ a little.) Given calibrated cameras and pixels, it goes on to minimise
//! the error in pixels, through each camera's own projection. The result says
//! how well the point is fixed: the parallax (the widest angle between two of its rays) and the rms error, and
//! whether it is in front of every view. Points seen with little parallax are poorly fixed in depth: a
//! common rule is to keep those with at least a degree or two.
//!
//! @code
//! // Two cameras from a relative pose (the first at the origin), and a match between their images.
//! const std::array<Isometry3<double>, 2> poses {Isometry3<double>(), E.pose()};
//! const std::array<Vector<double, 3>, 2> rays {ray1, ray2};   // in each camera's frame, e.g. (x, y, 1)
//! if(auto p = triangulate(poses, rays); p && p->inFront && p->parallax > 0.02)
//!   points.push_back(p->point);
//! @endcode
//!
//! Thread safety: the functions keep no state.

#pragma once

#include <cmath>
#include <optional>
#include <span>
#include <vector>
#include "Ravl2/Assert.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/Geometry/Isometry3.hh"

namespace Ravl2
{
  //! A triangulated point, and how well it is fixed.
  struct TriangulatedPoint {
    Point<double, 3> point = Point<double, 3>::Zero();
    //! The widest angle between two of its rays, radians. Depth is poorly fixed when it is small.
    double parallax = 0;
    //! The rms error over the views: for rays, of the error at right angles to each ray over its depth (about
    //! radians); for cameras, in pixels.
    double rms = 0;
    //! In front of every view (its depth along each ray positive).
    bool inFront = false;
  };

  //! @brief Triangulate a point from rays in world coordinates.
  //! @param centres Where each ray starts (each camera's centre).
  //! @param directions Each ray's direction, pointing out of the camera (any length but zero).
  //! @param iterations Gauss-Newton steps refining the point's image error.
  //! @return Nothing for fewer than two rays, or rays all parallel.
  [[nodiscard]] std::optional<TriangulatedPoint> triangulate(std::span<const Point<double, 3>> centres, std::span<const Vector<double, 3>> directions,
                                                             int iterations = 10);

  //! @brief Triangulate a point from rays in each camera's own frame.
  //! @param poses Each camera's pose: world to camera (as EssentialMatrix::pose(), Isometry3 unknowns in
  //!        SparseLM).
  //! @param rays The point's direction in each camera's frame (for a pinhole camera in OpenCV's frame,
  //!        ((x - cx) / fx, (y - cy) / fy, 1)).
  [[nodiscard]] std::optional<TriangulatedPoint> triangulate(std::span<const Isometry3<double>> poses, std::span<const Vector<double, 3>> rays,
                                                             int iterations = 10);

  //! @brief Triangulate a point from pixels in calibrated, posed cameras (any of the PinholeCamera types).
  //! The point found from the rays is refined to the least error in pixels, by each camera's own projection
  //! (distortion included), and the rms is in pixels.
  //! @param cameras The cameras; each holds its pose.
  //! @param pixels Where the point is in each, (row, col).
  //! @tparam CamRealT The cameras' number type (given where CameraT has no ValueT).
  template <typename CameraT, typename RealT, typename CamRealT = typename CameraT::ValueT>
  [[nodiscard]] std::optional<TriangulatedPoint> triangulate(std::span<const CameraT> cameras, std::span<const Point<RealT, 2>> pixels, int iterations = 10)
  {
    RavlAssertMsg(cameras.size() == pixels.size(), "triangulate: {} cameras for {} pixels.", cameras.size(), pixels.size());
    std::vector<Point<double, 3>> centres;
    std::vector<Vector<double, 3>> directions;
    for(size_t i = 0; i < cameras.size(); i++) {
      Vector<CamRealT, 3> direction;
      cameras[i].projectInverseDirection(direction, pixels[i].template cast<CamRealT>().eval());
      centres.push_back(cameras[i].origin().template cast<double>());
      directions.push_back(direction.template cast<double>());
    }
    auto result = triangulate(std::span<const Point<double, 3>>(centres), std::span<const Vector<double, 3>>(directions), iterations);
    if(!result || !result->inFront)
      return result;// Behind a camera: the rms stays that of the rays, and inFront says so.
    const auto n = Eigen::Index(cameras.size());
    // The pixel error and its Jacobian; false if a camera cannot project the point.
    auto pixelError = [&](Eigen::VectorXd &r, Eigen::MatrixXd *J, const Point<double, 3> &x) {
      r.resize(2 * n);
      if(J != nullptr)
        J->resize(2 * n, 3);
      const Vector<CamRealT, 3> xc = x.template cast<CamRealT>();
      for(Eigen::Index i = 0; i < n; i++) {
        const auto &camera = cameras[size_t(i)];
        Vector<CamRealT, 2> z;
        if(!camera.projectCheck(z, xc))
          return false;
        r.template segment<2>(2 * i) = z.template cast<double>() - pixels[size_t(i)].template cast<double>();
        if(J != nullptr) {
          Matrix<CamRealT, 2, 3> Jz;
          camera.projectJacobian(Jz, xc);
          J->template block<2, 3>(2 * i, 0) = Jz.template cast<double>();
        }
      }
      return true;
    };
    Point<double, 3> x = result->point;
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    if(!pixelError(r, &J, x))
      return result;
    double cost = r.squaredNorm();
    for(int iteration = 0; iteration < iterations; iteration++) {
      const Vector<double, 3> step = (J.transpose() * J).ldlt().solve(J.transpose() * r);
      if(!step.allFinite())
        break;
      bool improved = false;
      for(double scale = 1.0; scale > 1e-3; scale *= 0.5) {
        const Point<double, 3> trial = x - scale * step;
        Eigen::VectorXd rt;
        if(pixelError(rt, nullptr, trial) && rt.squaredNorm() < cost) {
          x = trial;
          cost = rt.squaredNorm();
          improved = true;
          break;
        }
      }
      if(!improved || step.norm() <= 1e-12 * (1.0 + x.norm()) || !pixelError(r, &J, x))
        break;
    }
    result->point = x;
    result->rms = std::sqrt(cost / double(n));
    return result;
  }

}// namespace Ravl2
