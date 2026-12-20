//! @file
//! @brief Example: two views of a scene from point matches, some of them wrong.
//!
//! 1. The fundamental matrix: needs no calibration; gives the line in one image on which a point's match lies.
//! 2. The essential matrix: with calibrated cameras, gives how the second camera stands relative to the first.
//!
//! The data is synthetic, so the program needs no files: run it and read the output beside the code.

#include <cmath>
#include <random>
#include <span>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/LeastSquares/EssentialMatrix.hh"
#include "Ravl2/LeastSquares/FundamentalMatrix.hh"

namespace
{
  using namespace Ravl2;

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }
}// namespace

int main()
{
  // ---- Two views of 200 points, 0.3 pixels of noise, a quarter of the matches wrong ----------------------
  std::mt19937 data(1);
  const PinholeCamera0<double> camera(700.0, Point<double, 2>(240.0, 320.0), IndexRange<2>({{0, 479}, {0, 639}}));
  // Each pose takes world points into its camera's frame. The second camera has moved half a metre and turned.
  const Isometry3<double> pose1(Quaternion<double>(), {0.0, 0.0, 2.0});
  const Isometry3<double> pose2(Quaternion<double>::fromRotationVector({0.05, -0.25, 0.1}), {0.5, 0.1, 2.2});
  std::vector<Point<double, 2>> first;
  std::vector<Point<double, 2>> second;
  std::vector<bool> wrong;
  while(first.size() < 200) {
    const double a = unit(data);
    const double b = unit(data);
    const double c = unit(data);
    const Vector<double, 3> X(0.6 * a, 0.6 * b, 0.5 * c);
    Point<double, 2> z1;
    Point<double, 2> z2;
    if(!camera.projectCheck(z1, pose1.transform(X)) || !camera.projectCheck(z2, pose2.transform(X)))
      continue;
    const bool spoil = first.size() % 4 == 0;
    const double n0 = unit(data);
    const double n1 = unit(data);
    const double n2 = unit(data);
    const double n3 = unit(data);
    first.push_back(z1 + Point<double, 2>(n0, n1) * 0.3);
    second.push_back(z2 + Point<double, 2>(n2, n3) * (spoil ? 80.0 : 0.3));
    wrong.push_back(spoil);
  }
  const std::span<const Point<double, 2>> firstSpan(first);
  const std::span<const Point<double, 2>> secondSpan(second);

  RobustFitOptions options;
  options.ransac.inlierThreshold = 1.5;// pixels from the epipolar line
  options.ransac.maxIterations = 2000; // Samples of eight need more tries than samples of four.

  // ---- 1. The fundamental matrix --------------------------------------------------------------------------
  fmt::print("1. Fundamental matrix from {} matches, a quarter of them wrong\n", first.size());
  {
    std::mt19937 rng(7);
    FundamentalMatrix<double> F;
    const auto fit = fitRobust(F, secondSpan, firstSpan, options, rng);// Note the order: second, then first.
    if(!fit) {
      fmt::print("   No fundamental matrix found.\n");
      return 1;
    }
    fmt::print("   {} matches agree, rms {:.2f} pixels from their epipolar lines\n", fit->inliers.size(), fit->rms);

    // The match of a point of the first image lies on a line in the second: a * row + b * col + c = 0.
    const Vector<double, 3> line = F.epipolarLine(first[1]);
    fmt::print("   the match of ({:.1f}, {:.1f}) is {:.2f} pixels from its line\n", first[1][0], first[1][1],
               std::abs(line[0] * second[1][0] + line[1] * second[1][1] + line[2]));
    // How well it sorted the matches.
    size_t kept = 0;
    for(const size_t i : fit->inliers)
      kept += wrong[i] ? 1 : 0;
    fmt::print("   of the {} wrong matches, {} were kept (those that happened to fall near their line)\n", first.size() / 4, kept);
    // The epipole: where the first camera's centre appears in the second image, (row, col).
    const Vector<double, 3> epipole = F.epipole2();
    fmt::print("   epipole in the second image ({:.0f}, {:.0f})\n", epipole[0] / epipole[2], epipole[1] / epipole[2]);
  }

  // ---- 2. The essential matrix ---------------------------------------------------------------------------
  fmt::print("2. Relative pose from the same matches, with the cameras calibrated\n");
  {
    std::mt19937 rng(7);
    EssentialMatrix<double> E;
    const auto fit = fitRobust(E, camera, secondSpan, camera, firstSpan, options, rng);
    if(!fit) {
      fmt::print("   No essential matrix found.\n");
      return 1;
    }
    // The pose from the first camera's frame to the second's. Its translation has length 1: two views cannot
    // say how far apart the cameras are, only in which direction.
    const Isometry3<double> found = E.pose();
    const Isometry3<double> truth = pose2 * pose1.inverse();
    const double turn = (found.rotation() * truth.rotation().inverse()).rotationVector().norm();
    const double angle = std::acos(std::min(1.0, found.translation().dot(truth.translation().normalized())));
    fmt::print("   {} matches agree, rms {:.2f} pixels\n", fit->inliers.size(), fit->rms);
    fmt::print("   rotation out by {:.2f} degrees, direction of translation out by {:.2f} degrees\n", turn * 57.29578, angle * 57.29578);
  }
  return 0;
}
