//! @file
//! @brief Example: fitting a model you can only simulate, with bounds, numerical Jacobians and covariance.
//!
//! A servo is logged following a command: its encoder reads in steps of 0.3 degrees. The servo is modelled as a
//! pure delay, a first order lag and an offset; the three are found by simulating the log's commands and
//! comparing with the readings. The simulation has no analytic derivative, so numericJacobian() supplies one,
//! with a step per unknown large enough to be smooth; the lag and the delay can't be negative, so they have
//! bounds. The fit is run twice: on a servo as logged, and on a log whose readings are stamped early, where the
//! delay ends on its bound.
//!
//! The data is synthetic, so the program needs no files: run it and read the output beside the code.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <random>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/NumericJacobian.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;

  constexpr double dt = 0.01;// the log's sample interval: 100 Hz
  constexpr double degree = std::numbers::pi / 180.0;

  //! The commands of a log, one a sample, in radians: steps and a sweep.
  std::vector<double> loggedCommands(size_t samples)
  {
    std::vector<double> commands;
    for(size_t i = 0; i < samples; i++) {
      const double t = static_cast<double>(i) * dt;
      const double steps = (std::fmod(t, 2.0) < 1.0 ? 20.0 : -10.0) * degree;
      commands.push_back(steps + 15.0 * degree * std::sin(2.5 * t));
    }
    return commands;
  }

  //! The command at time t, between samples by straight lines (the first before the log starts).
  //! A delay is between samples in general: reading the command this way keeps the simulation continuous in the
  //! delay, as differences need. Taking the nearest sample instead would make it jump as the delay crosses one.
  double commandAt(const std::vector<double> &commands, double t)
  {
    const double at = std::clamp(t / dt, 0.0, static_cast<double>(commands.size() - 1));
    const auto i = static_cast<size_t>(at);
    if(i + 1 >= commands.size())
      return commands.back();
    const double f = at - static_cast<double>(i);
    return commands[i] + f * (commands[i + 1] - commands[i]);
  }

  //! The servo's angle at each sample, from its delay, lag (time constant) and offset, in radians.
  void simulate(Eigen::VectorXd &angle, const std::vector<double> &commands, double delay, double lag, double offset)
  {
    angle.resize(static_cast<Eigen::Index>(commands.size()));
    double y = commands.front();
    const double a = 1.0 - std::exp(-dt / std::max(lag, 1e-6));
    for(size_t i = 0; i < commands.size(); i++) {
      const double t = static_cast<double>(i) * dt;
      y += a * (commandAt(commands, t - delay) - y);
      angle[static_cast<Eigen::Index>(i)] = y + offset;
    }
  }

  //! Fit a log; print what was found and how well.
  void fit(const char *title, double trueDelay, double trueLag, double trueOffset)
  {
    // The log: 6 seconds, read by an encoder in steps of 0.3 degrees, with a little noise before the steps.
    const size_t samples = 600;
    const std::vector<double> commands = loggedCommands(samples);
    Eigen::VectorXd logged;
    simulate(logged, commands, trueDelay, trueLag, trueOffset);
    std::mt19937 rng(11);
    std::normal_distribution<double> noise(0.0, 0.05 * degree);
    const double encoderStep = 0.3 * degree;
    for(auto &v : logged)
      v = encoderStep * std::round((v + noise(rng)) / encoderStep);

    // The unknowns: delay, lag, offset. The delay and the lag can't be negative.
    constexpr double inf = std::numeric_limits<double>::infinity();
    Eigen::VectorXd p(3);
    p << 0.05, 0.05, 0.0;
    const Eigen::Vector3d lower(0.0, 0.002, -inf);
    const Eigen::Vector3d upper(0.5, 1.0, inf);
    SparseLM problem;
    const SparseLM::Block id = problem.addBlock(p);
    problem.setBounds(id, lower, upper);

    // Steps: about a tenth of a sample for the times, and a tenth of an encoder step for the offset.
    NumericDifferences how;
    how.steps = Eigen::Vector3d(1e-3, 1e-3, 0.03 * degree);
    how.lower = lower;
    how.upper = upper;
    // The readings' noise: the encoder's rounding (its step over sqrt(12)) with the noise before it.
    const double sigma = std::hypot(encoderStep / std::sqrt(12.0), 0.05 * degree);
    auto residual = [&](Eigen::VectorXd &r, const Eigen::VectorXd &x) {
      simulate(r, commands, x[0], x[1], x[2]);
      r -= logged;
    };
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    auto terms = [&](auto &acc) {
      if(acc.wantsJacobian())
        numericJacobian(r, J, residual, p, how);
      else
        residual(r, p);
      acc.addElements(0, r, sigma, id, J);
    };
    LMOptions options;
    options.maxIterations = 50;
    const SolveReport report = problem.solve(options, terms);

    fmt::print("{}\n  {}\n", title, toString(report));
    fmt::print("  true:  delay {:6.2f} ms  lag {:6.2f} ms  offset {:6.3f} deg\n", trueDelay * 1e3, trueLag * 1e3, trueOffset / degree);
    fmt::print("  found: delay {:6.2f} ms  lag {:6.2f} ms  offset {:6.3f} deg\n", p[0] * 1e3, p[1] * 1e3, p[2] / degree);
    if(problem.heldAtBounds() > 0)
      fmt::print("  held at a bound: {}{}{}\n", problem.isHeldAtBound(id, 0) ? "delay " : "", problem.isHeldAtBound(id, 1) ? "lag " : "",
                 problem.isHeldAtBound(id, 2) ? "offset" : "");
    if(report.usable() && problem.computeCovariance(terms)) {
      const Eigen::MatrixXd cov = problem.covariance(id);
      fmt::print("  standard deviations: delay {:.2f} ms  lag {:.2f} ms  offset {:.4f} deg{}\n", std::sqrt(cov(0, 0)) * 1e3,
                 std::sqrt(cov(1, 1)) * 1e3, std::sqrt(cov(2, 2)) / degree,
                 problem.heldAtBounds() > 0 ? " (as though the bounds weren't there)" : "");
    }
    fmt::print("  rms error {:.3f} deg, {} readings\n\n", problem.groupReport(0).rms() * sigma / degree, samples);
  }
}// namespace

int main()
{
  fit("A servo with a delay", 0.023, 0.060, 1.2 * degree);
  // Readings stamped 8 ms early make the servo look as if it moves before it is told to: the best delay would
  // be negative, so the fit stops at the bound, and the rest of the model takes up what it can.
  fit("A log whose readings are stamped 8 ms early: the delay stops at its bound", -0.008, 0.045, -0.5 * degree);
  return 0;
}
