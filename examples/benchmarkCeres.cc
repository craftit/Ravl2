//! @file
//! @brief Benchmark: SparseLM against Ceres on the same synthetic bundle adjustments.
//!
//! Both solve the problem of test/SyntheticBundle.hh (views on orbits about a cloud of points, half a pixel of
//! noise, 2% outliers) with the same residual (reprojectionResidual(), its analytic Jacobians), the same pose
//! update (Manifold<Isometry3>, given to Ceres as a manifold), the same Huber kernel and sigma, the same stopping
//! tolerances, two poses held, and one thread. Ceres uses Schur elimination of the points, with its dense and its
//! sparse factorisation of the reduced system.
//!
//! Built only where Ceres is found. With RAVL2_WITH_CHOLMOD, SparseLM's sparse factorisation is CHOLMOD's (keep
//! the BLAS to one thread for a fair comparison: OPENBLAS_NUM_THREADS=1).
//!
//! @code
//! OPENBLAS_NUM_THREADS=1 ./benchmarkCeres                # the three standard sizes
//! ./benchmarkCeres --orbits 2 --views 40 --points 3000   # one problem of your own
//! @endcode

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>
#include <CLI/CLI.hpp>
#include <ceres/ceres.h>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/Manifold.hh"
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"
#include "SyntheticBundle.hh"

namespace
{
  using namespace Ravl2;
  using Test::BundleProblem;
  using Test::BundleSettings;

  constexpr double sigma = 0.5;     // pixels, the synthetic noise
  constexpr double huberScale = 2.0;// standard deviations

  struct Result {
    double seconds = 0;
    int iterations = 0;
    double initialCost = 0;
    double finalCost = 0;
    double worstPose = 0;  // radians + metres, as test_SparseLM's worstPoseError
    double medianPoint = 0;// metres
    size_t farPoints = 0;  // points more than 10 cm out: weakly seen points that drift
    std::string note;
  };

  void measure(Result &result, const BundleProblem &problem)
  {
    for(size_t i = 0; i < problem.poses.size(); i++)
      result.worstPose = std::max(result.worstPose, (problem.poses[i].rotation() * problem.truePoses[i].rotation().inverse()).rotationVector().norm() + (problem.poses[i].translation() - problem.truePoses[i].translation()).norm());
    std::vector<double> errors;
    for(size_t i = 0; i < problem.points.size(); i++)
      errors.push_back((problem.points[i] - problem.truePoints[i]).norm());
    std::nth_element(errors.begin(), errors.begin() + std::ptrdiff_t(errors.size() / 2), errors.end());
    result.medianPoint = errors[errors.size() / 2];
    result.farPoints = size_t(std::count_if(errors.begin(), errors.end(), [](double e) { return e > 0.1; }));
  }

  // ---- SparseLM ----------------------------------------------------------------------------------------------

  Result solveSparseLM(BundleProblem problem, int maxIterations, bool forceSparse)
  {
    problem.poses[0] = problem.truePoses[0];
    problem.poses[1] = problem.truePoses[1];
    SparseLM solver;
    if(forceSparse)
      solver.setDenseLimits(0, 2.0);// a fill limit no system reaches
    std::vector<SparseLM::Block> poseIds;
    std::vector<SparseLM::Block> pointIds;
    for(auto &pose : problem.poses)
      poseIds.push_back(solver.addBlock(pose));
    for(auto &point : problem.points)
      pointIds.push_back(solver.addBlock(point, Eliminate::Schur));
    solver.setFixed(poseIds[0], true);
    solver.setFixed(poseIds[1], true);
    solver.group(0).kernel = RobustKernel::huber(huberScale);
    LMOptions options;
    options.maxIterations = maxIterations;
    const auto start = std::chrono::steady_clock::now();
    const SolveReport report = solver.solve(options, [&](auto &acc) {
      const bool jac = acc.wantsJacobian();
      for(const auto &obs : problem.observations) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> Jpose;
        Matrix<double, 2, 3> Jpoint;
        if(reprojectionResidual(r, jac ? &Jpose : nullptr, jac ? &Jpoint : nullptr, problem.camera, problem.poses[obs.view], problem.points[obs.point],
                                obs.image))
          acc.add(0, r, sigma, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
      }
    });
    Result result;
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    result.iterations = report.iterations;
    result.initialCost = report.initialCost;
    result.finalCost = report.finalCost;
    result.note = fmt::format("{}, reduced {}", solver.isDense() ? "dense" : SparseLM::sparseBackend(), solver.reducedSize());
    measure(result, problem);
    return result;
  }

  // ---- Ceres -------------------------------------------------------------------------------------------------

  //! A pose as 7 numbers, (qw, qx, qy, qz, tx, ty, tz), moved as Manifold<Isometry3> moves it. The cost functions
  //! give Jacobians in the 6 step coordinates directly (their 7th column zero), so PlusJacobian is [I; 0].
  class PoseManifold final : public ceres::Manifold
  {
  public:
    static Isometry3<double> toPose(const double *x)
    {
      return {Quaternion<double>(x[0], x[1], x[2], x[3]), Vector<double, 3>(x[4], x[5], x[6])};
    }

    static void fromPose(double *x, const Isometry3<double> &pose)
    {
      x[0] = pose.rotation().w();
      x[1] = pose.rotation().x();
      x[2] = pose.rotation().y();
      x[3] = pose.rotation().z();
      x[4] = pose.translation()[0];
      x[5] = pose.translation()[1];
      x[6] = pose.translation()[2];
    }

    [[nodiscard]] int AmbientSize() const override { return 7; }
    [[nodiscard]] int TangentSize() const override { return 6; }

    bool Plus(const double *x, const double *delta, double *xPlusDelta) const override
    {
      Isometry3<double> pose = toPose(x);
      Ravl2::Manifold<Isometry3<double>>::retract(pose, Eigen::Map<const Vector<double, 6>>(delta));
      fromPose(xPlusDelta, pose);
      return true;
    }

    bool PlusJacobian(const double *, double *jacobian) const override
    {
      Eigen::Map<Eigen::Matrix<double, 7, 6, Eigen::RowMajor>> J(jacobian);
      J.setZero();
      J.topRows<6>().setIdentity();
      return true;
    }

    bool Minus(const double *y, const double *x, double *yMinusX) const override
    {
      const Isometry3<double> a = toPose(x);
      const Isometry3<double> b = toPose(y);
      const Quaternion<double> dq = b.rotation() * a.rotation().inverse();
      const Vector<double, 3> w = dq.rotationVector();
      const Vector<double, 3> v = b.translation() - dq.rotate<double>(a.translation());
      for(int i = 0; i < 3; i++) {
        yMinusX[i] = w[i];
        yMinusX[3 + i] = v[i];
      }
      return true;
    }

    bool MinusJacobian(const double *, double *jacobian) const override
    {
      Eigen::Map<Eigen::Matrix<double, 6, 7, Eigen::RowMajor>> J(jacobian);
      J.setZero();
      J.leftCols<6>().setIdentity();
      return true;
    }
  };

  //! One observation: reprojectionResidual() over sigma. A point behind the camera gives a zero residual (no
  //! term), as SparseLM leaves the term out.
  class Reprojection final : public ceres::SizedCostFunction<2, 7, 3>
  {
  public:
    Reprojection(const PinholeCamera0<double> &camera, const Point<double, 2> &image)
        : mCamera(camera),
          mImage(image)
    {}

    bool Evaluate(double const *const *parameters, double *residuals, double **jacobians) const override
    {
      const Isometry3<double> pose = PoseManifold::toPose(parameters[0]);
      const Vector<double, 3> point(parameters[1][0], parameters[1][1], parameters[1][2]);
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 3> Jpoint;
      const bool want = jacobians != nullptr;
      const bool seen = reprojectionResidual(r, want ? &Jpose : nullptr, want ? &Jpoint : nullptr, mCamera, pose, point, mImage);
      if(!seen) {
        r.setZero();
        Jpose.setZero();
        Jpoint.setZero();
      }
      residuals[0] = r[0] / sigma;
      residuals[1] = r[1] / sigma;
      if(want) {
        if(jacobians[0] != nullptr) {
          Eigen::Map<Eigen::Matrix<double, 2, 7, Eigen::RowMajor>> J(jacobians[0]);
          J.leftCols<6>() = Jpose / sigma;
          J.col(6).setZero();
        }
        if(jacobians[1] != nullptr) {
          Eigen::Map<Eigen::Matrix<double, 2, 3, Eigen::RowMajor>> J(jacobians[1]);
          J = Jpoint / sigma;
        }
      }
      return true;
    }

  private:
    PinholeCamera0<double> mCamera;
    Point<double, 2> mImage;
  };

  Result solveCeres(BundleProblem problem, int maxIterations, ceres::LinearSolverType linearSolver)
  {
    problem.poses[0] = problem.truePoses[0];
    problem.poses[1] = problem.truePoses[1];
    std::vector<std::array<double, 7>> poses(problem.poses.size());
    std::vector<std::array<double, 3>> points(problem.points.size());
    for(size_t i = 0; i < poses.size(); i++)
      PoseManifold::fromPose(poses[i].data(), problem.poses[i]);
    for(size_t i = 0; i < points.size(); i++)
      for(int k = 0; k < 3; k++)
        points[i][size_t(k)] = problem.points[i][k];

    ceres::Problem::Options problemOptions;
    problemOptions.manifold_ownership = ceres::DO_NOT_TAKE_OWNERSHIP;
    ceres::Problem ceresProblem(problemOptions);
    PoseManifold manifold;
    auto *loss = new ceres::HuberLoss(huberScale);// shared by every term; the problem deletes it once
    for(const auto &obs : problem.observations)
      ceresProblem.AddResidualBlock(new Reprojection(problem.camera, obs.image), loss, poses[obs.view].data(), points[obs.point].data());
    for(auto &pose : poses)
      ceresProblem.SetManifold(pose.data(), &manifold);
    ceresProblem.SetParameterBlockConstant(poses[0].data());
    ceresProblem.SetParameterBlockConstant(poses[1].data());

    ceres::Solver::Options options;
    options.linear_solver_type = linearSolver;
    auto ordering = std::make_shared<ceres::ParameterBlockOrdering>();
    for(auto &point : points)
      ordering->AddElementToGroup(point.data(), 0);
    for(auto &pose : poses)
      ordering->AddElementToGroup(pose.data(), 1);
    options.linear_solver_ordering = ordering;
    options.max_num_iterations = maxIterations;
    options.function_tolerance = 1e-9;// as LMOptions
    options.parameter_tolerance = 1e-10;
    options.gradient_tolerance = 1e-12;
    options.num_threads = 1;
    options.logging_type = ceres::SILENT;
    ceres::Solver::Summary summary;
    const auto start = std::chrono::steady_clock::now();
    ceres::Solve(options, &ceresProblem, &summary);
    Result result;
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    result.iterations = int(summary.iterations.size()) - 1;
    result.initialCost = summary.initial_cost;
    result.finalCost = summary.final_cost;
    result.note = summary.termination_type == ceres::CONVERGENCE ? "converged" : ceres::TerminationTypeToString(summary.termination_type);
    for(size_t i = 0; i < poses.size(); i++)
      problem.poses[i] = PoseManifold::toPose(poses[i].data());
    for(size_t i = 0; i < points.size(); i++)
      problem.points[i] = Vector<double, 3>(points[i][0], points[i][1], points[i][2]);
    measure(result, problem);
    return result;
  }

  void run(const std::string &name, const BundleSettings &settings, int maxIterations, int repeats)
  {
    const BundleProblem problem = Test::makeBundleProblem(settings);
    fmt::print("\n{}: {} poses, {} points, {} observations\n", name, problem.poses.size(), problem.points.size(), problem.observations.size());
    fmt::print("  {:<22} {:>10} {:>6} {:>10} {:>12} {:>12} {:>11} {:>12} {:>5}  {}\n", "solver", "time", "iters", "per iter", "start cost", "final cost",
               "worst pose", "median point", "far", "");
    auto best = [&](auto solve) {
      Result best;
      for(int k = 0; k < repeats; k++) {
        Result result = solve();
        if(k == 0 || result.seconds < best.seconds)
          best = result;
      }
      return best;
    };
    auto show = [](const std::string &label, const Result &r) {
      fmt::print("  {:<22} {:>8.1f}ms {:>6} {:>8.2f}ms {:>12.1f} {:>12.1f} {:>11.2e} {:>10.3f}mm {:>5}  {}\n", label, 1e3 * r.seconds, r.iterations,
                 1e3 * r.seconds / std::max(1, r.iterations), r.initialCost, r.finalCost, r.worstPose, 1e3 * r.medianPoint, r.farPoints, r.note);
    };
    show("SparseLM", best([&] { return solveSparseLM(problem, maxIterations, false); }));
    show("SparseLM, sparse", best([&] { return solveSparseLM(problem, maxIterations, true); }));
    show("Ceres dense Schur", best([&] { return solveCeres(problem, maxIterations, ceres::DENSE_SCHUR); }));
    show("Ceres sparse Schur", best([&] { return solveCeres(problem, maxIterations, ceres::SPARSE_SCHUR); }));
  }
}// namespace

int main(int argc, char **argv)
{
  BundleSettings custom;
  int maxIterations = 50;
  int repeats = 3;
  bool large = true;
  bool fast = false;
  CLI::App app {"SparseLM against Ceres on synthetic bundle adjustments"};
  auto *orbitsOption = app.add_option("--orbits", custom.orbits, "One problem of your own: orbits of views");
  app.add_option("--views", custom.viewsPerOrbit, "Views on each orbit")->needs(orbitsOption);
  app.add_option("--points", custom.points, "Points")->needs(orbitsOption);
  app.add_option("--iterations", maxIterations, "Most iterations for either solver")->capture_default_str();
  app.add_option("--repeats", repeats, "Runs of each, the fastest shown")->capture_default_str();
  app.add_flag("!--no-large", large, "Leave out the 600-pose problem (about a minute)");
  app.add_flag("--fast", fast, "SparseLM in fast numerics (Numerics.hh): results agree to rounding, not to the bit");
  CLI11_PARSE(app, argc, argv);
  if(fast)
    Ravl2::setDefaultNumerics(Ravl2::NumericsMode::Fast);
  google::InitGoogleLogging(argv[0]);

  fmt::print("SparseLM's numerics: {}. ", fast ? "fast" : "repeatable");
  fmt::print("SparseLM's sparse factorisation: {}. Costs are half the sum of Huber({}) of the errors in sigmas.\n", SparseLM::sparseBackend(),
             huberScale);
  if(*orbitsOption) {
    run("Your problem", custom, maxIterations, repeats);
    return 0;
  }
  BundleSettings small;// 15 poses, 300 points
  BundleSettings medium;
  medium.viewsPerOrbit = 50;
  medium.points = 1500;
  run("Small", small, maxIterations, repeats);
  run("Medium", medium, maxIterations, repeats);
  if(large) {
    BundleSettings big;
    big.orbits = 4;
    big.viewsPerOrbit = 150;
    big.points = 20000;
    run("Large", big, maxIterations, 1);
  }
  return 0;
}
