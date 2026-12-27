// A start from many views of a small object (LeastSquares/ManyViewStart.hh).

#include <cmath>
#include <numbers>
#include <random>
#include <stdexcept>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/LeastSquares/ManyViewStart.hh"
#include "PortableRandom.hh"

namespace
{
  using namespace Ravl2;

  struct HeldObject {
    std::vector<TrackPoint> seen;
    //! For each sighting: 0 right, 1 a jumped track after its jump, 2 anywhere.
    std::vector<int> wrong;
    std::vector<Isometry3<double>> poses;
    std::vector<Vector<double, 3>> points;
  };

  double turnBetween(const Matrix<double, 3, 3> &a, const Matrix<double, 3, 3> &b)
  {
    return std::acos(std::clamp(((a.transpose() * b).trace() - 1.0) / 2.0, -1.0, 1.0)) * 180.0 / std::numbers::pi;
  }

  //! The turn from the first view to the last.
  Matrix<double, 3, 3> firstToLast(const Isometry3<double> &first, const Isometry3<double> &last)
  {
    return last.rotation().toMatrix() * first.rotation().toMatrix().transpose();
  }

  //! A box 6 to 14 cm across, 0.6 to 0.8 m away (about 10 degrees of the view), turned in the hand through
  //! 'turnDegrees' over the views. Points on its faces are seen while their face is towards the camera, and 10% of
  //! sightings are missing. A share of tracks are wrong: half jump by 3 to 30 pixels part way, half are anywhere
  //! within 40 pixels in some views.
  HeldObject makeHeldObject(const PinholeCamera0<double> &camera, size_t views, double turnDegrees, size_t count, double noise, double wrongShare, std::mt19937 &rng)
  {
    Test::PortableUniform<double> u(-1, 1);
    Test::PortableUniform<double> u01(0, 1);
    Test::PortableNormal<double> gauss(0, 1);
    // Several draws in one call's arguments would come in an order the compiler chooses (GCC and clang differ),
    // so each is taken in a statement of its own.
    auto draw2 = [&](auto &dist) {
      const double a = dist(rng);
      const double b = dist(rng);
      return Point<double, 2>(a, b);
    };
    auto draw3 = [&](auto &dist) {
      const double a = dist(rng);
      const double b = dist(rng);
      const double c = dist(rng);
      return Vector<double, 3>(a, b, c);
    };
    HeldObject scene;
    const Vector<double, 3> half = Vector<double, 3>(0.03, 0.03, 0.03) + draw3(u01).cwiseProduct(Vector<double, 3>(0.04, 0.04, 0.03));
    std::vector<Vector<double, 3>> normals;
    for(size_t i = 0; i < count; i++) {
      const size_t face = rng() % 6;
      const auto axis = Eigen::Index(face / 2);
      const double sign = face % 2 == 1 ? 1.0 : -1.0;
      Vector<double, 3> p = half.cwiseProduct(draw3(u));
      p[axis] = sign * half[axis];
      Vector<double, 3> n = Vector<double, 3>::Zero();
      n[axis] = sign;
      scene.points.push_back(p);
      normals.push_back(n);
    }
    const double distance = 0.6 + 0.2 * u01(rng);
    const Point<double, 2> spinTilt = draw2(u);
    const Vector<double, 3> spinAxis = Vector<double, 3>(0.3 * spinTilt[0], 1.0, 0.3 * spinTilt[1]).normalized();
    const Point<double, 2> startTilt = draw2(u);
    const Vector<double, 3> start = Vector<double, 3>(0.5 * startTilt[0], 0.3 * startTilt[1], -1.0).normalized();
    for(size_t v = 0; v < views; v++) {
      const double angle = turnDegrees * std::numbers::pi / 180.0 * double(v) / double(views - 1);
      const Matrix<double, 3, 3> spin = Quaternion<double>::fromRotationVector(spinAxis * angle).toMatrix();
      const Vector<double, 3> centre = spin * start * distance + 0.02 * draw3(u);
      const Vector<double, 3> target = 0.02 * draw3(u);
      // Look at the target, OpenCV's frame (x right, y down, z forward), with the camera rolled a little.
      const Vector<double, 3> z = (target - centre).normalized();
      const Vector<double, 3> x = z.cross(spin * Vector<double, 3>(0, -1, 0)).normalized();
      Matrix<double, 3, 3> R;
      R.row(0) = x.transpose();
      R.row(1) = z.cross(x).transpose();
      R.row(2) = z.transpose();
      R = Quaternion<double>::fromRotationVector(Vector<double, 3>(0, 0, 0.15 * u(rng))).toMatrix() * R;
      Quaternion<double> q = Quaternion<double>::fromMatrix(R);
      q.normalise();
      scene.poses.emplace_back(q, -(R * centre));
    }
    for(size_t t = 0; t < count; t++) {
      const bool wrong = u01(rng) < wrongShare;
      const bool jump = u01(rng) < 0.5;
      const size_t jumpAt = views / 4 + rng() % (views / 2);// part way: a track shifted in every view is just another point
      const Point<double, 2> direction = draw2(u).normalized();
      const double size = 3.0 + 27.0 * u01(rng);
      for(size_t v = 0; v < views; v++) {
        const Isometry3<double> &pose = scene.poses[v];
        const Vector<double, 3> centre = -(pose.rotation().toMatrix().transpose() * pose.translation());
        const bool facing = normals[t].dot((centre - scene.points[t]).normalized()) > 0.15;
        const bool lost = u01(rng) < 0.1;
        Point<double, 2> z;
        if(!facing || lost || !camera.projectCheck(z, pose.transform(scene.points[t])))
          continue;
        z += noise * draw2(gauss);
        int kind = 0;
        if(wrong && jump && v >= jumpAt) {
          z += direction * size;
          kind = 1;
        } else if(wrong && !jump && rng() % 2 == 1) {
          z += 40.0 * draw2(u);
          kind = 2;
        }
        scene.seen.push_back({v, t, z});
        scene.wrong.push_back(kind);
      }
    }
    return scene;
  }

  // Unoptimised builds run these scenes about 80 times slower (Eigen at -O0: 1 to 6 minutes a test), so they take
  // fewer and smaller ones; optimised builds run every scene.
#ifdef NDEBUG
  constexpr bool kSmall = false;
#else
  constexpr bool kSmall = true;
#endif

  const PinholeCamera0<double> phone(975.0, Point<double, 2>(360.0, 640.0), IndexRange<2>({{0, 719}, {0, 1279}}));
}// namespace

TEST_CASE("startManyViews recovers a small object's views exactly from clean tracks, in the documented frame and scale")
{
  std::mt19937 rng(4);
  HeldObject scene = makeHeldObject(phone, 9, 60.0, kSmall ? 100 : 200, 0.0, 0.0, rng);
  // The last view sees only 10 of its tracks: too few for the core, so it is posed from the points.
  std::vector<TrackPoint> seen;
  size_t inLast = 0;
  for(const TrackPoint &tp : scene.seen)
    if(tp.view != 8 || inLast++ < 10)
      seen.push_back(tp);
  scene.seen = seen;
  const ManyViewStart start = startManyViews(phone, std::span<const TrackPoint>(scene.seen), ManyViewOptions(), rng);
  REQUIRE(start.ok());
  CHECK(start.coreViews < 9);
  CHECK(start.toldApart);
  CHECK(start.rmsError < 1e-3);
  // Every view, at the true turns relative to the first, and the first at the origin.
  REQUIRE(start.poses.size() == scene.poses.size());
  for(size_t v = 0; v < scene.poses.size(); v++) {
    REQUIRE(start.poses[v]);
    CHECK(turnBetween(firstToLast(*start.poses[0], *start.poses[v]), firstToLast(scene.poses[0], scene.poses[v])) < 0.01);
  }
  CHECK(start.poses[0]->translation().norm() < 1e-9);
  CHECK((start.poses[0]->rotation().toMatrix() - Matrix<double, 3, 3>::Identity()).norm() < 1e-9);
  // The points: their centre at a distance of 1, and the true shape up to that scale.
  Vector<double, 3> centre = Vector<double, 3>::Zero();
  Vector<double, 3> trueCentre = Vector<double, 3>::Zero();
  size_t placed = 0;
  // Sized by the tracks seen: one past the largest track number in the sightings.
  REQUIRE(start.points.size() <= scene.points.size());
  for(size_t t = 0; t < start.points.size(); t++)
    if(start.points[t]) {
      centre += *start.points[t];
      trueCentre += scene.poses[0].transform(scene.points[t]);
      placed++;
    }
  REQUIRE(placed > 30);
  centre /= double(placed);
  trueCentre /= double(placed);
  CHECK(std::abs(centre.norm() - 1.0) < 1e-9);
  const double scale = trueCentre.norm();
  for(size_t t = 0; t < start.points.size(); t++)
    if(start.points[t])
      CHECK((*start.points[t] * scale - scene.poses[0].transform(scene.points[t])).norm() < 1e-4);
  // The twin is the depth-reversed fit: clearly worse.
  CHECK(start.twinScore > start.score + 20.0);
}

TEST_CASE("startManyViews finds the turn of a small object within 10 degrees with noise and 30 percent wrong tracks, and leaves the wrong sightings out")
{
  int within = 0;
  int toldApartWrong = 0;
  size_t randomKept = 0;
  size_t randomCount = 0;
  size_t bothPiecesKept = 0;
  size_t jumpedTracks = 0;
  size_t rightLeftOut = 0;
  size_t rightCount = 0;
  // Unoptimised: seeds 1 and 2. The shares below are counted over a few dozen sightings, too few in one scene
  // (seed 1 alone leaves out 10.4% of the right sightings; seed 2 alone keeps 2 of 36 random ones).
  const unsigned seeds = kSmall ? 2 : 6;
  for(unsigned seed = 1; seed <= seeds; seed++) {
    std::mt19937 rng(seed);
    const HeldObject scene = makeHeldObject(phone, 10, 50.0, 200, 0.3, 0.3, rng);
    ManyViewOptions options;
    options.sigma = 0.3;
    const ManyViewStart start = startManyViews(phone, std::span<const TrackPoint>(scene.seen), options, rng);
    if(!start.ok() || !start.poses.front() || !start.poses.back())
      continue;
    const double error = turnBetween(firstToLast(*start.poses.front(), *start.poses.back()), firstToLast(scene.poses.front(), scene.poses.back()));
    CAPTURE(seed, error, start.score, start.twinScore);
    within += error < 10.0 ? 1 : 0;
    toldApartWrong += start.toldApart && error >= 10.0 ? 1 : 0;
    if(error >= 10.0)
      continue;
    // A jumped track is two consistent pieces, one of which is kept; right sightings of it may be the ones
    // left out.
    std::vector<int> pieces(scene.points.size(), 0);
    std::vector<bool> jumped(scene.points.size(), false);
    for(size_t s = 0; s < scene.seen.size(); s++) {
      const size_t t = scene.seen[s].track;
      if(scene.wrong[s] == 1)
        jumped[t] = true;
      if(scene.wrong[s] == 2) {
        randomCount++;
        randomKept += start.inliers[s] ? 1u : 0u;
      }
      if(start.inliers[s])
        pieces[t] |= scene.wrong[s] == 1 ? 2 : 1;
    }
    for(size_t s = 0; s < scene.seen.size(); s++)
      if(scene.wrong[s] == 0 && !jumped[scene.seen[s].track]) {
        rightCount++;
        rightLeftOut += start.inliers[s] ? 0u : 1u;
      }
    for(size_t t = 0; t < scene.points.size(); t++)
      if(jumped[t]) {
        jumpedTracks++;
        bothPiecesKept += pieces[t] == 3 ? 1u : 0u;
      }
  }
  CAPTURE(within, toldApartWrong, randomKept, randomCount, bothPiecesKept, jumpedTracks, rightLeftOut, rightCount);
  CHECK(within >= int(seeds) - 1);
  CHECK(toldApartWrong == 0);
  CHECK(randomKept * 20 < randomCount);
  // Both pieces of a jumped track kept: 7.4% of 379 jumped tracks over seeds 1 to 30 (10% over these six).
  CHECK(bothPiecesKept * 5 < jumpedTracks);
  // Right sightings left out: those of tracks seen only once, and noise beyond the threshold (5%).
  CHECK(rightLeftOut * 10 < rightCount);
}

TEST_CASE("startManyViews reaches the right turn where a core of many views but few tracks led it astray")
{
  // Scenes as above that it answered 106, 55 and 67 degrees off (the last two told apart): their cores had 9 or
  // 10 views and 13 to 26 tracks, a third of them wrong, and views posed from a short arc's shape came out turned.
  for(const unsigned seed : kSmall ? std::vector<unsigned> {212u} : std::vector<unsigned> {212u, 247u, 307u}) {
    CAPTURE(seed);
    std::mt19937 rng(seed);
    const HeldObject scene = makeHeldObject(phone, 10, 50.0, 200, 0.3, 0.3, rng);
    ManyViewOptions options;
    options.sigma = 0.3;
    const ManyViewStart start = startManyViews(phone, std::span<const TrackPoint>(scene.seen), options, rng);
    REQUIRE(start.ok());
    REQUIRE(start.poses.front());
    REQUIRE(start.poses.back());
    CHECK(turnBetween(firstToLast(*start.poses.front(), *start.poses.back()), firstToLast(scene.poses.front(), scene.poses.back())) < 10.0);
    CHECK(start.toldApart);
  }
}

TEST_CASE("startManyViews is repeatable with a seed, and refuses views that share too few tracks")
{
  std::mt19937 make(9);
  const HeldObject scene = makeHeldObject(phone, 8, 40.0, kSmall ? 60 : 150, 0.5, 0.2, make);
  auto run = [&](unsigned seed) {
    std::mt19937 rng(seed);
    ManyViewOptions options;
    options.sigma = 0.5;
    return startManyViews(phone, std::span<const TrackPoint>(scene.seen), options, rng);
  };
  const ManyViewStart a = run(3);
  const ManyViewStart b = run(3);
  REQUIRE(a.ok());
  CHECK(a.score == b.score);
  CHECK(a.inliers == b.inliers);
  for(size_t v = 0; v < a.poses.size(); v++) {
    REQUIRE(a.poses[v].has_value() == b.poses[v].has_value());
    if(a.poses[v])
      CHECK(a.poses[v]->translation() == b.poses[v]->translation());
  }

  // A sighting that can't be used (not finite) is left out, and the inliers still index the sightings given.
  std::vector<TrackPoint> withBad = scene.seen;
  withBad.insert(withBad.begin(), TrackPoint {0, 0, Point<double, 2>(std::nan(""), 1.0)});
  // Sized by the caller's counts, here past every view and track seen: the same answer, and empty entries after.
  std::mt19937 rngBad(3);
  ManyViewOptions options;
  options.sigma = 0.5;
  options.views = a.poses.size() + 2;
  options.tracks = a.points.size() + 5;
  const ManyViewStart c = startManyViews(phone, std::span<const TrackPoint>(withBad), options, rngBad);
  REQUIRE(c.inliers.size() == withBad.size());
  CHECK(!c.inliers[0]);
  CHECK(std::vector<bool>(c.inliers.begin() + 1, c.inliers.end()) == a.inliers);
  REQUIRE(c.poses.size() == options.views);
  REQUIRE(c.twinPoses.size() == options.views);
  REQUIRE(c.points.size() == options.tracks);
  for(size_t t = 0; t < c.points.size(); t++) {
    CHECK(c.points[t].has_value() == (t < a.points.size() && a.points[t].has_value()));
    if(t < a.points.size() && a.points[t])
      CHECK(*c.points[t] == *a.points[t]);
  }
  CHECK(!c.poses[a.poses.size()]);

  // A sighting outside the counts given is refused, even one that would be left out.
  ManyViewOptions tooFew;
  tooFew.tracks = a.points.size() - 1;
  std::mt19937 rngFew(1);
  CHECK_THROWS_AS(startManyViews(phone, std::span<const TrackPoint>(scene.seen), tooFew, rngFew), std::invalid_argument);
  std::vector<TrackPoint> behind = {TrackPoint {9, 0, Point<double, 2>(std::nan(""), 1.0)}};
  ManyViewOptions fewViews;
  fewViews.views = 8;
  CHECK_THROWS_AS(startManyViews(phone, std::span<const TrackPoint>(behind), fewViews, rngFew), std::invalid_argument);

  // Three views only: no core of four.
  std::vector<TrackPoint> three;
  for(const TrackPoint &tp : scene.seen)
    if(tp.view < 3)
      three.push_back(tp);
  std::mt19937 rng(1);
  ManyViewOptions counted;
  counted.views = 8;
  counted.tracks = 150;
  const ManyViewStart refused = startManyViews(phone, std::span<const TrackPoint>(three), counted, rng);
  CHECK(refused.status == ManyViewStatus::TooFewViews);
  CHECK(refused.poses.size() == 8);// Sized as asked on every return.
  CHECK(refused.points.size() == 150);
}
