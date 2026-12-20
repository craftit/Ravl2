//! @file
//! @brief Example: refining a surface with SparseLM's Eliminate::Sparse.
//!
//! A surface is a grid of heights. Several depth scans each read the height at the vertices they see, each scan
//! with an unknown offset of its own. The unknowns are a height for each vertex (thousands, each linked only to
//! its neighbours by a smoothness term) and an offset for each scan (few, each linked to half the heights).
//!
//! That pattern, many unknowns linked sparsely to each other and densely to a few others, is what
//! Eliminate::Sparse is for: the heights are eliminated by a sparse factorisation, and what is left to solve
//! is a small system over the scans' offsets. EnkiVision's surface refinement has the same shape, with poses
//! and photometric gains where this has offsets (test/SyntheticMesh.hh is a problem of that kind).

#include <cmath>
#include <random>
#include <vector>
#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;

  struct Reading {
    size_t scan = 0;
    size_t vertex = 0;
    double height = 0;
  };

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }
}// namespace

int main(int argc, char **argv)
{
  size_t width = 60;
  size_t scanCount = 12;
  CLI::App app {"Refine a grid of heights from depth scans with unknown offsets, with SparseLM"};
  app.add_option("--width", width, "The surface is width x width vertices")->capture_default_str();
  app.add_option("--scans", scanCount, "Number of scans")->capture_default_str();
  CLI11_PARSE(app, argc, argv);

  // ---- The surface and the scans ---------------------------------------------------------------------------
  std::mt19937 rng(1);
  const double noise = 0.0005;// metres
  std::vector<double> trueHeights(width * width);
  for(size_t i = 0; i < width; i++) {
    for(size_t j = 0; j < width; j++)
      trueHeights[i * width + j] = 0.01 * std::sin(0.2 * static_cast<double>(i)) * std::cos(0.15 * static_cast<double>(j));
  }
  std::vector<double> trueOffsets(scanCount);
  for(double &offset : trueOffsets)
    offset = 0.005 * unit(rng);
  trueOffsets[0] = 0.0;// The first scan is the reference.
  std::vector<Reading> readings;
  const double middle = 0.5 * static_cast<double>(width - 1);
  for(size_t s = 0; s < scanCount; s++) {
    // Each scan sees the vertices on its side of a line through the middle: about half of them.
    const double turn = 2.0 * 3.14159265358979323846 * static_cast<double>(s) / static_cast<double>(scanCount);
    for(size_t i = 0; i < width; i++) {
      for(size_t j = 0; j < width; j++) {
        if((static_cast<double>(i) - middle) * std::cos(turn) + (static_cast<double>(j) - middle) * std::sin(turn) < -0.1 * middle)
          continue;
        readings.push_back({s, i * width + j, trueHeights[i * width + j] + trueOffsets[s] + noise * unit(rng)});
      }
    }
  }

  // ---- The problem -----------------------------------------------------------------------------------------
  std::vector<double> heights(width * width, 0.0);
  std::vector<double> offsets(scanCount, 0.0);
  SparseLM solver;
  std::vector<SparseLM::Block> heightIds;
  std::vector<SparseLM::Block> offsetIds;
  for(double &h : heights)
    heightIds.push_back(solver.addBlock(h, Eliminate::Sparse));// Many, linked to their neighbours.
  for(double &o : offsets)
    offsetIds.push_back(solver.addBlock(o));// Few, kept: linked to every height their scan sees.
  // All the offsets and all the heights could move together: holding one scan's offset settles that.
  solver.setFixed(offsetIds[0], true);
  solver.setGroupCount(2);// 0: readings. 1: smoothness.

  const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
  const Matrix<double, 1, 1> quarter {-0.25};
  auto terms = [&](auto &acc) {
    // A reading: the vertex's height plus the scan's offset, minus what was read.
    for(const Reading &reading : readings)
      acc.add(0, heights[reading.vertex] + offsets[reading.scan] - reading.height, noise, acc.block(heightIds[reading.vertex], one),
              acc.block(offsetIds[reading.scan], one));
    // Smoothness: each vertex near the mean of its four neighbours. One term links five heights.
    for(size_t i = 1; i + 1 < width; i++) {
      for(size_t j = 1; j + 1 < width; j++) {
        const size_t v = i * width + j;
        const double r = heights[v] - 0.25 * (heights[v - 1] + heights[v + 1] + heights[v - width] + heights[v + width]);
        acc.add(1, r, 0.002, acc.block(heightIds[v], one), acc.block(heightIds[v - 1], quarter), acc.block(heightIds[v + 1], quarter),
                acc.block(heightIds[v - width], quarter), acc.block(heightIds[v + width], quarter));
      }
    }
  };

  const SolveReport report = solver.solve(LMOptions(), terms);
  fmt::print("{} heights, {} scans, {} readings\n{}\n", heights.size(), scanCount, readings.size(), toString(report));
  if(!report.usable()) {
    fmt::print("The fit failed.\n");
    return 1;
  }

  // ---- The result ------------------------------------------------------------------------------------------
  double heightError = 0;
  for(size_t v = 0; v < heights.size(); v++)
    heightError += std::abs(heights[v] - trueHeights[v]);
  double offsetError = 0;
  for(size_t s = 0; s < scanCount; s++)
    offsetError = std::max(offsetError, std::abs(offsets[s] - trueOffsets[s]));
  fmt::print("mean height error {:.3f} mm, worst scan offset error {:.3f} mm (noise {:.1f} mm a reading)\n",
             1000.0 * heightError / static_cast<double>(heights.size()), 1000.0 * offsetError, 1000.0 * noise);
  // The system that was factorised densely has only the scans' offsets in it.
  const SparseLMTimings &timings = solver.timings();
  fmt::print("kept system: {} unknowns; time {:.1f} ms, of which eliminating the heights {:.1f} ms\n", solver.reducedSize(),
             1e3 * timings.total, 1e3 * timings.interior);
  // How well a height and an offset are known.
  if(solver.computeCovariance(terms))
    fmt::print("standard deviation: a height in the middle {:.3f} mm, the second scan's offset {:.4f} mm\n",
               1000.0 * std::sqrt(solver.covariance(heightIds[(width / 2) * width + width / 2])(0, 0)),
               1000.0 * std::sqrt(solver.covariance(offsetIds[1])(0, 0)));
  return 0;
}
