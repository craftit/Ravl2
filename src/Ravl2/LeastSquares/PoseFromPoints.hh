//! @file
//! @brief A camera's pose from known 3D points and where they are seen in one picture, with wrong matches among
//! them: a three-point minimal solver (P3P) in RANSAC, a robust refit, and a second pose when the points allow
//! two.
//!
//! The minimal solver finds every pose that puts three points on three rays (up to four), following Persson and
//! Nordberg's "Lambda Twist" (ECCV 2018): the three distance equations are quadrics in the distances; a cubic
//! picks a combination of two that is degenerate, which splits into two planes, and each plane gives up to two
//! solutions. Each is polished by Gauss-Newton on the distances, and the pose that carries the three points onto
//! their rays is then found as the turn that best aligns the two triangles.
//!
//! The pose found by RANSAC is refitted to its agreeing matches by solveLM() (reprojection error, Huber kernel),
//! the matches that agree are chosen again, and it is refitted once more. Flat or distant objects often allow two
//! poses that explain the matches nearly equally well (the tilt mirrored about the line of sight): other poses
//! are drawn from the agreeing matches, refitted and scored, and the best one distinct from the first is given
//! with its score (if it scores better, it becomes the answer and the first the alternative). When it explains
//! nearly as many matches the result says so (ambiguous): choosing silently between them gives mirrored tilts.
//!
//! Coordinates: image points are (row, col) pixels. The pose takes model points into the camera's frame as
//! projectInverseDirection() gives it: OpenCV's (x right, y down, z forward) for cameras built the usual way
//! (fromParameters(), PinholeCamera0(f, centre, frame), ...), at the identity pose: x_cam = R X + t. The camera's
//! own pose is ignored, as in startTwoViews().
//!
//! @code
//! std::mt19937 rng(1);
//! const PoseFromPoints found = poseFromPoints(camera, std::span<const Point<float, 2>>(seen),
//!                                             std::span<const Point<double, 3>>(model), PoseFromPointsOptions(), rng);
//! if(found.ok() && !found.ambiguous) {
//!   // found.pose: model to camera; found.inliers: the matches that agree; found.covariance: of the pose's step
//! }
//! @endcode
//!
//! Repeatable: the same generator and seed give the same pose each run (no threads; the samples are drawn with
//! RANSAC's platform-independent arithmetic). Nothing is allocated for each sample.

#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <vector>
#include "Ravl2/Assert.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/LeastSquares/Ransac.hh"

namespace Ravl2
{
  //! A camera's pose as a rotation matrix and translation: x_cam = R X + t. For the solvers' inner loops.
  struct CameraPose {
    Matrix<double, 3, 3> R = Matrix<double, 3, 3>::Identity();
    Vector<double, 3> t = Vector<double, 3>::Zero();

    //! As an Isometry3: x_cam = isometry().transform(X).
    [[nodiscard]] Isometry3<double> isometry() const
    {
      Quaternion<double> q = Quaternion<double>::fromMatrix(R);
      q.normalise();
      return {q, t};
    }
    //! From an Isometry3.
    [[nodiscard]] static CameraPose from(const Isometry3<double> &pose)
    {
      return {pose.rotation().toMatrix(), pose.translation()};
    }
  };

  //! @brief Every pose that puts three model points on three rays from the camera's centre (P3P): up to four.
  //! @param rays The direction of each point from the camera, in its frame (need not be unit length).
  //! @param points The model points, matched by index.
  //! @return None if the points are in a line or two rays are the same.
  [[nodiscard]] RansacCandidates<CameraPose, 4> solveP3P(const std::array<Vector<double, 3>, 3> &rays, const std::array<Vector<double, 3>, 3> &points);

  //! Settings of poseFromPoints().
  struct PoseFromPointsOptions {
    double sigma = 1.0;//!< The standard deviation of an image point, pixels.
    //! RANSAC. inlierThreshold is in pixels; 0 means sqrt(5.99) sigma (95% of good matches).
    RansacOptions ransac {.maxIterations = 1000, .inlierThreshold = 0.0, .confidence = 0.999, .minInliers = 0};
    size_t minInliers = 6;//!< Fewer agreeing matches than this: no pose.
    //! Look for a second pose (flat or distant objects).
    bool findAlternative = true;
    //! Samples drawn from the agreeing matches to look for it.
    size_t alternativeSamples = 40;
    //! A second pose that explains more than this share of the first's agreeing matches makes the result
    //! ambiguous. Poses within 2 degrees of turn and 2% of the distance to the model count as one.
    double ambiguity = 0.75;
  };

  //! Why poseFromPoints() did or did not give a pose.
  enum class PoseFromPointsStatus : uint8_t
  {
    Ok,
    TooFewMatches,//!< Fewer than four usable matches.
    NoPose//!< No pose agreed with minInliers matches.
  };

  //! A second pose the matches allow, as poseFromPoints() scores it.
  struct AlternativePose {
    Isometry3<double> pose;
    size_t inliers = 0;//!< How many matches agree with it.
    double score = 0;//!< Its score over all matches, as PoseFromPoints::score.
  };

  //! What poseFromPoints() found.
  struct PoseFromPoints {
    PoseFromPointsStatus status = PoseFromPointsStatus::TooFewMatches;
    Isometry3<double> pose;//!< Model points to the camera's frame: x_cam = pose.transform(X).
    std::vector<size_t> inliers;//!< The matches that agree with it, in increasing order.
    //! The robust score over all matches: the sum of min(error^2, threshold^2), pixels^2. Lower is better.
    double score = 0;
    double rmsError = 0;//!< Of the agreeing matches, pixels.
    //! The covariance of the pose's step (rotation then translation, as Manifold<Isometry3>), from the refit with
    //! the agreeing matches at sigma. Empty if they leave a direction free.
    std::optional<Matrix<double, 6, 6>> covariance;
    //! The refit's weaklyConstrained(1e-6): some direction of the pose is hardly fixed by the matches.
    bool weaklyConstrained = false;
    //! Another pose explains nearly as many matches (more than ambiguity's share): check it against more
    //! information (another view, a prior, gravity).
    bool ambiguous = false;
    std::optional<AlternativePose> alternative;//!< The best distinct second pose found, ambiguous or not.
    size_t iterations = 0;//!< RANSAC's samples.

    [[nodiscard]] bool ok() const
    {
      return status == PoseFromPointsStatus::Ok;
    }
  };

  namespace detail
  {
    //! The squared reprojection error of a model point, in normalised units; infinite behind the camera.
    [[nodiscard]] inline double poseError2(const CameraPose &pose, const Point<double, 2> &seen, const Point<double, 3> &point)
    {
      const Vector<double, 3> x = pose.R * point + pose.t;
      if(!(x[2] > 0))
        return std::numeric_limits<double>::infinity();
      const double inv = 1.0 / x[2];
      const double dx = x[0] * inv - seen[0];
      const double dy = x[1] * inv - seen[1];
      return dx * dx + dy * dy;
    }

    //! Score a pose over all matches: (sum of min(e^2, t^2), count under t^2), normalised units.
    [[nodiscard]] std::pair<double, size_t> scorePose(const CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points,
                                                      double threshold2);

    //! The matches within the threshold of a pose, in increasing order.
    [[nodiscard]] std::vector<size_t> poseInliers(const CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points,
                                                  double threshold2);

    //! Refit a pose to the matches given (Huber kernel at 'sigma' standard deviations), filling the covariance and
    //! the weakness of the result.
    void refitPose(CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, std::span<const size_t> use, double sigma,
                    PoseFromPoints *result);

    //! Are two poses the same, up to noise? Within 2 degrees of turn and 2% of the distance to the model.
    [[nodiscard]] bool samePose(const CameraPose &a, const CameraPose &b, const Vector<double, 3> &modelCentre);

    //! Refit, choose the agreeing matches again and refit once more; then fill the result.
    void finishPose(PoseFromPoints &result, CameraPose pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, double sigma,
                    double threshold2);

    //! Pick the best of the candidate second poses: each refitted to its own agreeing matches, scored, and kept
    //! if still distinct from the first. If it scores better than the first, the two change places.
    void chooseAlternative(PoseFromPoints &result, std::span<const CameraPose> candidates, std::span<const Point<double, 2>> seen,
                           std::span<const Point<double, 3>> points, double sigma, double threshold2, const PoseFromPointsOptions &options);
  }// namespace detail

  //! @brief A camera's pose from model points and where they are seen, as normalised image coordinates (x / z,
  //! y / z of each ray, not pixels) and the focal length that turns pixel errors into them.
  template <std::uniform_random_bit_generator RngT>
  [[nodiscard]] PoseFromPoints poseFromPoints(std::span<const Point<double, 2>> seen, double focal, std::span<const Point<double, 3>> points,
                                              const PoseFromPointsOptions &options, RngT &rng)
  {
    RavlAssertMsg(seen.size() == points.size(), "poseFromPoints: {} image points for {} model points.", seen.size(), points.size());
    PoseFromPoints result;
    const size_t n = seen.size();
    if(n < 4)
      return result;
    const double sigma = options.sigma / focal;
    const double thresholdPixels = options.ransac.inlierThreshold > 0 ? options.ransac.inlierThreshold : std::sqrt(5.991) * options.sigma;
    const double threshold = thresholdPixels / focal;
    const double threshold2 = threshold * threshold;
    RansacOptions ransacOptions = options.ransac;
    ransacOptions.inlierThreshold = threshold;
    ransacOptions.minInliers = std::max(options.minInliers, ransacOptions.minInliers);

    auto fit = [&](std::span<const size_t> sample) {
      std::array<Vector<double, 3>, 3> rays;
      std::array<Vector<double, 3>, 3> model;
      for(size_t i = 0; i < 3; i++) {
        rays[i] = Vector<double, 3>(seen[sample[i]][0], seen[sample[i]][1], 1.0);
        model[i] = points[sample[i]];
      }
      return solveP3P(rays, model);
    };
    const auto found = ransac<CameraPose>(n, 3, ransacOptions, rng, fit,
                                          [&](const CameraPose &pose, size_t i) { return detail::poseError2(pose, seen[i], points[i]); });
    result.status = PoseFromPointsStatus::NoPose;
    if(!found)
      return result;
    result.iterations = found->iterations;
    detail::finishPose(result, found->model, seen, points, sigma, threshold2);
    if(result.inliers.size() < ransacOptions.minInliers) {
      result.status = PoseFromPointsStatus::NoPose;
      return result;
    }
    result.status = PoseFromPointsStatus::Ok;

    if(options.findAlternative && result.inliers.size() >= 3) {
      // The other poses that samples of the agreeing matches allow, distinct from the first and each other.
      const CameraPose first = CameraPose::from(result.pose);
      Vector<double, 3> centre = Vector<double, 3>::Zero();
      for(size_t i : result.inliers)
        centre += points[i];
      centre /= double(result.inliers.size());
      std::array<CameraPose, 8> candidates;
      size_t candidateCount = 0;
      const size_t m = result.inliers.size();
      std::array<size_t, 3> pick {};
      for(size_t s = 0; s < options.alternativeSamples; s++) {
        // Three distinct agreeing matches.
        for(size_t k = 0; k < 3; k++) {
          bool repeat = true;
          while(repeat) {
            pick[k] = result.inliers[(rng() - RngT::min()) % m];
            repeat = false;
            for(size_t j = 0; j < k; j++)
              repeat = repeat || pick[j] == pick[k];
          }
        }
        const auto poses = fit(std::span<const size_t>(pick));
        for(size_t c = 0; c < poses.count; c++) {
          const CameraPose &pose = poses.models[c];
          bool known = detail::samePose(pose, first, centre);
          for(size_t k = 0; k < candidateCount && !known; k++)
            known = detail::samePose(pose, candidates[k], centre);
          if(!known && candidateCount < candidates.size())
            candidates[candidateCount++] = pose;
        }
      }
      detail::chooseAlternative(result, std::span<const CameraPose>(candidates.data(), candidateCount), seen, points, sigma, threshold2, options);
      // Back to pixels.
      if(result.alternative)
        result.alternative->score *= focal * focal;
    }
    result.score *= focal * focal;
    result.rmsError *= focal;
    return result;
  }

  //! @brief A camera's pose from model points and where they are seen, for a calibrated camera (any of the
  //! PinholeCamera types; distortion is removed). The camera's own pose is ignored: the pose found takes the
  //! model into the camera's own frame. Matches whose ray points backwards or isn't finite are left out (none
  //! do with today's camera models); inliers index the matches given.
  //! @param seen Where each point is in the image, (row, col) pixels.
  //! @param points The model points, matched by index.
  template <typename CameraT, typename RealT, typename PointRealT, std::uniform_random_bit_generator RngT>
    requires std::is_floating_point_v<RealT> && std::is_floating_point_v<PointRealT>
  [[nodiscard]] PoseFromPoints poseFromPoints(const CameraT &camera, std::span<const Point<RealT, 2>> seen, std::span<const Point<PointRealT, 3>> points,
                                              const PoseFromPointsOptions &options, RngT &rng)
  {
    RavlAssertMsg(seen.size() == points.size(), "poseFromPoints: {} image points for {} model points.", seen.size(), points.size());
    using CamRealT = typename CameraT::ValueT;
    std::vector<Point<double, 2>> normalised;
    std::vector<Point<double, 3>> model;
    std::vector<size_t> used;
    normalised.reserve(seen.size());
    model.reserve(seen.size());
    used.reserve(seen.size());
    for(size_t i = 0; i < seen.size(); i++) {
      Vector<CamRealT, 3> direction;
      camera.projectInverseDirection(direction, seen[i].template cast<CamRealT>().eval());
      const Vector<double, 3> ray = (camera.extrinsicRotation() * direction).template cast<double>();
      const Point<double, 3> point = points[i].template cast<double>();
      if(!(ray[2] > 0) || !ray.allFinite() || !point.allFinite())
        continue;
      normalised.emplace_back(ray[0] / ray[2], ray[1] / ray[2]);
      model.push_back(point);
      used.push_back(i);
    }
    const double focal = 0.5 * (double(camera.fx()) + double(camera.fy()));
    PoseFromPoints result = poseFromPoints(std::span<const Point<double, 2>>(normalised), focal, std::span<const Point<double, 3>>(model), options, rng);
    for(size_t &i : result.inliers)
      i = used[i];
    return result;
  }

}// namespace Ravl2
