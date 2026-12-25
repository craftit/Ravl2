//! @file
//! @brief Robust fits built on solveLM() and ransac(): pose refinement, and homographies from point matches.

#pragma once

#include <optional>
#include <random>
#include <span>
#include <vector>
#include "Ravl2/Geometry/FitProjection.hh"
#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/Ransac.hh"
#include "Ravl2/LeastSquares/Residuals.hh"

namespace Ravl2
{
  //! @brief Refine the pose of a model from where its points are seen in an image.
  //! Minimises the reprojection error by Levenberg-Marquardt. Nothing is allocated.
  //!
  //! On nearly flat sets of points the reprojection error has a long shallow valley (a flat object can be
  //! tilted two ways and look almost the same), and the minimum may be far from the start: given the
  //! iterations, the solve follows the valley there. When tracking from the pose of the frame before, either
  //! keep the solve short or write the problem out with solveLM() and add a priorResidual() on the pose, which
  //! says how far it can have moved between frames.
  //! @param pose Takes model points into the camera's world frame: the starting pose, then the refined one.
  //! @param workspace Group 0's kernel and weight apply to the points. covariance() gives the pose's 6 x 6
  //!        covariance afterwards, in the step of Manifold.hh (rotation, then translation).
  //!
  //! @code
  //! LMWorkspace<Isometry3<double>> ws;                     // keep between frames
  //! ws.group(0).kernel = RobustKernel::huber(2.0);
  //! const SolveReport report = refinePose(pose, ws, camera, std::span<const Vector<float, 3>>(model),
  //!                                       std::span<const Point<float, 2>>(image), 0.5);
  //! if(report.usable()) { ... }
  //! @endcode
  //!
  //! @param camera Any pinhole camera.
  //! @param modelPoints The points in the model's frame.
  //! @param imagePoints Where each is seen, (row, col). The same number as modelPoints.
  //! @param sigma The standard deviation of an image point, in pixels.
  //! @return Why the fit stopped; see SolveReport::usable().
  template <typename CameraT, typename ModelPointT, typename ImagePointT, size_t GroupsN>
  SolveReport refinePose(Isometry3<double> &pose,
                         LMWorkspace<Isometry3<double>, GroupsN> &workspace,
                         const CameraT &camera,
                         std::span<const ModelPointT> modelPoints,
                         std::span<const ImagePointT> imagePoints,
                         double sigma = 1.0,
                         const LMOptions &options = LMOptions())
  {
    RavlAssertMsg(modelPoints.size() == imagePoints.size(), "refinePose: one image point for each model point.");
    return solveLM(pose, workspace, options, [&](auto &acc, const Isometry3<double> &T) {
      for(size_t i = 0; i < modelPoints.size(); i++) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> J;
        if(reprojectionResidual(r, acc.wantsJacobian() ? &J : nullptr, camera, T, modelPoints[i], imagePoints[i]))
          acc.add(0, r, J, sigma);
      }
    });
  }

  //! Settings of fitRobust().
  struct RobustFitOptions {
    RansacOptions ransac;//!< inlierThreshold is in the units of the points (pixels).
    //! Applied to the inliers in the final fit; the scale is in the units of the points.
    RobustKernel kernel = RobustKernel::huber(1.0);
    LMOptions refine;
  };

  //! What fitRobust() found besides the model.
  struct RobustFit {
    std::vector<size_t> inliers;//!< Indices of the matches the model was fitted to, in increasing order.
    double rms = 0;//!< Root mean square transfer error over them, in the units of the points.
    SolveReport report;//!< Of the final refinement.
  };

  namespace detail
  {
    //! The plain 3x3 homography of a projection: its scale values folded in.
    template <typename RealT>
    [[nodiscard]] Matrix<double, 3, 3> homographyOf(const Projection<RealT, 2> &proj)
    {
      Matrix<double, 3, 3> H = proj.matrix().template cast<double>();
      H.col(2) *= static_cast<double>(proj.IZ());
      H.row(0) *= static_cast<double>(proj.OZ());
      H.row(1) *= static_cast<double>(proj.OZ());
      return H;
    }
  }// namespace detail

  //! @brief Fit a projection taking the points 'org' to 'newPos' when some of the matches are wrong.
  //!
  //! Finds the largest consistent set of matches with RANSAC over exact four-point fits, then refines the
  //! homography on that set by Levenberg-Marquardt, minimising the transfer error in 'newPos'.
  //!
  //! @code
  //! std::mt19937 rng(1);                       // the result is repeatable for a seed
  //! RobustFitOptions options;
  //! options.ransac.inlierThreshold = 2.0;      // pixels
  //! Projection<float, 2> homography;
  //! if(auto fit = fitRobust(homography, std::span<const Point<float, 2>>(to), std::span<const Point<float, 2>>(from), options, rng))
  //!   SPDLOG_INFO("{} of {} matches agree, rms {} pixels", fit->inliers.size(), from.size(), fit->rms);
  //! @endcode
  //!
  //! @param proj The result. Unchanged on failure.
  //! @param newPos Where each point goes.
  //! @param org The points. The same number as newPos, at least 4.
  //! @param rng A random bit generator, such as std::mt19937; the result is repeatable for a given seed.
  //! @return Nothing if no homography agrees with at least four matches (or options.ransac.minInliers).
  template <typename RealT, std::uniform_random_bit_generator RngT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] std::optional<RobustFit> fitRobust(Projection<RealT, 2> &proj,
                                                   std::span<const Point<RealT, 2>> newPos,
                                                   std::span<const Point<RealT, 2>> org,
                                                   const RobustFitOptions &options,
                                                   RngT &rng)
  {
    RavlAssertMsg(newPos.size() == org.size(), "fitRobust(Projection): point arrays must have the same size.");
    using Matrix3T = Matrix<double, 3, 3>;
    using RowMajor3T = Eigen::Matrix<double, 3, 3, Eigen::RowMajor>;

    auto transferError2 = [&](const Matrix3T &H, size_t i) {
      Vector<double, 2> r;
      const Point<double, 2> from = org[i].template cast<double>();
      const Point<double, 2> to = newPos[i].template cast<double>();
      if(!transferResidual<double>(r, nullptr, H, from, to))
        return std::numeric_limits<double>::infinity();
      return r.squaredNorm();
    };

    RansacOptions ransacOptions = options.ransac;
    ransacOptions.minInliers = std::max<size_t>(ransacOptions.minInliers, 4);
    auto found = ransac<Matrix3T>(
      org.size(), 4, ransacOptions, rng,
      [&](std::span<const size_t> sample) -> std::optional<Matrix3T> {
        std::array<Point<RealT, 2>, 4> from;
        std::array<Point<RealT, 2>, 4> to;
        for(size_t i = 0; i < 4; i++) {
          from[i] = org[sample[i]];
          to[i] = newPos[sample[i]];
        }
        Projection<RealT, 2> exact;
        if(!fit(exact, to, from))
          return std::nullopt;
        const Matrix3T H = detail::homographyOf(exact);
        if(!H.allFinite())
          return std::nullopt;
        return H;
      },
      transferError2);
    if(!found)
      return std::nullopt;

    // Refine on the inliers. The 9 elements, row by row, are held at unit length: 8 degrees of freedom.
    RowMajor3T rows = found->model;
    UnitVector<double, 9> h(Eigen::Map<const Vector<double, 9>>(rows.data()));
    LMWorkspace<UnitVector<double, 9>, 1> workspace;
    workspace.group(0).kernel = options.kernel;
    RobustFit result;
    result.report = solveLM(h, workspace, options.refine, [&](auto &acc, const UnitVector<double, 9> &state) {
      const Matrix3T H = Eigen::Map<const RowMajor3T>(state.vector().data());
      const Matrix<double, 9, 8> basis = acc.wantsJacobian() ? state.tangentBasis() : Matrix<double, 9, 8>::Zero();
      for(const size_t i : found->inliers) {
        Vector<double, 2> r;
        Matrix<double, 2, 9> J;
        const Point<double, 2> from = org[i].template cast<double>();
        const Point<double, 2> to = newPos[i].template cast<double>();
        if(!transferResidual<double>(r, acc.wantsJacobian() ? &J : nullptr, H, from, to))
          continue;
        const Matrix<double, 2, 8> Jstep = acc.wantsJacobian() ? Matrix<double, 2, 8>(J * basis) : Matrix<double, 2, 8>::Zero();
        acc.add(0, r, Jstep);
      }
    });
    if(!result.report.usable())
      return std::nullopt;

    const Matrix3T H = Eigen::Map<const RowMajor3T>(h.vector().data());
    proj = Projection<RealT, 2>(H.template cast<RealT>(), RealT(1), RealT(1));
    result.inliers = std::move(found->inliers);
    result.rms = workspace.groupReport(0).rms();
    return result;
  }

}// namespace Ravl2
