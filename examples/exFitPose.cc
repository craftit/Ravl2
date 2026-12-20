//! @file
//! @brief Example: fitting with solveLM(), the fixed-size Levenberg-Marquardt solver.
//!
//! 1. The pose of a model from image points, a fifth of them wrong, with a robust kernel; then how well the
//!    answer is known (its covariance) and how the terms fared.
//! 2. Two kinds of unknown at once: the pose and a depth sensor's bias, from image points and depth readings.
//! 3. An unknown of your own type: a circle, given a Manifold.
//!
//! The data is synthetic, so the program needs no files: run it and read the output beside the code.

#include <cmath>
#include <random>
#include <tuple>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/Residuals.hh"

namespace
{
  using namespace Ravl2;

  //! A circle in the plane: an unknown that is not one of the library's types.
  struct Circle {
    Point<double, 2> centre = Point<double, 2>::Zero();
    double radius = 1.0;
  };

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  double poseError(const Isometry3<double> &a, const Isometry3<double> &b)
  {
    return (a.rotation() * b.rotation().inverse()).rotationVector().norm() + (a.translation() - b.translation()).norm();
  }
}// namespace

//! To use a type as an unknown, say how many degrees of freedom it has and how a step moves it.
//! The Jacobians given to the solver are with respect to this step.
template <>
struct Ravl2::Manifold<Circle> {
  static constexpr int tangentSize = 3;
  static void retract(Circle &x, const Vector<double, 3> &delta)
  {
    x.centre += delta.head<2>();
    x.radius += delta[2];
  }
};

int main()
{
  std::mt19937 rng(1);
  const PinholeCamera0<double> camera(600.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  const Isometry3<double> truth(Quaternion<double>::fromRotationVector({0.3, -0.2, 0.5}), {0.1, -0.05, 2.0});

  // Points of a model 0.4 m across, and where the camera sees them: half a pixel of noise, every fifth one wrong.
  std::vector<Vector<double, 3>> model;
  std::vector<Point<double, 2>> image;
  for(int i = 0; i < 100; i++) {
    const double a = unit(rng);
    const double b = unit(rng);
    const double c = unit(rng);
    const Vector<double, 3> X = Vector<double, 3>(a, b, c) * 0.2;
    Point<double, 2> z;
    if(!camera.projectCheck(z, truth.transform(X)))
      continue;
    const double n0 = unit(rng);
    const double n1 = unit(rng);
    z += Point<double, 2>(n0, n1) * 0.5;
    if(i % 5 == 0) {
      const double o0 = unit(rng);
      const double o1 = unit(rng);
      z += Point<double, 2>(o0, o1) * 60.0;
    }
    model.push_back(X);
    image.push_back(z);
  }
  // A starting guess a few degrees and centimetres out, as a tracker has from the frame before.
  const Isometry3<double> start(Quaternion<double>::fromRotationVector({0.34, -0.23, 0.55}), {0.12, -0.07, 2.06});

  // ---- 1. A pose from image points -------------------------------------------------------------------
  fmt::print("1. Pose from {} image points, a fifth of them wrong\n", model.size());
  {
    // The workspace holds everything a solve needs. Keep it between solves: a solve then allocates nothing.
    LMWorkspace<Isometry3<double>> ws;
    Isometry3<double> pose = start;
    const double sigma = 0.5;// Standard deviation of an image point, in pixels.

    // The problem is a function that visits its terms. The solver calls it each iteration with the current
    // state; when acc.wantsJacobian() is false it only wants the cost, and the Jacobian is not read.
    auto terms = [&](auto &acc, const Isometry3<double> &T) {
      for(size_t i = 0; i < model.size(); i++) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> J;
        if(reprojectionResidual(r, acc.wantsJacobian() ? &J : nullptr, camera, T, model[i], image[i]))
          acc.add(0, r, J, sigma);// Group 0; residual; Jacobian; measurement noise.
      }
    };

    // Plain least squares is dragged off by the wrong matches.
    SolveReport report = solveLM(pose, ws, LMOptions(), terms);
    fmt::print("   plain:  {}\n           pose error {:.4f}\n", toString(report), poseError(pose, truth));

    // A kernel limits what a term with a large error counts for. Its scale is in standard deviations, since
    // the residuals are divided by sigma. Kernels can be changed between solves.
    pose = start;
    ws.reset();// Forget the damping carried over from the last solve.
    ws.group(0).kernel = RobustKernel::huber(2.0);
    LMOptions options;
    options.reportConditioning = true;
    report = solveLM(pose, ws, options, terms);
    fmt::print("   huber:  {}\n           pose error {:.4f}\n", toString(report), poseError(pose, truth));

    // Always check the report: converged() for a finished fit, usable() for a state that can be used.
    if(!report.usable())
      fmt::print("   The fit failed: {}\n", toString(report.reason));

    // How the terms fared, before and after.
    const GroupReport &before = ws.initialGroupReport(0);
    const GroupReport &after = ws.groupReport(0);
    fmt::print("   terms {}, inliers {} -> {}; rms error over all of them, wrong matches included, {:.1f} -> {:.1f} sigma\n", after.terms,
               before.inliers, after.inliers, before.rms(), after.rms());

    // How well the pose is known: the covariance of a step (rotation first, then translation).
    if(const auto covariance = ws.covariance()) {
      const Vector<double, 6> sd = covariance->diagonal().cwiseSqrt();
      fmt::print("   standard deviation: rotation {:.5f} {:.5f} {:.5f} rad, translation {:.5f} {:.5f} {:.5f} m\n", sd[0], sd[1], sd[2],
                 sd[3], sd[4], sd[5]);
    }
    // A condition number in the millions or more means some direction is barely fixed by the data;
    // ws.weakestDirection() says which.
    fmt::print("   condition number {:.0f}\n", report.conditionNumber);
  }

  // ---- 2. A pose and a depth bias ---------------------------------------------------------------------
  fmt::print("2. A pose and a depth bias together\n");
  {
    const double trueBias = 0.013;
    std::vector<double> depths;
    for(const auto &X : model)
      depths.push_back(truth.transform(X)[2] + trueBias + 0.001 * unit(rng));

    // Several unknowns are a tuple. The Jacobian's columns follow the tuple: 6 for the pose, then 1.
    using StateT = std::tuple<Isometry3<double>, double>;
    StateT state {start, 0.0};
    LMWorkspace<StateT> ws;
    ws.group(0).kernel = RobustKernel::huber(2.0);// Image points.
    // Group 1, the depths, keeps the default: no kernel.
    const SolveReport report = solveLM(state, ws, LMOptions(), [&](auto &acc, const StateT &s) {
      const auto &[T, bias] = s;
      for(size_t i = 0; i < model.size(); i++) {
        Vector<double, 2> r;
        Matrix<double, 2, 6> Jpose;
        if(reprojectionResidual(r, acc.wantsJacobian() ? &Jpose : nullptr, camera, T, model[i], image[i])) {
          Matrix<double, 2, 7> J = Matrix<double, 2, 7>::Zero();
          if(acc.wantsJacobian())
            J.leftCols<6>() = Jpose;
          acc.add(0, r, J, 0.5);
        }
        // A depth reading: the point's depth in the camera, plus the bias, minus what was read.
        const Vector<double, 3> x = T.transform(model[i]);
        Matrix<double, 1, 7> Jd;
        Jd.leftCols<6>() = transformedPointJacobian(x).row(2);
        Jd[6] = 1.0;
        acc.add(1, x[2] + bias - depths[i], Jd, 0.001);
      }
    });
    fmt::print("   {}\n   pose error {:.5f}, bias {:.4f} (true {:.4f})\n", toString(report), poseError(std::get<0>(state), truth),
               std::get<1>(state), trueBias);
    // The bias and the camera's distance trade against each other here, held apart only by how large the
    // model looks. The covariance says how far to trust the answer: element 6 is the bias.
    if(const auto covariance = ws.covariance())
      fmt::print("   standard deviation of the bias {:.4f}\n", std::sqrt((*covariance)(6, 6)));
  }

  // ---- 3. An unknown of your own type ------------------------------------------------------------------
  fmt::print("3. A circle through noisy points\n");
  {
    std::vector<Point<double, 2>> points;
    for(int i = 0; i < 40; i++) {
      const double angle = 0.1 * static_cast<double>(i);// Two thirds of the way round.
      const double radius = 3.0 + 0.02 * unit(rng);
      points.emplace_back(5.0 + radius * std::cos(angle), -2.0 + radius * std::sin(angle));
    }
    Circle circle;
    circle.centre = Point<double, 2>(4.0, -1.0);
    LMWorkspace<Circle> ws;
    const SolveReport report = solveLM(circle, ws, LMOptions(), [&](auto &acc, const Circle &c) {
      for(const auto &p : points) {
        // The residual: distance from the centre, minus the radius. Its Jacobian with respect to the step of
        // Manifold<Circle>: (centre row, centre col, radius).
        const Vector<double, 2> d = p - c.centre;
        const double distance = d.norm();
        const Matrix<double, 1, 3> J {-d[0] / distance, -d[1] / distance, -1.0};
        acc.add(0, distance - c.radius, J, 0.02);
      }
    });
    fmt::print("   {}\n   centre ({:.3f}, {:.3f}) radius {:.3f}; true (5, -2) radius 3\n", toString(report), circle.centre[0],
               circle.centre[1], circle.radius);
  }
  return 0;
}
