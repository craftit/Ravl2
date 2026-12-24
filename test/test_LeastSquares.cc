#include <cstring>
#include <random>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/3D/PinholeCamera3.hh"
#include "Ravl2/Geometry/FitProjection.hh"
#include "Ravl2/LeastSquares/CheckJacobian.hh"
#include "Ravl2/LeastSquares/FitRobust.hh"
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/Ransac.hh"
#include "Ravl2/LeastSquares/Residuals.hh"

namespace
{
  using namespace Ravl2;
  using Catch::Approx;

  //! Uniform in [-1, 1], the same on every platform.
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  //! Two draws, one after the other (within one expression their order would differ between compilers).
  Vector<double, 2> unit2(std::mt19937 &rng)
  {
    const double a = unit(rng);
    const double b = unit(rng);
    return {a, b};
  }

  Vector<double, 3> unit3(std::mt19937 &rng)
  {
    const double a = unit(rng);
    const double b = unit(rng);
    const double c = unit(rng);
    return {a, b, c};
  }

  Isometry3<double> somePose()
  {
    return {Quaternion<double>::fromRotationVector({0.3, -0.2, 0.5}), {0.1, -0.05, 2.0}};
  }

  PinholeCamera0<double> someCamera()
  {
    return {600.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}})};
  }

  //! Points of a model about 0.4 across, and where a camera sees them at a pose.
  struct Scene {
    std::vector<Vector<double, 3>> model;
    std::vector<Point<double, 2>> image;
  };

  template <typename CameraT>
  Scene makeScene(const CameraT &camera, const Isometry3<double> &pose, size_t count, std::mt19937 &rng, double noise = 0.0)
  {
    Scene scene;
    for(size_t i = 0; i < count; i++) {
      const Vector<double, 3> X = unit3(rng) * 0.2;
      Point<double, 2> z;
      REQUIRE(camera.projectCheck(z, pose.transform(X)));
      const double n0 = unit(rng);
      const double n1 = unit(rng);
      z += Point<double, 2>(n0, n1) * noise;
      scene.model.push_back(X);
      scene.image.push_back(z);
    }
    return scene;
  }

  double poseDifference(const Isometry3<double> &a, const Isometry3<double> &b)
  {
    return (a.rotation() * b.rotation().inverse()).rotationVector().norm() + (a.translation() - b.translation()).norm();
  }
}// namespace

TEST_CASE("Quaternion rotation vectors go there and back")
{
  // fromMatrix in double (it must build with -Wdouble-promotion) and in each of its four branches.
  for(const Vector<double, 3> &w : {Vector<double, 3>(0.3, -0.2, 0.5), Vector<double, 3>(3.0, 0.1, 0.2), Vector<double, 3>(0.1, 3.0, 0.2),
                                    Vector<double, 3>(0.2, 0.1, 3.0)}) {
    const auto q = Quaternion<double>::fromRotationVector(w);
    const auto back = Quaternion<double>::fromMatrix(q.toMatrix());
    CHECK((back * q.inverse()).rotationVector().norm() < 1e-12);
  }

  const Vector<double, 3> w = GENERATE(Vector<double, 3>(0.3, -0.2, 0.5), Vector<double, 3>(1e-7, 2e-7, -1e-7),
                                       Vector<double, 3>(0, 0, 0), Vector<double, 3>(2.0, 1.5, -1.0));
  const auto q = Quaternion<double>::fromRotationVector(w);
  CHECK(q.isNormalised());
  CHECK((q.rotationVector() - w).norm() < 1e-12);
  if(w.norm() > 1e-3) {
    const auto viaAxis = Quaternion<double>::fromAngleAxis(w.norm(), w);
    CHECK((q.asVector() - viaAxis.asVector()).norm() < 1e-12);
  }
  // The same rotation with the other sign gives the same vector.
  CHECK((Quaternion<double>(Vector<double, 4>(-q.asVector())).rotationVector() - w).norm() < 1e-12);
}

TEST_CASE("Robust kernels: the weight is the slope of the cost and small errors are untouched")
{
  const RobustKernel kernel = GENERATE(RobustKernel::none(), RobustKernel::huber(1.5), RobustKernel::pseudoHuber(1.5),
                                       RobustKernel::cauchy(1.5), RobustKernel::tukey(1.5), RobustKernel::biGaussian(1.5, 9.0));
  CAPTURE(toString(kernel.kind));
  CHECK(kernel.rho(1e-8) == Approx(1e-8).epsilon(1e-6));
  CHECK(kernel.weight(1e-8) == Approx(1.0).epsilon(1e-6));
  for(const double s : {0.2, 1.0, 2.0, 3.0, 10.0}) {
    const double h = 1e-6;
    const double slope = (kernel.rho(s + h) - kernel.rho(s - h)) / (2 * h);
    CHECK(kernel.weight(s) == Approx(slope).margin(1e-6));
    CHECK(kernel.rho(s) <= s + 1e-12);
  }
  CHECK(kernel.isInlier(1.0));
  CHECK(kernel.isInlier(4.0) == (kernel.kind == RobustKernel::Kind::None));
  // Cost is continuous at the scale.
  CHECK(kernel.rho(2.25 - 1e-9) == Approx(kernel.rho(2.25 + 1e-9)).epsilon(1e-6));
}

TEST_CASE("robustScale is 1.4826 times the median size")
{
  std::vector<double> values {3.0, -1.0, 2.0, -5.0, 4.0};
  CHECK(robustScale(values) == Approx(1.4826 * 3.0));
  std::vector<double> even {1.0, -2.0, 3.0, 4.0};
  CHECK(robustScale(even) == Approx(1.4826 * 2.5));
  CHECK(robustScale({}) == 0.0);
}

TEST_CASE("Manifold steps follow the stated conventions")
{
  SECTION("Isometry3 steps on the left, rotation first, decoupled")
  {
    Isometry3<double> pose = somePose();
    const Isometry3<double> before = pose;
    Vector<double, 6> delta;
    delta << 0.02, -0.01, 0.03, 0.1, 0.2, -0.3;
    retract(pose, delta);
    const auto dq = Quaternion<double>::fromRotationVector(delta.head<3>());
    CHECK(((dq * before.rotation()).asVector() - pose.rotation().asVector()).norm() < 1e-12);
    CHECK((dq.rotate(before.translation()) + delta.tail<3>() - pose.translation()).norm() < 1e-12);
  }
  SECTION("UnitVector keeps unit length and its tangent is at right angles to it")
  {
    Vector<double, 9> v;
    v << -3, 1, 4, 1, -5, 9, 2, 6, 5;
    UnitVector<double, 9> u(v);
    const Matrix<double, 9, 8> basis = u.tangentBasis();
    CHECK((basis.transpose() * u.vector()).norm() < 1e-12);
    CHECK((basis.transpose() * basis - Matrix<double, 8, 8>::Identity()).norm() < 1e-12);
    Vector<double, 8> delta = Vector<double, 8>::Constant(0.1);
    retract(u, delta);
    CHECK(u.vector().norm() == Approx(1.0));
  }
  SECTION("A tuple steps its parts in order")
  {
    std::tuple<Isometry3<double>, double, Vector<double, 2>> state {somePose(), 1.0, Vector<double, 2>(2.0, 3.0)};
    static_assert(Manifold<decltype(state)>::tangentSize == 9);
    static_assert(Manifold<decltype(state)>::offset<2>() == 7);
    Vector<double, 9> delta = Vector<double, 9>::Zero();
    delta[5] = 0.5;
    delta[6] = 0.25;
    delta[8] = -1.0;
    retract(state, delta);
    CHECK(std::get<0>(state).translation()[2] == Approx(2.5));
    CHECK(std::get<1>(state) == Approx(1.25));
    CHECK(std::get<2>(state)[1] == Approx(2.0));
  }
}

TEST_CASE("Manifold local() is the step that retract() takes from one state to another")
{
  auto check = [](auto from, const auto &delta) {
    using StateT = decltype(from);
    StateT to = from;
    retract(to, delta);
    const auto back = Manifold<StateT>::local(from, to);
    CHECK((back - delta).norm() < 1e-9);
  };
  check(1.5, Vector<double, 1>(0.25));
  check(Vector<double, 3>(1, 2, 3), Vector<double, 3>(0.1, -0.2, 0.3));
  check(Quaternion<double>::fromRotationVector({0.3, -0.2, 1.0}), Vector<double, 3>(0.2, 0.1, -0.4));
  Vector<double, 6> poseStep;
  poseStep << 0.02, -0.01, 0.03, 0.1, 0.2, -0.3;
  check(somePose(), poseStep);
  check(UnitVector<double, 4>(Vector<double, 4>(1, -2, 0.5, 3)), Vector<double, 3>(0.1, -0.05, 0.2));
  check(std::tuple<Isometry3<double>, double>(somePose(), 2.0), (Vector<double, 7>() << poseStep, 0.5).finished());
  check(Similarity3<double>(somePose().rotation(), somePose().translation(), 1.7), (Vector<double, 7>() << poseStep, -0.3).finished());
}

TEST_CASE("Residual Jacobians agree with numerical differences")
{
  const Isometry3<double> pose = somePose();
  const Vector<double, 3> X {0.1, -0.15, 0.05};

  SECTION("Reprojection through a pinhole camera")
  {
    const auto camera = someCamera();
    const Point<double, 2> seen {200.0, 300.0};
    const double err = checkJacobian<2>(pose, [&](Vector<double, 2> &r, Matrix<double, 2, 6> *J, const Isometry3<double> &T) {
      REQUIRE(reprojectionResidual(r, J, camera, T, X, seen));
    });
    CHECK(err < 1e-6);
  }
  SECTION("Reprojection through a camera with lens distortion, float camera and data")
  {
    const PinholeCamera3<float> camera(PinholeCamera0<float>(600.0f, Point<float, 2>(240.0f, 320.0f), IndexRange<2>({{0, 479}, {0, 639}})), 0.1f, -0.05f);
    const Vector<float, 3> Xf = X.cast<float>();
    const Point<float, 2> seen {200.0f, 300.0f};
    // Float projection limits how fine a step can be resolved.
    const double err = checkJacobian<2>(
      pose,
      [&](Vector<double, 2> &r, Matrix<double, 2, 6> *J, const Isometry3<double> &T) {
        REQUIRE(reprojectionResidual(r, J, camera, T, Xf, seen));
      },
      1e-2);
    CHECK(err < 2e-2);
  }
  SECTION("Reprojection with respect to the point")
  {
    const auto camera = someCamera();
    const Point<double, 2> seen {200.0, 300.0};
    const double err = checkJacobian<2>(X, [&](Vector<double, 2> &r, Matrix<double, 2, 3> *J, const Vector<double, 3> &point) {
      REQUIRE(reprojectionResidual(r, static_cast<Matrix<double, 2, 6> *>(nullptr), J, camera, pose, point, seen));
    });
    CHECK(err < 1e-6);
  }
  SECTION("Point to plane")
  {
    const Vector<double, 3> normal = Vector<double, 3>(0.2, -0.3, 0.9).normalized();
    const Vector<double, 3> onPlane {0.0, 0.1, 2.1};
    const double err = checkJacobian<1>(pose, [&](Vector<double, 1> &r, Matrix<double, 1, 6> *J, const Isometry3<double> &T) {
      r[0] = pointToPlaneResidual(J, T, X, onPlane, normal);
    });
    CHECK(err < 1e-7);
  }
  SECTION("Point to point")
  {
    const double err = checkJacobian<3>(pose, [&](Vector<double, 3> &r, Matrix<double, 3, 6> *J, const Isometry3<double> &T) {
      pointToPointResidual(r, J, T, X, Vector<double, 3>(0.2, 0.1, 2.0));
    });
    CHECK(err < 1e-7);
  }
  SECTION("Point to plane, with respect to the point and to a bias of the reading")
  {
    const Vector<double, 3> normal = Vector<double, 3>(0.2, -0.3, 0.9).normalized();
    const Vector<double, 3> reading {0.0, 0.1, 2.1};
    const Vector<double, 3> ray = reading.normalized();
    Matrix<double, 1, 6> *noPose = nullptr;
    const double pointErr = checkJacobian<1>(X, [&](Vector<double, 1> &r, Matrix<double, 1, 3> *J, const Vector<double, 3> &point) {
      r[0] = pointToPlaneResidual(noPose, J, pose, point, reading, normal);
    });
    CHECK(pointErr < 1e-7);
    const double biasErr = checkJacobian<1>(0.003, [&](Vector<double, 1> &r, Matrix<double, 1, 1> *J, const double &bias) {
      double Jbias = 0;
      r[0] = pointToPlaneResidual<double, double>(nullptr, nullptr, &Jbias, pose, X, reading, normal, ray, bias);
      if(J != nullptr)
        (*J)(0, 0) = Jbias;
    });
    CHECK(biasErr < 1e-7);
    // A camera that reads 3 mm long: taking the bias off puts the plane 3 mm nearer along the ray.
    const double plain = pointToPlaneResidual<double, double>(nullptr, pose, X, reading, normal);
    const double biased = pointToPlaneResidual<double, double>(nullptr, nullptr, nullptr, pose, X, reading, normal, ray, 0.003);
    CHECK(biased - plain == Approx(0.003 * normal.dot(ray)));
    // The pose's Jacobian is that of the plain form.
    Matrix<double, 1, 6> Ja;
    Matrix<double, 1, 6> Jb;
    Matrix<double, 1, 3> Jpoint;
    CHECK(pointToPlaneResidual(&Ja, pose, X, reading, normal) == pointToPlaneResidual(&Jb, &Jpoint, pose, X, reading, normal));
    CHECK(Ja == Jb);
  }
  SECTION("Point to point, with respect to the point")
  {
    Matrix<double, 3, 6> *noPose = nullptr;
    const double err = checkJacobian<3>(X, [&](Vector<double, 3> &r, Matrix<double, 3, 3> *J, const Vector<double, 3> &point) {
      pointToPointResidual(r, noPose, J, pose, point, Vector<double, 3>(0.2, 0.1, 2.0));
    });
    CHECK(err < 1e-7);
  }
  SECTION("Relative pose of two unknown poses, near and far from the expected one")
  {
    const Isometry3<double> other(Quaternion<double>::fromRotationVector({-0.2, 0.5, 0.1}), {0.4, -0.1, 2.3});
    const Isometry3<double> offset = GENERATE(
      Isometry3<double>(Quaternion<double>::fromRotationVector({0.01, -0.02, 0.015}), {0.01, 0.0, -0.02}),
      Isometry3<double>(Quaternion<double>::fromRotationVector({-0.9, 0.4, 1.2}), {0.3, 0.2, 1.0}));
    const Isometry3<double> expected = offset * (other * pose.inverse());
    // The residual is the prior's residual of B * A^-1, and is zero when that is as expected.
    Vector<double, 6> r0;
    relativePoseResidual<double, double>(r0, nullptr, nullptr, pose, other, other * pose.inverse());
    CHECK(r0.norm() < 1e-12);
    const double errA = checkJacobian<6>(pose, [&](Vector<double, 6> &r, Matrix<double, 6, 6> *J, const Isometry3<double> &A) {
      relativePoseResidual<double, double>(r, J, nullptr, A, other, expected);
    });
    CHECK(errA < 1e-6);
    const double errB = checkJacobian<6>(other, [&](Vector<double, 6> &r, Matrix<double, 6, 6> *J, const Isometry3<double> &B) {
      relativePoseResidual<double, double>(r, nullptr, J, pose, B, expected);
    });
    CHECK(errB < 1e-6);
  }
  SECTION("A pose that is a product: the second factor's Jacobian is the product's times the adjoint of the first")
  {
    const Isometry3<double> rig(Quaternion<double>::fromRotationVector({0.1, 0.3, -0.2}), {0.05, 0.01, -0.02});
    const auto camera = someCamera();
    const Point<double, 2> seen {200.0, 300.0};
    const double err = checkJacobian<2>(pose, [&](Vector<double, 2> &r, Matrix<double, 2, 6> *J, const Isometry3<double> &T) {
      Matrix<double, 2, 6> Jc;
      REQUIRE(reprojectionResidual(r, J != nullptr ? &Jc : nullptr, camera, rig * T, X, seen));
      if(J != nullptr)
        *J = Jc * poseAdjoint(rig);
    });
    CHECK(err < 1e-6);
  }
  SECTION("Pose prior, near and far from the expected pose")
  {
    const Isometry3<double> expected = GENERATE(
      Isometry3<double>(Quaternion<double>::fromRotationVector({0.3, -0.2, 0.5}), {0.0, 0.0, 1.9}),
      Isometry3<double>(Quaternion<double>::fromRotationVector({-0.9, 0.4, 1.2}), {0.3, 0.2, 1.0}));
    const double err = checkJacobian<6>(pose, [&](Vector<double, 6> &r, Matrix<double, 6, 6> *J, const Isometry3<double> &T) {
      priorResidual(r, J, T, expected);
    });
    CHECK(err < 1e-6);
  }
  SECTION("Homography transfer, on a unit vector of its elements")
  {
    Vector<double, 9> v;
    v << 1.1, 0.1, 5.0, -0.2, 0.9, -3.0, 1e-4, -2e-4, 1.0;
    const UnitVector<double, 9> h(v);
    const double err = checkJacobian<2>(h, [&](Vector<double, 2> &r, Matrix<double, 2, 8> *J, const UnitVector<double, 9> &state) {
      const Matrix<double, 3, 3> H = Eigen::Map<const Eigen::Matrix<double, 3, 3, Eigen::RowMajor>>(state.vector().data());
      Matrix<double, 2, 9> Jh;
      REQUIRE(transferResidual<double>(r, J != nullptr ? &Jh : nullptr, H, Point<double, 2>(30.0, 40.0), Point<double, 2>(35.0, 33.0)));
      if(J != nullptr)
        *J = Jh * state.tangentBasis();
    });
    CHECK(err < 1e-6);
  }
}

TEST_CASE("Pose refinement recovers the pose from image points")
{
  std::mt19937 rng(7);
  const auto camera = someCamera();
  const Isometry3<double> truth = somePose();
  Isometry3<double> start = truth;
  Vector<double, 6> off;
  off << 0.05, -0.04, 0.06, 0.02, -0.03, 0.08;
  retract(start, off);

  SECTION("Exact data converges to the truth and reports it")
  {
    const Scene scene = makeScene(camera, truth, 40, rng);
    LMWorkspace<Isometry3<double>> ws;
    Isometry3<double> pose = start;
    LMOptions options;
    options.reportConditioning = true;
    const SolveReport report = refinePose(pose, ws, camera, std::span<const Vector<double, 3>>(scene.model), std::span<const Point<double, 2>>(scene.image), 1.0, options);
    INFO(toString(report));
    CHECK(report.converged());
    CHECK(report.iterations <= 10);
    CHECK(report.finalCost < 1e-12);
    CHECK(report.initialCost > 1.0);
    CHECK(poseDifference(pose, truth) < 1e-7);
    CHECK(ws.groupReport(0).terms == 40);
    CHECK(ws.initialGroupReport(0).rms() > 1.0);
    CHECK(ws.groupReport(0).rms() < 1e-5);
    CHECK(report.smallestEigenvalue > 0);
    CHECK(std::isfinite(report.conditionNumber));
    CHECK(ws.weakestDirection().norm() == Approx(1.0));
    CHECK(ws.covariance().has_value());
  }
  SECTION("A fifth of the matches wrong: a kernel finds the truth, plain least squares doesn't")
  {
    Scene scene = makeScene(camera, truth, 100, rng, 0.3);
    for(size_t i = 0; i < scene.image.size(); i += 5)
      scene.image[i] += unit2(rng) * 60.0;
    const std::span<const Vector<double, 3>> model(scene.model);
    const std::span<const Point<double, 2>> image(scene.image);

    LMWorkspace<Isometry3<double>> ws;
    Isometry3<double> plain = start;
    REQUIRE(refinePose(plain, ws, camera, model, image).usable());

    const RobustKernel kernel = GENERATE(RobustKernel::tukey(3.0), RobustKernel::cauchy(1.0), RobustKernel::huber(1.0));
    CAPTURE(toString(kernel.kind));
    LMOptions options;
    options.maxIterations = 50;
    Isometry3<double> robust = start;
    if(kernel.kind == RobustKernel::Kind::Tukey) {
      // A Tukey cut ignores everything beyond it: from this far away that is every match, and the solve says so.
      ws.group(0).kernel = kernel;
      const SolveReport far = refinePose(robust, ws, camera, model, image, 0.3, options);
      CHECK(far.reason == StopReason::AllOutliers);
      CHECK_FALSE(far.usable());
      CHECK(poseDifference(robust, start) < 1e-12);
      // So it is started wide and tightened.
      for(const double cut : {300.0, 60.0, 12.0}) {
        ws.group(0).kernel = RobustKernel::tukey(cut);
        REQUIRE(refinePose(robust, ws, camera, model, image, 0.3, options).usable());
      }
    }
    ws.group(0).kernel = kernel;
    ws.reset();
    const SolveReport report = refinePose(robust, ws, camera, model, image, 0.3, options);
    INFO(toString(report));
    CHECK(report.usable());
    CHECK(poseDifference(robust, truth) < 0.3 * poseDifference(plain, truth));
    CHECK(poseDifference(robust, truth) < 0.01);
    if(kernel.kind == RobustKernel::Kind::Tukey)
      CHECK(ws.groupReport(0).inlierShare() == Approx(0.8).margin(0.03));
    // The covariance is that of the inliers' fit: a pixel of noise is a small part of a degree.
    const auto cov = ws.covariance();
    REQUIRE(cov.has_value());
    CHECK(std::sqrt((*cov)(0, 0)) < 0.01);
  }
}

TEST_CASE("A solve gives the same bits each time and allocates nothing in its workspace")
{
  std::mt19937 rng(11);
  const auto camera = someCamera();
  const Isometry3<double> truth = somePose();
  const Scene scene = makeScene(camera, truth, 60, rng, 0.5);
  Isometry3<double> results[2];
  for(auto &pose : results) {
    LMWorkspace<Isometry3<double>> ws;
    ws.group(0).kernel = RobustKernel::huber(1.0);
    pose = Isometry3<double>(Quaternion<double>::fromRotationVector({0.25, -0.15, 0.45}), {0.08, -0.02, 2.1});
    refinePose(pose, ws, camera, std::span<const Vector<double, 3>>(scene.model), std::span<const Point<double, 2>>(scene.image));
  }
  CHECK(std::memcmp(results[0].rotation().asVector().data(), results[1].rotation().asVector().data(), 4 * sizeof(double)) == 0);
  CHECK(std::memcmp(results[0].translation().data(), results[1].translation().data(), 3 * sizeof(double)) == 0);
  static_assert(std::is_trivially_destructible_v<LMWorkspace<Isometry3<double>>>);
}

TEST_CASE("Depth on one flat face leaves directions unfixed and the report says which")
{
  // Points on the plane z = 2 seen square on: sliding in the plane and turning about its normal cost nothing.
  std::mt19937 rng(3);
  std::vector<Vector<double, 3>> points;
  for(int i = 0; i < 50; i++)
    points.emplace_back(unit3(rng).cwiseProduct(Vector<double, 3>(0.2, 0.2, 0.0)));
  const Vector<double, 3> normal {0, 0, 1};
  const Vector<double, 3> onPlane {0, 0, 2.0};

  LMWorkspace<Isometry3<double>> ws;
  Isometry3<double> pose(Quaternion<double>::fromRotationVector({0.05, -0.04, 0.3}), {0.01, 0.02, 1.9});
  LMOptions options;
  options.reportConditioning = true;
  const SolveReport report = solveLM(pose, ws, options, [&](auto &acc, const Isometry3<double> &T) {
    for(const auto &p : points) {
      Matrix<double, 1, 6> J;
      const double r = pointToPlaneResidual(acc.wantsJacobian() ? &J : nullptr, T, p, onPlane, normal);
      acc.add(0, r, J, 0.001);
    }
  });
  INFO(toString(report));
  CHECK(report.usable());
  CHECK(report.finalCost < 1e-10);
  CHECK(report.smallestEigenvalue < 1e-6 * ws.normalMatrix().diagonal().maxCoeff());
  CHECK(report.conditionNumber > 1e6);
  // The cheap estimates, which need no option, say so too.
  CHECK(report.weaklyConstrained());
  CHECK(toString(report).find("weakly constrained") != std::string::npos);
  // The weakest direction moves no point off the plane: no tilt (w_x, w_y) and no translation along the normal.
  const auto weak = ws.weakestDirection();
  CHECK(std::abs(weak[0]) < 1e-3);
  CHECK(std::abs(weak[1]) < 1e-3);
  CHECK(std::abs(weak[5]) < 1e-3);
  // The fixed parts are found all the same.
  CHECK(pose.translation()[2] == Approx(2.0).margin(1e-6));
  CHECK(pose.rotation().rotate(normal)[2] == Approx(1.0).margin(1e-9));
}

TEST_CASE("The report's cheap estimates find an open direction that is a mix of unknowns, and pass a healthy fit")
{
  // Depth on a tilted flat face: sliding along it moves every unknown a little, so no diagonal entry is small,
  // but the pivots show it.
  std::mt19937 rng(3);
  const Vector<double, 3> normal = Vector<double, 3>(0.3, -0.5, 0.8).normalized();
  const Vector<double, 3> onPlane {0.1, 0.0, 2.0};
  std::vector<Vector<double, 3>> points;
  for(int i = 0; i < 50; i++) {
    const Vector<double, 3> p = unit3(rng) * 0.2;
    points.push_back(p - normal * normal.dot(p));
  }
  auto fitTo = [&](bool withPoints) {
    LMWorkspace<Isometry3<double>> ws;
    Isometry3<double> pose(Quaternion<double>::fromRotationVector({0.02, -0.01, 0.03}), onPlane + Vector<double, 3>(0.01, 0.0, -0.02));
    return solveLM(pose, ws, LMOptions(), [&](auto &acc, const Isometry3<double> &T) {
      for(const auto &p : points) {
        Matrix<double, 1, 6> J;
        const double r = pointToPlaneResidual(acc.wantsJacobian() ? &J : nullptr, T, p, onPlane, normal);
        acc.add(0, r, J, 0.001);
        if(withPoints) {
          // Knowing where each point should be closes every direction.
          Vector<double, 3> r3;
          Matrix<double, 3, 6> J3;
          pointToPointResidual(r3, acc.wantsJacobian() ? &J3 : nullptr, T, p, Vector<double, 3>(p + onPlane));
          acc.add(0, r3, J3, 0.01);
        }
      }
    });
  };
  const SolveReport open = fitTo(false);
  INFO(toString(open));
  CHECK(open.usable());
  CHECK(open.diagonalRatio > 1e-4);
  CHECK(open.weakestPivot < 1e-10);
  CHECK(open.weaklyConstrained());
  CHECK(toString(open).find("weakly constrained") != std::string::npos);

  const SolveReport held = fitTo(true);
  INFO(toString(held));
  CHECK(held.converged());
  CHECK(held.diagonalRatio > 1e-4);
  CHECK(held.weakestPivot > 1e-4);
  CHECK_FALSE(held.weaklyConstrained(1e-6));
  CHECK(toString(held).find("weakly") == std::string::npos);
  // A solve that could not run has no estimates, and is not called weak.
  CHECK_FALSE(SolveReport().weaklyConstrained());
  // The tolerance is for the pivot. A spread diagonal alone is not a flag (real fits have ratios down to 1e-6);
  // a diagonal entry of nothing is, at any tolerance.
  SolveReport thin;
  thin.diagonalRatio = 1.2e-6;
  thin.weakestPivot = 7e-3;
  CHECK_FALSE(thin.weaklyConstrained(1e-4));
  thin.weakestPivot = 1e-13;
  CHECK(thin.weaklyConstrained(1e-6));
  thin.weakestPivot = 7e-3;
  thin.diagonalRatio = 3.6e-12;
  CHECK(thin.weaklyConstrained());
}

TEST_CASE("Directions the terms do not hold: every damping scale solves and mean-diagonal damping moves them least")
{
  // A flat face seen square on, 0.1 too near: sliding in the plane and turning about its normal cost nothing, and
  // nothing asks for them. The only right move is along the normal. Damping gives the first step a slight tilt
  // (the points are not centred), which is taken out again at another depth: that leaves the translation moved
  // sideways a little. The less the damping distorts the step, the less it moves.
  std::mt19937 rng(4);
  std::vector<Vector<double, 3>> points;
  for(int i = 0; i < 50; i++) {
    // One draw to a statement: the order of draws within one expression differs between compilers, and the
    // sizes checked below depend on where the points fall.
    const double px = unit(rng) * 0.2;
    const double py = unit(rng) * 0.2;
    points.emplace_back(px, py, 0.0);
  }
  const Vector<double, 3> normal {0, 0, 1};
  const Vector<double, 3> onPlane {0, 0, 2.0};
  const Isometry3<double> start(Quaternion<double>(), {0.013, -0.021, 1.9});

  auto run = [&](DampingScale scale, int iterations, SolveReport &report) {
    LMWorkspace<Isometry3<double>> ws;
    Isometry3<double> pose = start;
    LMOptions options;
    options.dampingScale = scale;
    options.maxIterations = iterations;
    report = solveLM(pose, ws, options, [&](auto &acc, const Isometry3<double> &T) {
      for(const auto &p : points) {
        Matrix<double, 1, 6> J;
        const double r = pointToPlaneResidual(acc.wantsJacobian() ? &J : nullptr, T, p, onPlane, normal);
        acc.add(0, r, J, 0.001);
      }
    });
    return pose;
  };
  // How far the centre of the face slid in its plane.
  auto slide = [&](const Isometry3<double> &pose) {
    const Vector<double, 3> moved = pose.translation() - start.translation();
    return std::hypot(moved[0], moved[1]);
  };

  const int iterations = GENERATE(1, 30);
  CAPTURE(iterations);
  SolveReport marquardt;
  SolveReport mean;
  const Isometry3<double> byMarquardt = run(DampingScale::Diagonal, iterations, marquardt);
  const Isometry3<double> byMean = run(DampingScale::MeanDiagonal, iterations, mean);
  INFO(toString(marquardt));
  INFO(toString(mean));
  CHECK(marquardt.usable());
  CHECK(mean.usable());
  CAPTURE(slide(byMean), slide(byMarquardt));
  // What matters is the order of the two, and that neither is large: the sizes depend on the points.
  CHECK(slide(byMean) < slide(byMarquardt));
  CHECK(slide(byMean) < 5e-4);
  CHECK(slide(byMarquardt) < 5e-3);
  CHECK(mean.finalCost < mean.initialCost * 1e-3);
  if(iterations > 1) {
    // Both find what the terms do hold.
    CHECK(mean.converged());
    CHECK(marquardt.converged());
    CHECK(byMean.translation()[2] == Approx(2.0).margin(1e-6));
    CHECK(byMarquardt.translation()[2] == Approx(2.0).margin(1e-6));
  }
}

TEST_CASE("Several unknowns together: a pose and a depth bias")
{
  // Depth readings of a surface, all too long by a bias, with image points to fix the pose.
  std::mt19937 rng(5);
  const auto camera = someCamera();
  const Isometry3<double> truth = somePose();
  const double trueBias = 0.013;
  const Scene scene = makeScene(camera, truth, 60, rng);
  std::vector<double> depths;
  for(const auto &X : scene.model)
    depths.push_back(truth.transform(X)[2] + trueBias);

  using StateT = std::tuple<Isometry3<double>, double>;
  StateT state {Isometry3<double>(Quaternion<double>::fromRotationVector({0.28, -0.22, 0.47}), {0.11, -0.04, 2.03}), 0.0};
  LMWorkspace<StateT, 2> ws;
  const SolveReport report = solveLM(state, ws, LMOptions(), [&](auto &acc, const StateT &s) {
    const auto &[T, bias] = s;
    for(size_t i = 0; i < scene.model.size(); i++) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 7> J = Matrix<double, 2, 7>::Zero();
      if(!reprojectionResidual(r, acc.wantsJacobian() ? &Jpose : nullptr, camera, T, scene.model[i], scene.image[i]))
        continue;
      if(acc.wantsJacobian())
        J.leftCols<6>() = Jpose;
      acc.add(0, r, J);
      // depth: (T X).z + bias - reading
      const Vector<double, 3> x = T.transform(scene.model[i]);
      Matrix<double, 1, 7> Jd;
      Jd.leftCols<6>() = transformedPointJacobian(x).row(2);
      Jd[6] = 1.0;
      acc.add(1, x[2] + bias - depths[i], Jd, 0.002);
    }
  });
  INFO(toString(report));
  CHECK(report.converged());
  CHECK(std::get<1>(state) == Approx(trueBias).margin(1e-7));
  CHECK(poseDifference(std::get<0>(state), truth) < 1e-6);
  CHECK(ws.groupReport(1).terms == 60);
  const auto cov = ws.covariance();
  REQUIRE(cov.has_value());
  CHECK((*cov)(6, 6) > 0);
}

TEST_CASE("Short solves in an outer loop carry their damping and tighten a kernel")
{
  // The pattern for fits that choose their terms afresh each round: two iterations a call.
  std::mt19937 rng(9);
  const auto camera = someCamera();
  const Isometry3<double> truth = somePose();
  Scene scene = makeScene(camera, truth, 80, rng, 0.2);
  for(size_t i = 0; i < scene.image.size(); i += 4)
    scene.image[i] += unit2(rng) * 40.0;

  LMWorkspace<Isometry3<double>> ws;
  Isometry3<double> pose = truth;
  Vector<double, 6> off;
  off << 0.03, -0.02, 0.04, 0.01, -0.02, 0.05;
  retract(pose, off);
  LMOptions options;
  options.maxIterations = 2;
  // Only the pose is wanted from each round, so the Jacobians of each round's last step are skipped.
  options.finalLinearisation = GENERATE(true, false);
  CHECK(ws.damping() == 0.0);
  double lastDamping = 0;
  for(double cut = 40.0; cut >= 2.0; cut *= 0.7) {
    ws.group(0).kernel = RobustKernel::tukey(cut);
    const SolveReport report = refinePose(pose, ws, camera, std::span<const Vector<double, 3>>(scene.model),
                                          std::span<const Point<double, 2>>(scene.image), 1.0, options);
    REQUIRE(report.usable());
    CHECK(report.iterations <= 2);
    lastDamping = ws.damping();
    CHECK(lastDamping > 0.0);
  }
  CHECK(lastDamping < 1e-3);// It fell from its starting value as steps were kept.
  CHECK(poseDifference(pose, truth) < 0.005);
  CHECK(ws.groupReport(0).inlierShare() == Approx(0.75).margin(0.05));
  ws.reset();
  CHECK(ws.damping() == 0.0);
}

TEST_CASE("Solves that cannot run say why and leave the state alone")
{
  LMWorkspace<Vector<double, 2>> ws;
  Vector<double, 2> x {1.0, 2.0};
  SECTION("No terms")
  {
    const SolveReport report = solveLM(x, ws, LMOptions(), [](auto &, const Vector<double, 2> &) {});
    CHECK(report.reason == StopReason::NoTerms);
    CHECK_FALSE(report.usable());
  }
  SECTION("Terms that are not finite")
  {
    const SolveReport report = solveLM(x, ws, LMOptions(), [](auto &acc, const Vector<double, 2> &) {
      acc.add(0, std::numeric_limits<double>::quiet_NaN(), Matrix<double, 1, 2>::Zero());
    });
    CHECK(report.reason == StopReason::NotFinite);
  }
  SECTION("No time")
  {
    LMOptions options;
    options.timeBudget = std::chrono::nanoseconds(0);
    const SolveReport report = solveLM(x, ws, options, [](auto &acc, const Vector<double, 2> &s) {
      acc.add(0, s, Matrix<double, 2, 2>::Identity());
    });
    CHECK(report.reason == StopReason::TimeBudget);
    CHECK(report.usable());
    CHECK(report.iterations == 0);
  }
  SECTION("An unknown no term depends on is left where it is, and there is no covariance")
  {
    const SolveReport report = solveLM(x, ws, LMOptions(), [](auto &acc, const Vector<double, 2> &s) {
      Matrix<double, 1, 2> J;
      J << 1.0, 0.0;
      acc.add(0, s[0] - 5.0, J);
    });
    CHECK(report.usable());
    CHECK(x[0] == Approx(5.0));
    CHECK(x[1] == 2.0);
    CHECK_FALSE(ws.covariance().has_value());
    return;
  }
  CHECK(x[0] == 1.0);
  CHECK(x[1] == 2.0);
}

TEST_CASE("Measurement noise: sigmas, an information matrix and implicit terms weigh terms alike")
{
  // Two readings of one number, the second ten times less certain: the fit is their weighted mean.
  LMWorkspace<double, 1> ws;
  SECTION("Sigma per term, and the covariance of the result")
  {
    double x = 0;
    solveLM(x, ws, LMOptions(), [](auto &acc, const double &s) {
      Matrix<double, 1, 1> J = Matrix<double, 1, 1>::Identity();
      acc.add(0, s - 1.0, J, 0.1);
      acc.add(0, s - 2.0, J, 1.0);
    });
    CHECK(x == Approx((100.0 + 2.0) / 101.0));
    CHECK((*ws.covariance())(0, 0) == Approx(1.0 / 101.0));
  }
  SECTION("Sigmas per element and an information matrix give the same answer")
  {
    double a = 0;
    double b = 0;
    const Vector<double, 2> sigmas {0.1, 1.0};
    const Matrix<double, 2, 1> J = Matrix<double, 2, 1>::Ones();
    solveLM(a, ws, LMOptions(), [&](auto &acc, const double &s) {
      acc.addWithSigmas(0, Vector<double, 2>(s - 1.0, s - 2.0), J, sigmas);
    });
    solveLM(b, ws, LMOptions(), [&](auto &acc, const double &s) {
      Matrix<double, 2, 2> W = Matrix<double, 2, 2>::Zero();
      W(0, 0) = 100.0;
      W(1, 1) = 1.0;
      acc.addWithInformation(0, Vector<double, 2>(s - 1.0, s - 2.0), J, W);
    });
    CHECK(a == Approx((100.0 + 2.0) / 101.0));
    CHECK(b == Approx(a));
  }
  SECTION("An implicit term is its Sampson error")
  {
    // A point z near the line y = m x: F = z_y - m z_x, with unit noise on z. Its whitened size is the
    // distance of the point from the line.
    const double m = 0.75;
    const Vector<double, 2> z {2.0, 3.0};
    Vector<double, 1> r = Vector<double, 1>::Zero();
    Matrix<double, 1, 1> J = Matrix<double, 1, 1>::Zero();
    const Vector<double, 1> F {z[1] - m * z[0]};
    const Matrix<double, 1, 1> Fx {-z[0]};
    Matrix<double, 1, 2> Fz;
    Fz << -m, 1.0;
    REQUIRE(whitenImplicit<1, 1, 2>(r, &J, F, Fx, Fz, Matrix<double, 2, 2>::Identity()));
    CHECK(std::abs(r[0]) == Approx(std::abs(z[1] - m * z[0]) / std::sqrt(1 + m * m)));
    CHECK(J(0, 0) == Approx(-z[0] / std::sqrt(1 + m * m)));
  }
}

TEST_CASE("RANSAC finds a line among outliers and is repeatable for a seed")
{
  std::mt19937 data(21);
  std::vector<Point<double, 2>> points;
  for(int i = 0; i < 100; i++) {
    const double x = 10.0 * unit(data);
    if(i % 3 == 0) {
      const double y = 10.0 * unit(data);
      points.emplace_back(x, y);
    } else {
      points.emplace_back(x, 0.5 * x + 1.0 + 0.01 * unit(data));
    }
  }
  struct Line {
    double slope = 0;
    double offset = 0;
  };
  auto run = [&](unsigned seed) {
    std::mt19937 rng(seed);
    RansacOptions options;
    options.inlierThreshold = 0.05;
    return ransac<Line>(
      points.size(), 2, options, rng,
      [&](std::span<const size_t> sample) -> std::optional<Line> {
        const auto &a = points[sample[0]];
        const auto &b = points[sample[1]];
        if(std::abs(a[0] - b[0]) < 1e-6)
          return std::nullopt;
        const double slope = (b[1] - a[1]) / (b[0] - a[0]);
        return Line {slope, a[1] - slope * a[0]};
      },
      [&](const Line &line, size_t i) { return sqr(points[i][1] - line.slope * points[i][0] - line.offset); });
  };
  const auto first = run(1);
  REQUIRE(first.has_value());
  CHECK(first->model.slope == Approx(0.5).margin(0.01));
  CHECK(first->model.offset == Approx(1.0).margin(0.05));
  CHECK(first->inliers.size() >= 60);
  CHECK(first->inliers.size() <= 70);
  CHECK(first->iterations < 500);// It stopped early.
  const auto again = run(1);
  REQUIRE(again.has_value());
  CHECK(again->model.slope == first->model.slope);
  CHECK(again->inliers == first->inliers);
  CHECK(again->iterations == first->iterations);

  std::mt19937 rng(1);
  CHECK_FALSE(ransac<Line>(1, 2, RansacOptions(), rng, [](std::span<const size_t>) { return std::optional<Line>(); },
                           [](const Line &, size_t) { return 0.0; }).has_value());
}

TEST_CASE("fitRobust finds a homography when a third of the matches are wrong")
{
  using RealT = float;
  Matrix<RealT, 3, 3> H;
  H << 1.1f, 0.08f, 12.0f,
    -0.05f, 0.95f, -7.0f,
    1e-4f, -2e-4f, 1.0f;
  const Projection<RealT, 2> truth(H);
  std::mt19937 data(33);
  std::vector<Point<RealT, 2>> org;
  std::vector<Point<RealT, 2>> newPos;
  size_t wrong = 0;
  for(int i = 0; i < 150; i++) {
    // One draw to a statement, so every compiler makes the same data.
    const Vector<double, 2> place = unit2(data);
    const Vector<double, 2> offset = unit2(data);
    const Point<RealT, 2> p(static_cast<RealT>(240.0 + 240.0 * place[0]), static_cast<RealT>(320.0 + 320.0 * place[1]));
    Point<RealT, 2> q = truth(p);
    if(i % 3 == 0) {
      q += (offset * 100.0).cast<RealT>();
      wrong++;
    } else {
      q += (offset * 0.3).cast<RealT>();
    }
    org.push_back(p);
    newPos.push_back(q);
  }

  // Plain least squares is pulled well off by the wrong matches.
  Projection<RealT, 2> plain;
  REQUIRE(fit(plain, newPos, org));

  RobustFitOptions options;
  options.ransac.inlierThreshold = 2.0;
  std::mt19937 rng(1);
  Projection<RealT, 2> proj;
  const auto found = fitRobust(proj, std::span<const Point<RealT, 2>>(newPos), std::span<const Point<RealT, 2>>(org), options, rng);
  REQUIRE(found.has_value());
  INFO(toString(found->report));
  CHECK(found->inliers.size() >= 150 - wrong);
  CHECK(found->inliers.size() <= 150 - wrong + 3);
  CHECK(found->rms < 0.5);
  double worst = 0;
  double worstPlain = 0;
  for(const auto &p : org) {
    worst = std::max(worst, static_cast<double>((proj(p) - truth(p)).norm()));
    worstPlain = std::max(worstPlain, static_cast<double>((plain(p) - truth(p)).norm()));
  }
  CHECK(worst < 0.3);
  CHECK(worstPlain > 3.0);

  // The same seed gives the same projection.
  std::mt19937 rng2(1);
  Projection<RealT, 2> proj2;
  REQUIRE(fitRobust(proj2, std::span<const Point<RealT, 2>>(newPos), std::span<const Point<RealT, 2>>(org), options, rng2).has_value());
  CHECK(proj2.matrix() == proj.matrix());

  // Too few matches.
  std::mt19937 rng3(1);
  CHECK_FALSE(fitRobust(proj2, std::span<const Point<RealT, 2>>(newPos).first(3), std::span<const Point<RealT, 2>>(org).first(3), options, rng3).has_value());
}
