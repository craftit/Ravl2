//! @file
//! @brief Example: bundle adjustment with SparseLM, the Levenberg-Marquardt solver for large sparse problems.
//!
//! Cameras on a ring look at a cloud of points. Each camera's pose and each point's position are unknown, and
//! are found from where the points were seen. The data is synthetic, so the program needs no files.
//!
//! For unknowns that are many, linked sparsely to each other and densely to the rest (the offsets of a mesh's
//! vertices), see Eliminate::Sparse in SparseLM.hh and the worked problem in test/SyntheticMesh.hh.

#include <cmath>
#include <random>
#include <vector>
#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;

  struct Observation {
    size_t view = 0;
    size_t point = 0;
    Point<double, 2> image = Point<double, 2>::Zero();//!< (row, col)
  };

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  Vector<double, 3> unit3(std::mt19937 &rng)
  {
    const double a = unit(rng);
    const double b = unit(rng);
    const double c = unit(rng);
    return {a, b, c};
  }
}// namespace

int main(int argc, char **argv)
{
  size_t viewCount = 24;
  size_t pointCount = 400;
  double outlierShare = 0.05;
  CLI::App app {"Bundle adjustment of synthetic views of a point cloud, with SparseLM"};
  app.add_option("--views", viewCount, "Number of cameras")->capture_default_str();
  app.add_option("--points", pointCount, "Number of points")->capture_default_str();
  app.add_option("--outliers", outlierShare, "Share of observations that are wrong")->capture_default_str();
  CLI11_PARSE(app, argc, argv);

  // ---- The scene, and what the cameras saw -------------------------------------------------------------
  std::mt19937 rng(1);
  const PinholeCamera0<double> camera(800.0, Point<double, 2>(360.0, 640.0), IndexRange<2>({{0, 719}, {0, 1279}}));
  std::vector<Isometry3<double>> truePoses;// World to camera.
  std::vector<Vector<double, 3>> truePoints;
  for(size_t v = 0; v < viewCount; v++) {
    const double turn = 2.0 * 3.14159265358979323846 * static_cast<double>(v) / static_cast<double>(viewCount);
    const auto spin = Quaternion<double>::fromRotationVector({0.0, 0.0, turn});
    const auto tilt = Quaternion<double>::fromRotationVector({0.4, 0.0, 0.0});
    truePoses.emplace_back(tilt * spin, Vector<double, 3>(0.0, 0.0, 1.2));
  }
  for(size_t p = 0; p < pointCount; p++)
    truePoints.push_back(unit3(rng) * 0.15);
  std::vector<Observation> observations;
  for(size_t p = 0; p < pointCount; p++) {
    // Each point is seen by a run of neighbouring cameras: a third of the ring.
    const size_t first = rng() % viewCount;
    for(size_t k = 0; k < std::max<size_t>(3, viewCount / 3); k++) {
      const size_t view = (first + k) % viewCount;
      Point<double, 2> z;
      if(!camera.projectCheck(z, truePoses[view].transform(truePoints[p])))
        continue;
      const double n0 = unit(rng);
      const double n1 = unit(rng);
      z += Point<double, 2>(n0, n1) * 0.5;
      if(static_cast<double>(rng() % 10000) < outlierShare * 10000.0) {
        const double o0 = unit(rng);
        const double o1 = unit(rng);
        z += Point<double, 2>(o0, o1) * 40.0;
      }
      observations.push_back({view, p, z});
    }
  }

  // The starting guess: poses a degree or so out, points a centimetre out.
  std::vector<Isometry3<double>> poses = truePoses;
  std::vector<Vector<double, 3>> points = truePoints;
  for(size_t v = 2; v < viewCount; v++) {
    // One draw to a statement: the order of draws within one expression differs between compilers.
    const Vector<double, 3> turn = unit3(rng) * 0.02;
    const Vector<double, 3> shift = unit3(rng) * 0.005;
    poses[v] = Isometry3<double>(Quaternion<double>::fromRotationVector(turn) * truePoses[v].rotation(), truePoses[v].translation() + shift);
  }
  for(auto &X : points)
    X += unit3(rng) * 0.01;

  // ---- The problem --------------------------------------------------------------------------------------
  // Each unknown is a block: an object of yours, registered by reference. The solver moves it in place, so
  // the vectors must not be resized while it is registered.
  SparseLM solver;
  std::vector<SparseLM::Block> poseIds;
  std::vector<SparseLM::Block> pointIds;
  for(auto &pose : poses)
    poseIds.push_back(solver.addBlock(pose));
  // Points are eliminated first (Schur complement): the system then factorised has only the poses in it.
  // A term may depend on only one such block.
  for(auto &point : points)
    pointIds.push_back(solver.addBlock(point, Eliminate::Schur));

  // Image points alone leave the scene's position, direction and size open. Holding two poses settles them.
  // Blocks can be held and freed between solves.
  solver.setFixed(poseIds[0], true);
  solver.setFixed(poseIds[1], true);

  // The kernel's scale is in standard deviations, since residuals are divided by the sigma given to add().
  solver.group(0).kernel = RobustKernel::huber(2.0);

  LMOptions options;
  options.maxIterations = 30;

  // The terms: called each iteration. Each names the blocks it depends on, with its Jacobian for each.
  const double sigma = 0.5;// pixels
  const SolveReport report = solver.solve(options, [&](auto &acc) {
    const bool jacobians = acc.wantsJacobian();
    for(const Observation &obs : observations) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 3> Jpoint;
      if(reprojectionResidual(r, jacobians ? &Jpose : nullptr, jacobians ? &Jpoint : nullptr, camera, poses[obs.view], points[obs.point],
                              obs.image))
        acc.add(0, r, sigma, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
    }
  });

  // ---- The result ---------------------------------------------------------------------------------------
  fmt::print("{} views, {} points, {} observations\n", viewCount, pointCount, observations.size());
  fmt::print("{}\n", toString(report));
  if(!report.usable()) {
    fmt::print("The fit failed.\n");
    return 1;
  }
  const GroupReport &before = solver.initialGroupReport(0);
  const GroupReport &after = solver.groupReport(0);
  fmt::print("rms error {:.2f} -> {:.2f} sigma; inliers {} -> {} of {}\n", before.rms(), after.rms(), before.inliers, after.inliers,
             after.terms);
  double pointError = 0;
  for(size_t p = 0; p < pointCount; p++)
    pointError += (points[p] - truePoints[p]).norm();
  double poseError = 0;
  for(size_t v = 0; v < viewCount; v++)
    poseError = std::max(poseError, (poses[v].translation() - truePoses[v].translation()).norm());
  fmt::print("mean point error {:.2f} mm, worst camera position error {:.2f} mm\n", 1000.0 * pointError / static_cast<double>(pointCount),
             1000.0 * poseError);
  const SparseLMTimings &timings = solver.timings();
  fmt::print("reduced system: {} unknowns, factorised {}\n", solver.reducedSize(), solver.isDense() ? "densely" : "sparsely");
  fmt::print("time {:.1f} ms: terms {:.1f}, eliminating points {:.1f}, factorising {:.1f}\n", 1e3 * timings.total,
             1e3 * (timings.linearise + timings.cost), 1e3 * timings.eliminate, 1e3 * timings.factorise);
  return 0;
}
