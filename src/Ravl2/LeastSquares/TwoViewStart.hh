//! @file
//! @brief Starting a reconstruction from two views of calibrated cameras: the motion between them and the first
//! points, whether the scene is a general one or nearly a plane.
//!
//! Both an essential matrix (five points, any scene) and a homography (a plane, or a camera that only turned) are
//! fitted with RANSAC, and each is scored over every match by how many it explains and how well. A scene that is
//! nearly a plane (a box face filling the picture) is better served by the homography: the essential matrix of a
//! plane is poorly fixed, and with little parallax it is fitted to the noise. The homography is chosen when its
//! share of the two scores is above TwoViewStartOptions::homographyShare (ORB-SLAM's rule and its 0.45; Mur-Artal
//! et al., "ORB-SLAM: a Versatile and Accurate Monocular SLAM System", 2015).
//!
//! A homography gives up to eight motions (Faugeras' decomposition); the matches are triangulated under each, and
//! the one with the most points in front of both cameras and close to their matches is taken. Two views of a
//! plane are often truly ambiguous: two motions explain them equally well. The result then says so (ambiguous)
//! and gives the other motion, for a third view to decide. If no motion of the homography puts the points in
//! front, the essential matrix is used instead.
//!
//! Coordinates: image points are (row, col) pixels. The motion and the points are in the cameras' frames as
//! projectInverseDirection() gives them: OpenCV's (x right, y down, z forward) for cameras built the usual way
//! (fromParameters(), PinholeCamera0(f, centre, frame), ...), at the identity pose. The translation has length 1:
//! two views cannot tell the scale.
//!
//! @code
//! std::mt19937 rng(1);
//! const TwoViewStart start = startTwoViews(camera, std::span<const Point<float, 2>>(second), camera,
//!                                          std::span<const Point<float, 2>>(first), TwoViewStartOptions(), rng);
//! if(start.ok() && !start.ambiguous) {
//!   // start.pose: first camera's frame to the second's; start.points: in the first camera's frame.
//! }
//! @endcode

#pragma once

#include <algorithm>
#include <array>
#include <optional>
#include <random>
#include <span>
#include <vector>
#include "Ravl2/3D/Triangulate.hh"
#include "Ravl2/LeastSquares/EssentialMatrix.hh"
#include "Ravl2/LeastSquares/FitRobust.hh"

namespace Ravl2
{
  //! Settings of startTwoViews().
  struct TwoViewStartOptions {
    double sigma = 1.0;//!< The standard deviation of an image point, pixels.
    //! RANSAC for both models. inlierThreshold is in pixels; 0 means sqrt(5.99) sigma (95% of good matches).
    RansacOptions ransac {.maxIterations = 500, .inlierThreshold = 0.0, .confidence = 0.999, .minInliers = 0};
    //! Choose the homography when its share of the two models' scores is above this.
    double homographyShare = 0.45;
    //! Points must be seen with at least this parallax (radians) to fix depth...
    double minParallax = 1.0 * 3.14159265358979323846 / 180.0;
    //! ...and at least this many of them, or the views are too close: wait for the camera to move further.
    size_t minPoints = 30;
    //! A homography's second-best motion that has more than this share of the best's good points makes the
    //! result ambiguous. Motions within 3 degrees of turn, and 10 of translation and normal, count as one.
    double ambiguity = 0.75;
  };

  //! Which model startTwoViews() chose.
  enum class TwoViewModel : uint8_t
  {
    Essential,
    Homography
  };

  //! Why startTwoViews() did or did not give a start.
  enum class TwoViewStatus : uint8_t
  {
    Ok,
    TooFewMatches,//!< Fewer than eight.
    NoModel,//!< Neither model agreed with enough matches.
    NoMotion,//!< Neither model gave a motion that puts the matches in front of both cameras.
    //! Fewer than minPoints points seen with minParallax: the views are too close together, or the camera only
    //! turned. Wait for the camera to move further.
    TooLittleParallax
  };

  //! A motion that a homography allows, and the plane it implies.
  struct HomographyMotion {
    Isometry3<double> pose;//!< First camera's frame to the second's; the translation has length 1.
    //! The plane's unit normal in the first camera's frame, pointing away from the camera: n . X = d > 0 for the
    //! plane's points X.
    Vector<double, 3> normal = Vector<double, 3>::Zero();
  };

  //! What startTwoViews() found.
  struct TwoViewStart {
    TwoViewStatus status = TwoViewStatus::TooFewMatches;
    TwoViewModel model = TwoViewModel::Essential;
    Isometry3<double> pose;//!< First camera's frame to the second's; the translation has length 1.
    //! For a homography: the plane's normal in the first camera's frame, pointing away from it (n . X > 0 on the
    //! plane).
    Vector<double, 3> planeNormal = Vector<double, 3>::Zero();
    //! For a homography: another motion explained the matches nearly as well. Check both against a third view.
    bool ambiguous = false;
    std::optional<HomographyMotion> alternative;//!< That other motion, when ambiguous.
    std::vector<size_t> inliers;//!< The matches the chosen model agrees with, in increasing order.
    //! The points triangulated from the inliers that are in front of both cameras and close to their matches, in
    //! the first camera's frame; pointMatch says which match each came from, pointParallax its parallax.
    std::vector<Point<double, 3>> points;
    std::vector<size_t> pointMatch;
    std::vector<double> pointParallax;
    double medianParallax = 0;//!< Of those points, radians.
    double essentialScore = 0;//!< Each model's score over all matches (higher is better).
    double homographyScore = 0;

    [[nodiscard]] bool ok() const
    {
      return status == TwoViewStatus::Ok;
    }
  };

  //! @brief The motions a homography between normalised image points allows: x2 ~ H x1 with H = R + t n^T / d.
  //! Up to eight (Faugeras' method); none when two of H's singular values are (nearly) equal: a camera that only
  //! turned, or a degenerate H.
  [[nodiscard]] std::vector<HomographyMotion> decomposeHomography(const Matrix<double, 3, 3> &H);

  namespace detail
  {
    //! Score each model over all matches (normalised points), as ORB-SLAM does: each image's squared error over
    //! sigma^2 is counted if under the 95% chi-square bound, by how far under it is.
    [[nodiscard]] double homographyScore(const Matrix<double, 3, 3> &H, std::span<const Point<double, 2>> second, std::span<const Point<double, 2>> first,
                                         double sigma2, double sigma1);
    [[nodiscard]] double essentialScore(const Matrix<double, 3, 3> &E, std::span<const Point<double, 2>> second, std::span<const Point<double, 2>> first,
                                        double sigma2, double sigma1);
    //! Triangulate the inliers under a motion and fill the result's points. Returns the number that are good.
    size_t triangulateStart(TwoViewStart &start, const Isometry3<double> &pose, std::span<const Point<double, 2>> second,
                            std::span<const Point<double, 2>> first, std::span<const size_t> inliers, double maxError2, double maxError1);
    //! Are two of a homography's motions the same, up to noise?
    [[nodiscard]] bool sameHomographyMotion(const HomographyMotion &a, const HomographyMotion &b);
    //! Pick among a homography's motions and fill the result.
    void chooseHomographyMotion(TwoViewStart &start, const Matrix<double, 3, 3> &H, std::span<const Point<double, 2>> second,
                                std::span<const Point<double, 2>> first, double maxError2, double maxError1, const TwoViewStartOptions &options);
  }// namespace detail

  //! @brief Start from two views, given points as normalised image coordinates (x / z, y / z of each ray, not
  //! pixels) and each camera's focal length to turn pixel errors into them.
  template <std::uniform_random_bit_generator RngT>
  [[nodiscard]] TwoViewStart startTwoViews(std::span<const Point<double, 2>> second, double focal2, std::span<const Point<double, 2>> first, double focal1,
                                           const TwoViewStartOptions &options, RngT &rng)
  {
    RavlAssertMsg(second.size() == first.size(), "startTwoViews: {} points in the second view for {} in the first.", second.size(), first.size());
    TwoViewStart start;
    const size_t n = first.size();
    if(n < 8)
      return start;
    const double sigma2 = options.sigma / focal2;
    const double sigma1 = options.sigma / focal1;
    const double thresholdPixels = options.ransac.inlierThreshold > 0 ? options.ransac.inlierThreshold : std::sqrt(5.991) * options.sigma;

    // The essential matrix, from rays.
    std::vector<Vector<double, 3>> rays2;
    std::vector<Vector<double, 3>> rays1;
    for(size_t i = 0; i < n; i++) {
      rays2.emplace_back(second[i][0], second[i][1], 1.0);
      rays1.emplace_back(first[i][0], first[i][1], 1.0);
    }
    const double focal = 0.5 * (focal1 + focal2);
    RobustFitOptions essentialOptions;
    essentialOptions.ransac = options.ransac;
    essentialOptions.ransac.inlierThreshold = thresholdPixels / focal;
    essentialOptions.kernel = RobustKernel::huber(options.sigma / focal);
    EssentialMatrix<double> E;
    const auto essentialFit = fitRobust(E, std::span<const Vector<double, 3>>(rays2), std::span<const Vector<double, 3>>(rays1), essentialOptions, rng);

    // The homography, in normalised coordinates, its error measured in the second image.
    RobustFitOptions homographyOptions;
    homographyOptions.ransac = options.ransac;
    homographyOptions.ransac.inlierThreshold = thresholdPixels / focal2;
    homographyOptions.kernel = RobustKernel::huber(sigma2);
    Projection<double, 2> projection;
    const auto homographyFit = fitRobust(projection, second, first, homographyOptions, rng);
    const Matrix<double, 3, 3> H = homographyFit ? detail::homographyOf(projection) : Matrix<double, 3, 3>::Identity();

    if(essentialFit)
      start.essentialScore = detail::essentialScore(E.matrix(), second, first, sigma2, sigma1);
    if(homographyFit)
      start.homographyScore = detail::homographyScore(H, second, first, sigma2, sigma1);
    if(!essentialFit && !homographyFit) {
      start.status = TwoViewStatus::NoModel;
      return start;
    }
    const double total = start.essentialScore + start.homographyScore;
    const bool useHomography = homographyFit && (!essentialFit || (total > 0 && start.homographyScore / total > options.homographyShare));
    const double maxError2 = std::sqrt(5.991) * sigma2;
    const double maxError1 = std::sqrt(5.991) * sigma1;
    if(useHomography) {
      start.model = TwoViewModel::Homography;
      start.inliers = homographyFit->inliers;
      detail::chooseHomographyMotion(start, H, second, first, maxError2, maxError1, options);
      if(start.status == TwoViewStatus::NoMotion) {
        if(!essentialFit)
          return start;
        // No motion of the homography puts the points in front: the essential matrix may.
        TwoViewStart fresh;
        fresh.essentialScore = start.essentialScore;
        fresh.homographyScore = start.homographyScore;
        start = std::move(fresh);
      }
    }
    if(start.model == TwoViewModel::Essential) {
      start.inliers = essentialFit->inliers;
      start.pose = E.pose();
      detail::triangulateStart(start, start.pose, second, first, start.inliers, maxError2, maxError1);
      if(start.points.empty()) {
        start.status = TwoViewStatus::NoMotion;
        return start;
      }
    }
    const auto wide = size_t(std::count_if(start.pointParallax.begin(), start.pointParallax.end(), [&](double p) { return p >= options.minParallax; }));
    start.status = wide >= options.minPoints ? TwoViewStatus::Ok : TwoViewStatus::TooLittleParallax;
    return start;
  }

  //! @brief Start from two views of calibrated cameras (any of the PinholeCamera types; distortion is removed).
  //! Each camera's pose is ignored: its rays are taken in its own frame, and the motion between the frames is found.
  //! Matches whose ray points backwards or isn't finite in either view are left out (none do with today's camera
  //! models); inliers and pointMatch index the matches given.
  //! @param camera2 The second view's camera.
  //! @param second Where each point is in the second image, (row, col) pixels.
  //! @param first Where each is in the first, matched by index.
  template <typename Camera2T, typename Camera1T, typename RealT, std::uniform_random_bit_generator RngT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] TwoViewStart startTwoViews(const Camera2T &camera2, std::span<const Point<RealT, 2>> second, const Camera1T &camera1,
                                           std::span<const Point<RealT, 2>> first, const TwoViewStartOptions &options, RngT &rng)
  {
    RavlAssertMsg(second.size() == first.size(), "startTwoViews: {} points in the second view for {} in the first.", second.size(), first.size());
    // Each ray in its camera's own frame (projectInverseDirection() gives it in the world's).
    auto rayOf = [](const auto &camera, const Point<RealT, 2> &p) {
      using CamRealT = typename std::decay_t<decltype(camera)>::ValueT;
      Vector<CamRealT, 3> ray;
      camera.projectInverseDirection(ray, p.template cast<CamRealT>().eval());
      return Vector<double, 3>((camera.extrinsicRotation() * ray).template cast<double>());
    };
    std::vector<Point<double, 2>> second2;
    std::vector<Point<double, 2>> first1;
    std::vector<size_t> used;// the match each kept one came from
    for(size_t i = 0; i < first.size(); i++) {
      const Vector<double, 3> ray2 = rayOf(camera2, second[i]);
      const Vector<double, 3> ray1 = rayOf(camera1, first[i]);
      if(!(ray2[2] > 0) || !(ray1[2] > 0) || !ray2.allFinite() || !ray1.allFinite())
        continue;
      second2.emplace_back(ray2[0] / ray2[2], ray2[1] / ray2[2]);
      first1.emplace_back(ray1[0] / ray1[2], ray1[1] / ray1[2]);
      used.push_back(i);
    }
    const double focal2 = 0.5 * (double(camera2.fx()) + double(camera2.fy()));
    const double focal1 = 0.5 * (double(camera1.fx()) + double(camera1.fy()));
    TwoViewStart start = startTwoViews(std::span<const Point<double, 2>>(second2), focal2, std::span<const Point<double, 2>>(first1), focal1, options, rng);
    for(size_t &i : start.inliers)
      i = used[i];
    for(size_t &i : start.pointMatch)
      i = used[i];
    return start;
  }

}// namespace Ravl2
