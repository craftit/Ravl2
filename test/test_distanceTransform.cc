
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/Array.hh"
#include "Ravl2/Image/DistanceTransform.hh"

namespace
{
  using namespace Ravl2;

  //! A random mask with about one pixel in 'every' set.
  Array<uint8_t, 2> randomMask(const IndexRange<2> &range, unsigned every, unsigned seed)
  {
    std::mt19937 rng(seed);
    Array<uint8_t, 2> mask(range);
    for(int r : range[0])
      for(int c : range[1])
        mask[r][c] = (rng() % every) == 0 ? 255 : 0;
    return mask;
  }

  //! The squared distance by looking at every pixel.
  double bruteSquared(const Array<uint8_t, 2> &mask, int r, int c, bool setValue)
  {
    double best = std::numeric_limits<double>::infinity();
    for(int i : mask.range(0))
      for(int j : mask.range(1))
        if((mask[i][j] != 0) == setValue)
          best = std::min(best, double((i - r) * (i - r) + (j - c) * (j - c)));
    return best;
  }
}// namespace

TEST_CASE("Distance transforms are exact, against looking at every pixel")
{
  // An origin away from zero, rows and columns of different lengths.
  const IndexRange<2> range({{-7, 30}, {5, 52}});
  const unsigned every = GENERATE(3u, 40u, 400u);
  CAPTURE(every);
  const auto mask = randomMask(range, every, 11);
  const auto squared = squaredDistanceToSet(mask);
  const auto plain = distanceToSet(mask);
  const auto toSurface = signedDistance(mask);
  const auto toCentres = signedDistance(mask, SignedDistanceT::ToVoxelCentres);
  REQUIRE(squared.range() == range);
  REQUIRE(toSurface.range() == range);
  bool allExact = true;
  for(int r : range[0]) {
    for(int c : range[1]) {
      const bool inside = mask[r][c] != 0;
      const double toSet = bruteSquared(mask, r, c, true);
      const double toOther = std::sqrt(bruteSquared(mask, r, c, false));
      const double expectSurface = inside ? -(toOther - 0.5) : std::sqrt(toSet) - 0.5;
      const double expectCentres = inside ? -toOther : std::sqrt(toSet);
      // Squared distances are whole numbers, exact in float; the others to float's precision.
      auto near = [](double value, double expected) { return std::abs(value - expected) <= 1e-6 * std::max(1.0, std::abs(expected)); };
      if(double(squared[r][c]) != toSet || !near(double(plain[r][c]), std::sqrt(toSet)) || !near(double(toSurface[r][c]), expectSurface)
         || !near(double(toCentres[r][c]), expectCentres)) {
        UNSCOPED_INFO("at " << r << "," << c << " squared " << squared[r][c] << " expected " << toSet << " signed " << toSurface[r][c]
                            << " expected " << expectSurface);
        allExact = false;
      }
    }
  }
  CHECK(allExact);
}

TEST_CASE("Signed distance of a disc: zero on the edge between pixels, and empty or full masks")
{
  SECTION("A disc")
  {
    Array<uint8_t, 2> mask(IndexRange<2>({{0, 40}, {0, 40}}));
    for(int r : mask.range(0))
      for(int c : mask.range(1))
        mask[r][c] = (r - 20) * (r - 20) + (c - 20) * (c - 20) <= 100 ? 1 : 0;
    const auto field = signedDistance(mask);
    // The disc's row through its centre ends at column 30: half a pixel either side of the edge.
    CHECK(field[20][30] == -0.5f);
    CHECK(field[20][31] == 0.5f);
    CHECK(field[20][20] == -(std::sqrt(101.0f) - 0.5f));// (21,30) is outside, sqrt(101) away
    CHECK(field[20][39] == 8.5f);
  }
  SECTION("Nothing inside: infinite everywhere")
  {
    const Array<uint8_t, 2> empty(IndexRange<2>({{0, 5}, {0, 6}}));
    const auto field = signedDistance(empty);
    CHECK(field[2][3] == std::numeric_limits<float>::infinity());
    CHECK(squaredDistanceToSet(empty)[0][0] == std::numeric_limits<float>::infinity());
  }
  SECTION("Everything inside: minus infinity everywhere")
  {
    Array<uint8_t, 2> full(IndexRange<2>({{0, 5}, {0, 6}}));
    fill(full, uint8_t(1));
    const auto field = signedDistance(full);
    CHECK(field[2][3] == -std::numeric_limits<float>::infinity());
    CHECK(distanceToSet(full)[4][5] == 0.0f);
  }
  SECTION("An empty range gives an empty result")
  {
    const Array<uint8_t, 2> none(IndexRange<2>({{3, 2}, {0, 6}}));
    CHECK(signedDistance(none).range().empty());
    CHECK(distanceToSet(none).range().empty());
  }
}

TEST_CASE("Distance transforms take a predicate, and reuse their output and workspace")
{
  // Grey levels: inside where at least 128.
  Array<uint16_t, 2> image(IndexRange<2>({{0, 30}, {0, 50}}));
  for(int r : image.range(0))
    for(int c : image.range(1))
      image[r][c] = uint16_t((r * 7 + c * 13) % 256);
  Array<uint8_t, 2> mask(image.range());
  for(int r : image.range(0))
    for(int c : image.range(1))
      mask[r][c] = image[r][c] >= 128 ? 1 : 0;
  const auto expected = signedDistance(mask);

  DistanceTransformWorkspace workspace;
  Array<float, 2> field;
  auto bright = [](uint16_t value) { return value >= 128; };
  signedDistance(field, image, bright, workspace);
  const float *storage = &field[0][0];
  const double *scratch = &workspace.mCost[0][0];
  signedDistance(field, image, bright, workspace);
  CHECK(&field[0][0] == storage);
  CHECK(&workspace.mCost[0][0] == scratch);
  bool same = true;
  for(int r : image.range(0))
    for(int c : image.range(1))
      same = same && field[r][c] == expected[r][c];
  CHECK(same);
}
