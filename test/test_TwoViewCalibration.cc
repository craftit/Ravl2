#include <random>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/3D/PinholeCamera2.hh"
#include "Ravl2/3D/PinholeCameraFisheye.hh"
#include "Ravl2/3D/PinholeCamera3.hh"
#include "Ravl2/3D/PinholeCamera1.hh"
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/LeastSquares/CameraIntrinsics.hh"
#include "Ravl2/LeastSquares/CheckJacobian.hh"
#include "Ravl2/LeastSquares/EssentialMatrix.hh"
#include "Ravl2/LeastSquares/TwoViewStart.hh"
#include "Ravl2/LeastSquares/FundamentalMatrix.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;
  using Catch::Approx;

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  //! Matches between two views of points scattered in depth.
  struct TwoViews {
    std::vector<Point<double, 2>> first;
    std::vector<Point<double, 2>> second;
  };

  TwoViews makeTwoViews(size_t count, double noise, std::mt19937 &rng)
  {
    const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
    const Isometry3<double> pose1(Quaternion<double>(), {0.0, 0.0, 2.0});
    const Isometry3<double> pose2(Quaternion<double>::fromRotationVector({0.05, -0.25, 0.1}), {0.5, 0.1, 2.2});
    TwoViews views;
    while(views.first.size() < count) {
      const double a = unit(rng);
      const double b = unit(rng);
      const double c = unit(rng);
      const Vector<double, 3> X(0.6 * a, 0.6 * b, 0.5 * c);
      Point<double, 2> z1;
      Point<double, 2> z2;
      if(!camera.projectCheck(z1, pose1.transform(X)) || !camera.projectCheck(z2, pose2.transform(X)))
        continue;
      const double n0 = unit(rng);
      const double n1 = unit(rng);
      const double n2 = unit(rng);
      const double n3 = unit(rng);
      views.first.push_back(z1 + Point<double, 2>(n0, n1) * noise);
      views.second.push_back(z2 + Point<double, 2>(n2, n3) * noise);
    }
    return views;
  }

  double worstSampson(const FundamentalMatrix<double> &F, const TwoViews &views)
  {
    double worst = 0;
    for(size_t i = 0; i < views.first.size(); i++)
      worst = std::max(worst, std::abs(sampsonResidual(F, views.first[i], views.second[i])));
    return worst;
  }
}// namespace

TEST_CASE("FundamentalMatrix keeps rank 2 and its residual's Jacobian agrees with numerical differences")
{
  Matrix<double, 3, 3> M;
  M << 0.2, -1.3, 0.4, 0.9, 0.1, -0.7, -0.3, 0.8, 0.5;
  const auto F = FundamentalMatrix<double>::fromMatrix(M);
  const Matrix<double, 3, 3> m = F.matrix();
  CHECK(std::abs(m.determinant()) < 1e-12);
  const Eigen::JacobiSVD<Matrix<double, 3, 3>> svd(m);
  CHECK(svd.singularValues()[0] == Approx(1.0));
  CHECK(svd.singularValues()[2] < 1e-12);
  CHECK(F.U().determinant() == Approx(1.0));
  CHECK(F.V().determinant() == Approx(1.0));
  // The epipoles are the null vectors.
  CHECK((m * F.epipole1()).norm() < 1e-12);
  CHECK((m.transpose() * F.epipole2()).norm() < 1e-12);
  // A step keeps it a fundamental matrix.
  FundamentalMatrix<double> moved = F;
  Vector<double, 7> delta;
  delta << 0.1, -0.2, 0.05, 0.3, 0.1, -0.1, 0.2;
  retract(moved, delta);
  CHECK(std::abs(moved.matrix().determinant()) < 1e-12);
  CHECK(moved.ratio() > 0.0);
  CHECK(moved.ratio() <= 1.0);

  const Point<double, 2> p1(120.0, 300.0);
  const Point<double, 2> p2(180.0, 250.0);
  const double worst = checkJacobian<1>(F, [&](Vector<double, 1> &r, Matrix<double, 1, 7> *J, const FundamentalMatrix<double> &state) {
    r[0] = sampsonResidual(J, state.matrix(), fundamentalStepDerivatives(state), p1, p2);
  });
  CHECK(worst < 1e-6);
  // An epipolar line is in pixels and passes through the match of an exact pair.
  const Vector<double, 3> line = F.epipolarLine(p1);
  CHECK(std::hypot(line[0], line[1]) == Approx(1.0));
}

TEST_CASE("fitFundamental finds the matrix of exact matches and refuses matches that do not fix one")
{
  std::mt19937 rng(11);
  const TwoViews views = makeTwoViews(40, 0.0, rng);
  const auto F = fitFundamental<double>(views.second, views.first);
  REQUIRE(F.has_value());
  CHECK(worstSampson(*F, views) < 1e-6);
  for(size_t i = 0; i < 5; i++) {
    const Vector<double, 3> line = F->epipolarLine(views.first[i]);
    CHECK(std::abs(line[0] * views.second[i][0] + line[1] * views.second[i][1] + line[2]) < 1e-6);
  }
  // Too few, and all on one line.
  CHECK_FALSE(fitFundamental<double>(std::span(views.second).first(7), std::span(views.first).first(7)).has_value());
  std::vector<Point<double, 2>> line1;
  std::vector<Point<double, 2>> line2;
  for(int i = 0; i < 12; i++) {
    line1.emplace_back(10.0 * i, 20.0 * i);
    line2.emplace_back(5.0 + 10.0 * i, 20.0 * i);
  }
  CHECK_FALSE(fitFundamental<double>(line2, line1).has_value());
}

TEST_CASE("fitRobust finds a fundamental matrix when a quarter of the matches are wrong")
{
  std::mt19937 rng(12);
  const double noise = 0.3;
  TwoViews views = makeTwoViews(200, noise, rng);
  const TwoViews clean = views;
  for(size_t i = 0; i < views.first.size(); i += 4) {
    const double a = unit(rng);
    const double b = unit(rng);
    views.second[i] += Point<double, 2>(80.0 * a, 80.0 * b);
  }
  RobustFitOptions options;
  options.ransac.inlierThreshold = 1.5;
  options.ransac.maxIterations = 2000;
  std::mt19937 fitRng(3);
  FundamentalMatrix<double> F;
  const auto fit = fitRobust(F, std::span<const Point<double, 2>>(views.second), std::span<const Point<double, 2>>(views.first), options, fitRng);
  REQUIRE(fit.has_value());
  INFO(toString(fit->report));
  CHECK(fit->report.usable());
  CHECK(fit->inliers.size() >= 140);
  CHECK(fit->inliers.size() <= 165);
  CHECK(fit->rms < 1.0);
  // Against the matches before they were spoilt: all near their epipolar lines.
  double sum = 0;
  for(size_t i = 0; i < clean.first.size(); i++)
    sum += sqr(sampsonResidual(F, clean.first[i], clean.second[i]));
  CHECK(std::sqrt(sum / static_cast<double>(clean.first.size())) < 3.0 * noise);

  // The same seed gives the same answer.
  std::mt19937 againRng(3);
  FundamentalMatrix<double> again;
  REQUIRE(fitRobust(again, std::span<const Point<double, 2>>(views.second), std::span<const Point<double, 2>>(views.first), options, againRng).has_value());
  CHECK((again.matrix() - F.matrix()).norm() == 0.0);
}

TEST_CASE("EssentialMatrix: its residual's Jacobian agrees with numerical differences and a pose goes there and back")
{
  const Isometry3<double> pose(Quaternion<double>::fromRotationVector({0.05, -0.25, 0.1}), {0.5, 0.1, 0.2});
  const auto E = EssentialMatrix<double>::fromPose(pose);
  CHECK(E.pose().translation().norm() == Approx(1.0));
  CHECK((E.pose().translation() - pose.translation().normalized()).norm() < 1e-12);
  // A point seen from both satisfies it.
  const Vector<double, 3> X1(0.2, -0.3, 2.0);
  const Vector<double, 3> X2 = pose.transform(X1);
  CHECK(std::abs(X2.dot(E.matrix() * X1)) < 1e-12);
  CHECK(std::abs(sampsonResidual(E, X1, X2)) < 1e-12);

  const Point<double, 2> p1(0.11, -0.2);
  const Point<double, 2> p2(0.3, 0.05);
  const double worst = checkJacobian<1>(E, [&](Vector<double, 1> &r, Matrix<double, 1, 5> *J, const EssentialMatrix<double> &state) {
    r[0] = sampsonResidual<5>(J, state.matrix(), essentialStepDerivatives(state), p1, p2);
  });
  CHECK(worst < 1e-6);
}

TEST_CASE("fitRobust finds the relative pose of two cameras when a quarter of the matches are wrong")
{
  std::mt19937 rng(14);
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> pose1(Quaternion<double>(), {0.0, 0.0, 2.0});
  const Isometry3<double> pose2(Quaternion<double>::fromRotationVector({0.05, -0.25, 0.1}), {0.5, 0.1, 2.2});
  // The first camera's frame to the second's.
  const Isometry3<double> relative = pose2 * pose1.inverse();
  const double noise = 0.3;
  TwoViews views = makeTwoViews(200, noise, rng);
  for(size_t i = 0; i < views.first.size(); i += 4) {
    const double a = unit(rng);
    const double b = unit(rng);
    views.second[i] += Point<double, 2>(80.0 * a, 80.0 * b);
  }
  RobustFitOptions options;
  options.ransac.inlierThreshold = 1.5;
  options.ransac.maxIterations = 2000;
  std::mt19937 fitRng(5);
  EssentialMatrix<double> E;
  const auto fit = fitRobust(E, camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
  REQUIRE(fit.has_value());
  INFO(toString(fit->report));
  CHECK(fit->inliers.size() >= 140);
  CHECK(fit->inliers.size() <= 165);
  CHECK(fit->rms < 1.0);
  // The rotation to a fraction of a degree, and the direction of the translation to a few degrees.
  const double turn = (E.rotation() * relative.rotation().inverse()).rotationVector().norm();
  const double cosine = E.direction().vector().dot(relative.translation().normalized());
  CAPTURE(turn, cosine);
  CHECK(turn < 0.01);
  CHECK(cosine > 0.995);
}

TEST_CASE("The five-point method finds the true essential matrix among its solutions, for points on a plane too")
{
  std::mt19937 rng(21);
  size_t found = 0, trials = 0, worstCount = 10, bestCount = 0;
  for(const bool planar : {false, true}) {
    for(int trial = 0; trial < 25; trial++) {
      trials++;
      // The first camera's frame to the second's: a turn of up to about 0.4 rad and a unit shift.
      const Quaternion<double> rotation = Quaternion<double>::fromRotationVector(Vector<double, 3>(0.3 * unit(rng), 0.3 * unit(rng), 0.3 * unit(rng)));
      const Vector<double, 3> shift = Vector<double, 3>(unit(rng), 0.3 * unit(rng), 0.2 * unit(rng)).normalized();
      const Isometry3<double> relative(rotation, shift);
      std::array<Vector<double, 3>, 5> rays1, rays2;
      for(size_t i = 0; i < 5; i++) {
        // Points 3 to 6 units in front of the first camera; on the plane z = 4 + 0.3 x when planar.
        Vector<double, 3> X(unit(rng), unit(rng), 4.5 + 1.5 * unit(rng));
        if(planar)
          X[2] = 4.0 + 0.3 * X[0];
        rays1[i] = X.normalized();
        rays2[i] = relative.transform(X).normalized();
      }
      std::array<EssentialMatrix<double>, 10> solutions;
      const size_t n = fitEssentialFivePoint(solutions, rays2, rays1);
      worstCount = std::min(worstCount, n);
      bestCount = std::max(bestCount, n);
      bool hit = false;
      for(size_t k = 0; k < n; k++) {
        const double turn = (solutions[k].rotation() * rotation.inverse()).rotationVector().norm();
        const double cosine = solutions[k].direction().vector().dot(shift);
        hit = hit || (turn < 1e-7 && cosine > 1 - 1e-12);
      }
      found += hit;
    }
  }
  CAPTURE(worstCount, bestCount);
  CHECK(found == trials);
  CHECK(bestCount <= 10);
}

TEST_CASE("fitRobust finds the relative pose of two views of a flat scene, where the eight-point method fails")
{
  std::mt19937 rng(31);
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> pose1(Quaternion<double>(), {0.0, 0.0, 2.0});
  const Isometry3<double> pose2(Quaternion<double>::fromRotationVector({0.05, -0.25, 0.1}), {0.5, 0.1, 2.2});
  const Isometry3<double> relative = pose2 * pose1.inverse();
  // Points on a tilted plane (a table, a wall), with 0.3 px of noise, and a fifth of the matches wrong.
  TwoViews views;
  while(views.first.size() < 150) {
    const double a = unit(rng), b = unit(rng);
    const Vector<double, 3> X(0.6 * a, 0.6 * b, 0.25 * a - 0.1 * b);
    Point<double, 2> z1, z2;
    if(!camera.projectCheck(z1, pose1.transform(X)) || !camera.projectCheck(z2, pose2.transform(X)))
      continue;
    views.first.push_back(z1 + Point<double, 2>(unit(rng), unit(rng)) * 0.3);
    views.second.push_back(z2 + Point<double, 2>(unit(rng), unit(rng)) * 0.3);
  }
  for(size_t i = 0; i < views.first.size(); i += 5)
    views.second[i] += Point<double, 2>(60.0 * unit(rng), 60.0 * unit(rng));

  RobustFitOptions options;
  options.ransac.inlierThreshold = 1.5;
  std::mt19937 fitRng(5);
  EssentialMatrix<double> E;
  const auto fit = fitRobust(E, camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
  REQUIRE(fit.has_value());
  CHECK(fit->inliers.size() >= 115);
  CHECK(fit->rms < 1.0);
  const double turn = (E.rotation() * relative.rotation().inverse()).rotationVector().norm();
  const double cosine = E.direction().vector().dot(relative.translation().normalized());
  CAPTURE(turn, cosine);
  CHECK(turn < 0.01);
  CHECK(cosine > 0.99);

  // The eight-point method on the true matches alone: its matrix is not determined by points on a plane.
  std::vector<Vector<double, 3>> rays1, rays2;
  for(size_t i = 0; i < views.first.size(); i++) {
    if(i % 5 == 0)
      continue;
    Vector<double, 3> r1, r2;
    camera.projectInverseDirection(r1, views.first[i]);
    camera.projectInverseDirection(r2, views.second[i]);
    rays1.push_back(r1);
    rays2.push_back(r2);
  }
  const auto eight = fitEssential(rays2, rays1);
  const double eightTurn = eight ? (eight->rotation() * relative.rotation().inverse()).rotationVector().norm() : 1.0;
  const double eightCosine = eight ? eight->direction().vector().dot(relative.translation().normalized()) : 0.0;
  CAPTURE(eightTurn, eightCosine);
  CHECK((eightTurn > 0.02 || eightCosine < 0.99));
}

TEST_CASE("Camera intrinsics are read and set in the documented order")
{
  const PinholeCamera0<double> base(601.0, 603.0, 610.0, 605.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({{0, 479}, {0, 639}}));
  PinholeCamera4<double> camera(base, {-0.12, 0.05, 0.001, -0.0008, 0.01});
  const Vector<double, 9> values = intrinsics(camera);
  CHECK(values[0] == camera.fx());
  CHECK(values[1] == camera.fy());
  CHECK(values[2] == camera.cx());
  CHECK(values[3] == camera.cy());
  CHECK(values[4] == -0.12);
  CHECK(values[8] == 0.01);
  Vector<double, 9> delta = Vector<double, 9>::Zero();
  delta[1] = 2.0;
  delta[6] = 0.002;
  retract(camera, delta);
  CHECK(camera.fy() == Approx(607.0));
  CHECK(camera.p1() == Approx(0.003));
  CHECK(camera.fx() == 610.0);
  CHECK(camera.range() == base.range());

  // The Jacobian's first columns are known: the principal point moves the image point one for one.
  Matrix<double, 2, 9> J;
  REQUIRE(projectIntrinsicsJacobian(J, camera, Vector<double, 3>(0.1, -0.2, 1.5)));
  CHECK(J(0, 2) == Approx(1.0).margin(1e-6));
  CHECK(J(1, 3) == Approx(1.0).margin(1e-6));
  CHECK(std::abs(J(0, 3)) < 1e-6);
  CHECK(std::abs(J(0, 0)) > 1e-3);
}

namespace
{
  //! The worst difference between the analytic and numerical Jacobians over points across the image, relative
  //! to the size of each column.
  template <typename CameraT>
  double worstJacobianDifference(const CameraT &camera)
  {
    constexpr int N = CameraIntrinsics<CameraT>::size;
    // The camera looks from (0.1, -0.2, -2) at the origin, a little turned.
    const Matrix<double, 3, 3> R = camera.R().template cast<double>();
    const Vector<double, 3> t = camera.t().template cast<double>();
    double worst = 0;
    int used = 0;
    for(int i = -4; i <= 4; i++) {
      for(int j = -4; j <= 4; j++) {
        // A point on the ray through normalised (0.12 i, 0.12 j), and one on the axis.
        const Vector<double, 3> Q = (i == 0 && j == 0) ? Vector<double, 3>(0, 0, 2.5) : Vector<double, 3>(0.3 * i, 0.3 * j, 2.5);
        const Vector<double, 3> x = R.transpose() * (Q - t);
        Matrix<double, 2, N> analytic;
        Matrix<double, 2, N> numerical;
        if(!projectIntrinsicsJacobian(analytic, camera, x))
          continue;
        REQUIRE(projectIntrinsicsJacobianNumerical(numerical, camera, x));
        used++;
        for(int k = 0; k < N; k++) {
          const double size = std::max(1.0, numerical.col(k).norm());
          worst = std::max(worst, (analytic.col(k) - numerical.col(k)).norm() / size);
        }
      }
    }
    CHECK(used > 60);
    return worst;
  }
}// namespace

TEST_CASE("Each camera's analytic Jacobian with respect to its intrinsics agrees with central differences")
{
  const Matrix<double, 3, 3> R = Quaternion<double>::fromRotationVector({0.05, -0.1, 0.2}).toMatrix();
  const PinholeCamera0<double> base(245.0, 318.0, 610.0, 590.0, R, Vector<double, 3>(0.1, -0.2, 0.3), IndexRange<2>({{0, 479}, {0, 639}}));
  CHECK(worstJacobianDifference(base) < 1e-8);
  for(const double k : {0.0, 1.0}) {
    CAPTURE(k);
    CHECK(worstJacobianDifference(PinholeCamera1<double>(base, -2e-4 * k)) < 1e-6);
    const double s = 610.0 * 0.5;
    CHECK(worstJacobianDifference(PinholeCamera2<double>(base, 0.5, 0.6, 0.15 * k / (s * s), -0.05 * k / (s * s * s * s))) < 1e-5);
    CHECK(worstJacobianDifference(PinholeCamera3<double>(base, -0.2 * k, 0.05 * k)) < 1e-6);
    CHECK(worstJacobianDifference(PinholeCamera4<double>(base, {-0.12 * k, 0.05 * k, 0.001 * k, -0.0008 * k, 0.01 * k})) < 1e-6);
    CHECK(worstJacobianDifference(PinholeCameraFisheye<double>(base, {0.05 * k, -0.01 * k, 0.002 * k, -0.0005 * k})) < 1e-6);
  }
  // Single precision cameras: the analytic Jacobian is worked out in double, so it is the double camera's to
  // the precision of the parameters (central differences in float are good to about 1%).
  const PinholeCamera4<float> single(PinholeCamera0<float>(245.0f, 318.0f, 610.0f, 590.0f, R.cast<float>(), Vector<float, 3>(0.1f, -0.2f, 0.3f), IndexRange<2>({{0, 479}, {0, 639}})), {-0.12f, 0.05f, 0.001f, -0.0008f, 0.01f});
  const PinholeCamera4<double> same(base, {double(-0.12f), double(0.05f), double(0.001f), double(-0.0008f), double(0.01f)});
  Matrix<double, 2, 9> Jsingle;
  Matrix<double, 2, 9> Jsame;
  const Vector<double, 3> x = R.transpose() * (Vector<double, 3>(0.6, -0.9, 2.5) - Vector<double, 3>(0.1, -0.2, 0.3));
  REQUIRE(projectIntrinsicsJacobian(Jsingle, single, x));
  REQUIRE(projectIntrinsicsJacobian(Jsame, same, x));
  CHECK((Jsingle - Jsame).cwiseAbs().maxCoeff() < 1e-4 * Jsame.cwiseAbs().maxCoeff());
}

TEST_CASE("PinholeCamera2 calibrates, with its distortion scaled to the normalised image plane")
{
  const IndexRange<2> frame({{0, 479}, {0, 639}});
  const PinholeCamera0<double> trueBase(245.0, 318.0, 610.0, 605.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame);
  // Pixel sizes 0.5 and 0.6: k3 and k5 are per square and fourth power of the scaled offset.
  const double s = 610.0 * 0.5;
  const PinholeCamera2<double> truth(trueBase, 0.5, 0.6, 0.15 / (s * s), -0.05 / (s * s * s * s));

  // The order, and a step and back.
  const Vector<double, 6> values = intrinsics(truth);
  CHECK(values[0] == 610.0);
  CHECK(values[3] == 318.0);
  CHECK(values[4] == Approx(0.15));
  CHECK(values[5] == Approx(-0.05));
  PinholeCamera2<double> moved = truth;
  Vector<double, 6> delta = Vector<double, 6>::Zero();
  delta[0] = 10.0;
  delta[4] = 0.01;
  retract(moved, delta);
  CHECK(intrinsics(moved)[0] == Approx(620.0));
  CHECK(intrinsics(moved)[4] == Approx(0.16));
  CHECK(intrinsics(moved)[5] == Approx(-0.05));
  CHECK(moved.sizeX() == 0.5);
  CHECK(moved.sizeY() == 0.6);
  retract(moved, (-delta).eval());
  CHECK((intrinsics(moved) - values).cwiseAbs().maxCoeff() < 1e-12);

  // From exact chart corners in 10 views: a guessed focal length, the centre of the image and no distortion.
  std::vector<Vector<double, 3>> chart;
  for(int i = 0; i < 9; i++)
    for(int j = 0; j < 7; j++)
      chart.emplace_back(0.03 * (i - 4), 0.03 * (j - 3), 0.0);
  struct Corner {
    size_t view = 0;
    size_t corner = 0;
    Point<double, 2> image;
  };
  std::vector<Isometry3<double>> poses;
  std::vector<Corner> corners;
  for(size_t v = 0; v < 10; v++) {
    const double t = static_cast<double>(v);
    poses.emplace_back(Quaternion<double>::fromRotationVector({0.5 * std::cos(0.9 * t), 0.5 * std::sin(1.3 * t), 0.3 * std::sin(0.5 * t)}),
                       Vector<double, 3>(0.03 * std::sin(2.0 * t), 0.04 * std::cos(1.7 * t), 0.42 + 0.02 * static_cast<double>(v % 3)));
    for(size_t c = 0; c < chart.size(); c++) {
      Point<double, 2> z;
      if(truth.projectCheck(z, poses[v].transform(chart[c])))
        corners.push_back({v, c, z});
    }
  }
  REQUIRE(corners.size() > 500);
  PinholeCamera2<double> camera(PinholeCamera0<double>(239.5, 319.5, 560.0, 560.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame), 0.5, 0.6, 0.0, 0.0);
  SparseLM solver;
  const SparseLM::Block cameraId = solver.addBlock(camera);
  std::vector<SparseLM::Block> poseIds;
  for(auto &pose : poses) {
    retract(pose, (Vector<double, 6>() << 0.01, -0.01, 0.02, 0.005, -0.005, 0.01).finished());
    poseIds.push_back(solver.addBlock(pose));
  }
  LMOptions options;
  options.maxIterations = 60;
  const SolveReport report = solver.solve(options, [&](auto &acc) {
    const bool jac = acc.wantsJacobian();
    for(const Corner &obs : corners) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 6> Jcamera;
      if(reprojectionResidual(r, jac ? &Jpose : nullptr, nullptr, jac ? &Jcamera : nullptr, camera, poses[obs.view], chart[obs.corner], obs.image))
        acc.add(0, r, 0.2, acc.block(poseIds[obs.view], Jpose), acc.block(cameraId, Jcamera));
    }
  });
  INFO(toString(report));
  CHECK(report.converged());
  const Vector<double, 6> found = intrinsics(camera);
  CAPTURE(found.transpose(), values.transpose());
  CHECK((found.head<4>() - values.head<4>()).cwiseAbs().maxCoeff() < 1e-3);
  CHECK((found.tail<2>() - values.tail<2>()).cwiseAbs().maxCoeff() < 1e-5);
  CHECK(solver.groupReport(0).rms() < 1e-4);
}

TEST_CASE("Calibration from views of a flat chart recovers the focal lengths, centre and distortion")
{
  std::mt19937 rng(21);
  const IndexRange<2> frame({{0, 479}, {0, 639}});
  const PinholeCamera0<double> trueBase(245.0, 318.0, 610.0, 605.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame);
  const PinholeCamera4<double> truth(trueBase, {-0.12, 0.05, 0.001, -0.0008, 0.0});
  const double noise = GENERATE(0.0, 0.2);
  CAPTURE(noise);

  // A chart of 9 x 7 corners 30 mm apart, seen in 10 views from different sides.
  std::vector<Vector<double, 3>> chart;
  for(int i = 0; i < 9; i++) {
    for(int j = 0; j < 7; j++)
      chart.emplace_back(0.03 * (i - 4), 0.03 * (j - 3), 0.0);
  }
  struct Corner {
    size_t view = 0;
    size_t corner = 0;
    Point<double, 2> image;
  };
  std::vector<Isometry3<double>> truePoses;
  std::vector<Corner> corners;
  for(size_t v = 0; v < 10; v++) {
    const double t = static_cast<double>(v);
    const Vector<double, 3> turn(0.5 * std::cos(0.9 * t), 0.5 * std::sin(1.3 * t), 0.3 * std::sin(0.5 * t));
    const Vector<double, 3> shift(0.03 * std::sin(2.0 * t), 0.04 * std::cos(1.7 * t), 0.42 + 0.02 * static_cast<double>(v % 3));
    truePoses.emplace_back(Quaternion<double>::fromRotationVector(turn), shift);
    for(size_t c = 0; c < chart.size(); c++) {
      Point<double, 2> z;
      if(!truth.projectCheck(z, truePoses[v].transform(chart[c])))
        continue;
      const double n0 = unit(rng);
      const double n1 = unit(rng);
      corners.push_back({v, c, z + Point<double, 2>(n0, n1) * noise});
    }
  }
  REQUIRE(corners.size() > 500);

  // Start: a guessed focal length, the centre of the image, no distortion; poses a little out.
  PinholeCamera4<double> camera(PinholeCamera0<double>(239.5, 319.5, 560.0, 560.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame));
  std::vector<Isometry3<double>> poses = truePoses;
  for(auto &pose : poses) {
    Vector<double, 6> off;
    for(int k = 0; k < 6; k++)
      off[k] = unit(rng) * (k < 3 ? 0.02 : 0.01);
    retract(pose, off);
  }

  SparseLM solver;
  const SparseLM::Block cameraId = solver.addBlock(camera);
  std::vector<SparseLM::Block> poseIds;
  for(auto &pose : poses)
    poseIds.push_back(solver.addBlock(pose));
  LMOptions options;
  options.maxIterations = 60;
  auto terms = [&](auto &acc) {
    const bool jac = acc.wantsJacobian();
    for(const Corner &obs : corners) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 9> Jcamera;
      if(reprojectionResidual(r, jac ? &Jpose : nullptr, nullptr, jac ? &Jcamera : nullptr, camera, poses[obs.view], chart[obs.corner], obs.image))
        acc.add(0, r, 0.2, acc.block(poseIds[obs.view], Jpose), acc.block(cameraId, Jcamera));
    }
    // k3 is not to be found from a lens this mild: hold it at zero.
    Matrix<double, 1, 9> Jk3 = Matrix<double, 1, 9>::Zero();
    Jk3[8] = 1.0;
    acc.add(0, camera.coefficients()[4], 1e-4, acc.block(cameraId, Jk3));
  };
  const SolveReport report = solver.solve(options, terms);
  INFO(toString(report));
  CHECK(report.converged());
  const Vector<double, 9> found = intrinsics(camera);
  const Vector<double, 9> wanted = intrinsics(truth);
  CAPTURE(found.transpose(), wanted.transpose());
  if(noise == 0.0) {
    CHECK((found.head<4>() - wanted.head<4>()).cwiseAbs().maxCoeff() < 1e-3);
    CHECK((found.tail<5>() - wanted.tail<5>()).cwiseAbs().maxCoeff() < 1e-5);
    CHECK(solver.groupReport(0).rms() < 1e-4);
  } else {
    // A fifth of a pixel of noise on 600 corners: a pixel or so in the focal lengths and centre.
    CHECK((found.head<4>() - wanted.head<4>()).cwiseAbs().maxCoeff() < 3.0);
    CHECK(std::abs(found[4] - wanted[4]) < 0.02);
    CHECK(solver.groupReport(0).rms() < 1.5);
    // The covariance says how well each parameter is known, and the errors are within a few of its deviations.
    REQUIRE(solver.computeCovariance(terms));
    const Eigen::MatrixXd covariance = solver.covariance(cameraId);
    REQUIRE(covariance.rows() == 9);
    for(int k = 0; k < 4; k++) {
      CAPTURE(k, std::sqrt(covariance(k, k)));
      CHECK(std::abs(found[k] - wanted[k]) < 5.0 * std::sqrt(covariance(k, k)));
    }
  }
}

TEST_CASE("decomposeHomography finds the true motion and plane among its candidates")
{
  const Quaternion<double> rotation = Quaternion<double>::fromRotationVector({0.05, -0.2, 0.1});
  const Vector<double, 3> t(0.4, 0.05, 0.1);
  const Vector<double, 3> n = Vector<double, 3>(0.1, -0.3, 1.0).normalized();
  const double d = 2.5;
  // Up to scale and sign, as a fit gives it.
  const Matrix<double, 3, 3> H = -2.3 * (rotation.toMatrix() + t * n.transpose() / d);
  const std::vector<HomographyMotion> motions = decomposeHomography(H);
  CHECK(motions.size() == 8);
  bool found = false;
  for(const auto &m : motions) {
    const double turn = (m.pose.rotation() * rotation.inverse()).rotationVector().norm();
    if(turn < 1e-6 && m.pose.translation().dot(t.normalized()) > 1 - 1e-9 && m.normal.dot(n) > 1 - 1e-9)
      found = true;
  }
  CHECK(found);
  // A camera that only turned: no motion.
  CHECK(decomposeHomography(rotation.toMatrix()).empty());
}

namespace
{
  //! Matches of points in front of a camera that moves by 'relative' (first camera's frame to the second's).
  //! depthSpread 0: a plane z = 2 + tilt x, filling the picture (a box face).
  TwoViews viewsOf(const PinholeCamera0<double> &camera, const Isometry3<double> &relative, size_t count, double depthSpread, double tilt, double noise,
                   std::mt19937 &rng, std::vector<Vector<double, 3>> *points = nullptr)
  {
    TwoViews views;
    while(views.first.size() < count) {
      const double a = unit(rng);
      const double b = unit(rng);
      const double c = unit(rng);
      const Vector<double, 3> X(0.9 * a, 0.7 * b, 2.0 + tilt * a + depthSpread * c);
      Point<double, 2> z1;
      Point<double, 2> z2;
      if(!camera.projectCheck(z1, X) || !camera.projectCheck(z2, relative.transform(X)))
        continue;
      views.first.push_back(z1 + Point<double, 2>(unit(rng), unit(rng)) * noise);
      views.second.push_back(z2 + Point<double, 2>(unit(rng), unit(rng)) * noise);
      if(points != nullptr)
        points->push_back(X);
    }
    return views;
  }

  bool sameMotion(const Isometry3<double> &a, const Isometry3<double> &b, double maxTurn, double minCosine)
  {
    return (a.rotation() * b.rotation().inverse()).rotationVector().norm() < maxTurn && a.translation().normalized().dot(b.translation().normalized()) > minCosine;
  }
}// namespace

TEST_CASE("startTwoViews chooses the essential matrix for a deep scene and a homography for a box face")
{
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> relative(Quaternion<double>::fromRotationVector({0.02, -0.12, 0.03}), {0.3, 0.02, 0.05});
  std::mt19937 rng(41);
  std::mt19937 fitRng(3);
  TwoViewStartOptions options;
  options.sigma = 0.5;

  SECTION("A scene with depth, a tenth of the matches wrong")
  {
    std::vector<Vector<double, 3>> truth;
    TwoViews views = viewsOf(camera, relative, 200, 1.0, 0.0, 0.5, rng, &truth);
    for(size_t i = 0; i < views.first.size(); i += 10)
      views.second[i] += Point<double, 2>(50.0 * unit(rng), 50.0 * unit(rng));
    const TwoViewStart start =
      startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
    INFO("essential " << start.essentialScore << " homography " << start.homographyScore);
    REQUIRE(start.ok());
    CHECK(start.model == TwoViewModel::Essential);
    CHECK(sameMotion(start.pose, relative, 0.01, 0.99));
    CHECK(start.points.size() >= 150);
    // The points, at the scale where the baseline is 1.
    const double scale = 1.0 / relative.translation().norm();
    size_t close = 0;
    for(size_t k = 0; k < start.points.size(); k++)
      close += (start.points[k] - scale * truth[start.pointMatch[k]]).norm() < 0.05 * scale * truth[start.pointMatch[k]].norm() ? 1u : 0u;
    CHECK(double(close) > 0.9 * double(start.points.size()));
  }
  SECTION("A box face filling the picture")
  {
    const double tilt = GENERATE(0.0, 0.4);
    INFO("tilt " << tilt);
    TwoViews views = viewsOf(camera, relative, 200, 0.0, tilt, 0.5, rng);
    for(size_t i = 0; i < views.first.size(); i += 10)
      views.second[i] += Point<double, 2>(50.0 * unit(rng), 50.0 * unit(rng));
    const TwoViewStart start =
      startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
    INFO("essential " << start.essentialScore << " homography " << start.homographyScore << " ambiguous " << start.ambiguous);
    REQUIRE(start.ok());
    CHECK(start.model == TwoViewModel::Homography);
    CHECK(start.inliers.size() >= 160);// Of 180 true: a few fall outside the bound with noise in both images.
    // The true motion is the one chosen or, when the views cannot tell, the other.
    const bool chosen = sameMotion(start.pose, relative, 0.01, 0.99);
    const bool other = start.alternative && sameMotion(start.alternative->pose, relative, 0.01, 0.99);
    CHECK((chosen || (start.ambiguous && other)));
    if(chosen) {
      // Pointing away from the camera.
      const Vector<double, 3> trueNormal = Vector<double, 3>(-tilt, 0, 1).normalized();
      CHECK(start.planeNormal.dot(trueNormal) > 0.99);
    }
  }
}

TEST_CASE("startTwoViews refuses a camera that only turned, one that hardly moved, and too few matches")
{
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  std::mt19937 rng(43);
  std::mt19937 fitRng(4);
  TwoViewStartOptions options;
  options.sigma = 0.5;
  // Only turned: any scene is then related by a homography with no translation.
  const Isometry3<double> turned(Quaternion<double>::fromRotationVector({0.02, -0.1, 0.03}), Vector<double, 3>::Zero());
  TwoViews views = viewsOf(camera, turned, 150, 1.0, 0.0, 0.3, rng);
  TwoViewStart start =
    startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
  INFO("status " << int(start.status) << " model " << int(start.model));
  CHECK_FALSE(start.ok());
  // Moved 5 mm, 2 m away: under a degree of parallax.
  const Isometry3<double> nudged(Quaternion<double>::fromRotationVector({0.0, -0.01, 0.0}), {0.005, 0.0, 0.0});
  views = viewsOf(camera, nudged, 150, 1.0, 0.0, 0.3, rng);
  start = startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
  CHECK(start.status == TwoViewStatus::TooLittleParallax);
  // Seven matches.
  start = startTwoViews(camera, std::span<const Point<double, 2>>(views.second).first(7), camera, std::span<const Point<double, 2>>(views.first).first(7),
                        options, fitRng);
  CHECK(start.status == TwoViewStatus::TooFewMatches);
}

TEST_CASE("startTwoViews removes each camera's distortion")
{
  const PinholeCamera0<double> base(240.0, 320.0, 700.0, 700.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({{0, 479}, {0, 639}}));
  const PinholeCamera3<double> camera(base, -0.25, 0.08);
  const Isometry3<double> relative(Quaternion<double>::fromRotationVector({0.02, -0.12, 0.03}), {0.3, 0.02, 0.05});
  std::mt19937 rng(47);
  std::mt19937 fitRng(5);
  TwoViews views;
  while(views.first.size() < 200) {
    const Vector<double, 3> X(0.9 * unit(rng), 0.7 * unit(rng), 2.0 + unit(rng));
    Point<double, 2> z1;
    Point<double, 2> z2;
    if(!camera.projectCheck(z1, X) || !camera.projectCheck(z2, relative.transform(X)))
      continue;
    views.first.push_back(z1);
    views.second.push_back(z2);
  }
  const TwoViewStart start = startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first),
                                           TwoViewStartOptions(), fitRng);
  REQUIRE(start.ok());
  CHECK(start.model == TwoViewModel::Essential);
  // The base camera's frame is (row, col, depth), so compare with the motion in that frame: the same as 'relative'.
  CHECK(sameMotion(start.pose, relative, 0.005, 0.999));
  CHECK(start.inliers.size() >= 195);
}

TEST_CASE("startTwoViews: forward motion, a short baseline at a plane, and the plane's normal pointing away")
{
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  std::mt19937 rng(53);
  std::mt19937 fitRng(6);
  TwoViewStartOptions options;
  options.sigma = 0.5;
  auto start = [&](const TwoViews &views) {
    return startTwoViews(camera, std::span<const Point<double, 2>>(views.second), camera, std::span<const Point<double, 2>>(views.first), options, fitRng);
  };

  SECTION("Moving straight ahead")
  {
    const double depthSpread = GENERATE(0.0, 1.0);
    INFO("depth spread " << depthSpread);
    // Towards the plane z = 2 (or a deep scene), turning a little.
    const Isometry3<double> forward(Quaternion<double>::fromRotationVector({0.0, 0.02, 0.0}), {0.0, 0.0, -0.4});
    const TwoViews views = viewsOf(camera, forward, 200, depthSpread, 0.0, 0.3, rng);
    const TwoViewStart found = start(views);
    INFO("status " << int(found.status) << " model " << int(found.model) << " ambiguous " << found.ambiguous);
    REQUIRE(found.ok());
    CHECK(sameMotion(found.pose, forward, 0.01, 0.99));
    // Not ambiguous with itself.
    if(found.ambiguous) {
      REQUIRE(found.alternative.has_value());
      CHECK_FALSE(sameMotion(found.alternative->pose, found.pose, 0.02, 0.98));
    }
  }
  SECTION("A camera that only turned, before a deep scene or a plane, has too little parallax")
  {
    const double depthSpread = GENERATE(0.0, 1.0);
    INFO("depth spread " << depthSpread);
    const Isometry3<double> turned(Quaternion<double>::fromRotationVector({0.02, -0.1, 0.03}), Vector<double, 3>::Zero());
    const TwoViewStart found = start(viewsOf(camera, turned, 150, depthSpread, 0.0, 0.3, rng));
    INFO("model " << int(found.model));
    CHECK(found.status == TwoViewStatus::TooLittleParallax);
  }
  SECTION("Moved 2 cm before a plane 2 m away: too little parallax")
  {
    const Isometry3<double> nudged(Quaternion<double>::fromRotationVector({0.0, -0.01, 0.0}), {0.02, 0.0, 0.0});
    const TwoViewStart found = start(viewsOf(camera, nudged, 150, 0.0, 0.3, 0.3, rng));
    INFO("model " << int(found.model));
    CHECK(found.status == TwoViewStatus::TooLittleParallax);
  }
  SECTION("The normal points away from the first camera, n . X > 0 on the plane, whichever way it faces")
  {
    // A wall to the right, its normal pointing slightly back towards the camera's axis: n[2] < 0.
    const Vector<double, 3> n = Vector<double, 3>(0.8, 0.1, -0.1).normalized();
    const double d = 0.3;
    const Isometry3<double> relative(Quaternion<double>::fromRotationVector({0.0, -0.05, 0.02}), {0.25, 0.05, 0.05});
    TwoViews views;
    while(views.first.size() < 200) {
      const Vector<double, 3> ray(0.2 + 0.25 * (unit(rng) + 1) / 2, 0.3 * unit(rng), 1.0);
      const Vector<double, 3> X = ray * (d / n.dot(ray));
      Point<double, 2> z1;
      Point<double, 2> z2;
      if(!camera.projectCheck(z1, X) || !camera.projectCheck(z2, relative.transform(X)))
        continue;
      views.first.push_back(z1 + Point<double, 2>(unit(rng), unit(rng)) * 0.3);
      views.second.push_back(z2 + Point<double, 2>(unit(rng), unit(rng)) * 0.3);
    }
    const TwoViewStart found = start(views);
    INFO("status " << int(found.status) << " model " << int(found.model) << " ambiguous " << found.ambiguous << " normal " << found.planeNormal.transpose());
    REQUIRE(found.ok());
    REQUIRE(found.model == TwoViewModel::Homography);
    if(sameMotion(found.pose, relative, 0.03, 0.99)) {
      CHECK(found.planeNormal.dot(n) > 0.99);
    } else {
      REQUIRE(found.alternative.has_value());
      CHECK(sameMotion(found.alternative->pose, relative, 0.03, 0.99));
      CHECK(found.alternative->normal.dot(n) > 0.99);
    }
    for(const auto &X : found.points)
      CHECK(found.planeNormal.dot(X) > 0);
  }
}

TEST_CASE("startTwoViews takes each camera's rays in its own frame, whatever its pose")
{
  // World to camera poses; the motion between the cameras' frames is P2 P1^-1.
  const Isometry3<double> P1(Quaternion<double>::fromRotationVector({0.3, -0.5, 0.2}), {1.0, -2.0, 0.5});
  const Isometry3<double> relative(Quaternion<double>::fromRotationVector({0.02, -0.12, 0.03}), {0.3, 0.02, 0.05});
  const Isometry3<double> P2 = relative * P1;
  const IndexRange<2> frame({{0, 479}, {0, 639}});
  const PinholeCamera0<double> camera1(frame, 700.0f, P1);
  const PinholeCamera0<double> camera2(frame, 700.0f, P2);
  std::mt19937 rng(59);
  std::mt19937 fitRng(7);
  TwoViews views;
  while(views.first.size() < 200) {
    const Vector<double, 3> X(0.9 * unit(rng), 0.7 * unit(rng), 2.0 + unit(rng));// in the first camera's frame
    const Vector<double, 3> world = P1.inverse().transform(X);
    Point<double, 2> z1;
    Point<double, 2> z2;
    if(!camera1.projectCheck(z1, world) || !camera2.projectCheck(z2, world))
      continue;
    views.first.push_back(z1);
    views.second.push_back(z2);
  }
  const TwoViewStart start = startTwoViews(camera2, std::span<const Point<double, 2>>(views.second), camera1, std::span<const Point<double, 2>>(views.first),
                                           TwoViewStartOptions(), fitRng);
  REQUIRE(start.ok());
  CHECK(start.model == TwoViewModel::Essential);
  CHECK(sameMotion(start.pose, relative, 0.005, 0.999));
  CHECK(start.inliers.size() >= 195);
}
