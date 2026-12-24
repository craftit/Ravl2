//! Similarities: joining reconstructions made at their own scale, and fixing or holding the scale of one made
//! from pictures alone.

#include <cmath>
#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/Geometry/Similarity3.hh"
#include "Ravl2/LeastSquares/CheckJacobian.hh"
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"
#include "SyntheticBundle.hh"

namespace
{
  using namespace Ravl2;
  using Catch::Approx;

  Similarity3<double> someSimilarity()
  {
    return {Quaternion<double>::fromRotationVector({0.4, -0.3, 0.9}), Vector<double, 3>(0.5, -1.2, 2.0), 2.5};
  }

  Isometry3<double> somePose(double a)
  {
    return {Quaternion<double>::fromRotationVector({0.1 * a, -0.2 + a, 0.3}), Vector<double, 3>(0.2 * a, -0.4, 1.5 + a)};
  }

  Vector<double, 3> centreOf(const Isometry3<double> &pose)
  {
    return pose.inverse()(Vector<double, 3>::Zero());
  }
}// namespace

TEST_CASE("Similarity3 composes, inverts, fits, and moves a camera with its world")
{
  const Similarity3<double> S = someSimilarity();
  const Similarity3<double> T(Quaternion<double>::fromRotationVector({-0.2, 0.1, 0.05}), Vector<double, 3>(1, 2, 3), 0.7);
  const Vector<double, 3> x(0.3, -0.7, 1.1);
  CHECK((S(x) - (S.scale() * S.rotation().toMatrix() * x + S.translation())).norm() < 1e-12);
  CHECK(((S * T)(x) - S(T(x))).norm() < 1e-12);
  CHECK((S.inverse()(S(x)) - x).norm() < 1e-12);
  CHECK(((S.matrix() * x.homogeneous()).head<3>() - S(x)).norm() < 1e-12);
  // A camera moved with its world sees each point along the same ray.
  const Isometry3<double> pose = somePose(0.3);
  const Isometry3<double> moved = poseInFrame(S, pose);
  const Vector<double, 3> seen = pose(x);
  const Vector<double, 3> seenMoved = moved(S(x));
  CHECK((seenMoved - S.scale() * seen).norm() < 1e-12);
  CHECK((centreOf(moved) - S(centreOf(pose))).norm() < 1e-12);
  // Fitting it back from points.
  std::vector<Point<double, 3>> from;
  std::vector<Point<double, 3>> to;
  for(int i = 0; i < 6; i++) {
    from.emplace_back(std::sin(i), std::cos(1.7 * i), 0.3 * i);
    to.push_back(S(from.back()));
  }
  Similarity3<double> fitted;
  REQUIRE(fitSimilarity(fitted, std::span<const Point<double, 3>>(from), std::span<const Point<double, 3>>(to)));
  CHECK(fitted.scale() == Approx(S.scale()).epsilon(1e-9));
  CHECK(Manifold<Similarity3<double>>::local(S, fitted).norm() < 1e-9);
  // Points on a line leave the turn about it free.
  for(int i = 0; i < 6; i++) {
    from[size_t(i)] = Point<double, 3>(i, 2 * i, -i);
    to[size_t(i)] = S(from[size_t(i)]);
  }
  CHECK_FALSE(fitSimilarity(fitted, std::span<const Point<double, 3>>(from), std::span<const Point<double, 3>>(to)));
}

TEST_CASE("Similarity residuals have Jacobians that agree with central differences")
{
  const Similarity3<double> S = someSimilarity();
  const Vector<double, 3> a(0.3, -0.7, 1.1);
  const Vector<double, 3> b(1.0, 0.2, -0.4);
  const Isometry3<double> poseA = somePose(0.2);
  // B near where S puts A, so the rotation residual is not tiny but not near pi either.
  Isometry3<double> poseB = poseInFrame(S, poseA);
  Vector<double, 6> off;
  off << 0.3, -0.2, 0.1, 0.05, 0.02, -0.04;
  retract(poseB, off);
  constexpr double tolerance = 1e-6;

  CHECK(checkJacobian<3>(S, [&](Vector<double, 3> &r, Matrix<double, 3, 7> *J, const Similarity3<double> &s) {
          similarityPointResidual<double, double>(r, J, nullptr, nullptr, s, a, b);
        }) < tolerance);
  CHECK(checkJacobian<3>(a, [&](Vector<double, 3> &r, Matrix<double, 3, 3> *J, const Vector<double, 3> &p) {
          similarityPointResidual<double, double>(r, nullptr, J, nullptr, S, p, b);
        }) < tolerance);
  CHECK(checkJacobian<3>(b, [&](Vector<double, 3> &r, Matrix<double, 3, 3> *J, const Vector<double, 3> &p) {
          similarityPointResidual<double, double>(r, nullptr, nullptr, J, S, a, p);
        }) < tolerance);

  CHECK(checkJacobian<6>(S, [&](Vector<double, 6> &r, Matrix<double, 6, 7> *J, const Similarity3<double> &s) {
          similarityPoseResidual<double, double>(r, J, nullptr, nullptr, s, poseA, poseB);
        }) < tolerance);
  CHECK(checkJacobian<6>(poseA, [&](Vector<double, 6> &r, Matrix<double, 6, 6> *J, const Isometry3<double> &p) {
          similarityPoseResidual<double, double>(r, nullptr, J, nullptr, S, p, poseB);
        }) < tolerance);
  CHECK(checkJacobian<6>(poseB, [&](Vector<double, 6> &r, Matrix<double, 6, 6> *J, const Isometry3<double> &p) {
          similarityPoseResidual<double, double>(r, nullptr, nullptr, J, S, poseA, p);
        }) < tolerance);

  CHECK(checkJacobian<1>(a, [&](Vector<double, 1> &r, Matrix<double, 1, 3> *J, const Vector<double, 3> &p) {
          r[0] = distanceResidual<double, double>(J, nullptr, p, b, 2.0);
        }) < tolerance);
  CHECK(checkJacobian<1>(b, [&](Vector<double, 1> &r, Matrix<double, 1, 3> *J, const Vector<double, 3> &p) {
          r[0] = distanceResidual<double, double>(nullptr, J, a, p, 2.0);
        }) < tolerance);
  CHECK(checkJacobian<1>(poseA, [&](Vector<double, 1> &r, Matrix<double, 1, 6> *J, const Isometry3<double> &p) {
          r[0] = centreDistanceResidual<double, double>(J, nullptr, p, poseB, 2.0);
        }) < tolerance);
  CHECK(checkJacobian<1>(poseB, [&](Vector<double, 1> &r, Matrix<double, 1, 6> *J, const Isometry3<double> &p) {
          r[0] = centreDistanceResidual<double, double>(nullptr, J, poseA, p, 2.0);
        }) < tolerance);

  // At agreement the residuals are zero.
  Vector<double, 6> r6;
  similarityPoseResidual<double, double>(r6, nullptr, nullptr, nullptr, S, poseA, poseInFrame(S, poseA));
  CHECK(r6.norm() < 1e-12);
}

TEST_CASE("SparseLM joins two reconstructions of one scene made at their own scales")
{
  // Reconstruction B is A moved by a similarity, with noise on its cameras and points. Find the similarity from
  // the cameras, the points, or both, starting from the identity.
  std::mt19937 rng(4);
  std::normal_distribution<double> noise(0.0, 1.0);
  const Similarity3<double> truth = someSimilarity();
  std::vector<Isometry3<double>> posesA;
  std::vector<Isometry3<double>> posesB;
  std::vector<Vector<double, 3>> pointsA;
  std::vector<Vector<double, 3>> pointsB;
  for(int i = 0; i < 8; i++) {
    posesA.push_back(somePose(0.2 * i));
    Isometry3<double> b = poseInFrame(truth, posesA.back());
    Vector<double, 6> e;
    e << 0.002 * noise(rng), 0.002 * noise(rng), 0.002 * noise(rng), 0.01 * noise(rng), 0.01 * noise(rng), 0.01 * noise(rng);
    retract(b, e);
    posesB.push_back(b);
  }
  for(int i = 0; i < 30; i++) {
    pointsA.emplace_back(std::sin(1.3 * i), std::cos(0.7 * i), 0.1 * i);
    pointsB.push_back(truth(pointsA.back()) + 0.01 * Vector<double, 3>(noise(rng), noise(rng), noise(rng)));
  }
  const auto useCameras = GENERATE(true, false);
  const auto usePoints = GENERATE(true, false);
  if(!useCameras && !usePoints)
    return;
  INFO("cameras " << useCameras << " points " << usePoints);
  Similarity3<double> S;
  SparseLM solver;
  const SparseLM::Block id = solver.addBlock(S);
  Vector<double, 6> poseSigmas;
  poseSigmas << 0.002, 0.002, 0.002, 0.01, 0.01, 0.01;
  const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) {
    const bool jac = acc.wantsJacobian();
    if(useCameras)
      for(size_t i = 0; i < posesA.size(); i++) {
        Vector<double, 6> r;
        Matrix<double, 6, 7> J;
        similarityPoseResidual<double, double>(r, jac ? &J : nullptr, nullptr, nullptr, S, posesA[i], posesB[i]);
        acc.addWithSigmas(0, r, poseSigmas, acc.block(id, J));
      }
    if(usePoints)
      for(size_t i = 0; i < pointsA.size(); i++) {
        Vector<double, 3> r;
        Matrix<double, 3, 7> J;
        similarityPointResidual<double, double>(r, jac ? &J : nullptr, nullptr, nullptr, S, pointsA[i], pointsB[i]);
        acc.add(0, r, 0.01, acc.block(id, J));
      }
  });
  INFO(toString(report));
  REQUIRE(report.converged());
  CHECK(S.scale() == Approx(truth.scale()).epsilon(0.01));
  CHECK(Manifold<Similarity3<double>>::local(truth, S).head<3>().norm() < 0.01);
  CHECK((S.translation() - truth.translation()).norm() < 0.05);
}

TEST_CASE("Bundle adjustment from pictures alone, with its scale free, given, or held")
{
  // Cameras and points from pictures alone: with the first camera held, the scale is the one direction nothing
  // fixes. Start everything 30% too large. Free, the solve must still converge to the noise and leave the
  // scale near where it started; with a known distance between two camera centres it must take that scale; held,
  // it must keep the scale it started with.
  using Test::BundleProblem;
  using Test::BundleSettings;
  BundleSettings settings;
  settings.points = 150;
  settings.outlierShare = 0;
  settings.pixelNoise = 0.5;
  BundleProblem problem = Test::makeBundleProblem(settings);
  const double startScale = 1.3;
  for(auto &pose : problem.poses)
    pose = Isometry3<double>(pose.rotation(), pose.translation() * startScale);
  for(auto &point : problem.points)
    point *= startScale;
  const size_t far = problem.poses.size() / 2;
  const double trueBaseline = (centreOf(problem.truePoses[0]) - centreOf(problem.truePoses[far])).norm();
  const double startBaseline = (centreOf(problem.poses[0]) - centreOf(problem.poses[far])).norm();

  enum class Scale { Free, Given, Held };
  const Scale mode = GENERATE(Scale::Free, Scale::Given, Scale::Held);
  const auto damping = GENERATE(DampingScale::Identity, DampingScale::Diagonal);
  INFO("mode " << int(mode) << " damping " << int(damping));
  SparseLM solver;
  solver.setGroupCount(2);
  std::vector<SparseLM::Block> poseIds;
  std::vector<SparseLM::Block> pointIds;
  for(auto &pose : problem.poses)
    poseIds.push_back(solver.addBlock(pose));
  for(auto &point : problem.points)
    pointIds.push_back(solver.addBlock(point, Eliminate::Schur));
  solver.setFixed(poseIds[0], true);
  const double length = mode == Scale::Given ? trueBaseline : startBaseline;
  LMOptions options;
  options.dampingScale = damping;
  options.maxIterations = 100;
  const SolveReport report = solver.solve(options, [&](auto &acc) {
    const bool jac = acc.wantsJacobian();
    for(const auto &obs : problem.observations) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 3> Jpoint;
      if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, problem.camera, problem.poses[obs.view],
                              problem.points[obs.point], obs.image))
        acc.add(0, r, 0.5, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
    }
    if(mode != Scale::Free) {
      Matrix<double, 1, 6> JA;
      Matrix<double, 1, 6> JB;
      const double r = centreDistanceResidual<double, double>(jac ? &JA : nullptr, jac ? &JB : nullptr, problem.poses[0], problem.poses[far], length);
      acc.add(1, r, 1e-5, acc.block(poseIds[0], JA), acc.block(poseIds[far], JB));
    }
  });
  INFO(toString(report));
  REQUIRE(report.converged());
  // About one unit of cost a residual at the noise: the reprojections are at the noise.
  const double perTerm = 2.0 * report.finalCost / double(problem.observations.size());
  CHECK(perTerm < 2.0);
  const double baseline = (centreOf(problem.poses[0]) - centreOf(problem.poses[far])).norm();
  if(mode == Scale::Free) {
    // Nothing moves it far along the free direction.
    CHECK(baseline / startBaseline == Approx(1.0).margin(0.05));
  } else {
    CHECK(baseline == Approx(length).epsilon(1e-4));
  }
  // Up to a similarity, the shape is right. (The first camera is held at its starting guess, a little turned
  // as well as 30% out, so compare after aligning by Umeyama's fit rather than assuming the gauge.)
  const std::vector<Point<double, 3>> estimated(problem.points.begin(), problem.points.end());
  const std::vector<Point<double, 3>> truePoints(problem.truePoints.begin(), problem.truePoints.end());
  Similarity3<double> alignment;
  REQUIRE(fitSimilarity(alignment, std::span<const Point<double, 3>>(estimated), std::span<const Point<double, 3>>(truePoints)));
  double sum = 0;
  for(size_t i = 0; i < estimated.size(); i++)
    sum += (alignment(estimated[i]) - truePoints[i]).squaredNorm();
  const double rms = std::sqrt(sum / double(estimated.size()));
  INFO("rms point error " << rms << ", baseline over start " << baseline / startBaseline);
  CHECK(rms < 0.003);
}
