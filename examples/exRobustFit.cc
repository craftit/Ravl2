//! @file
//! @brief Example: fitting when some of the data is wrong, with ransac() and fitRobust().
//!
//! 1. ransac() with a model of your own: a line through points, a third of which are elsewhere.
//! 2. fitRobust() for a homography between two sets of matched points.
//!
//! The data is synthetic, so the program needs no files: run it and read the output beside the code.

#include <cmath>
#include <optional>
#include <random>
#include <span>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/Geometry/FitProjection.hh"
#include "Ravl2/LeastSquares/FitRobust.hh"
#include "Ravl2/LeastSquares/Ransac.hh"

namespace
{
  using namespace Ravl2;

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  //! y = slope * x + offset
  struct Line {
    double slope = 0;
    double offset = 0;
  };
}// namespace

int main()
{
  std::mt19937 data(1);

  // ---- 1. A line, with ransac() --------------------------------------------------------------------------
  fmt::print("1. A line through 100 points, a third of them elsewhere\n");
  {
    std::vector<Point<double, 2>> points;
    for(int i = 0; i < 100; i++) {
      const double x = 10.0 * unit(data);
      const double other = unit(data);
      // On y = 0.5 x + 1 to within 0.01, or anywhere.
      points.emplace_back(x, i % 3 == 0 ? 10.0 * other : 0.5 * x + 1.0 + 0.01 * other);
    }

    RansacOptions options;
    options.inlierThreshold = 0.05;// A point within this of the line agrees with it. In the units of the error.
    // The generator decides the samples: the same seed gives the same answer.
    std::mt19937 rng(7);
    const auto found = ransac<Line>(
      points.size(), 2, options, rng,
      // Fit a model to a sample (here two points); return nothing if the sample can't give one.
      [&](std::span<const size_t> sample) -> std::optional<Line> {
        const Point<double, 2> &a = points[sample[0]];
        const Point<double, 2> &b = points[sample[1]];
        if(std::abs(a[0] - b[0]) < 1e-6)
          return std::nullopt;
        const double slope = (b[1] - a[1]) / (b[0] - a[0]);
        return Line {slope, a[1] - slope * a[0]};
      },
      // The squared error of one item against a model.
      [&](const Line &line, size_t i) {
        const double error = points[i][1] - line.slope * points[i][0] - line.offset;
        return error * error;
      });
    if(!found) {
      fmt::print("   No line found.\n");
      return 1;
    }
    fmt::print("   y = {:.3f} x + {:.3f} (true: 0.5 x + 1), {} points agree, {} samples tried\n", found->model.slope, found->model.offset,
               found->inliers.size(), found->iterations);
    // The model is that of the best sample, not a fit to all that agree: refine it on found->inliers if the
    // last digit matters (fitRobust(), below, does so for a homography).
  }

  // ---- 2. A homography, with fitRobust() -----------------------------------------------------------------
  fmt::print("2. A homography from 150 matches, a third of them wrong\n");
  {
    Matrix<float, 3, 3> H;
    H << 1.1f, 0.08f, 12.0f, -0.05f, 0.95f, -7.0f, 1e-4f, -2e-4f, 1.0f;
    const Projection<float, 2> truth(H);
    std::vector<Point<float, 2>> from;
    std::vector<Point<float, 2>> to;
    for(int i = 0; i < 150; i++) {
      const double row = 240.0 + 240.0 * unit(data);
      const double col = 320.0 + 320.0 * unit(data);
      const double n0 = unit(data);
      const double n1 = unit(data);
      const Point<float, 2> p(static_cast<float>(row), static_cast<float>(col));
      const double size = i % 3 == 0 ? 100.0 : 0.3;// A wrong match, or a third of a pixel of noise.
      from.push_back(p);
      to.push_back(truth(p) + Point<float, 2>(static_cast<float>(size * n0), static_cast<float>(size * n1)));
    }

    // How far the fit is from the truth: the worst distance between where each puts a grid of points.
    auto worstError = [&](const Projection<float, 2> &fitted) {
      float worst = 0;
      for(float row = 0; row <= 480; row += 120) {
        for(float col = 0; col <= 640; col += 160)
          worst = std::max(worst, (fitted(Point<float, 2>(row, col)) - truth(Point<float, 2>(row, col))).norm());
      }
      return worst;
    };

    // Plain least squares uses every match.
    Projection<float, 2> plain;
    if(fit(plain, to, from))
      fmt::print("   plain:  worst error {:.1f} pixels\n", worstError(plain));

    RobustFitOptions options;
    options.ransac.inlierThreshold = 2.0;// pixels
    std::mt19937 rng(7);
    Projection<float, 2> robust;
    const auto result = fitRobust(robust, std::span<const Point<float, 2>>(to), std::span<const Point<float, 2>>(from), options, rng);
    if(!result) {
      fmt::print("   No homography found.\n");
      return 1;
    }
    fmt::print("   robust: worst error {:.2f} pixels; {} of {} matches agree, rms {:.2f} pixels\n", worstError(robust), result->inliers.size(),
               from.size(), result->rms);
  }
  return 0;
}
