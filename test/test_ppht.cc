// Tests of the Progressive Probabilistic Hough Transform (PPHT.hh).

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Image/PPHT.hh"

namespace Ravl2
{
  namespace
  {
    //! Gaussian noise that is the same on every compiler (std::normal_distribution isn't).
    struct Noise {
      std::mt19937 rng;
      explicit Noise(unsigned seed) : rng(seed) {}
      double uniform() { return (double(rng()) + 0.5) / 4294967296.0; }
      double gauss()
      {
        const double u = uniform();
        const double v = uniform();
        return std::sqrt(-2 * std::log(u)) * std::cos(2 * std::numbers::pi * v);
      }
    };

    using Pt = Point<double, 2>;

    //! 150 inside the convex polygon (vertices anticlockwise in (row, col)), 50 outside, each pixel the mean over
    //! 8 x 8 samples, plus noise.
    Array<float, 2> polygonImage(const IndexRange<2> &range, const std::vector<Pt> &vertices, double noise, Noise &rng)
    {
      auto inside = [&](double r, double c) {
        for(std::size_t i = 0; i < vertices.size(); ++i) {
          const Pt &a = vertices[i];
          const Pt &b = vertices[(i + 1) % vertices.size()];
          if((b[0] - a[0]) * (c - a[1]) - (b[1] - a[1]) * (r - a[0]) < 0)
            return false;
        }
        return true;
      };
      Array<float, 2> image(range);
      for(int r : range[0])
        for(int c : range[1]) {
          int count = 0;
          for(int i = 0; i < 8; i++)
            for(int j = 0; j < 8; j++)
              count += inside(r + (i + 0.5) / 8 - 0.5, c + (j + 0.5) / 8 - 0.5) ? 1 : 0;
          image[r][c] = float(50 + 100.0 * count / 64 + noise * rng.gauss());
        }
      return image;
    }

    double distanceToLine(const HoughSegment &s, const Pt &p)
    {
      return std::abs(double(s.normal[0]) * p[0] + double(s.normal[1]) * p[1] - double(s.offset));
    }

    //! The segment that lies along a-b (both ends within 'tol' of the line), if any.
    const HoughSegment *alongEdge(const std::vector<HoughSegment> &segments, const Pt &a, const Pt &b, double tol)
    {
      for(const auto &s : segments)
        if(distanceToLine(s, a) < tol && distanceToLine(s, b) < tol)
          return &s;
      return nullptr;
    }

    double distance(const Point<float, 2> &p, const Pt &q) { return std::hypot(double(p[0]) - q[0], double(p[1]) - q[1]); }
  }// namespace

  TEST_CASE("The PPHT threshold is the Poisson tail and stays finite for many votes")
  {
    for(const double expected : {0.01, 0.5, 3.0, 20.0}) {
      const int k = houghThreshold(expected, 1e-4);
      auto tail = [&](int from) {
        double sum = 0;
        for(int j = from; j < from + 400; ++j)
          sum += std::exp(j * std::log(expected) - expected - std::lgamma(j + 1.0));
        return sum;
      };
      CHECK(k >= 2);
      CHECK(tail(k) <= 1e-4);
      if(k > 2)
        CHECK(tail(k - 1) > 1e-4);
    }
    // A hundred votes expected: the threshold is about five standard deviations above.
    const int big = houghThreshold(100, 1e-6);
    CHECK(big > 140);
    CHECK(big < 165);
    CHECK(houghThreshold(200, 1e-6) > big);
    CHECK(houghThreshold(1e5, 1e-6) > 100000);
    CHECK(houghThreshold(0, 1e-6) == 2);
  }

  TEST_CASE("PPHT finds a triangle's sides to a fraction of a pixel and nothing else")
  {
    Noise rng(7);
    const IndexRange<2> range({{-20, 139}, {30, 229}});
    const std::vector<Pt> corners {Pt(-0.3, 60.4), Pt(120.7, 80.2), Pt(30.1, 210.6)};
    const auto image = polygonImage(range, corners, 3.0, rng);
    const auto gradient = gaussianGradient(image, 1.0f);
    const auto segments = houghSegments(detectEdges(gradient), range);
    CHECK(segments.size() == 3);
    for(std::size_t i = 0; i < 3; ++i) {
      const Pt &a = corners[i];
      const Pt &b = corners[(i + 1) % 3];
      const HoughSegment *s = alongEdge(segments, a, b, 0.15);
      REQUIRE(s != nullptr);
      // Ends at the corners, less the rounding the smoothing does there.
      const double ends = std::min(distance(s->start, a) + distance(s->end, b), distance(s->start, b) + distance(s->end, a));
      CHECK(ends < 10);
      CHECK(s->rms < 0.2f);
      // The triangle is bright, so its normals point inside: towards the third corner.
      const Pt &c = corners[(i + 2) % 3];
      CHECK(double(s->normal[0]) * c[0] + double(s->normal[1]) * c[1] > double(s->offset));
      CHECK(s->votes >= s->threshold);
    }
  }

  TEST_CASE("PPHT runs a dashed line across its gaps")
  {
    // A bright bar 4 pixels wide, broken into dashes 20 long with gaps of 4: chains end at every dash, the
    // Hough lines don't. Smoothing leaves gaps of about 9 between the sides' edgels.
    Noise rng(3);
    const IndexRange<2> range({{0, 79}, {0, 159}});
    Array<float, 2> image(range);
    for(int r : range[0])
      for(int c : range[1]) {
        const bool bar = r >= 38 && r < 42 && c >= 10 && c < 150 && (c - 10) % 24 < 20;
        image[r][c] = float((bar ? 150 : 50) + 2 * rng.gauss());
      }
    const auto gradient = gaussianGradient(image, 1.0f);
    EdgeLineParams params;
    params.maxGap = 10;
    const auto segments = houghSegments(detectEdges(gradient), range, params);
    for(const auto &s : segments)
      UNSCOPED_INFO("segment " << s.start.transpose() << " to " << s.end.transpose() << " support " << s.support << " votes " << s.votes << "/" << s.threshold);
    // The bar's two sides, each across all six dashes.
    REQUIRE(segments.size() == 2);
    for(const auto &s : segments) {
      CHECK(std::abs(s.normal[0]) > 0.999f);
      CHECK(s.length() > 125);
      CHECK(std::abs(std::abs(s.offset) - 39.5f * std::abs(s.normal[0])) < 2.2f);
    }
  }

  TEST_CASE("PPHT finds no lines in noise")
  {
    Noise rng(11);
    const IndexRange<2> range({{0, 199}, {0, 199}});
    Array<float, 2> image(range);
    for(int r : range[0])
      for(int c : range[1])
        image[r][c] = float(100 + 10 * rng.gauss());
    EdgeDetectorParams edges;
    edges.lowThreshold = 1;
    edges.highThreshold = 2;
    const auto chains = detectEdges(gaussianGradient(image, 1.0f), edges);
    std::size_t edgels = 0;
    for(const auto &chain : chains)
      edgels += chain.edgels.size();
    CHECK(edgels > 5000);
    const auto found = houghSegments(chains, range);
    for(const auto &s : found)
      UNSCOPED_INFO("segment " << s.start.transpose() << " to " << s.end.transpose() << " support " << s.support << " votes " << s.votes << "/" << s.threshold << " rms " << s.rms);
    CHECK(found.empty());
  }

  TEST_CASE("PPHT gives the same lines for the same seed and on chains")
  {
    Noise rng(5);
    const IndexRange<2> range({{0, 99}, {0, 99}});
    const auto image = polygonImage(range, {Pt(10.2, 10.7), Pt(90.4, 15.1), Pt(80.9, 88.3), Pt(12.6, 70.0)}, 5.0, rng);
    const auto gradient = gaussianGradient(image, 1.0f);
    const auto chains = detectEdges(gradient);
    std::vector<Edgel> edgels;
    for(const auto &chain : chains)
      edgels.insert(edgels.end(), chain.edgels.begin(), chain.edgels.end());
    const auto a = houghSegments(edgels, range);
    const auto b = houghSegments(edgels, range);
    REQUIRE(a.size() == 4);
    REQUIRE(b.size() == a.size());
    for(std::size_t i = 0; i < a.size(); ++i) {
      CHECK(a[i].start == b[i].start);
      CHECK(a[i].end == b[i].end);
    }
    // Another order finds the same sides.
    EdgeLineParams other;
    other.seed = 99;
    CHECK(houghSegments(edgels, range, other).size() == 4);
    // From the chains: the same edgels, so the same lines.
    CHECK(houghSegments(chains, range).size() == 4);
  }

}// namespace Ravl2
