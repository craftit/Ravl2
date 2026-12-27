//! @file
//! @brief A start from many views of a small or distant object: the cameras' poses and the points, up to scale,
//! from points followed over 4 to 15 or so views, some of them wrong, with gaps.
//!
//! Two views of an object that fills a small part of the picture can't fix the turn between them: a turn tens of
//! degrees out, with the depths stretched to match, explains the matches almost as well (the bas-relief
//! ambiguity). Several views that turn round the object fix it, all but for one choice: the object and its
//! mirror image in depth (the depth-reversed twin, the Necker reversal) explain the pictures equally well but for
//! perspective. So the start works as follows.
//!
//! 1. The core: a set of views (at least four) with many tracks seen in all of them, scored by tracks times the
//!    square root of views (a core of many views with few tracks gives too few right tracks to factorise).
//! 2. On the core, an affine camera model (each view a 2 x 4 projection): the tracks' image coordinates then lie
//!    in a space of four dimensions. Samples of four tracks give the space; the one with the least median error
//!    wins, and tracks far from it are left out (the threshold comes from that median, since the affine model
//!    differs from the pictures by the perspective too). This is RANSAC with a least median score.
//! 3. The affine factorisation of the remaining tracks (Tomasi and Kanade, 1992), made metric for scaled
//!    orthographic cameras: the rows of each view's projection of equal length and at right angles. That gives
//!    each view's turn and the points, and their depth-reversed twin.
//! 4. Each twin is refined with perspective (bundle adjustment with SparseLM, a Huber kernel), the observations
//!    within the threshold of it chosen again, and refined once more. A core over a short arc fixes its depths
//!    poorly (the bas-relief ambiguity again), and views posed from a shape with the wrong depths come out turned
//!    wrongly the further they are from the core. With options.coreRelief the refined core's depths are also
//!    scaled by each of options.reliefScales, and each of those continued as below too.
//! 5. Views outside the core are posed from the points (poseFromPoints()), and tracks outside it triangulated
//!    from the views they are seen in; then all are refined together, the observations chosen again, and refined.
//! 6. The twin with the lower robust score (the sum over every observation of min(error^2, threshold^2)) is the
//!    answer. They count as told apart when the other's score is higher by options.twinMargin sigma^2.
//!
//! Coordinates: image points are (row, col) pixels for the camera overload, normalised (x / z, y / z of each ray,
//! OpenCV's frame: x right, y down, z forward) for the other. The poses take the world into each camera's frame
//! (x_cam = R X + t). The world is the first posed view's camera frame, and the scale puts the points' centre at
//! a distance of 1 from it.
//!
//! @code
//! std::vector<TrackPoint> seen;          // {view, track, (row, col)} for each sighting
//! std::mt19937 rng(1);
//! const ManyViewStart start = startManyViews(camera, std::span<const TrackPoint>(seen), ManyViewOptions(), rng);
//! if(start.ok() && start.toldApart) {
//!   // start.poses[view], start.points[track]: empty where a view or track couldn't be placed
//! }
//! @endcode
//!
//! Repeatable: the same generator and seed give the same result (one draw from it seeds the sampling).

#pragma once

#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <vector>
#include "Ravl2/Assert.hh"
#include "Ravl2/Geometry/Isometry3.hh"

namespace Ravl2
{
  //! A point seen in a view: one sighting of a track.
  struct TrackPoint {
    size_t view = 0;
    size_t track = 0;
    //! Where it was seen: (row, col) pixels for startManyViews() with a camera; normalised (x / z, y / z) for the
    //! one with a focal length.
    Point<double, 2> seen = Point<double, 2>::Zero();
  };

  //! Settings of startManyViews().
  struct ManyViewOptions {
    double sigma = 1.0;//!< The standard deviation of an image point, pixels.
    double inlierThreshold = 0.0;//!< An observation's error to count as agreeing, pixels; 0 means sqrt(5.99) sigma.
    size_t minTrackViews = 3;//!< Tracks seen in fewer views are left out.
    size_t minCoreViews = 4;//!< The fewest views of the core.
    size_t minCoreTracks = 12;//!< The fewest tracks seen in all of the core's views.
    size_t samples = 500;//!< Samples of four tracks for each core's affine model.
    size_t starts = 3;//!< Cores to start from (each gives the two twins); the best result over all is kept.
    //! Then starts along the bas-relief family about the best: its depths along the first, middle and last views'
    //! lines of sight scaled by each of these (negative reverses them).
    std::vector<double> reliefScales {-1.5, -1.0, -0.6, 0.6, 1.6, 2.5};
    //! Also start from each refined core with its depths (along its middle view's line of sight) scaled by each
    //! of reliefScales. Off by default: on EnkiVision's real tracks it changed nothing (the tracks, not the
    //! search, limit those) at 2.2 to 3 times the time. In simulation (10 views over 50 degrees, 30% wrong tracks)
    //! it took wrong answers from 2% to under 1%: worth trying where the search misses (the truth's minimum, or
    //! the reference poses, score better than the answer).
    bool coreRelief = false;
    //! The difference between the twins' robust scores, in sigma^2, to count them as told apart.
    double twinMargin = 20.0;
    //! Solutions whose views' turns differ by less than this (degrees) count as the same.
    double twinAngle = 10.0;
    int iterations = 50;//!< The most iterations of each bundle adjustment.
    //! The caller's view and track counts, to size the result's poses and points by: views and tracks numbered
    //! past every sighting then have entries, empty. 0 (the default): one past the largest number in the
    //! sightings. A count below a number in the sightings throws std::invalid_argument.
    size_t views = 0;
    size_t tracks = 0;
  };

  //! Why startManyViews() did or did not give a start.
  enum class ManyViewStatus : uint8_t
  {
    Ok,
    TooFewViews,//!< No core of minCoreViews views with minCoreTracks tracks seen in all.
    NoModel//!< The affine model or its metric upgrade failed (the views hardly turn, or most tracks are wrong).
  };

  //! What startManyViews() found.
  struct ManyViewStart {
    ManyViewStatus status = ManyViewStatus::TooFewViews;
    //! Each view's pose, world to camera, by view number; empty for a view that couldn't be posed. Sized by
    //! ManyViewOptions::views if given, else one past the largest view number in the sightings given (a view
    //! numbered higher was never seen, and has no entry).
    std::vector<std::optional<Isometry3<double>>> poses;
    //! Each track's point, by track number; empty for a track that couldn't be placed. Sized by
    //! ManyViewOptions::tracks if given, else one past the largest track number in the sightings given: give the
    //! count, or check the size, before indexing by tracks of your own.
    std::vector<std::optional<Point<double, 3>>> points;
    std::vector<bool> inliers;//!< For each sighting given: does it agree with the answer?
    double rmsError = 0;//!< Of the agreeing sightings, pixels.
    double score = 0;//!< The robust score over every sighting: sum of min(error^2, threshold^2), pixels^2.
    //! The depth-reversed twin, refined as the answer was: its poses and its score.
    std::vector<std::optional<Isometry3<double>>> twinPoses;
    double twinScore = 0;
    //! The twin's score is higher by more than options.twinMargin sigma^2: the answer is the better of two
    //! clearly different fits. When false, perspective can't tell them apart: check with more information. When
    //! true it says only that: tracks with errors of a pixel or two that are systematic (distortion, rolling
    //! shutter, drifting features) can fit a wrong turn better (see the ReadMe's measurements on real tracks).
    bool toldApart = false;
    size_t coreViews = 0;//!< Views in the core.
    size_t coreTracks = 0;//!< Tracks seen in all of the core's views (before wrong ones were left out).

    [[nodiscard]] bool ok() const
    {
      return status == ManyViewStatus::Ok;
    }
  };

  namespace detail
  {
    [[nodiscard]] ManyViewStart startManyViews(std::span<const TrackPoint> normalised, double focal, const ManyViewOptions &options, uint64_t seed);
    //! Throws std::invalid_argument if a sighting's view or track is outside ManyViewOptions::views or tracks.
    void checkCounts(std::span<const TrackPoint> seen, const ManyViewOptions &options);
  }

  //! @brief A start from many views, from normalised image points (x / z, y / z) and the focal length that turns
  //! pixel errors into them.
  template <std::uniform_random_bit_generator RngT>
  [[nodiscard]] ManyViewStart startManyViews(std::span<const TrackPoint> normalised, double focal, const ManyViewOptions &options, RngT &rng)
  {
    return detail::startManyViews(normalised, focal, options, uint64_t(rng()));
  }

  //! @brief A start from many views of a calibrated camera (any of the PinholeCamera types; distortion is
  //! removed). The camera's own pose is ignored.
  //! @param seen Each sighting, (row, col) pixels.
  template <typename CameraT, std::uniform_random_bit_generator RngT>
  [[nodiscard]] ManyViewStart startManyViews(const CameraT &camera, std::span<const TrackPoint> seen, const ManyViewOptions &options, RngT &rng)
  {
    using CamRealT = typename CameraT::ValueT;
    detail::checkCounts(seen, options);// Before any sighting is left out.
    std::vector<TrackPoint> normalised;
    std::vector<size_t> used;
    normalised.reserve(seen.size());
    used.reserve(seen.size());
    for(size_t i = 0; i < seen.size(); i++) {
      Vector<CamRealT, 3> direction;
      camera.projectInverseDirection(direction, seen[i].seen.template cast<CamRealT>().eval());
      const Vector<double, 3> ray = (camera.extrinsicRotation() * direction).template cast<double>();
      if(!(ray[2] > 0) || !ray.allFinite())
        continue;
      normalised.push_back({seen[i].view, seen[i].track, Point<double, 2>(ray[0] / ray[2], ray[1] / ray[2])});
      used.push_back(i);
    }
    const double focal = 0.5 * (double(camera.fx()) + double(camera.fy()));
    ManyViewStart result = startManyViews(std::span<const TrackPoint>(normalised), focal, options, rng);
    std::vector<bool> inliers(seen.size(), false);
    for(size_t k = 0; k < used.size() && k < result.inliers.size(); k++)
      inliers[used[k]] = result.inliers[k];
    result.inliers = std::move(inliers);
    return result;
  }

}// namespace Ravl2
