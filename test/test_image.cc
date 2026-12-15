
#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Geometry/Projection.hh"

#include "Ravl2/Image/BilinearInterpolation.hh"
#include "Ravl2/Image/WarpScale.hh"
#include "Ravl2/Image/PeakDetector.hh"
#include "Ravl2/Image/Array2Sqr2Iter.hh"
#include "Ravl2/Image/Array2Sqr2Iter2.hh"
#include "Ravl2/Image/Matching.hh"
#include "Ravl2/Image/MatchPatch.hh"
#include "Ravl2/Image/ImageExtend.hh"
#include "Ravl2/Image/DrawFrame.hh"
#include "Ravl2/Image/Segmentation/Boundary.hh"
#include "Ravl2/Image/SummedAreaTable.hh"
#include "Ravl2/Image/SummedAreaTable2.hh"
#include "Ravl2/Image/MatchNormalisedCorrelation.hh"
#include "Ravl2/Image/ImagePyramid.hh"
#include "Ravl2/Image/ZigZagIter.hh"
#include "Ravl2/Image/DCT2d.hh"
#include "Ravl2/Image/Warp.hh"
#include "Ravl2/Image/WarpIter.hh"

namespace Ravl2
{
  TEST_CASE("BilinearInterpolation")
  {
    Ravl2::Array<float,2> img({4,4},0);
    img[1][1] = 1.0;

    for(int i = 0;i < 3;i++) {
      for(int j = 0;j < 3;j++) {
        auto value = interpolateBilinear(img, std::array<float, 2>({float(i), float(j)}));
        ASSERT_FLOAT_EQ(img[i][j],value);
      }
    }

    auto value1 = interpolateBilinear(img, std::array<float, 2>({0.5f, 0.5f}));
    ASSERT_FLOAT_EQ(0.25f,value1);

    auto value2 = interpolateBilinear(img, std::array<float, 2>({1.5f, 1.5f}));
    ASSERT_FLOAT_EQ(0.25f,value2);
  }

  TEST_CASE("WarpIter")
  {
    SECTION("Shift")
    {
      Ravl2::IndexRange<2> const rng { 12, 10 };

      auto transform = [](const Ravl2::Point2f &p) -> Ravl2::Point2f {
        return p + Ravl2::toPoint<float>(1, 1);
      };

      auto iter = Ravl2::beginWarp(rng, transform);
      CHECK(iter.valid());
      int count = 0;
      int rows = 0;
      while(iter.valid()) {
        do {
          auto groundTruth = transform(Ravl2::toPoint<float>(iter.index()));
          SPDLOG_TRACE("Index:{} Pnt:{} GT:{}", iter.index(), iter.point(), groundTruth);
          CHECK(Ravl2::isNearZero(Ravl2::euclidDistance(groundTruth,iter.warpedIndex())));
          count++;
        } while(iter.next());
        rows++;
      }
      CHECK(count == rng.area());
      CHECK(rows == rng.size(0));
    }

    SECTION("Affine")
    {
      Ravl2::IndexRange<2> const rng { 12, 10 };
      Ravl2::Affine<float,2> affine = Ravl2::Affine<float,2>::identity();
      affine.scale(Ravl2::toVector<float>(1,2));

      auto iter = Ravl2::beginWarp(rng, affine);
      CHECK(iter.valid());
      int count = 0;
      int rows = 0;
      while(iter.valid()) {
        do {
          auto groundTruth = affine(Ravl2::toPoint<float>(iter.index()));
          SPDLOG_TRACE("Index:{} Pnt:{} GT:{}", iter.index(), iter.warpedIndex(), groundTruth);
          CHECK(Ravl2::isNearZero(Ravl2::euclidDistance(groundTruth,iter.warpedIndex())));
          count++;
        } while(iter.next());
        rows++;
      }
      CHECK(count == rng.area());
      CHECK(rows == rng.size(0));
    }

    SECTION("Projective")
    {
      Ravl2::IndexRange<2> const rng { 12, 10 };
      Matrix<float, 3, 3> const projMat({{-592.402f, 128.055f,0.0f}, {-691.364f, 149.244f, 170.722f}, {-2.92932f, 0.632021f, 1.0f}});
      Ravl2::Projection<float,2> const projection(projMat);

      auto iter = Ravl2::beginWarp(rng, projection);
      CHECK(iter.valid());
      int count = 0;
      int rows = 0;
      while(iter.valid()) {
        do {
          auto groundTruth = projection(Ravl2::toPoint<float>(iter.index()));
          float const norm = groundTruth.norm();
          SPDLOG_TRACE("Index:{} Pnt:{} GT:{}  Dist:{} ", iter.index(), iter.point(), groundTruth, Ravl2::euclidDistance(groundTruth,iter.point())/norm);
          CHECK(Ravl2::isNearZero(Ravl2::euclidDistance(groundTruth,iter.warpedIndex())/norm, 1e-5f));
          count++;
        } while(iter.next());
        rows++;
      }
      CHECK(count == rng.area());
      CHECK(rows == rng.size(0));
    }
  }



  TEST_CASE("Warp")
  {
    SECTION("Clamp, Wrap and Mirror fill pixels that map outside the source")
    {
      // Source value = column. Shifting by 5 columns maps the right half of the target outside the source;
      // these modes used to leave those pixels unwritten.
      Ravl2::Array<float, 2> img({10, 10});
      for(int r = 0; r < 10; ++r)
        for(int c = 0; c < 10; ++c)
          img[r][c] = float(c);
      auto transform = [](const Ravl2::Point2f &p) -> Ravl2::Point2f { return p + Ravl2::toPoint<float>(0, 5); };

      Ravl2::Array<float, 2> clamped(img.range(), -1.0f);
      Ravl2::warp<Ravl2::WarpWrapMode::Clamp>(clamped, img, transform);
      CHECK(clamped[4][2] == 7.0f);
      CHECK(clamped[4][9] >= 8.0f);// clamped to the right edge

      Ravl2::Array<float, 2> wrapped(img.range(), -1.0f);
      Ravl2::warp<Ravl2::WarpWrapMode::Wrap>(wrapped, img, transform);
      CHECK(wrapped[4][9] >= 0.0f);

      Ravl2::Array<float, 2> mirrored(img.range(), -1.0f);
      Ravl2::warp<Ravl2::WarpWrapMode::Mirror>(mirrored, img, transform);
      CHECK(mirrored[4][9] >= 0.0f);
    }

    SECTION("Shift")
    {
      Ravl2::Array<float, 2> img({10, 10}, 0);
      clip(img, img.range().shrink(3)) = 1.0f;
      SPDLOG_TRACE("Source:{}", img);

      auto transform = [](const Ravl2::Point2f &p) -> Ravl2::Point2f {
        return p + Ravl2::toPoint<float>(1, 1);
      };

      Ravl2::Array<float, 2> target(img.range(), 0);
      Ravl2::warp(target, img, transform);

      SPDLOG_TRACE("Target:{}", target);
      //IndexRange<2> rng = img.range().shift(1, 1);
    }

    SECTION("Shift")
    {
      Ravl2::Array<uint8_t, 2> img({10, 10}, 0);
      clip(img, img.range().shrink(3)) = 1;
      SPDLOG_TRACE("Source:{}", img);

      auto transform = [](const Ravl2::Point2f &p) -> Ravl2::Point2f {
        return p + Ravl2::toPoint<float>(1, 1);
      };

      Ravl2::Array<uint8_t, 2> target(img.range(), 0);
      Ravl2::warp(target, img, transform);

      SPDLOG_TRACE("Target:{}", target);
      //IndexRange<2> rng = img.range().shift(1, 1);
    }

  }

  TEST_CASE("Warps sample where the transform says")
  {
    // Against sampling each position by itself, for images that don't start at 0, some of the target mapping outside.
    auto check = [](auto real) {
      using RealT = decltype(real);
      Array<uint8_t, 2> img(IndexRange<2>({{-20, 40}, {-30, 50}}));
      uint32_t seed = 1;
      for(auto &p : img)
        p = uint8_t((seed = seed * 1664525u + 1013904223u) >> 24);
      Matrix<RealT, 3, 3> m;
      m << RealT(0.9), RealT(0.2), RealT(3.3), RealT(-0.15), RealT(1.1), RealT(-4.7), RealT(0.002), RealT(-0.003), RealT(1);
      const Projection<RealT, 2> projection(m);
      const Affine<RealT, 2> affine(Matrix<RealT, 2, 2>(m.template block<2, 2>(0, 0)), toPoint<RealT>(3.3, -4.7));
      const auto general = [&](const Point<RealT, 2> &p) -> Point<RealT, 2> { return projection(p); };
      auto compare = [&](const auto &transform, const IndexRange<2> &range, bool inside) {
        Array<RealT, 2> out(range, RealT(-1));
        CHECK(warp<WarpWrapMode::Leave, RealT>(out, img, transform, RealT(0)) == inside);
        double worst = 0;
        int used = 0;
        for(auto it = out.begin(); it.valid(); ++it) {
          const Point<RealT, 2> at = transform(toPoint<RealT>(it.index()));
          if(*it == RealT(-1))
            continue;
          ++used;
          // A position on the edge of the image can round to just outside it here, where warp() has it just inside.
          const int r = std::clamp(int(std::floor(at[0])), img.range(0).min(), img.range(0).max() - 1);
          const int c = std::clamp(int(std::floor(at[1])), img.range(1).min(), img.range(1).max() - 1);
          const double u = double(at[0]) - r, t = double(at[1]) - c;
          const double expected = (1 - u) * ((1 - t) * img[r][c] + t * img[r][c + 1]) + u * ((1 - t) * img[r + 1][c] + t * img[r + 1][c + 1]);
          worst = std::max(worst, std::abs(double(*it) - expected));
        }
        CHECK((used == range.area()) == inside);
        CHECK(used > 100);
        // Of 255, in an image of noise: stepping along in float is a few 1e-4 pixels out at the end of a large target.
        CHECK(worst < (std::is_same_v<RealT, double> ? 1e-4 : 0.1));
      };
      const IndexRange<2> small({{-9, 9}, {-9, 9}});
      const IndexRange<2> large({{-30, 45}, {-40, 60}});
      for(const auto &[range, inside] : {std::pair {small, true}, std::pair {large, false}}) {
        compare(projection, range, inside);
        compare(affine, range, inside);
        compare(general, range, inside);
      }
    };
    check(float());
    check(double());
  }

  TEST_CASE("WarpBounds")
  {
    SECTION("Projection")
    {
      Ravl2::IndexRange<2> rng({{-8, 7}, {-12, 9}});
      // ([-592.402  128.055        0] [-691.364  149.244  170.722] [-2.92932 0.632021        1]) iz=1 oz=1
      Matrix<float, 3, 3> projMat({{-592.402f, 128.055f,0.0f}, {-691.364f, 149.244f, 170.722f}, {-2.92932f, 0.632021f, 1.0f}});
      Ravl2::Projection<float,2> projection(projMat);
      auto bounds = Ravl2::projectedBounds(projection, rng);
      SPDLOG_INFO("Bounds:{}", bounds);

      auto checkPnt = [&](const Ravl2::Point2f &pnt) {
        auto projPnt = projection(pnt);
        SPDLOG_INFO("Pnt:{} Proj:{}", pnt, projPnt);
        CHECK(bounds.contains(projPnt));
      };
      checkPnt(Ravl2::toPoint<float>(-8,-12));
      checkPnt(Ravl2::toPoint<float>(7,9));
      checkPnt(Ravl2::toPoint<float>(7,-12));
      checkPnt(Ravl2::toPoint<float>(-8,9));

#if 0
      checkPnt(Ravl2::toPoint<float>(0,0));
      checkPnt(Ravl2::toPoint<float>(0,0));

      CHECK(bounds.contains(projection(Ravl2::toPoint<float>(7,9))));

      for(auto ind : rng) {
        auto projPnt = projection(Ravl2::toPoint<float>(ind));
        if(!bounds.contains(projPnt)) {
          SPDLOG_INFO("Ind:{} Proj:{}", ind, projPnt);
        }
        CHECK(bounds.contains(projPnt));
      }
#endif
    }
  }

  TEST_CASE("PeakDetection")
  {
    Array<int,2> img({10,10}, 0);
    Index<2> at({5,5});

    // Check 3x3
    ASSERT_FALSE(PeakDetect3(img,at));
    img[at] = 1;
    ASSERT_TRUE(PeakDetect3(img,at));
    img[at + Index<2>(1,0)] = 1;
    ASSERT_FALSE(PeakDetect3(img,at));
    img[at + Index<2>(1,0)] = 0;
    img[at + Index<2>(0,1)] = 1;
    ASSERT_FALSE(PeakDetect3(img,at));
    img[at + Index<2>(0,1)] = 0;
    img[at + Index<2>(-1,0)] = 1;
    ASSERT_FALSE(PeakDetect3(img,at));
    img[at + Index<2>(-1,0)] = 0;
    img[at + Index<2>(0,-1)] = 1;
    ASSERT_FALSE(PeakDetect3(img,at));
    img[at + Index<2>(0,-1)] = 0;
    img[at] = 0;

    // Check 5x5
    ASSERT_FALSE(PeakDetect5(img,at));
    img[at] = 1;
    ASSERT_TRUE(PeakDetect5(img,at));
    img[at + Index<2>(1,0)] = 1;
    ASSERT_FALSE(PeakDetect5(img,at));
    img[at + Index<2>(1,0)] = 0;
    img[at + Index<2>(0,1)] = 1;
    ASSERT_FALSE(PeakDetect5(img,at));
    img[at + Index<2>(0,1)] = 0;
    img[at + Index<2>(-1,0)] = 1;
    ASSERT_FALSE(PeakDetect5(img,at));
    img[at + Index<2>(-1,0)] = 0;
    img[at + Index<2>(0,-1)] = 1;
    ASSERT_FALSE(PeakDetect5(img,at));
    img[at + Index<2>(0,-1)] = 0;
    img[at] = 0;

    // Check 7x7
    ASSERT_FALSE(PeakDetect7(img,at));
    img[at] = 1;
    ASSERT_TRUE(PeakDetect7(img,at));
    img[at + Index<2>(1,0)] = 1;
    ASSERT_FALSE(PeakDetect7(img,at));
    img[at + Index<2>(1,0)] = 0;
    img[at + Index<2>(0,1)] = 1;
    ASSERT_FALSE(PeakDetect7(img,at));
    img[at + Index<2>(0,1)] = 0;
    img[at + Index<2>(-1,0)] = 1;
    ASSERT_FALSE(PeakDetect7(img,at));
    img[at + Index<2>(-1,0)] = 0;
    img[at + Index<2>(0,-1)] = 1;
    ASSERT_FALSE(PeakDetect7(img,at));
  }


  TEST_CASE("Wide frames on non-square images")
  {
    // 4 rows x 10 columns: the wide DrawFrame swapped rows and columns, so this went out of bounds.
    Array<int, 2> img({4, 10}, 0);
    DrawFrame(img, 1, 1, img.range());
    int count = 0;
    for(auto v : img)
      count += v;
    CHECK(count == 2 * 10 + 2 * 2);// top and bottom rows, plus both ends of the two middle rows
    CHECK(img[0][9] == 1);
    CHECK(img[2][0] == 1);
    CHECK(img[2][9] == 1);
    CHECK(img[1][5] == 0);

    // Clipped by the image edge.
    Array<int, 2> clipped({4, 10}, 0);
    DrawFrame(clipped, 1, 2, IndexRange<2>({{-1, 5}, {3, 20}}));
    CHECK(clipped[0][3] == 1);
    CHECK(clipped[3][4] == 1);
    CHECK(clipped[3][6] == 0);

    Array<uint8_t, 2> src({4, 10}, 5);
    Array<uint8_t, 2> extended;
    extendImageFill(extended, src, 2, uint8_t(0));
    REQUIRE(extended.range() == IndexRange<2>({{-2, 5}, {-2, 11}}));
    CHECK(extended[-2][-2] == 0);
    CHECK(extended[5][11] == 0);
    CHECK(extended[0][0] == 5);
  }

  TEST_CASE("Summed area tables rebuild in their own memory unless it is shared")
  {
    Array<uint8_t, 2> first(IndexRange<2>({{-3, 40}, {5, 70}}));
    Array<uint8_t, 2> second(first.range());
    for(int r : first.range(0))
      for(int c : first.range(1)) {
        first[r][c] = uint8_t((r * 7 + c * 3) % 251);
        second[r][c] = uint8_t((r * 11 + c * 5) % 241);
      }
    SummedAreaTable<uint32_t> table;
    table.build(first);
    const uint32_t *memory = table.buffer().get();
    table.build(second);
    CHECK(table.buffer().get() == memory);// Same range and not shared: reused.
    const auto expected = SummedAreaTable<uint32_t>::buildTable(second);
    CHECK(table.range() == expected.range());
    CHECK(table.ClipRange() == expected.ClipRange());
    bool same = true;
    for(int r : expected.range(0))
      for(int c : expected.range(1))
        same = same && table[r][c] == expected[r][c];
    CHECK(same);
    CHECK(table.sum(IndexRange<2>({{0, 9}, {10, 19}})) == expected.sum(IndexRange<2>({{0, 9}, {10, 19}})));

    // A copy still held elsewhere keeps its values: the rebuild gets new memory.
    const SummedAreaTable<uint32_t> held = table;
    const uint32_t before = held[10][20];
    table.build(first);
    CHECK(table.buffer().get() != memory);
    CHECK(held[10][20] == before);
    // Another size gets new memory too.
    table.build(clone(clip(first, IndexRange<2>({{0, 9}, {10, 29}}))));
    CHECK(table.range() == IndexRange<2>({{-1, 10}, {9, 30}}));
  }

  TEST_CASE("Summed area tables and normalised correlation")
  {
    // Sum of a 3x3 block of ones was 4: the corners above and left of the range weren't used.
    Array<uint8_t, 2> ones({6, 6}, 1);
    auto sat2 = SummedAreaTable2C<int64_t>::BuildTable(ones);
    CHECK(sat2.Sum(IndexRange<2>({{1, 3}, {2, 4}}))[0] == 9);
    CHECK(sat2.Sum1(IndexRange<2>({{0, 5}, {0, 5}})) == 36);

    // Top half 1s, bottom half 3s: top minus bottom is 8 - 24 = -16, the same as the horizontal case
    // on the transposed image. Ranges here are in table-corner coordinates.
    Array<int, 2> halves({4, 4}, 1);
    Array<int, 2> halvesT({4, 4}, 1);
    for(int r = 0; r < 4; ++r)
      for(int c = 0; c < 4; ++c) {
        halves[r][c] = r < 2 ? 1 : 3;
        halvesT[r][c] = c < 2 ? 1 : 3;
      }
    auto sat = SummedAreaTable<int>::buildTable(halves);
    auto satT = SummedAreaTable<int>::buildTable(halvesT);
    const IndexRange<2> corners({{-1, 3}, {-1, 3}});
    CHECK(sat.verticalDifference2(corners, 1) == -16);
    CHECK(satT.horizontalDifference2(corners, 1) == -16);

    // An exact copy of part of the image is found with a score of 1.
    Array<uint8_t, 2> img({20, 20});
    for(int r = 0; r < 20; ++r)
      for(int c = 0; c < 20; ++c)
        img[r][c] = uint8_t((r * 37 + c * 11 + r * c * 7) % 251);
    Array<uint8_t, 2> templ({5, 4});
    for(int r = 0; r < 5; ++r)
      for(int c = 0; c < 4; ++c)
        templ[r][c] = img[6 + r][9 + c];
    MatchNormalisedCorrelation matcher(img);
    float score = 0;
    Index<2> at;
    REQUIRE(matcher.Search(templ, IndexRange<2>({{0, 19}, {0, 19}}), score, at));
    CHECK(at == Index<2>(6, 9));
    CHECK(std::abs(score - 1.0f) < 1e-3f);

    // Positions outside the search area are not considered.
    (void)matcher.Search(templ, IndexRange<2>({{0, 3}, {0, 3}}), score, at);
    CHECK(IndexRange<2>({{0, 3}, {0, 3}}).contains(at));
    CHECK(score < 0.999f);
  }

  TEST_CASE("Reference DCT works for any range")
  {
    // Non-square, non-zero origin: the cosine terms used absolute indices and swapped the sizes.
    Array<float, 2> img(IndexRange<2>({{10, 13}, {20, 25}}));
    Array<float, 2> img0({4, 6});
    for(int r = 0; r < 4; ++r)
      for(int c = 0; c < 6; ++c) {
        img[10 + r][20 + c] = float((r * 7 + c * 3) % 11);
        img0[r][c] = img[10 + r][20 + c];
      }
    Array<float, 2> coeffs, coeffs0, back;
    forwardDCT(coeffs, img);
    forwardDCT(coeffs0, img0);
    CHECK(std::abs(coeffs[11][23] - coeffs0[1][3]) < 1e-4f);
    inverseDCT(back, coeffs);
    for(int r = 0; r < 4; ++r)
      for(int c = 0; c < 6; ++c)
        CHECK(std::abs(back[10 + r][20 + c] - img[10 + r][20 + c]) < 1e-3f);
  }

  TEST_CASE("Boundary to polygon offsets every vertex once")
  {
    // A single pixel at (2,3): its polygon corners are the pixel corners, half a pixel from the centre.
    auto poly = toPolygon<float>(toBoundary(IndexRange<2>({{2, 2}, {3, 3}})));
    REQUIRE(poly.size() == 4);
    for(const auto &p : poly) {
      CHECK(std::abs(std::abs(p[0] - 2.0f) - 0.5f) < 1e-6f);
      CHECK(std::abs(std::abs(p[1] - 3.0f) - 0.5f) < 1e-6f);
    }
  }

  TEST_CASE("SubPixelPeakDetection")
  {
    Array<float,2> img({3,3} , 0);
    img[1][1] = 1;
    Point2f at = LocatePeakSubPixel(img,Index<2>({1,1}));
    ASSERT_FALSE(std::abs(at[0] - 1) > 0.000001f);
    ASSERT_FALSE(std::abs(at[1] - 1) > 0.000001f);
    img[1][0] = 0.5;
    img[2][1] = 0.5;

    at = LocatePeakSubPixel(img,Index<2>({1,1}));
    //cerr << "At=" << at << "\n";
    // Raised neighbours to the left (col 0) and below (row 2) pull the peak to row 1.1, col 0.9.
    ASSERT_FALSE(std::abs(at[0] - 1.1f) > 0.000001f);
    ASSERT_FALSE(std::abs(at[1] - 0.9f) > 0.000001f);
  }

  TEST_CASE("SubPixelPeakDetection1")
  {
    auto offset = locatePeakSubPixel1(0.0f,1.0f,0.0f);
    //SPDLOG_INFO("Offset:{}", offset);
    ASSERT_FLOAT_EQ(offset,0.0f);
    offset = locatePeakSubPixel1(0.5f,0.8f,0.3f);
    //SPDLOG_INFO("Offset:{}", offset);
    ASSERT_FLOAT_EQ(offset,-0.25f);
    offset = locatePeakSubPixel1(0.3f,0.8f,0.5f);
    ASSERT_FLOAT_EQ(offset,0.25f);
    //SPDLOG_INFO("Offset:{}", offset);
    offset = locatePeakSubPixel1(0.9f,1.0f,0.1f);
    ASSERT_FLOAT_EQ(offset,-0.5f);
    //SPDLOG_INFO("Offset:{}", offset);
    offset = locatePeakSubPixel1(0.1f,1.0f,0.9f);
    ASSERT_FLOAT_EQ(offset,0.5f);
    //SPDLOG_INFO("Offset:{}", offset);
    offset = locatePeakSubPixel1(9.0f,10.0f,1.0f);
    ASSERT_FLOAT_EQ(offset,-0.5f);
    //SPDLOG_INFO("Offset:{}", offset);

  }

  // Test 2x2 iterators.

  TEST_CASE("Array2Sqr2Iter")
  {

    Array<int, 2> data({4, 4});

    int count = 1;
    for(auto &ita : data)
      ita = count++;

    //SPDLOG_INFO("Data:{}", data);
    count = 0;
    int sqrs = 0;
    Array2dSqr2IterC<int> it(data);
    ASSERT_TRUE(it);
    ASSERT_EQ(it.DataBL(), 5);
    ASSERT_EQ(it.DataBR(), 6);
    ASSERT_EQ(it.DataTL(), 1);
    ASSERT_EQ(it.DataTR(), 2);
    for(; it.valid() && sqrs < 10; ++it, ++sqrs)
      count += it.DataBR() + it.DataBL() + it.DataTR() + it.DataTL();
    ASSERT_FALSE(it);
    ASSERT_FALSE(it.valid());
    ASSERT_EQ(sqrs, 9);
    ASSERT_EQ(count, 306);
  }

  TEST_CASE("Array2Sqr2Iter2")
  {

    Array<int, 2> data({4, 4});

    int count = 1;
    for(auto &ita : data)
      ita = count++;

    Array<int16_t,2> data2({4,4},1);

    Array2dSqr2Iter2C<int,int16_t> it2(data,data2);
    ASSERT_TRUE(it2.valid());
    CHECK(it2.DataTL1() == 1);
    CHECK(it2.DataTR1() == 2);
    ASSERT_EQ(it2.DataBL1(),5);
    ASSERT_EQ(it2.DataBR1(),6);
    ASSERT_EQ(it2.DataTL2(),1);
    ASSERT_EQ(it2.DataTR2(),1);
    ASSERT_EQ(it2.DataBL2(),1);
    ASSERT_EQ(it2.DataBR2(),1);
    int sqrs = 0;
    count = 0;
    for(;it2.valid() && sqrs < 10;++it2,sqrs++)
      count += it2.DataBR1() + it2.DataBL1() + it2.DataTR1() + it2.DataTL1() +
        it2.DataBR2() + it2.DataBL2() + it2.DataTR2() + it2.DataTL2();
    ASSERT_EQ(sqrs,9);
    ASSERT_EQ(count,342);

    Array2dSqr2Iter2C<int,int> it2a(data,data);
    ASSERT_EQ(it2a.DataTL1(),1);
    ASSERT_EQ(it2a.DataTR1(),2);
    ASSERT_EQ(it2a.DataBL1(),5);
    ASSERT_EQ(it2a.DataBR1(),6);
    for(;it2a;++it2a) {
      ASSERT_EQ(it2a.DataBR1(), it2a.DataBR2());
      ASSERT_EQ(it2a.DataTR1(), it2a.DataTR2());
      ASSERT_EQ(it2a.DataBL1(), it2a.DataBL2());
      ASSERT_EQ(it2a.DataTL1(), it2a.DataTL2());
    }
  }

  TEST_CASE("matchSumAbsDifference")
  {
    using ByteT = uint8_t;
    for(size_t imgSize = 3;imgSize < 19;imgSize++) {
      Array<ByteT,2> img1({imgSize,imgSize});
      Array<ByteT,2> img2({imgSize,imgSize});
      int v = 0;
      for(auto &it : img1)
        it = ByteT((v++ % 32) + 1);

      v = 0;
      for(auto &it : img2)
        it = ByteT((v++ % 32) + 2);
      auto sum = matchSumAbsDifference<ByteT,int>(img1,img2);
      SPDLOG_INFO("Sum {} = {}",imgSize, sum);
      CHECK(sum == int(imgSize * imgSize));
    }
  }

  TEST_CASE("Patch searches find the template position")
  {
    // Smooth blob so the absolute-difference surface has a clear minimum.
    Array<int, 2> img({30, 30});
    for(int r = 0; r < 30; ++r)
      for(int c = 0; c < 30; ++c)
        img[r][c] = int(200.0 * std::exp(-((r - 14.0) * (r - 14.0) + (c - 16.0) * (c - 16.0)) / 40.0));
    Array<int, 2> patch({7, 7});
    for(int r = 0; r < 7; ++r)
      for(int c = 0; c < 7; ++c)
        patch[r][c] = img[10 + r][12 + c];

    // These never compiled: the exhaustive search compared with the whole image, and the creep search called a
    // function that doesn't exist and then discarded its sub-pixel result.
    auto [at, score] = searchMinAbsDifference<int, int>(patch, img);
    CHECK(at == Index<2>(10, 12));
    CHECK(score == 0);

    Point<float, 2> rat;
    int minScore = 0;
    (void)searchMinAbsDifferenceCreep<int, int>(patch, img, Index<2>(7, 9), rat, minScore, 3);
    CHECK(minScore == 0);
    CHECK(std::abs(rat[0] - 10.0f) < 0.5f);
    CHECK(std::abs(rat[1] - 12.0f) < 0.5f);
  }

  TEST_CASE("Small images: mirror borders and summed area tables")
  {
    // Mirroring used to need an image wider than the border, and read unwritten border otherwise.
    Array<int, 2> img({2, 3});
    for(int r = 0; r < 2; ++r)
      for(int c = 0; c < 3; ++c)
        img[r][c] = r * 10 + c;
    Array<int, 2> mirrored;
    extendImageMirror(mirrored, img, 4);
    REQUIRE(mirrored.range() == img.range().expand(4));
    // Columns reflect about the edge without repeating it: ... 0 1 2 1 | 0 1 2 | 1 0 1 2 ...
    CHECK(mirrored[0][-1] == 1);
    CHECK(mirrored[0][-2] == 2);
    CHECK(mirrored[0][-3] == 1);
    CHECK(mirrored[0][-4] == 0);
    CHECK(mirrored[0][3] == 1);
    CHECK(mirrored[0][4] == 0);
    CHECK(mirrored[0][6] == 2);
    // Rows likewise (two rows: 0 1 | 0 1 | 0 1 ...), corners included.
    CHECK(mirrored[-1][0] == 10);
    CHECK(mirrored[-2][0] == 0);
    CHECK(mirrored[3][3] == 11);
    // A 1-pixel image is replicated.
    Array<int, 2> one({1, 1}, 7);
    extendImageMirror(mirrored, one, 3);
    CHECK(mirrored[-3][3] == 7);

    // Summed area tables of images under 2x2 used to come back empty.
    for(auto size : {Index<2>(1, 1), Index<2>(1, 5), Index<2>(4, 1), Index<2>(3, 3)}) {
      Array<int, 2> small(IndexRange<2>({size[0], size[1]}));
      int total = 0;
      for(int r = 0; r < size[0]; ++r)
        for(int c = 0; c < size[1]; ++c) {
          small[r][c] = r * 7 + c + 1;
          total += small[r][c];
        }
      auto table = SummedAreaTable<int>::buildTable(small);
      CHECK(table.sum(small.range()) == total);
      CHECK(table.sum(IndexRange<2>({{0, 0}, {0, 0}})) == small[0][0]);
      // The row and column after the image repeat the totals.
      CHECK(table[size[0]][size[1]] == total);
    }
  }

  TEST_CASE("imageExtend")
  {
    Array<int,2> img({3,3});
    int val = 0;
    for(auto &it : img)
      it = val++;

    {
      Array<int, 2> result;
      extendImageFill(result,img,2,-1);
      CHECK(result[result.range().min()] == -1);
      CHECK(result[result.range().max()] == -1);
    }

    {
      Array<int, 2> result;
      extendImageCopy(result, img, 2);
      CHECK(result.range() == img.range().expand(2));
      CHECK(result[result.range().min()] == img[img.range().min()]);
      CHECK(result[result.range().max()] == img[img.range().max()]);
    }

    {
      Array<int, 2> result;
      extendImageMirror(result,img,2);
      // Since we have a 3x3 image, the result should be 7x7, with outer corners mirroring the internal opposite corner.
      CHECK(result[result.range().min()] == img[img.range().max()]);
      CHECK(result[result.range().max()] == img[img.range().min()]);
    }

  }


  TEST_CASE("ZigZagIter")
  {
    SECTION("ZigZagIter on 3x3")
    {
      Array<int, 2> img({3, 3}, 0);
      int val = 1;
      for (ZigZagIterC it(img.range()); it.valid(); ++it) {
        CHECK(img.range().contains(*it));
        CHECK(img[*it] == 0);
        img[*it] = val++;
      }
      CHECK(img.range().elements() == size_t(val - 1));
      //SPDLOG_INFO("ZigZagIter:{}", img);
      CHECK(img[0][0] == 1);
      CHECK(img[0][1] == 2);
      CHECK(img[1][0] == 3);
      CHECK(img[2][0] == 4);
      CHECK(img[1][1] == 5);
      CHECK(img[0][2] == 6);
      CHECK(img[1][2] == 7);
      CHECK(img[2][1] == 8);
      CHECK(img[2][2] == 9);
    }

    SECTION("ZigZagIter on a range of sizes")
    {
      for (size_t imgSize = 1; imgSize < 19; imgSize++) {
        Array<int, 2> img({imgSize, imgSize}, 0);
        int val = 1;
        for (ZigZagIterC it(img.range()); it.valid(); ++it) {
          CHECK(img.range().contains(*it));
          CHECK(img[*it] == 0);
          img[*it] = val++;
        }
        CHECK(img.range().elements() == size_t(val - 1));
        //SPDLOG_INFO("ZigZagIter:{}", img);
      }
    }

  }


  TEST_CASE("DiscreteCosineTransform (forwardDCT)")
  {
    using RealT = float;
    Array<RealT,2> img({16,16});

    // Generate random image.
    auto Random1 = []() -> RealT { return RealT(rand() % 256) / 256; };
    for(auto &it : img)
      it = Random1();

    img[3][3] = 1;
    img[4][3] = 1;
    img[4][4] = 1;
    img[3][4] = 1;
    Array<RealT,2> res;
    forwardDCT(res, img);
    //SPDLOG_INFO("Res:{}", res);

    SECTION("Check reference inverse forwardDCT.")
    {
      Array<RealT, 2> rimg;
      inverseDCT(rimg, res);

      for (auto it = zip(rimg, img); it.valid(); ++it) {
        CHECK(std::abs(it.template data<0>() - it.template data<1>()) < 0.001f);
      }
    }

    SECTION("ChanDCT.")
    {
      ChanDCT chandct(unsigned(img.range(0).size()));
      Array<RealT, 2> cimg = chandct.forwardDCT(img);
      //SPDLOG_INFO("ChanRes:{}", cimg);
      for (auto it = zip(cimg, res); it.valid(); ++it) {
        CHECK(std::abs(it.template data<0>() - it.template data<1>()) < 0.001f);
      }

    }

    SECTION("VecRadDCT.")
    {
      // This only computes the first 6 coefficients.
      unsigned nPts = 6;
      VecRadDCT vrdct(unsigned(img.range(0).size()), nPts);
      Array<RealT, 2> cimg2;
      for (int i = 0; i < 50000; i++)
        cimg2 = vrdct.forwardDCT(img);

      //SPDLOG_INFO("VecRadRes:{}", cimg2);
      unsigned count = 0;
      for (auto it = zip(cimg2, res); it.valid(); ++it) {
        CHECK(std::abs(it.template data<0>() - it.template data<1>()) < 0.001f);
        count++;
        if(count > nPts)
          break;
      }
    }
  }

  TEST_CASE("ImagePyramid")
  {
    SECTION("ConstructAndFind")
    {
      using PixelT = uint8_t;
      //Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
      // Make an image
      Array<PixelT, 2> patch({27, 27}, 0);
      patch[2][2] = 1.0f;
      patch[2][3] = 1.0f;
      patch[3][2] = 1.0f;
      patch[3][3] = 1.0f;

      auto sumImg = SummedAreaTable<uint32_t>::buildTable(patch);
      auto pyramid = buildImagePyramid(patch, sumImg, 3, toVector<float>(2, 2), 0, 4);

      ASSERT_EQ(pyramid.numLevels(), 3u);
      auto level = pyramid.findAreaScale(0.33f);
      //SPDLOG_INFO("Level: {}", level);
      ASSERT_EQ(level, 1u);
    }SECTION("Construct")
    {
      // Try using the build method that constructs the summed area table.
      // Make an image
      Array<uint8_t, 2> patch({27, 27}, 0);
      patch[2][2] = 1.0f;
      patch[2][3] = 1.0f;
      patch[3][2] = 1.0f;
      patch[3][3] = 1.0f;

      auto pyramid = buildImagePyramid(patch, 3, toVector<float>(2, 2));

      ASSERT_EQ(pyramid.numLevels(), 3u);
      auto level = pyramid.findAreaScale(0.33f);
      SPDLOG_TRACE("Level: {}", level);
      ASSERT_EQ(level, 1u);
    }

    SECTION("ConstructFloat")
    {
      using PixelT = float;
      //Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
      // Make an image
      Array<PixelT, 2> patch({28, 28}, 0);

      clip(patch, patch.range().shrink(6)) = 1.0f;

      auto pyramid = buildImagePyramid(patch, 3, toVector<float>(2, 2), 0, 4);

      ASSERT_EQ(pyramid.numLevels(), 3u);
      auto level = pyramid.findAreaScale(0.33f);
      //SPDLOG_INFO("Level: {}", level);
      ASSERT_EQ(level, 1u);
      //    for(size_t i = 0;i < pyramid.numLevels();i++) {
      //      SPDLOG_INFO("Level:{} Img:{} ", i, pyramid.level(i).image());
      //    }

    }

    SECTION("ConstructOffset")
    {
      using PixelT = float;
      //Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
      // Make an image
      IndexRange<2> range({{4, 15}, {8, 19}});
      Array<PixelT, 2> patch(range, 0);

      clip(patch, patch.range().shrink(2)) = 1.0f;

      auto pyramid = buildImagePyramid(patch, 3, toVector<float>(2, 2), 0, 4);

      ASSERT_EQ(pyramid.numLevels(), 3u);
      auto level = pyramid.findAreaScale(0.33f);
      //SPDLOG_INFO("Level: {}", level);
      ASSERT_EQ(level, 1u);
      //    for(size_t i = 0;i < pyramid.numLevels();i++) {
      //      SPDLOG_INFO("Level:{} Img:{} ", i, pyramid.level(i).image());
      //    }

    }

    SECTION("Level transforms put level pixels where they are on the image")
    {
      // A box average keeps a square's centroid, so the centroid measured on each level shows where the level
      // sits; transformFrom() must map it back to the square's centroid on the image (and transformTo() the other
      // way). With a pure scale, a level point came out 0.5 (s - 1) image pixels up and left (1.5 px at 4x).
      for(const Index<2> origin : {toIndex(0, 0), toIndex(-37, 21)}) {
        Array<uint8_t, 2> img(IndexRange<2>({{origin[0], origin[0] + 479}, {origin[1], origin[1] + 639}}), 0);
        const IndexRange<2> square({{origin[0] + 200, origin[0] + 263}, {origin[1] + 300, origin[1] + 363}});
        fill(clip(img, square), uint8_t(200));
        const Point<float, 2> truth = toPoint<float>(float(origin[0]) + 231.5f, float(origin[1]) + 331.5f);

        auto pyramid = buildImagePyramid(img, 5, toVector<float>(2, 2));
        REQUIRE(pyramid.numLevels() == 5u);
        for(size_t i = 0; i < pyramid.numLevels(); ++i) {
          const auto &level = pyramid.level(i);
          double sum = 0;
          Vector<double, 2> moment = Vector<double, 2>::Zero();
          for(auto it = level.image().begin(); it.valid(); ++it) {
            sum += double(*it);
            moment += double(*it) * toVector<double>(it.index()[0], it.index()[1]);
          }
          REQUIRE(sum > 0);
          const Point<float, 2> centroid = (moment / sum).cast<float>();
          const float s = 1.0f / level.transformTo().scaleVector()[0];
          const float tolerance = std::max(0.25f, 0.03f * s);
          const Point<float, 2> onImage = level.transformFrom()(centroid);
          CHECK((onImage - truth).norm() < tolerance);
          CHECK((level.transformTo()(truth) - centroid).norm() < tolerance / s);
        }
      }
    }

    SECTION("Construct Negative Origin")
    {
      using PixelT = float;
      //Ravl2::SetSPDLogLevel beQuiet(spdlog::level::off);
      // Make an image
      IndexRange<2> const range({{-20, 30}, {-30, 60}});
      Array<PixelT, 2> const patch(range, 0);

      auto pyramid = Ravl2::buildImagePyramid(patch, 12, Ravl2::toVector<float>(2, 2), 2, 300);

    }
  }
}