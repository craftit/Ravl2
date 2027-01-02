#include <cstring>
#include <numbers>
#include <random>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"
#include "Ravl2/LeastSquares/DenseCholesky.hh"
#include "SyntheticBundle.hh"
#include "SyntheticMesh.hh"

namespace
{
  using namespace Ravl2;
  using Catch::Approx;
  using Ravl2::Test::BundleProblem;
  using Ravl2::Test::BundleSettings;

  //! Register a bundle problem's blocks and solve it. The first two poses are held, which fixes the frame and scale.
  SolveReport solveBundle(SparseLM &solver, BundleProblem &problem, Eliminate points, const LMOptions &options)
  {
    std::vector<SparseLM::Block> poseIds;
    std::vector<SparseLM::Block> pointIds;
    solver.clearBlocks();
    for(auto &pose : problem.poses)
      poseIds.push_back(solver.addBlock(pose));
    for(auto &point : problem.points)
      pointIds.push_back(solver.addBlock(point, points));
    problem.poses[0] = problem.truePoses[0];
    problem.poses[1] = problem.truePoses[1];
    solver.setFixed(poseIds[0], true);
    solver.setFixed(poseIds[1], true);
    return solver.solve(options, [&](auto &acc) {
      const bool jac = acc.wantsJacobian();
      for(const auto &obs : problem.observations) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> Jpose;
        Matrix<double, 2, 3> Jpoint;
        if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, problem.camera, problem.poses[obs.view],
                                problem.points[obs.point], obs.image))
          acc.add(0, r, 1.0, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
      }
    });
  }

  double worstPointError(const BundleProblem &problem)
  {
    double worst = 0;
    for(size_t i = 0; i < problem.points.size(); i++)
      worst = std::max(worst, (problem.points[i] - problem.truePoints[i]).norm());
    return worst;
  }

  double meanPointError(const BundleProblem &problem)
  {
    double sum = 0;
    for(size_t i = 0; i < problem.points.size(); i++)
      sum += (problem.points[i] - problem.truePoints[i]).norm();
    return sum / static_cast<double>(problem.points.size());
  }

  double worstPoseError(const BundleProblem &problem)
  {
    double worst = 0;
    for(size_t i = 0; i < problem.poses.size(); i++) {
      worst = std::max(worst, (problem.poses[i].rotation() * problem.truePoses[i].rotation().inverse()).rotationVector().norm()
                                + (problem.poses[i].translation() - problem.truePoses[i].translation()).norm());
    }
    return worst;
  }
}// namespace

TEST_CASE("Bundle adjustment recovers poses and points")
{
  BundleSettings settings;
  settings.viewsPerOrbit = 15;
  settings.points = 200;
  settings.pixelNoise = 0.0;
  settings.outlierShare = 0.0;
  LMOptions options;
  options.maxIterations = 50;

  SECTION("Exact data: the truth is found, by dense and by sparse factorisation alike")
  {
    const bool sparse = GENERATE(false, true);
    CAPTURE(sparse);
    BundleProblem problem = Test::makeBundleProblem(settings);
    SparseLM solver;
    if(sparse)
      solver.setDenseLimits(0, 2.0);
    const SolveReport report = solveBundle(solver, problem, Eliminate::Schur, options);
    INFO(toString(report));
    CHECK(report.converged());
    CHECK(solver.isDense() == !sparse);
    CHECK(solver.reducedSize() == 13 * 6);
    CHECK(report.finalCost < 1e-10);
    CHECK(worstPointError(problem) < 1e-6);
    CHECK(worstPoseError(problem) < 1e-6);
    CHECK(solver.groupReport(0).terms == problem.observations.size());
    CHECK(solver.initialGroupReport(0).rms() > 1.0);
  }
  SECTION("Eliminating the points gives the same answer as solving for everything at once")
  {
    settings.pixelNoise = 0.5;
    BundleProblem a = Test::makeBundleProblem(settings);
    BundleProblem b = a;
    SparseLM solverA;
    SparseLM solverB;
    const SolveReport reportA = solveBundle(solverA, a, Eliminate::Schur, options);
    const SolveReport reportB = solveBundle(solverB, b, Eliminate::No, options);
    CHECK(reportA.converged());
    CHECK(reportB.converged());
    CHECK(solverB.reducedSize() == 13 * 6 + 200 * 3);
    CHECK(reportA.finalCost == Approx(reportB.finalCost).epsilon(1e-6));
    for(size_t i = 0; i < a.poses.size(); i++)
      CHECK((a.poses[i].translation() - b.poses[i].translation()).norm() < 1e-5);
    // Noise of half a pixel leaves the points within a millimetre or so on average (those seen from three
    // neighbouring views are weaker).
    CHECK(meanPointError(a) < 0.002);
  }
  SECTION("Wrong matches: a kernel keeps the answer, and repeated runs give the same bits")
  {
    settings.pixelNoise = 0.5;
    settings.outlierShare = 0.05;
    const bool sparse = GENERATE(false, true);
    BundleProblem plain = Test::makeBundleProblem(settings);
    BundleProblem robust = plain;
    BundleProblem again = plain;
    SparseLM solver;
    if(sparse)
      solver.setDenseLimits(0, 2.0);
    REQUIRE(solveBundle(solver, plain, Eliminate::Schur, options).usable());
    solver.group(0).kernel = RobustKernel::huber(1.5);
    solver.setDamping(0);
    const SolveReport report = solveBundle(solver, robust, Eliminate::Schur, options);
    INFO(toString(report));
    CHECK(report.converged());
    // A point seen three times with one of them wrong can't be saved, so judge by the poses and the mean.
    INFO("poses " << worstPoseError(robust) << " plain " << worstPoseError(plain) << " points " << meanPointError(robust) << " plain "
                  << meanPointError(plain));
    CHECK(worstPoseError(robust) < 0.005);
    CHECK(worstPoseError(robust) < 0.5 * worstPoseError(plain));
    CHECK(meanPointError(robust) < 0.5 * meanPointError(plain));
    CHECK(solver.groupReport(0).inlierShare() < 0.97);

    SparseLM second;
    if(sparse)
      second.setDenseLimits(0, 2.0);
    second.group(0).kernel = RobustKernel::huber(1.5);
    solveBundle(second, again, Eliminate::Schur, options);
    CHECK(std::memcmp(again.points.data(), robust.points.data(), again.points.size() * sizeof(again.points[0])) == 0);
  }
  SECTION("Threads give the same bits as the calling thread alone")
  {
    // Enough points that their pairs are shared out (each thread is given at least 20000).
    settings.points = 4000;
    settings.pixelNoise = 0.5;
    settings.outlierShare = 0.05;
    options.maxIterations = 5;
    const BundleProblem start = Test::makeBundleProblem(settings);
    std::vector<BundleProblem> results;
    for(const unsigned threads : {1u, 3u, 0u}) {
      BundleProblem problem = start;
      SparseLM solver;
      solver.setThreads(threads);
      CHECK(solver.threads() == threads);
      solver.group(0).kernel = RobustKernel::huber(1.5);
      REQUIRE(solveBundle(solver, problem, Eliminate::Schur, options).usable());
      CHECK(solver.isDense());
      results.push_back(problem);
    }
    for(size_t k = 1; k < results.size(); k++) {
      CHECK(std::memcmp(results[k].points.data(), results[0].points.data(), start.points.size() * sizeof(start.points[0])) == 0);
      CHECK(std::memcmp(results[k].poses.data(), results[0].poses.data(), start.poses.size() * sizeof(start.poses[0])) == 0);
    }
  }
}

TEST_CASE("SparseLM picks dense or sparse factorisation by size and fill")
{
  // 40 poses: 228 unknowns in the reduced system, most of it in use.
  BundleSettings settings;
  settings.viewsPerOrbit = 40;
  settings.points = 400;
  LMOptions options;
  options.maxIterations = 3;
  BundleProblem problem = Test::makeBundleProblem(settings);
  SparseLM solver;
  CAPTURE(SparseLM::sparseBackend());
  SECTION("Small systems are always dense")
  {
    solveBundle(solver, problem, Eliminate::Schur, options);
    CHECK(solver.isDense());
  }
  SECTION("Above the always-dense size a full system stays dense and its fill is reported")
  {
    solver.setDenseLimits(100, 0.5);
    solveBundle(solver, problem, Eliminate::Schur, options);
    CHECK(solver.isDense());
    CHECK(solver.reducedFill() > 0.5);
    CHECK(solver.reducedFill() <= 1.0);
  }
  SECTION("A fill limit it does not reach makes it sparse")
  {
    solver.setDenseLimits(100, 1.5);
    solveBundle(solver, problem, Eliminate::Schur, options);
    CHECK_FALSE(solver.isDense());
  }
  SECTION("So does being too large for a dense matrix")
  {
    solver.setDenseLimits(100, 0.5, 200);
    solveBundle(solver, problem, Eliminate::Schur, options);
    CHECK_FALSE(solver.isDense());
    CHECK(solver.reducedFill() > 0.5);
  }
}

TEST_CASE("SparseLM's fast numerics agree with its repeatable numerics, and the default mode is followed")
{
  // 40 poses, factorised densely (228 unknowns), with noise and wrong matches.
  BundleSettings settings;
  settings.viewsPerOrbit = 40;
  settings.points = 400;
  LMOptions options;
  options.maxIterations = 20;
  const BundleProblem start = Test::makeBundleProblem(settings);
  const auto solveIn = [&](NumericsMode mode, BundleProblem &problem) {
    problem = start;
    SparseLM solver;
    solver.setNumerics(mode);
    const SolveReport report = solveBundle(solver, problem, Eliminate::Schur, options);
    CHECK(solver.isDense());
    return report;
  };
  CAPTURE(detail::fastCholeskyAvailable());
  BundleProblem repeatable;
  BundleProblem fast;
  const SolveReport reportRepeatable = solveIn(NumericsMode::Repeatable, repeatable);
  const SolveReport reportFast = solveIn(NumericsMode::Fast, fast);
  REQUIRE(reportRepeatable.converged());
  REQUIRE(reportFast.converged());
  CHECK(reportFast.iterations == reportRepeatable.iterations);
  CHECK(reportFast.finalCost == Approx(reportRepeatable.finalCost).epsilon(1e-10));
  for(size_t i = 0; i < start.poses.size(); i++) {
    CHECK((fast.poses[i].translation() - repeatable.poses[i].translation()).norm() < 1e-9);
    CHECK((fast.poses[i].rotation() * repeatable.poses[i].rotation().inverse()).rotationVector().norm() < 1e-9);
  }
  for(size_t i = 0; i < start.points.size(); i++)
    CHECK((fast.points[i] - repeatable.points[i]).norm() < 1e-9);

  // Default follows setDefaultNumerics(), whose own default is Repeatable: the same bits as asking for each.
  REQUIRE(defaultNumerics() == NumericsMode::Repeatable);
  BundleProblem byDefault;
  solveIn(NumericsMode::Default, byDefault);
  CHECK(std::memcmp(byDefault.points.data(), repeatable.points.data(), sizeof(repeatable.points[0]) * repeatable.points.size()) == 0);
  setDefaultNumerics(NumericsMode::Fast);
  solveIn(NumericsMode::Default, byDefault);
  setDefaultNumerics(NumericsMode::Default);
  CHECK(defaultNumerics() == NumericsMode::Repeatable);
  CHECK(std::memcmp(byDefault.points.data(), fast.points.data(), sizeof(fast.points[0]) * fast.points.size()) == 0);
}

TEST_CASE("The blocked dense Cholesky agrees with Eigen's, whatever the threads, and refuses what isn't positive definite")
{
  // 301 unknowns in blocks of 64 (the last a part block), so every step runs, with panels and trailing strips.
  const Eigen::Index n = 301;
  std::mt19937 rng(7);
  std::normal_distribution<double> normal;
  Eigen::MatrixXd m(n, n);
  for(Eigen::Index i = 0; i < m.size(); i++)
    m.data()[i] = normal(rng);
  const Eigen::MatrixXd spd = m * m.transpose() + double(n) * Eigen::MatrixXd::Identity(n, n);
  Eigen::VectorXd b(n);
  for(Eigen::Index i = 0; i < n; i++)
    b[i] = normal(rng);
  const Eigen::LLT<Eigen::MatrixXd> llt(spd);
  const Eigen::VectorXd expected = llt.solve(b);
  const Eigen::MatrixXd expectedL = llt.matrixL();

  const auto solve = [&](unsigned threads, std::ptrdiff_t block) {
    Eigen::MatrixXd a = spd;
    Eigen::VectorXd x(n);
    REQUIRE(detail::choleskySolveBlocked(a.data(), n, b.data(), x.data(), threads, block));
    return std::pair {Eigen::MatrixXd(a.triangularView<Eigen::Lower>()), x};
  };
  const auto [l1, x1] = solve(1, 64);
  CHECK((x1 - expected).norm() < 1e-12 * expected.norm());
  CHECK((l1 - expectedL).norm() < 1e-12 * expectedL.norm());// the factor in place, as SparseLM reads its diagonal
  // Threads share the strips: the same bits for any count.
  const auto [l4, x4] = solve(4, 64);
  CHECK(std::memcmp(x4.data(), x1.data(), sizeof(double) * size_t(n)) == 0);
  CHECK(std::memcmp(l4.data(), l1.data(), sizeof(double) * size_t(n * n)) == 0);
  // One block (the fast path for small systems) agrees too.
  {
    Eigen::MatrixXd a = spd;
    Eigen::VectorXd x(n);
    REQUIRE(detail::choleskySolveFast(a.data(), n, b.data(), x.data(), 4));
    CHECK((x - expected).norm() < 1e-12 * expected.norm());
  }
  // Not positive definite in a later block: refused.
  Eigen::MatrixXd bad = spd;
  bad(200, 200) = -1.0;
  Eigen::VectorXd x(n);
  CHECK_FALSE(detail::choleskySolveBlocked(bad.data(), n, b.data(), x.data(), 4, 64));
}

TEST_CASE("SparseLM handles blocks of mixed sizes linked in a chain")
{
  // A row of heights, each measured with noise and tied to its neighbours by a smoothness term, with one bias
  // shared by all the measurements and held by a prior. Solved sparsely: the chain is a band, and the bias
  // links to every height.
  const size_t count = 400;
  std::mt19937 rng(4);
  std::vector<double> truth(count);
  std::vector<double> measured(count);
  std::vector<double> heights(count, 0.0);
  const double trueBias = 0.3;
  for(size_t i = 0; i < count; i++) {
    truth[i] = std::sin(static_cast<double>(i) * 0.05);
    measured[i] = truth[i] + trueBias + 0.01 * Test::bundleUnit(rng);
  }
  double bias = 0.0;
  const bool sparse = GENERATE(false, true);
  SparseLM solver;
  // Sparse here by measurement: it starts dense, finds almost none of the matrix in use, and changes over.
  if(sparse)
    solver.setDenseLimits(0, 0.5);
  solver.setGroupCount(3);
  std::vector<SparseLM::Block> ids;
  for(auto &h : heights)
    ids.push_back(solver.addBlock(h));
  const SparseLM::Block biasId = solver.addBlock(bias);
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  const Matrix<double, 1, 1> minusOne = -one;
  LMOptions options;
  const SolveReport report = solver.solve(options, [&](auto &acc) {
    for(size_t i = 0; i < count; i++)
      acc.add(0, heights[i] + bias - measured[i], 0.01, acc.block(ids[i], one), acc.block(biasId, one));
    for(size_t i = 0; i + 1 < count; i++)
      acc.add(1, heights[i + 1] - heights[i], 0.1, acc.block(ids[i + 1], one), acc.block(ids[i], minusOne));
    acc.add(2, bias - trueBias, 0.001, acc.block(biasId, one));
  });
  INFO(toString(report));
  CHECK(report.converged());
  CHECK(solver.isDense() == !sparse);
  CHECK(solver.reducedSize() == count + 1);
  if(sparse)
    CHECK(solver.reducedFill() < 0.05);
  CHECK(bias == Approx(trueBias).margin(0.002));
  double worst = 0;
  for(size_t i = 0; i < count; i++)
    worst = std::max(worst, std::abs(heights[i] - truth[i]));
  CHECK(worst < 0.03);
  CHECK(solver.groupReport(1).terms == count - 1);
  // It is a linear problem: a few steps get there as the damping falls.
  CHECK(report.accepted <= 6);
}

TEST_CASE("Mesh offsets eliminated sparsely: a surface, poses, gains and a bias are recovered")
{
  Test::MeshSettings settings;
  LMOptions options;
  options.maxIterations = 60;
  options.costTolerance = 1e-12;

  SECTION("Exact data: the truth is found, and it is the answer found without eliminating the offsets")
  {
    Test::MeshProblem sparse = Test::makeMeshProblem(settings);
    Test::MeshProblem plain = sparse;
    SparseLM solverA;
    SparseLM solverB;
    const SolveReport reportA = Test::solveMesh(solverA, sparse, Eliminate::Sparse, options);
    const SolveReport reportB = Test::solveMesh(solverB, plain, Eliminate::No, options);
    INFO(toString(reportA));
    INFO(toString(reportB));
    CHECK(reportA.converged());
    CHECK(reportB.converged());
    // 7 free poses, 8 gain pairs and the bias are kept; the 144 offsets are not.
    CHECK(solverA.reducedSize() == 7 * 6 + 8 * 2 + 1);
    CHECK(solverB.reducedSize() == 7 * 6 + 8 * 2 + 1 + 144);
    CHECK(reportA.initialCost == Approx(reportB.initialCost).epsilon(1e-12));
    CHECK(reportA.iterations == reportB.iterations);
    CHECK(Test::meshError(sparse) < 2e-6);
    CHECK(Test::meshError(plain) < 2e-6);
    for(size_t i = 0; i < sparse.state.heights.size(); i++)
      CHECK(sparse.state.heights[i] == Approx(plain.state.heights[i]).margin(1e-7));
    CHECK(solverA.groupReport(0).terms == sparse.terms.size());
    CHECK(solverA.groupReport(3).terms == 100);
    CHECK(solverA.timings().interior > 0.0);
  }
  SECTION("Noisy data: close to the truth, and repeated runs give the same bits")
  {
    settings.noise = 0.0002;
    settings.width = 20;
    settings.views = 12;
    Test::MeshProblem first = Test::makeMeshProblem(settings);
    Test::MeshProblem second = first;
    SparseLM solverA;
    SparseLM solverB;
    const SolveReport report = Test::solveMesh(solverA, first, Eliminate::Sparse, options);
    Test::solveMesh(solverB, second, Eliminate::Sparse, options);
    INFO(toString(report));
    CHECK(report.converged());
    CHECK(Test::meshError(first) < 0.002);
    CHECK(std::memcmp(first.state.heights.data(), second.state.heights.data(), first.state.heights.size() * sizeof(double)) == 0);
    CHECK(first.state.depthBias == second.state.depthBias);
  }
  SECTION("Offsets alone, with every other block held")
  {
    Test::MeshProblem problem = Test::makeMeshProblem(settings);
    problem.state.poses = problem.truth.poses;
    problem.state.gains = problem.truth.gains;
    problem.state.depthBias = problem.truth.depthBias;
    SparseLM solver;
    solver.setGroupCount(1);
    std::vector<SparseLM::Block> ids;
    for(auto &h : problem.state.heights)
      ids.push_back(solver.addBlock(h, Eliminate::Sparse));
    const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
    const Matrix<double, 1, 1> minusOne = -one;
    const size_t W = problem.width;
    const SolveReport report = solver.solve(options, [&](auto &acc) {
      for(size_t v = 0; v < ids.size(); v++)
        acc.add(0, problem.state.heights[v] - problem.truth.heights[v], 0.001, acc.block(ids[v], one));
      for(size_t v = 0; v + W < ids.size(); v++)
        acc.add(0, problem.state.heights[v + W] - problem.state.heights[v] - (problem.truth.heights[v + W] - problem.truth.heights[v]), 0.001,
                acc.block(ids[v + W], one), acc.block(ids[v], minusOne));
    });
    INFO(toString(report));
    CHECK(report.converged());
    CHECK(solver.reducedSize() == 0);
    CHECK(Test::meshError(problem) < 1e-9);
  }
}

TEST_CASE("SparseLM links a scalar block to a larger block added before it")
{
  // Linear: r = a.x + s - c for a vector x and a scalar s. The link's block has one row and three columns.
  const bool sparse = GENERATE(false, true);
  const Eliminate scalarKind = GENERATE(Eliminate::No, Eliminate::Sparse);
  CAPTURE(sparse, static_cast<int>(scalarKind));
  const Vector<double, 3> xTrue {0.4, -1.2, 2.5};
  const double sTrue = 0.75;
  Vector<double, 3> x = Vector<double, 3>::Zero();
  double s = 0.0;
  SparseLM solver;
  if(sparse)
    solver.setDenseLimits(0, 2.0);
  const SparseLM::Block xId = solver.addBlock(x);
  const SparseLM::Block sId = solver.addBlock(s, scalarKind);
  LMOptions options;
  options.initialDamping = 1e-9;
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  const SolveReport report = solver.solve(options, [&](auto &acc) {
    for(int i = 0; i < 8; i++) {
      const double t = 0.7 * static_cast<double>(i);
      const Matrix<double, 1, 3> a {std::cos(t), std::sin(2.0 * t), 1.0 + 0.1 * t * t};
      acc.add(0, a.dot(x) + s - (a.dot(xTrue) + sTrue), 1.0, acc.block(xId, a), acc.block(sId, one));
    }
  });
  INFO(toString(report));
  CHECK(report.converged());
  CHECK(report.iterations <= 3);
  CHECK((x - xTrue).norm() < 1e-6);
  CHECK(s == Approx(sTrue).margin(1e-6));
}

TEST_CASE("SparseLM gives the marginal covariance of kept blocks")
{
  SECTION("Independent measurements of a vector and a scalar: the variances are the measurements'")
  {
    Vector<double, 3> x = Vector<double, 3>::Zero();
    double s = 0.0;
    SparseLM solver;
    const SparseLM::Block xId = solver.addBlock(x);
    const SparseLM::Block sId = solver.addBlock(s);
    const Matrix<double, 3, 3> I3 = Matrix<double, 3, 3>::Identity();
    const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
    auto terms = [&](auto &acc) {
      // Four readings of x at sigma 0.2, one of s at sigma 0.5.
      for(int i = 0; i < 4; i++)
        acc.add(0, x - Vector<double, 3>(1.0, 2.0, 3.0), 0.2, acc.block(xId, I3));
      acc.add(0, s - 4.0, 0.5, acc.block(sId, one));
    };
    CHECK_FALSE(solver.hasCovariance());
    REQUIRE(solver.solve(LMOptions(), terms).converged());
    CHECK_FALSE(solver.hasCovariance());
    REQUIRE(solver.computeCovariance(terms));
    CHECK(solver.hasCovariance());
    const Eigen::MatrixXd cx = solver.covariance(xId);
    REQUIRE(cx.rows() == 3);
    REQUIRE(cx.cols() == 3);
    CHECK((cx - Eigen::MatrixXd::Identity(3, 3) * (0.04 / 4.0)).norm() < 1e-12);
    CHECK(solver.covariance(sId)(0, 0) == Approx(0.25));
    CHECK(solver.covariance(xId, sId).norm() < 1e-12);
    // Holding a block: nothing to report for it, and the others are unchanged.
    solver.setFixed(sId, true);
    CHECK_FALSE(solver.hasCovariance());
    REQUIRE(solver.computeCovariance(terms));
    CHECK(solver.covariance(sId)(0, 0) == 0.0);
    CHECK(solver.covariance(xId)(1, 1) == Approx(0.01));
  }
  SECTION("Bundle adjustment: eliminating the points, or storing sparsely, does not change a pose's covariance")
  {
    BundleSettings settings;
    settings.pixelNoise = 0.5;
    LMOptions options;
    options.maxIterations = 30;
    std::array<Eigen::MatrixXd, 3> own;
    std::array<Eigen::MatrixXd, 3> cross;
    std::array<Eigen::MatrixXd, 3> pointCov;
    std::array<Eigen::MatrixXd, 3> pointPose;
    std::array<Eigen::MatrixXd, 3> pointPoint;
    for(size_t variant = 0; variant < 3; variant++) {
      BundleProblem problem = Test::makeBundleProblem(settings);
      SparseLM solver;
      if(variant == 2)
        solver.setDenseLimits(0, 2.0);
      // As solveBundle(), keeping the block ids and the term function.
      std::vector<SparseLM::Block> poseIds;
      std::vector<SparseLM::Block> pointIds;
      for(auto &pose : problem.poses)
        poseIds.push_back(solver.addBlock(pose));
      for(auto &point : problem.points)
        pointIds.push_back(solver.addBlock(point, variant == 0 ? Eliminate::No : Eliminate::Schur));
      problem.poses[0] = problem.truePoses[0];
      problem.poses[1] = problem.truePoses[1];
      solver.setFixed(poseIds[0], true);
      solver.setFixed(poseIds[1], true);
      auto terms = [&](auto &acc) {
        const bool jac = acc.wantsJacobian();
        for(const auto &obs : problem.observations) {
          Vector<double, 2> r;
          Matrix<double, 2, 6> Jpose;
          Matrix<double, 2, 3> Jpoint;
          if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, problem.camera, problem.poses[obs.view],
                                  problem.points[obs.point], obs.image))
            acc.add(0, r, 0.5, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
        }
      };
      REQUIRE(solver.solve(options, terms).converged());
      REQUIRE(solver.computeCovariance(terms));
      CHECK(solver.isDense() == (variant != 2));
      own[variant] = solver.covariance(poseIds[5]);
      cross[variant] = solver.covariance(poseIds[5], poseIds[9]);
      // A point's covariance, whether the point was kept or eliminated.
      pointCov[variant] = solver.covariance(pointIds[17]);
      REQUIRE(pointCov[variant].rows() == 3);
      // Between a point and a pose, and between two points, kept or eliminated.
      pointPose[variant] = solver.covariance(pointIds[17], poseIds[5]);
      REQUIRE(pointPose[variant].rows() == 3);
      REQUIRE(pointPose[variant].cols() == 6);
      CHECK((solver.covariance(poseIds[5], pointIds[17]) - pointPose[variant].transpose()).norm() <= 1e-9 * pointPose[variant].norm());
      pointPoint[variant] = solver.covariance(pointIds[17], pointIds[23]);
      CHECK((solver.covariance(pointIds[23], pointIds[17]) - pointPoint[variant].transpose()).norm() <= 1e-9 * pointPoint[variant].norm());
      CHECK((solver.covariance(pointIds[17], pointIds[17]) - pointCov[variant]).norm() == 0.0);
      CHECK(solver.covariance(pointIds[17], poseIds[0]).norm() == 0.0);
      CHECK((solver.covariance(poseIds[9], poseIds[5]) - cross[variant].transpose()).norm() <= 1e-9 * cross[variant].norm());
      CHECK(solver.covariance(poseIds[0]).norm() == 0.0);
      // Seen with half a pixel of noise from about a metre: known to well under a degree and a centimetre.
      CHECK(own[variant](0, 0) > 0.0);
      CHECK(std::sqrt(own[variant].diagonal().head<3>().maxCoeff()) < 0.01);
      CHECK(std::sqrt(own[variant].diagonal().tail<3>().maxCoeff()) < 0.01);
    }
    for(size_t variant = 1; variant < 3; variant++) {
      CAPTURE(variant);
      CHECK((own[variant] - own[0]).norm() < 1e-3 * own[0].norm());
      CHECK((cross[variant] - cross[0]).norm() < 1e-3 * own[0].norm());
      CHECK((pointCov[variant] - pointCov[0]).norm() < 1e-3 * pointCov[0].norm());
      CHECK((pointPose[variant] - pointPose[0]).norm() < 1e-3 * pointPose[0].norm());
      CHECK((pointPoint[variant] - pointPoint[0]).norm() < 1e-3 * pointPoint[0].norm());
    }
    // Not trivially zero: the point and the pose that sees it, and two points seen together, move together.
    CHECK(pointPose[0].norm() > 0.01 * std::sqrt(pointCov[0].norm() * own[0].norm()));
    CHECK(pointPoint[0].norm() > 0.01 * pointCov[0].norm());
    CHECK(pointCov[0](0, 0) > 0.0);
  }
  SECTION("Mesh offsets eliminated sparsely: the same covariance as keeping them")
  {
    Test::MeshSettings settings;
    settings.noise = 0.0002;
    LMOptions options;
    options.maxIterations = 60;
    std::array<double, 2> biasVariance {};
    std::array<double, 2> heightVariance {};
    std::array<double, 2> heightsCovariance {};
    std::array<double, 2> heightBias {};
    for(size_t variant = 0; variant < 2; variant++) {
      Test::MeshProblem problem = Test::makeMeshProblem(settings);
      SparseLM solver;
      bool covarianceOk = false;
      REQUIRE(Test::solveMesh(solver, problem, variant == 0 ? Eliminate::No : Eliminate::Sparse, options, &covarianceOk).usable());
      REQUIRE(covarianceOk);
      // The bias is the last block registered by solveMesh().
      biasVariance[variant] = solver.covariance(SparseLM::Block {static_cast<uint32_t>(solver.blockCount() - 1)})(0, 0);
      // The heights are the first blocks: one in the middle of the mesh, kept in one solve and eliminated in the other.
      const SparseLM::Block height {static_cast<uint32_t>(problem.width * 5 + 6)};
      const SparseLM::Block neighbour {static_cast<uint32_t>(problem.width * 5 + 7)};
      const SparseLM::Block bias {static_cast<uint32_t>(solver.blockCount() - 1)};
      heightVariance[variant] = solver.covariance(height)(0, 0);
      // Between two eliminated heights, and between an eliminated height and a kept block.
      heightsCovariance[variant] = solver.covariance(height, neighbour)(0, 0);
      heightBias[variant] = solver.covariance(height, bias)(0, 0);
      CHECK(solver.covariance(bias, height)(0, 0) == Approx(heightBias[variant]).epsilon(1e-12));
    }
    CHECK(heightVariance[0] > 0.0);
    CHECK(heightVariance[1] == Approx(heightVariance[0]).epsilon(1e-3));
    CHECK(biasVariance[0] > 0.0);
    CHECK(biasVariance[1] == Approx(biasVariance[0]).epsilon(1e-3));
    CHECK(std::abs(heightsCovariance[0]) > 0.01 * heightVariance[0]);
    CHECK(heightsCovariance[1] == Approx(heightsCovariance[0]).epsilon(1e-3));
    CHECK(std::abs(heightBias[0]) > 0.01 * std::sqrt(heightVariance[0] * biasVariance[0]));
    CHECK(heightBias[1] == Approx(heightBias[0]).epsilon(1e-3));
  }
  SECTION("A gauge left free: no covariance")
  {
    BundleProblem problem = Test::makeBundleProblem(BundleSettings());
    SparseLM solver;
    std::vector<SparseLM::Block> poseIds;
    std::vector<SparseLM::Block> pointIds;
    for(auto &pose : problem.poses)
      poseIds.push_back(solver.addBlock(pose));
    for(auto &point : problem.points)
      pointIds.push_back(solver.addBlock(point, Eliminate::Schur));
    auto terms = [&](auto &acc) {
      const bool jac = acc.wantsJacobian();
      for(const auto &obs : problem.observations) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> Jpose;
        Matrix<double, 2, 3> Jpoint;
        if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, problem.camera, problem.poses[obs.view],
                                problem.points[obs.point], obs.image))
          acc.add(0, r, 1.0, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
      }
    };
    if(solver.computeCovariance(terms)) {
      // Rounding can let a singular system through the factorisation: the variances are then enormous.
      CHECK(solver.covariance(poseIds[3]).diagonal().maxCoeff() > 1.0);
    } else {
      CHECK_FALSE(solver.hasCovariance());
    }
  }
}

TEST_CASE("SparseLM takes blocks whose size is known only at run time")
{
  // A polynomial of run-time degree through points whose heights share an unknown offset (a fixed-size block).
  // Linear, so the answer is that of the same fit with fixed-size blocks.
  const int degree = GENERATE(1, 4);
  const Eliminate kind = GENERATE(Eliminate::No, Eliminate::Sparse);
  const bool sparse = GENERATE(false, true);
  CAPTURE(degree, static_cast<int>(kind), sparse);
  const Eigen::Index count = degree + 1;
  Eigen::VectorXd trueCoefficients(count);
  for(Eigen::Index i = 0; i < count; i++)
    trueCoefficients[i] = 0.5 - 0.3 * static_cast<double>(i);
  const Vector<double, 2> trueShift {0.25, -1.5};

  Eigen::VectorXd coefficients = Eigen::VectorXd::Zero(count);
  Vector<double, 2> shift = Vector<double, 2>::Zero();
  SparseLM solver;
  if(sparse)
    solver.setDenseLimits(0, 2.0);
  const SparseLM::Block shiftId = solver.addBlock(shift);
  const SparseLM::Block coefficientsId = solver.addBlock(coefficients, kind);
  LMOptions options;
  options.initialDamping = 1e-9;
  auto terms = [&](auto &acc) {
    for(int i = 0; i < 12; i++) {
      const double t = -1.0 + 0.2 * static_cast<double>(i);
      Matrix<double, 2, Eigen::Dynamic> Jc(2, count);
      double power = 1.0;
      Vector<double, 2> predicted = shift;
      Vector<double, 2> measured = trueShift;
      for(Eigen::Index k = 0; k < count; k++) {
        // The polynomial goes into the first element, and with the other sign and half size into the second.
        Jc(0, k) = power;
        Jc(1, k) = -0.5 * power;
        predicted[0] += coefficients[k] * power;
        predicted[1] -= 0.5 * coefficients[k] * power;
        measured[0] += trueCoefficients[k] * power;
        measured[1] -= 0.5 * trueCoefficients[k] * power;
        power *= t;
      }
      const Matrix<double, 2, 2> Js = Matrix<double, 2, 2>::Identity();
      acc.add(0, predicted - measured, 0.1, acc.block(coefficientsId, Jc), acc.block(shiftId, Js));
    }
    // The first coefficient and the shift's first element add to the same thing: a prior separates them.
    const Vector<double, 2> expected = trueShift;
    const Matrix<double, 2, 2> I2 = Matrix<double, 2, 2>::Identity();
    acc.add(0, shift - expected, 1.0, acc.block(shiftId, I2));
  };
  const SolveReport report = solver.solve(options, terms);
  INFO(toString(report));
  CHECK(report.converged());
  CHECK(report.iterations <= 3);
  CHECK((coefficients - trueCoefficients).norm() < 1e-6);
  CHECK((shift - trueShift).norm() < 1e-6);
  CHECK(solver.reducedSize() == (kind == Eliminate::No ? static_cast<size_t>(count) + 2 : size_t(2)));
  // Its covariance has its run-time size.
  REQUIRE(solver.computeCovariance(terms));
  const Eigen::MatrixXd covariance = solver.covariance(coefficientsId);
  CHECK(covariance.rows() == count);
  CHECK(covariance(0, 0) > 0.0);
  CHECK((covariance - covariance.transpose()).norm() < 1e-9 * covariance.norm());
}

TEST_CASE("SparseLM blocks can be removed and added between solves, as a window slides along a track")
{
  // Poses along a line, each tied to the next by a measured step, and the first of the window to where it was
  // last found. The window holds five poses and moves along one at a time.
  const size_t length = 12;
  const size_t window = 5;
  std::vector<Vector<double, 3>> truth;
  for(size_t i = 0; i < length; i++)
    truth.emplace_back(0.1 * static_cast<double>(i), 0.02 * std::sin(0.7 * static_cast<double>(i)), 1.0);
  std::vector<Vector<double, 3>> estimate(length, Vector<double, 3>::Zero());
  estimate[0] = truth[0];

  SparseLM solver;
  std::vector<SparseLM::Block> ids(length);
  const Matrix<double, 3, 3> I3 = Matrix<double, 3, 3>::Identity();
  const Matrix<double, 3, 3> minusI3 = -I3;
  size_t first = 0;
  size_t last = 0;// One past the newest in the window.
  auto terms = [&](auto &acc) {
    acc.add(0, estimate[first] - truth[first], 0.01, acc.block(ids[first], I3));
    for(size_t i = first; i + 1 < last; i++)
      acc.add(0, (estimate[i + 1] - estimate[i]) - (truth[i + 1] - truth[i]), 0.01, acc.block(ids[i + 1], I3), acc.block(ids[i], minusI3));
  };
  uint32_t highestHandle = 0;
  for(size_t newest = 0; newest < length; newest++) {
    ids[newest] = solver.addBlock(estimate[newest]);
    highestHandle = std::max(highestHandle, ids[newest].index);
    last = newest + 1;
    if(last - first > window) {
      solver.removeBlock(ids[first]);
      first++;
    }
    CHECK(solver.blockCount() == last - first);
    const SolveReport report = solver.solve(LMOptions(), terms);
    INFO(toString(report));
    REQUIRE(report.usable());
    CHECK(solver.reducedSize() == 3 * (last - first));
    for(size_t i = first; i < last; i++)
      CHECK((estimate[i] - truth[i]).norm() < 1e-6);
  }
  // Handles were reused: no more were ever made than the window holds, plus the one being added.
  CHECK(highestHandle <= window);
  // A removed block's estimate is left as it was.
  CHECK((estimate[0] - truth[0]).norm() < 1e-6);
}

TEST_CASE("SparseLM marginalises the blocks that leave a sliding window, giving the batch solution")
{
  // Points on a track, each tied to the next and to the one after by noisy steps, the first tied to where it
  // is known to be. The terms are linear, so marginalising is exact wherever it is done: the window's final
  // estimates must be those of solving the whole track at once.
  const size_t length = 14;
  const size_t window = 4;
  std::mt19937 rng(21);
  std::normal_distribution<double> noise(0.0, 0.01);
  std::vector<Vector<double, 2>> truth;
  for(size_t i = 0; i < length; i++)
    truth.emplace_back(0.1 * static_cast<double>(i), 0.05 * std::sin(0.5 * static_cast<double>(i)));
  struct Step {
    size_t a = 0;
    size_t b = 0;
    Vector<double, 2> measured;
  };
  std::vector<Step> steps;
  for(size_t i = 0; i + 1 < length; i++)
    for(size_t k = 1; k <= 2 && i + k < length; k++)
      steps.push_back({i, i + k, truth[i + k] - truth[i] + Vector<double, 2>(noise(rng), noise(rng))});
  const Matrix<double, 2, 2> I2 = Matrix<double, 2, 2>::Identity();
  const Matrix<double, 2, 2> minusI2 = -I2;

  auto solveTrack = [&](bool slide) {
    std::vector<Vector<double, 2>> estimate(length, Vector<double, 2>::Zero());
    std::vector<SparseLM::Block> ids(length);
    std::vector<uint8_t> present(length, 0);
    SparseLM solver;
    solver.setGroupCount(2);
    auto terms = [&](auto &acc) {
      if(present[0] != 0)
        acc.add(0, estimate[0] - truth[0], 0.01, acc.block(ids[0], I2));
      for(const Step &step : steps)
        if(present[step.a] != 0 && present[step.b] != 0)
          acc.add(0, (estimate[step.b] - estimate[step.a]) - step.measured, 0.01, acc.block(ids[step.b], I2), acc.block(ids[step.a], minusI2));
    };
    size_t first = 0;
    for(size_t newest = 0; newest < length; newest++) {
      if(newest > 0)
        estimate[newest] = estimate[newest - 1];
      ids[newest] = solver.addBlock(estimate[newest]);
      present[newest] = 1;
      if(!slide && newest + 1 < length)
        continue;
      if(slide && newest + 1 - first > window) {
        // Move the oldest off the optimum first: with linear terms the prior must not depend on where it is made.
        estimate[first] += Vector<double, 2>(0.03, -0.02);
        REQUIRE(solver.marginalise(ids[first], terms, 1));
        present[first] = 0;
        first++;
      }
      const SolveReport report = solver.solve(LMOptions(), terms);
      INFO(toString(report));
      REQUIRE(report.usable());
      if(slide && newest > window)
        CHECK(solver.priorCount() == 1);
    }
    return estimate;
  };
  const std::vector<Vector<double, 2>> batch = solveTrack(false);
  const std::vector<Vector<double, 2>> slid = solveTrack(true);
  for(size_t i = length - window; i < length; i++)
    CHECK((slid[i] - batch[i]).norm() < 1e-9);
  // Without the prior the window would have nothing to hold it in place: what marginalising keeps matters.
  CHECK((batch[length - 1] - truth[length - 1]).norm() < 0.05);
}

TEST_CASE("SparseLM's prior from marginalised poses keeps the optimum and the covariance of the poses that stay")
{
  // A loop of poses measured relative to each other, the first held. Marginalise three at the optimum: the
  // others must stay where they are, and be known as well as before (the marginal covariance is unchanged).
  const size_t n = 9;
  std::vector<Isometry3<double>> truth;
  for(size_t i = 0; i < n; i++) {
    const double turn = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
    truth.emplace_back(Quaternion<double>::fromRotationVector({0.1 * std::sin(turn), turn, 0.05}), Vector<double, 3>(std::sin(turn), 0.1 * std::cos(2 * turn), 2.0 - std::cos(turn)));
  }
  std::mt19937 rng(5);
  struct Link {
    size_t a = 0;
    size_t b = 0;
    Isometry3<double> measured;
  };
  std::vector<Link> links;
  Vector<double, 6> sigmas;
  sigmas << 0.002, 0.002, 0.002, 0.001, 0.001, 0.001;
  for(size_t i = 0; i < n; i++)
    for(size_t k = 1; k <= 2; k++) {
      const size_t b = (i + k) % n;
      Isometry3<double> measured = truth[b] * truth[i].inverse();
      Vector<double, 6> e;
      for(int c = 0; c < 6; c++)
        e[c] = Test::bundleUnit(rng) * sigmas[c];
      retract(measured, e);
      links.push_back({i, b, measured});
    }
  auto run = [&](bool viaRemove) {
    std::vector<Isometry3<double>> poses = truth;
    std::vector<uint8_t> present(n, 1);
    SparseLM solver;
    solver.setGroupCount(2);
    std::vector<SparseLM::Block> ids;
    for(auto &pose : poses)
      ids.push_back(solver.addBlock(pose));
    solver.setFixed(ids[0], true);
    auto terms = [&](auto &acc) {
      for(const Link &link : links) {
        if(present[link.a] == 0 || present[link.b] == 0)
          continue;
        Vector<double, 6> r;
        Matrix<double, 6, 6> JA;
        Matrix<double, 6, 6> JB;
        const bool jac = acc.wantsJacobian();
        relativePoseResidual(r, jac ? &JA : nullptr, jac ? &JB : nullptr, poses[link.a], poses[link.b], link.measured);
        acc.addWithSigmas(0, r, sigmas, acc.block(ids[link.a], JA), acc.block(ids[link.b], JB));
      }
    };
    LMOptions options;
    options.costTolerance = 1e-14;
    options.stepTolerance = 1e-14;
    REQUIRE(solver.solve(options, terms).usable());
    REQUIRE(solver.computeCovariance(terms));
    const std::vector<Isometry3<double>> optimum = poses;
    std::vector<Eigen::MatrixXd> before;
    for(size_t i = 4; i < n; i++)
      before.push_back(solver.covariance(ids[i]));
    const Eigen::MatrixXd crossBefore = solver.covariance(ids[5], ids[8]);

    // Marginalise two together, then one more: the second folds the first prior into its own.
    const std::array<SparseLM::Block, 2> leaving {ids[1], ids[2]};
    REQUIRE(solver.marginalise(leaving, terms, 1));
    present[1] = present[2] = 0;
    CHECK(solver.priorCount() == 1);
    REQUIRE(solver.marginalise(ids[3], terms, 1));
    present[3] = 0;
    CHECK(solver.priorCount() == 1);
    CHECK(solver.blockCount() == n - 3);

    const SolveReport report = solver.solve(options, terms);
    INFO(toString(report));
    REQUIRE(report.usable());
    for(size_t i = 4; i < n; i++) {
      CHECK((poses[i].translation() - optimum[i].translation()).norm() < 1e-8);
      CHECK(Manifold<Isometry3<double>>::local(optimum[i], poses[i]).norm() < 1e-8);
    }
    REQUIRE(solver.computeCovariance(terms));
    for(size_t i = 4; i < n; i++) {
      const Eigen::MatrixXd after = solver.covariance(ids[i]);
      INFO("pose " << i);
      CHECK((after - before[i - 4]).norm() < 1e-6 * before[i - 4].norm());
    }
    CHECK((solver.covariance(ids[5], ids[8]) - crossBefore).norm() < 1e-6 * crossBefore.norm());

    // Moving the poses off the optimum: the prior pulls them back to it, as the terms it replaced would have.
    for(size_t i = 4; i < n; i++) {
      Vector<double, 6> push;
      push << 0.01, -0.02, 0.01, 0.02, 0.01, -0.01;
      retract(poses[i], push);
    }
    // Start the damping afresh: the solves to 1e-14 above left it high, for steps too small to see here.
    solver.setDamping(0);
    REQUIRE(solver.solve(options, terms).usable());
    for(size_t i = 4; i < n; i++)
      CHECK(Manifold<Isometry3<double>>::local(optimum[i], poses[i]).norm() < 1e-6);

    // Pose 4 leaves too, its links dropped first so that only the prior is on it. Removing it marginalises it
    // out of the prior, as marginalise() does.
    present[4] = 0;
    if(viaRemove)
      solver.removeBlock(ids[4]);
    else
      REQUIRE(solver.marginalise(ids[4], terms, 1));
    CHECK(solver.priorCount() == 1);
    solver.setDamping(0);
    REQUIRE(solver.solve(options, terms).usable());
    solver.clearPriors();
    CHECK(solver.priorCount() == 0);
    return poses;
  };
  const std::vector<Isometry3<double>> removed = run(true);
  const std::vector<Isometry3<double>> marginalised = run(false);
  for(size_t i = 5; i < n; i++)
    CHECK(Manifold<Isometry3<double>>::local(marginalised[i], removed[i]).norm() < 1e-9);
}

TEST_CASE("SparseLM closes a loop of poses from relative poses, by sigmas or an information matrix alike")
{
  // Twelve poses round a circle, each measured relative to the one before, and the last relative to the first.
  // The start has drifted; the loop closure spreads the error round.
  const size_t n = 12;
  std::vector<Isometry3<double>> truth;
  for(size_t i = 0; i < n; i++) {
    const double turn = 2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(n);
    truth.emplace_back(Quaternion<double>::fromRotationVector({0.1 * std::sin(turn), turn, 0.05}), Vector<double, 3>(std::sin(turn), 0.1 * std::cos(2 * turn), 2.0 - std::cos(turn)));
  }
  std::mt19937 rng(8);
  struct Link {
    size_t a = 0;
    size_t b = 0;
    Isometry3<double> measured;
  };
  std::vector<Link> links;
  Vector<double, 6> sigmas;
  sigmas << 0.002, 0.002, 0.002, 0.001, 0.001, 0.001;// radians, metres
  for(size_t i = 0; i < n; i++) {
    const size_t b = (i + 1) % n;
    Isometry3<double> measured = truth[b] * truth[i].inverse();
    Vector<double, 6> noise;
    for(int k = 0; k < 6; k++)
      noise[k] = Test::bundleUnit(rng) * sigmas[k];
    retract(measured, noise);
    links.push_back({i, b, measured});
  }
  // Start by chaining the measurements with a drift added at each step.
  std::vector<Isometry3<double>> start {truth[0]};
  for(size_t i = 0; i + 1 < n; i++) {
    Isometry3<double> next = links[i].measured * start[i];
    Vector<double, 6> drift;
    drift << 0.01, -0.02, 0.01, 0.01, 0.005, -0.01;
    retract(next, drift);
    start.push_back(next);
  }
  auto worstError = [&](const std::vector<Isometry3<double>> &poses) {
    double worst = 0;
    for(size_t i = 0; i < n; i++)
      worst = std::max(worst, (poses[i].translation() - truth[i].translation()).norm());
    return worst;
  };
  auto solveWith = [&](bool information, std::vector<Isometry3<double>> &poses) {
    poses = start;
    SparseLM solver;
    std::vector<SparseLM::Block> ids;
    for(auto &pose : poses)
      ids.push_back(solver.addBlock(pose));
    solver.setFixed(ids[0], true);
    const Matrix<double, 6, 6> W = sigmas.cwiseInverse().cwiseAbs2().asDiagonal();
    return solver.solve(LMOptions(), [&](auto &acc) {
      for(const Link &link : links) {
        Vector<double, 6> r;
        Matrix<double, 6, 6> JA;
        Matrix<double, 6, 6> JB;
        const bool jac = acc.wantsJacobian();
        relativePoseResidual(r, jac ? &JA : nullptr, jac ? &JB : nullptr, poses[link.a], poses[link.b], link.measured);
        if(information)
          acc.addWithInformation(0, r, W, acc.block(ids[link.a], JA), acc.block(ids[link.b], JB));
        else
          acc.addWithSigmas(0, r, sigmas, acc.block(ids[link.a], JA), acc.block(ids[link.b], JB));
      }
    });
  };
  std::vector<Isometry3<double>> bySigmas;
  std::vector<Isometry3<double>> byInformation;
  const SolveReport report = solveWith(false, bySigmas);
  INFO(toString(report));
  CHECK(report.converged());
  CHECK(worstError(start) > 0.05);
  CHECK(worstError(bySigmas) < 0.01);
  // Twelve terms of six residuals with noise within one sigma, less the 66 unknowns: a cost of a few units.
  CHECK(report.finalCost < 12.0);
  const SolveReport report2 = solveWith(true, byInformation);
  CHECK(report2.finalCost == Approx(report.finalCost).epsilon(1e-9));
  for(size_t i = 0; i < n; i++)
    CHECK((bySigmas[i].translation() - byInformation[i].translation()).norm() < 1e-9);
}

TEST_CASE("SparseLM leaves free a direction its information matrix says nothing about")
{
  // Two numbers, a reading of each, and a constraint on their difference only: the information of the
  // constraint is singular. The sum stays as the readings have it and the difference is pulled to the constraint.
  Vector<double, 2> x {0.0, 0.0};
  SparseLM solver;
  const SparseLM::Block id = solver.addBlock(x);
  Matrix<double, 2, 2> W;
  W << 1.0, -1.0, -1.0, 1.0;// information on x0 - x1 only
  const Matrix<double, 2, 2> I = Matrix<double, 2, 2>::Identity();
  const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) {
    acc.add(0, Vector<double, 2>(x - Vector<double, 2>(3.0, 1.0)), 1.0, acc.block(id, I));
    acc.addWithInformation(0, Vector<double, 2>(x - Vector<double, 2>(10.0, 10.0)), W * 1e6, acc.block(id, I));
  });
  CHECK(report.converged());
  CHECK(x[0] + x[1] == Approx(4.0).epsilon(1e-6));
  CHECK(x[0] - x[1] == Approx(0.0).margin(1e-5));
}

TEST_CASE("SparseLM's report has the cheap estimates of conditioning for the kept system")
{
  // Two numbers: both read (healthy); then one that no term depends on (open).
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  for(const bool readBoth : {true, false}) {
    double a = 0;
    double b = 0;
    SparseLM solver;
    const SparseLM::Block ida = solver.addBlock(a);
    const SparseLM::Block idb = solver.addBlock(b);
    const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) {
      acc.add(0, a - 1.0, 1.0, acc.block(ida, one));
      if(readBoth)
        acc.add(0, b - 2.0, 0.5, acc.block(idb, one));
    });
    INFO(toString(report));
    CHECK(report.usable());
    if(readBoth) {
      CHECK(report.diagonalRatio == Approx(0.25));
      CHECK(report.weakestPivot > 0.9);
      CHECK_FALSE(report.weaklyConstrained());
    } else {
      CHECK(report.diagonalRatio == 0.0);
      CHECK(report.weaklyConstrained());
      // A solve from the answer tries no step, and still has the diagonal's figure.
      const SolveReport again = solver.solve(LMOptions(), [&](auto &acc) { acc.add(0, a - 1.0, 1.0, acc.block(ida, one)); });
      CHECK(again.iterations == 0);
      CHECK(again.diagonalRatio == 0.0);
      CHECK(std::isnan(again.weakestPivot));
    }
  }
}

TEST_CASE("SparseLM reports problems it cannot solve")
{
  SparseLM solver;
  double x = 1.0;
  const SparseLM::Block id = solver.addBlock(x);
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  SECTION("No terms")
  {
    CHECK(solver.solve(LMOptions(), [](auto &) {}).reason == StopReason::NoTerms);
  }
  SECTION("Every block fixed leaves nothing to solve")
  {
    solver.setFixed(id, true);
    const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) { acc.add(0, x - 3.0, 1.0, acc.block(id, one)); });
    CHECK(report.reason == StopReason::NoTerms);
    CHECK(x == 1.0);
  }
  SECTION("A Tukey cut that excludes everything")
  {
    solver.group(0).kernel = RobustKernel::tukey(0.5);
    const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) { acc.add(0, x - 3.0, 1.0, acc.block(id, one)); });
    CHECK(report.reason == StopReason::AllOutliers);
    CHECK(x == 1.0);
  }
  SECTION("Freeing a block again lets it move")
  {
    solver.setFixed(id, true);
    solver.setFixed(id, false);
    const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) { acc.add(0, x - 3.0, 1.0, acc.block(id, one)); });
    CHECK(report.converged());
    CHECK(x == Approx(3.0));
  }
}

TEST_CASE("SparseLM eliminates small blocks each linked to many kept blocks, as a surface seen by many views")
{
  // Linear, from exact data. Each view has a pose (6) and a light (10), and every term sees a shared stretch (6)
  // and bias (1). Each grey (1) is seen by many views, some twice by the same view, so eliminating it reaches many
  // kept rows and goes through the batched update: seen by every other view, batches reach the whole system; seen,
  // as on a turntable, by a window of neighbouring views, they reach a part of it. Each landmark (3) is seen by a
  // few views.
  const bool windowed = GENERATE(false, true);
  CAPTURE(windowed);
  const size_t views = windowed ? 48 : 12;
  const size_t greys = windowed ? 300 : 60;
  auto sees = [&](size_t view, size_t grey) {
    return windowed ? (view + views - grey * views / greys) % views < 4 : (grey + view) % 2 == 0;
  };
  constexpr size_t landmarks = 40;
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> uniform(-1.0, 1.0);
  struct GreyTerm {
    size_t view = 0;
    size_t grey = 0;
    Matrix<double, 1, 6> pose;
    Matrix<double, 1, 10> light;
    Matrix<double, 1, 6> stretch;
    Matrix<double, 1, 1> bias;
    Matrix<double, 1, 1> value;
  };
  struct LandmarkTerm {
    size_t view = 0;
    size_t landmark = 0;
    Matrix<double, 2, 6> pose;
    Matrix<double, 2, 3> point;
  };
  auto fillRandom = [&](auto &matrix) {
    for(Eigen::Index i = 0; i < matrix.size(); i++)
      matrix.data()[i] = uniform(rng);
  };
  std::vector<GreyTerm> greyTerms;
  for(size_t g = 0; g < greys; g++) {
    for(size_t v = 0; v < views; v++) {
      if(!sees(v, g))
        continue;
      for(int repeat = 0; repeat < ((g + v) % 6 == 0 ? 2 : 1); repeat++) {
        GreyTerm term;
        term.view = v;
        term.grey = g;
        fillRandom(term.pose);
        fillRandom(term.light);
        fillRandom(term.stretch);
        term.stretch *= 0.1;
        fillRandom(term.bias);
        term.value(0, 0) = 1.5 + 0.5 * uniform(rng);
        greyTerms.push_back(term);
      }
    }
  }
  std::vector<LandmarkTerm> landmarkTerms;
  for(size_t l = 0; l < landmarks; l++) {
    for(size_t k = 0; k < 4; k++) {
      LandmarkTerm term;
      term.view = (l + k) % views;
      term.landmark = l;
      fillRandom(term.pose);
      fillRandom(term.point);
      landmarkTerms.push_back(term);
    }
  }
  std::vector<Vector<double, 6>> poseTrue(views);
  std::vector<Vector<double, 10>> lightTrue(views);
  std::vector<double> greyTrue(greys);
  std::vector<Vector<double, 3>> landmarkTrue(landmarks);
  for(auto &x : poseTrue)
    fillRandom(x);
  for(auto &x : lightTrue)
    fillRandom(x);
  for(auto &x : greyTrue)
    x = uniform(rng);
  for(auto &x : landmarkTrue)
    fillRandom(x);
  Vector<double, 6> stretchTrue;
  fillRandom(stretchTrue);
  const double biasTrue = 0.3;

  struct Solution {
    std::vector<Vector<double, 6>> poses;
    std::vector<Vector<double, 10>> lights;
    std::vector<double> greys;
    std::vector<Vector<double, 3>> landmarks;
    Vector<double, 6> stretch = Vector<double, 6>::Zero();
    double bias = 0;
    SolveReport report;
  };
  auto solve = [&](Eliminate kind) {
    Solution s;
    s.poses.assign(views, Vector<double, 6>::Zero());
    s.lights.assign(views, Vector<double, 10>::Zero());
    s.greys.assign(greys, 0.0);
    s.landmarks.assign(landmarks, Vector<double, 3>::Zero());
    SparseLM solver;
    std::vector<SparseLM::Block> poseIds, lightIds, greyIds, landmarkIds;
    for(size_t v = 0; v < views; v++) {
      poseIds.push_back(solver.addBlock(s.poses[v]));
      lightIds.push_back(solver.addBlock(s.lights[v]));
    }
    const SparseLM::Block stretchId = solver.addBlock(s.stretch);
    const SparseLM::Block biasId = solver.addBlock(s.bias);
    for(auto &x : s.greys)
      greyIds.push_back(solver.addBlock(x, kind));
    for(auto &x : s.landmarks)
      landmarkIds.push_back(solver.addBlock(x, kind));
    LMOptions options;
    options.initialDamping = 1e-9;
    s.report = solver.solve(options, [&](auto &acc) {
      for(const GreyTerm &t : greyTerms) {
        auto predict = [&](const auto &pose, const auto &light, const auto &stretch, double bias, double grey) {
          return t.pose.dot(pose) + t.light.dot(light) + t.stretch.dot(stretch) + t.bias(0, 0) * bias + t.value(0, 0) * grey;
        };
        const double r = predict(s.poses[t.view], s.lights[t.view], s.stretch, s.bias, s.greys[t.grey])
          - predict(poseTrue[t.view], lightTrue[t.view], stretchTrue, biasTrue, greyTrue[t.grey]);
        acc.add(0, r, 1.0, acc.block(poseIds[t.view], t.pose), acc.block(lightIds[t.view], t.light), acc.block(stretchId, t.stretch),
                acc.block(biasId, t.bias), acc.block(greyIds[t.grey], t.value));
      }
      for(const LandmarkTerm &t : landmarkTerms) {
        const Vector<double, 2> r = t.pose * (s.poses[t.view] - poseTrue[t.view]) + t.point * (s.landmarks[t.landmark] - landmarkTrue[t.landmark]);
        acc.add(0, r, 1.0, acc.block(poseIds[t.view], t.pose), acc.block(landmarkIds[t.landmark], t.point));
      }
    });
    return s;
  };
  auto worstError = [&](const Solution &s) {
    double worst = std::abs(s.bias - biasTrue);
    worst = std::max(worst, (s.stretch - stretchTrue).cwiseAbs().maxCoeff());
    for(size_t v = 0; v < views; v++) {
      worst = std::max(worst, (s.poses[v] - poseTrue[v]).cwiseAbs().maxCoeff());
      worst = std::max(worst, (s.lights[v] - lightTrue[v]).cwiseAbs().maxCoeff());
    }
    for(size_t g = 0; g < greys; g++)
      worst = std::max(worst, std::abs(s.greys[g] - greyTrue[g]));
    for(size_t l = 0; l < landmarks; l++)
      worst = std::max(worst, (s.landmarks[l] - landmarkTrue[l]).cwiseAbs().maxCoeff());
    return worst;
  };

  const Solution kept = solve(Eliminate::No);
  const Solution eliminated = solve(Eliminate::Schur);
  INFO(toString(eliminated.report));
  CHECK(kept.report.converged());
  CHECK(eliminated.report.converged());
  CHECK(worstError(kept) < 1e-8);
  CHECK(worstError(eliminated) < 1e-8);

  // The same bits each run.
  const Solution again = solve(Eliminate::Schur);
  CHECK(again.report.finalCost == eliminated.report.finalCost);
  CHECK(again.greys == eliminated.greys);
  bool samePoses = true;
  for(size_t v = 0; v < views; v++)
    samePoses = samePoses && again.poses[v] == eliminated.poses[v] && again.lights[v] == eliminated.lights[v];
  CHECK(samePoses);
}

TEST_CASE("SparseLM's weakest pivot is found when the kept system is factorised sparsely")
{
  // Three numbers: a read, b - c measured; c read too (healthy) or not (b + c open).
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  for(const bool sparse : {false, true}) {
    for(const bool readC : {true, false}) {
      CAPTURE(sparse, readC);
      double a = 0;
      double b = 0;
      double c = 0;
      SparseLM solver;
      if(sparse)
        solver.setDenseLimits(0, 2.0);
      const SparseLM::Block ida = solver.addBlock(a);
      const SparseLM::Block idb = solver.addBlock(b);
      const SparseLM::Block idc = solver.addBlock(c);
      const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) {
        acc.add(0, a - 1.0, 1.0, acc.block(ida, one));
        acc.add(0, b - c - 0.5, 1.0, acc.block(idb, one), acc.block(idc, Matrix<double, 1, 1>(-one)));
        if(readC)
          acc.add(0, c - 2.0, 1.0, acc.block(idc, one));
      });
      INFO(toString(report));
      REQUIRE(report.usable());
      CHECK(solver.isDense() == !sparse);
      if(sparse && std::string(SparseLM::sparseBackend()) == "CHOLMOD") {
        CHECK(std::isnan(report.weakestPivot));
        continue;
      }
      if(readC) {
        CHECK(report.weakestPivot > 0.3);
        CHECK_FALSE(report.weaklyConstrained());
      } else {
        // Held up by the damping it was last factorised with (SolveReport::weakestPivot).
        CHECK(report.weakestPivot < 1e-3);
      }
      CHECK(std::isnan(report.weakestEliminatedPivot));
      CHECK_FALSE(solver.weakestEliminatedBlock().has_value());
    }
  }
}

TEST_CASE("SparseLM reports the eliminated block least fixed by its own terms")
{
  // Points located from a kept origin, each seen by two rays at right angles, except point 3: seen by two rays
  // 0.01 rad apart (far away, or a short baseline), or by one ray (open along it). Each ray measures the two
  // directions across it.
  auto across = [](const Vector<double, 3> &direction) {
    const Vector<double, 3> d = direction.normalized();
    const Vector<double, 3> u = d.cross(Vector<double, 3>(0.3, -0.2, 1.0)).normalized();
    Matrix<double, 2, 3> B;
    B.row(0) = u.transpose();
    B.row(1) = d.cross(u).transpose();
    return B;
  };
  // Points seen across the axes, and along them (a camera moving forward sees far points along z): the figure for
  // points doesn't depend on which. Sparsely eliminated blocks give a pivot share, which does, so only across.
  for(const Eliminate kind : {Eliminate::Schur, Eliminate::Sparse})
  for(const Vector<double, 3> &d1 : {Vector<double, 3>(1.0, 1.0, 1.0), Vector<double, 3>(0.0, 0.0, 1.0), Vector<double, 3>(1.0, 0.0, 0.0)}) {
    if(kind == Eliminate::Sparse && d1.minCoeff() == 0.0)
      continue;
    const Vector<double, 3> sideways = d1.cross(Vector<double, 3>(0.3, -0.7, 0.2)).normalized();
    for(const double angle : {std::numbers::pi / 2, 0.01, -1.0}) {
      CAPTURE(int(kind), d1.transpose(), angle);
      const Vector<double, 3> d2 = Eigen::AngleAxisd(angle, sideways) * d1;
      Vector<double, 3> origin = Vector<double, 3>::Zero();
      std::vector<Vector<double, 3>> points(6, Vector<double, 3>::Zero());
      SparseLM solver;
      const SparseLM::Block originId = solver.addBlock(origin);
      std::vector<SparseLM::Block> ids;
      for(auto &p : points)
        ids.push_back(solver.addBlock(p, kind));
      const Matrix<double, 3, 3> I = Matrix<double, 3, 3>::Identity();
      auto terms = [&](auto &acc) {
        acc.add(0, Vector<double, 3>(origin - Vector<double, 3>(1.0, 2.0, 3.0)), 1.0, acc.block(originId, I));
        for(size_t i = 0; i < points.size(); i++) {
          const Vector<double, 3> r = points[i] - origin - Vector<double, 3>(double(i), 1.0, -double(i));
          const bool weak = i == 3;
          std::vector<Vector<double, 3>> rays {d1, weak ? d2 : Vector<double, 3>(d1.cross(sideways))};
          if(weak && angle < 0)
            rays.pop_back();
          for(const auto &ray : rays) {
            const Matrix<double, 2, 3> B = across(ray);
            acc.add(0, Vector<double, 2>(B * r), 0.1, acc.block(ids[i], B), acc.block(originId, Matrix<double, 2, 3>(-B)));
          }
        }
      };
      const SolveReport report = solver.solve(LMOptions(), terms);
      INFO(toString(report) << " weakest eliminated pivot " << report.weakestEliminatedPivot);
      REQUIRE(report.usable());
      // The kept origin is healthy whatever the points do.
      CHECK_FALSE(report.weaklyConstrained());
      REQUIRE(solver.weakestEliminatedBlock().has_value());
      if(angle > 1.0) {
        CHECK(report.weakestEliminatedPivot > 0.3);
      } else {
        // About the square of the angle between the rays, or held up by the damping for one ray.
        CHECK(report.weakestEliminatedPivot < 1e-3);
        if(angle > 0 && kind == Eliminate::Schur) {
          // A quarter of the square of the angle, for any direction.
          CHECK(report.weakestEliminatedPivot > angle * angle / 4 * 0.8);
          CHECK(report.weakestEliminatedPivot < angle * angle / 4 * 1.25);
        } else if(angle > 0) {
          CHECK(report.weakestEliminatedPivot > angle * angle / 3);
          CHECK(report.weakestEliminatedPivot < angle * angle * 3);
        }
        CHECK(solver.weakestEliminatedBlock()->index == ids[3].index);
      }
      // The covariance's own (undamped) pass doesn't change which block the solve named.
      const auto named = solver.weakestEliminatedBlock()->index;
      (void)solver.computeCovariance(terms);
      REQUIRE(solver.weakestEliminatedBlock().has_value());
      CHECK(solver.weakestEliminatedBlock()->index == named);
    }
  }
}

TEST_CASE("SparseLM's weakest pivot matches each pivot to its own unknown when the factorisation reorders them")
{
  // A hub linked to six others, and read a thousand times more finely: a sparse factorisation puts it last. Every
  // unknown is well fixed; matching a pivot to another unknown's diagonal would make one look open.
  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  for(const bool sparse : {false, true}) {
    CAPTURE(sparse);
    double hub = 0;
    std::array<double, 6> others {};
    SparseLM solver;
    if(sparse)
      solver.setDenseLimits(0, 2.0);
    const SparseLM::Block hubId = solver.addBlock(hub);
    std::vector<SparseLM::Block> ids;
    for(double &x : others)
      ids.push_back(solver.addBlock(x));
    const SolveReport report = solver.solve(LMOptions(), [&](auto &acc) {
      acc.add(0, hub - 1.0, 0.001, acc.block(hubId, one));
      for(size_t i = 0; i < others.size(); i++) {
        acc.add(0, others[i] - double(i), 1.0, acc.block(ids[i], one));
        acc.add(0, others[i] - hub, 1.0, acc.block(ids[i], one), acc.block(hubId, Matrix<double, 1, 1>(-one)));
      }
    });
    INFO(toString(report));
    REQUIRE(report.usable());
    CHECK(solver.isDense() == !sparse);
    if(sparse && std::string(SparseLM::sparseBackend()) == "CHOLMOD")
      continue;
    CHECK(report.weakestPivot > 0.3);
  }
}
