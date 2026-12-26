// A camera's pose from known 3D points (LeastSquares/PoseFromPoints.hh).

#include <cmath>
#include <numbers>
#include <random>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/LeastSquares/PoseFromPoints.hh"

namespace
{
  using namespace Ravl2;

  //! The angle between two poses' rotations, radians.
  double turnBetween(const Isometry3<double> &a, const Isometry3<double> &b)
  {
    const double cosine = std::clamp(((a.rotation().toMatrix().transpose() * b.rotation().toMatrix()).trace() - 1.0) / 2.0, -1.0, 1.0);
    return std::acos(cosine);
  }

  //! Where the camera is, for a pose taking the model into its frame.
  Vector<double, 3> cameraCentre(const Isometry3<double> &pose)
  {
    return -(pose.rotation().toMatrix().transpose() * pose.translation());
  }

  struct Scene {
    std::vector<Point<double, 2>> seen;
    std::vector<Point<double, 3>> model;
    std::vector<bool> good;
  };

  //! Model points in a box (flatness 0: a plane) seen by the camera at 'pose', with noise, and a share of
  //! wrong matches (random image points).
  Scene makeScene(const PinholeCamera0<double> &camera, const Isometry3<double> &pose, size_t count, double size, double flatness, double noise,
                  double wrongShare, std::mt19937 &rng)
  {
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    std::uniform_real_distribution<double> share(0.0, 1.0);
    std::normal_distribution<double> gauss(0.0, 1.0);
    Scene scene;
    while(scene.seen.size() < count) {
      const Point<double, 3> X(size * unit(rng), size * unit(rng), flatness * size * unit(rng));
      Point<double, 2> z;
      if(!camera.projectCheck(z, pose.transform(X)) || !camera.range().contains(Index<2>(int(z[0]), int(z[1]))))
        continue;
      const bool wrong = share(rng) < wrongShare;
      if(wrong)
        z = Point<double, 2>(240.0 + 240.0 * unit(rng), 320.0 + 320.0 * unit(rng));
      else
        z += noise * Point<double, 2>(gauss(rng), gauss(rng));
      scene.seen.push_back(z);
      scene.model.push_back(X);
      scene.good.push_back(!wrong);
    }
    return scene;
  }
}// namespace

TEST_CASE("solveP3P finds the true pose among its solutions, and each puts the three points on their rays")
{
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> unit(-1.0, 1.0);
  int trials = 0;
  int found = 0;
  int solutions = 0;
  double worstRay = 0;
  for(int trial = 0; trial < 2000; trial++) {
    const Isometry3<double> truth(Quaternion<double>::fromRotationVector(Vector<double, 3>(unit(rng), unit(rng), unit(rng)) * 1.5), Vector<double, 3>(unit(rng), unit(rng), 4.0 + unit(rng)));
    std::array<Vector<double, 3>, 3> points;
    std::array<Vector<double, 3>, 3> rays;
    bool inFront = true;
    for(size_t i = 0; i < 3; i++) {
      points[i] = Vector<double, 3>(unit(rng), unit(rng), unit(rng));
      const Vector<double, 3> x = truth.transform(points[i]);
      inFront = inFront && x[2] > 0.1;
      rays[i] = x * (0.5 + 0.5 * std::abs(unit(rng)));// any length
    }
    if(!inFront)
      continue;
    trials++;
    const auto poses = solveP3P(rays, points);
    solutions += int(poses.count);
    bool match = false;
    for(size_t c = 0; c < poses.count; c++) {
      const Isometry3<double> pose = poses.models[c].isometry();
      match = match || (turnBetween(pose, truth) < 1e-7 && (pose.translation() - truth.translation()).norm() < 1e-7);
      CHECK((poses.models[c].R.transpose() * poses.models[c].R - Matrix<double, 3, 3>::Identity()).norm() < 1e-12);
      for(size_t i = 0; i < 3; i++) {
        const Vector<double, 3> x = poses.models[c].R * points[i] + poses.models[c].t;
        worstRay = std::max(worstRay, (x.normalized() - rays[i].normalized()).norm());
      }
    }
    found += match;
  }
  CAPTURE(trials, found, solutions, worstRay);
  CHECK(found == trials);
  CHECK(worstRay < 1e-8);
  CHECK(solutions >= trials);

  // Three points in a line, or two rays the same: nothing.
  const std::array<Vector<double, 3>, 3> line {Vector<double, 3>(0, 0, 0), Vector<double, 3>(1, 0, 0), Vector<double, 3>(2, 0, 0)};
  const std::array<Vector<double, 3>, 3> rays {Vector<double, 3>(0, 0, 1), Vector<double, 3>(0.1, 0, 1), Vector<double, 3>(0, 0.1, 1)};
  CHECK(solveP3P(rays, line).count == 0);
  const std::array<Vector<double, 3>, 3> triangle {Vector<double, 3>(0, 0, 0), Vector<double, 3>(1, 0, 0), Vector<double, 3>(0, 1, 0)};
  const std::array<Vector<double, 3>, 3> same {Vector<double, 3>(0, 0, 1), Vector<double, 3>(0, 0, 2), Vector<double, 3>(0, 0.1, 1)};
  CHECK(solveP3P(same, triangle).count == 0);
}

TEST_CASE("poseFromPoints finds a camera's pose with 30 to 60 percent wrong matches, for solid and flat models")
{
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> truth(Quaternion<double>::fromRotationVector({0.3, -0.5, 0.2}), {0.1, -0.05, 1.5});
  for(const double flatness : {1.0, 0.0}) {
    for(const double wrong : {0.3, 0.6}) {
      CAPTURE(flatness, wrong);
      std::mt19937 rng(5);
      const Scene scene = makeScene(camera, truth, 400, 0.4, flatness, 0.5, wrong, rng);
      PoseFromPointsOptions options;
      options.sigma = 0.5;
      const PoseFromPoints found = poseFromPoints(camera, std::span<const Point<double, 2>>(scene.seen), std::span<const Point<double, 3>>(scene.model), options, rng);
      REQUIRE(found.ok());
      CAPTURE(found.inliers.size(), found.rmsError, found.iterations);
      CHECK(turnBetween(found.pose, truth) < 0.1 * std::numbers::pi / 180.0);
      CHECK((cameraCentre(found.pose) - cameraCentre(truth)).norm() < 0.005);
      size_t right = 0;
      size_t wronglyIn = 0;
      for(const size_t i : found.inliers)
        (scene.good[i] ? right : wronglyIn)++;
      const auto goodCount = size_t(std::count(scene.good.begin(), scene.good.end(), true));
      CHECK(right > goodCount * 9 / 10);
      CHECK(wronglyIn < goodCount / 20 + 2);// a random point can land near its own
      CHECK(found.rmsError < 1.0);
      REQUIRE(found.covariance);
      // The covariance is about right: the turn's error is within a few of its standard deviations.
      const double turnSigma = std::sqrt(found.covariance->topLeftCorner<3, 3>().trace());
      CHECK(turnBetween(found.pose, truth) < 5 * turnSigma);
      CHECK(!found.weaklyConstrained);
      CHECK(!found.ambiguous);
    }
  }
}

TEST_CASE("poseFromPoints reports the second pose of a small flat target seen from far away")
{
  // A 10 cm square of points 2 m away, tilted 25 degrees: the tilt mirrored about the line of sight explains the
  // matches nearly as well.
  const PinholeCamera0<double> camera(800.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> truth(Quaternion<double>::fromRotationVector({0.0, 25.0 * std::numbers::pi / 180.0, 0.0}), {0.02, 0.01, 2.0});
  std::mt19937 rng(8);
  const Scene scene = makeScene(camera, truth, 60, 0.05, 0.0, 1.0, 0.0, rng);
  PoseFromPointsOptions options;
  const PoseFromPoints found = poseFromPoints(camera, std::span<const Point<double, 2>>(scene.seen), std::span<const Point<double, 3>>(scene.model), options, rng);
  REQUIRE(found.ok());
  REQUIRE(found.alternative);
  CAPTURE(found.score, found.alternative->score, found.alternative->inliers, found.inliers.size());
  CHECK(found.ambiguous);
  // The answer scores better than the alternative; one of the two is the truth (within the noise: 1 pixel on a
  // target 40 pixels across); they differ by about twice the tilt.
  CHECK(found.score <= found.alternative->score);
  const double toFirst = turnBetween(found.pose, truth);
  const double toSecond = turnBetween(found.alternative->pose, truth);
  CAPTURE(toFirst, toSecond);
  CHECK(std::min(toFirst, toSecond) < 5.0 * std::numbers::pi / 180.0);
  CHECK(turnBetween(found.pose, found.alternative->pose) > 20.0 * std::numbers::pi / 180.0);
}

TEST_CASE("poseFromPoints gives the same pose each run with the same seed, and refuses too few matches")
{
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> truth(Quaternion<double>::fromRotationVector({-0.2, 0.1, 0.4}), {0.0, 0.1, 2.0});
  std::mt19937 make(3);
  const Scene scene = makeScene(camera, truth, 200, 0.5, 1.0, 1.0, 0.4, make);
  auto run = [&](unsigned seed) {
    std::mt19937 rng(seed);
    return poseFromPoints(camera, std::span<const Point<double, 2>>(scene.seen), std::span<const Point<double, 3>>(scene.model), PoseFromPointsOptions(), rng);
  };
  const PoseFromPoints a = run(1);
  const PoseFromPoints b = run(1);
  REQUIRE(a.ok());
  CHECK(a.pose.translation() == b.pose.translation());
  CHECK(a.pose.rotation().toMatrix() == b.pose.rotation().toMatrix());
  CHECK(a.inliers == b.inliers);

  // A match that can't be used (a model point that isn't finite) is left out, and the inliers still index the
  // matches given.
  Scene withBad = scene;
  withBad.seen.insert(withBad.seen.begin(), Point<double, 2>(240.0, 320.0));
  withBad.model.insert(withBad.model.begin(), Point<double, 3>(std::nan(""), 0.0, 0.0));
  std::mt19937 rngBad(1);
  const PoseFromPoints c = poseFromPoints(camera, std::span<const Point<double, 2>>(withBad.seen), std::span<const Point<double, 3>>(withBad.model), PoseFromPointsOptions(), rngBad);
  REQUIRE(c.ok());
  REQUIRE(c.inliers.size() == a.inliers.size());
  for(size_t k = 0; k < a.inliers.size(); k++)
    CHECK(c.inliers[k] == a.inliers[k] + 1);

  std::mt19937 rng(1);
  const std::span<const Point<double, 2>> three(scene.seen.data(), 3);
  const std::span<const Point<double, 3>> threeModel(scene.model.data(), 3);
  CHECK(poseFromPoints(camera, three, threeModel, PoseFromPointsOptions(), rng).status == PoseFromPointsStatus::TooFewMatches);
}
