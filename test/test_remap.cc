
#include <algorithm>
#include <cmath>
#include <limits>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Image/Remap.hh"
#include "Ravl2/3D/PinholeCamera4.hh"

namespace
{
  using namespace Ravl2;

  //! A map moving every point by (dr, dc), over a range.
  RemapMap shiftMap(const IndexRange<2> &range, float dr, float dc)
  {
    RemapMap map(range);
    for(int r : range[0])
      for(int c : range[1])
        map[r][c] = toPoint<float>(float(r) + dr, float(c) + dc);
    return map;
  }
}// namespace

TEST_CASE("Remap samples where the map says, in the source's own coordinates")
{
  // A source starting away from zero.
  const IndexRange<2> range({{-4, 12}, {7, 30}});
  Array<uint8_t, 2> source(range);
  for(int r : range[0])
    for(int c : range[1])
      source[r][c] = uint8_t(10 * (r + 4) + (c - 7));

  SECTION("Whole-pixel shifts copy, with the outside value where the source ends")
  {
    const auto out = remap(source, shiftMap(range, 1.0f, -2.0f), RemapSampling::Bilinear, uint8_t(255));
    REQUIRE(out.range() == range);
    CHECK(out[0][10] == source[1][8]);
    CHECK(out[range[0].max()][10] == 255);// the row below the source
    CHECK(out[0][range[1].min()] == 255); // two columns left of it
    const auto nearest = remap(source, shiftMap(range, 1.0f, -2.0f), RemapSampling::Nearest, uint8_t(255));
    CHECK(nearest[0][10] == source[1][8]);
  }
  SECTION("Half a pixel along a row blends two neighbours, or picks the next pixel when nearest")
  {
    const auto out = remap(source, shiftMap(range, 0.0f, 0.5f), RemapSampling::Bilinear);
    // Two values one apart blend to a half, rounded up.
    CHECK(out[-1][10] == uint8_t(std::lround(0.5 * (source[-1][10] + source[-1][11]))));
    const auto nearest = remap(source, shiftMap(range, 0.0f, 0.5f), RemapSampling::Nearest);
    CHECK(nearest[-1][10] == source[-1][11]);
  }
  SECTION("At the source's edge, pixels outside count as the outside value")
  {
    // Half a pixel beyond the last column: half the last pixel, half 'outside'.
    RemapMap map(IndexRange<2>({{0, 1}, {0, 1}}));
    map[0][0] = toPoint<float>(2.0f, float(range[1].max()) + 0.5f);
    const auto out = remap(source, map, RemapSampling::Bilinear, uint8_t(100));
    CHECK(out[0][0] == uint8_t(std::lround(0.5 * (source[2][range[1].max()] + 100))));
    // A NaN point is outside.
    map[0][0] = toPoint<float>(std::numeric_limits<float>::quiet_NaN(), 3.0f);
    CHECK(remap(source, map, RemapSampling::Bilinear, uint8_t(7))[0][0] == 7);
    CHECK(remap(source, map, RemapSampling::Nearest, uint8_t(7))[0][0] == 7);
  }
  SECTION("A table made once gives what the map gives, frame after frame, into the same array")
  {
    const auto map = shiftMap(range, -0.25f, 1.6f);
    const RemapTable table(map);
    REQUIRE(table.range() == range);
    const auto fromMap = remap(source, map, RemapSampling::Bilinear, uint8_t(9));
    Array<uint8_t, 2> out;
    remap(out, source, table, RemapSampling::Bilinear, uint8_t(9));
    const uint8_t *storage = &out[0][10];
    remap(out, source, table, RemapSampling::Bilinear, uint8_t(9));
    CHECK(&out[0][10] == storage);
    bool same = true;
    for(int r : range[0])
      for(int c : range[1])
        same = same && out[r][c] == fromMap[r][c];
    CHECK(same);
  }
  SECTION("Colour is the grey result in each channel, and the output array is reused")
  {
    Array<PixelRGB8, 2> colour(range);
    for(int r : range[0])
      for(int c : range[1])
        colour[r][c] = PixelRGB8(source[r][c], uint8_t(255 - source[r][c]), uint8_t(source[r][c] / 2));
    const auto map = shiftMap(range, 0.3f, -0.7f);
    const auto grey = remap(source, map, RemapSampling::Bilinear);
    Array<PixelRGB8, 2> out;
    remap(out, colour, map, RemapSampling::Bilinear);
    const PixelRGB8 *storage = &out[0][10];
    remap(out, colour, map, RemapSampling::Bilinear);
    CHECK(&out[0][10] == storage);
    // Edges included: both blend with zero outside.
    bool same = true;
    for(int r : range[0])
      for(int c : range[1])
        same = same && out[r][c][0] == grey[r][c];
    CHECK(same);
  }
}

TEST_CASE("Undistorting with a camera without distortion maps each pixel to itself")
{
  const IndexRange<2> frame({48, 64});// Ravl2 sizes: 48 rows, 64 cols
  const auto camera = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
    31.5, 23.5, 60.0, 61.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame, {0.0, 0.0, 0.0, 0.0, 0.0});
  const auto map = undistortMap(camera, frame);
  REQUIRE(map.range() == frame);
  float worst = 0;
  for(int r : frame[0])
    for(int c : frame[1])
      worst = std::max({worst, std::abs(map[r][c][0] - float(r)), std::abs(map[r][c][1] - float(c))});
  CHECK(worst < 1e-4f);
}
