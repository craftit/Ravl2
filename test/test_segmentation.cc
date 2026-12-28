//
// Created by charles galambos on 27/07/2024.
//

#include <stdexcept>
#include <random>
#include <unordered_set>
#include <algorithm>
#include <deque>
#include <limits>
#include <tuple>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <spdlog/spdlog.h>
#include "Ravl2/Image/Segmentation/FloodRegion.hh"
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaER.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaLinear.hh"
#include "Ravl2/Image/Segmentation/ConnectedComponents.hh"
#include "Ravl2/Image/Segmentation/Segmentation.hh"

#define DODEBUG 0

#if DODEBUG
#include <opencv2/highgui.hpp>
#include "Ravl2/OpenCV/Image.hh"
#endif

namespace Ravl2
{
  class SegmentExtremaTracerProbe : public SegmentExtrema<uint8_t>
  {
  public:
    using SegmentExtrema<uint8_t>::SegmentExtrema;

    bool trace(const Array<uint8_t, 2> &img,
               const Index<2> &seed,
               int threshold,
               uint32_t area,
               int32_t perimeter,
               Boundary &boundary,
               bool touchesImageBorder = true) const
    {
      return touchesImageBorder ? traceRegionBoundary<true>(img, seed, threshold, area, perimeter, boundary)
                                : traceRegionBoundary<false>(img, seed, threshold, area, perimeter, boundary);
    }
  };

  std::unordered_set<CrackC> edgeSet(const Boundary &boundary)
  {
    return {boundary.edges().begin(), boundary.edges().end()};
  }

  struct BruteRegionStats {
    uint32_t area = 0;
    int32_t perimeter = 0;
    int32_t euler = 0;
  };

  template <class PixelT>
  BruteRegionStats bruteRegionStats(const Array<PixelT, 2> &img, const Index<2> &seed, int threshold)
  {
    const int rowMin = img.range().min(0);
    const int colMin = img.range().min(1);
    const int rows = img.range().range(0).size();
    const int cols = img.range().range(1).size();
    const auto offset = [=](int row, int col) { return size_t(row - rowMin) * size_t(cols) + size_t(col - colMin); };
    std::vector<uint8_t> region(size_t(rows) * size_t(cols), 0);
    std::deque<Index<2>> pending;
    if(img[seed] <= threshold) {
      pending.push_back(seed);
      region[offset(seed[0], seed[1])] = 1;
    }
    constexpr int dr[4] = {-1, 1, 0, 0};
    constexpr int dc[4] = {0, 0, -1, 1};
    while(!pending.empty()) {
      const auto at = pending.front();
      pending.pop_front();
      for(int i = 0; i < 4; ++i) {
        const int row = at[0] + dr[i];
        const int col = at[1] + dc[i];
        if(row < rowMin || row >= rowMin + rows || col < colMin || col >= colMin + cols)
          continue;
        const size_t index = offset(row, col);
        if(region[index] == 0 && img[toIndex(row, col)] <= threshold) {
          region[index] = 1;
          pending.push_back(toIndex(row, col));
        }
      }
    }

    BruteRegionStats result;
    for(int row = rowMin; row < rowMin + rows; ++row) {
      for(int col = colMin; col < colMin + cols; ++col) {
        if(region[offset(row, col)] == 0)
          continue;
        ++result.area;
        for(int i = 0; i < 4; ++i) {
          const int nr = row + dr[i];
          const int nc = col + dc[i];
          if(nr < rowMin || nr >= rowMin + rows || nc < colMin || nc >= colMin + cols
             || region[offset(nr, nc)] == 0)
            ++result.perimeter;
        }
      }
    }

    const int paddedRows = rows + 2;
    const int paddedCols = cols + 2;
    const auto paddedOffset = [=](int row, int col) { return size_t(row) * size_t(paddedCols) + size_t(col); };
    std::vector<uint8_t> exterior(size_t(paddedRows) * size_t(paddedCols), 0);
    std::deque<Index<2>> background;
    background.push_back(toIndex(0, 0));
    exterior[paddedOffset(0, 0)] = 1;
    while(!background.empty()) {
      const auto at = background.front();
      background.pop_front();
      for(int rowDelta = -1; rowDelta <= 1; ++rowDelta) {
        for(int colDelta = -1; colDelta <= 1; ++colDelta) {
          if(rowDelta == 0 && colDelta == 0)
            continue;
          const int row = at[0] + rowDelta;
          const int col = at[1] + colDelta;
          if(row < 0 || row >= paddedRows || col < 0 || col >= paddedCols)
            continue;
          const size_t index = paddedOffset(row, col);
          const bool isRegion = row > 0 && row <= rows && col > 0 && col <= cols
            && region[offset(rowMin + row - 1, colMin + col - 1)] != 0;
          if(exterior[index] == 0 && !isRegion) {
            exterior[index] = 1;
            background.push_back(toIndex(row, col));
          }
        }
      }
    }
    int holes = 0;
    for(int row = 1; row <= rows; ++row) {
      for(int col = 1; col <= cols; ++col) {
        const size_t index = paddedOffset(row, col);
        if(exterior[index] != 0 || region[offset(rowMin + row - 1, colMin + col - 1)] != 0)
          continue;
        ++holes;
        background.push_back(toIndex(row, col));
        exterior[index] = 1;
        while(!background.empty()) {
          const auto at = background.front();
          background.pop_front();
          for(int rowDelta = -1; rowDelta <= 1; ++rowDelta) {
            for(int colDelta = -1; colDelta <= 1; ++colDelta) {
              if(rowDelta == 0 && colDelta == 0)
                continue;
              const int nr = at[0] + rowDelta;
              const int nc = at[1] + colDelta;
              if(nr < 1 || nr > rows || nc < 1 || nc > cols)
                continue;
              const size_t next = paddedOffset(nr, nc);
              if(exterior[next] == 0 && region[offset(rowMin + nr - 1, colMin + nc - 1)] == 0) {
                exterior[next] = 1;
                background.push_back(toIndex(nr, nc));
              }
            }
          }
        }
      }
    }
    result.euler = 1 - holes;
    return result;
  }

  TEST_CASE("FloodRegion")
  {
    using PixelT = int;
    Array<PixelT, 2> img({10, 10}, 99);
    Index<2> at = toIndex(5, 5);

    // Setup a square in the middle of the image.
    auto rng = img.range().shrink(2);
    fill(clip(img, rng), 10);
    //SPDLOG_INFO("Image: {}", img);

    SECTION("Test boundary creation")
    {
      FloodRegionC<PixelT> flood(img);

      Boundary boundary;
      //SPDLOG_INFO("Seed: {}", at);
      CHECK(flood.GrowRegion(at, FloodRegionLessThanThresholdC(15), boundary));
      for(auto it : boundary.edges()) {
        //SPDLOG_INFO("Edge: {}", it);
        CHECK(img[it.leftPixel()] == 10);
        CHECK(img[it.rightPixel()] == 99);
      }
      CHECK(boundary.boundingBox() == rng);
      SPDLOG_TRACE("Boundary: {}  ({})", boundary.size(), size_t((rng.range(0).size() + rng.range(1).size()) * 2));
      CHECK(boundary.size() == size_t((rng.range(0).size() + rng.range(1).size()) * 2));
      CHECK(boundary.area() == rng.area());
    }

    SECTION("Test mask creation")
    {
      FloodRegionC<PixelT> flood(img);

      Array<unsigned, 2> mask;
      size_t area = flood.GrowRegion(at, FloodRegionLessThanThresholdC(15), mask);
      CHECK(area == size_t(rng.area()));
      int count = 0;
      //SPDLOG_INFO("Mask: {}", mask);
      for(auto it = zip(mask, clip(img, mask.range())); it.valid(); ++it) {
        if(it.template data<0>() == 1) {
          CHECK(it.template data<1>() == 10);
          count++;
        } else {
          CHECK(it.template data<1>() == 99);
        }
      }
      CHECK(count == rng.area());
      // SPDLOG_INFO("Mask: {}", mask);
    }
  }

  TEST_CASE("SegmentExtrema on images with many minima")
  {
    // A checkerboard has ceil(area/2) local minima; the region map was sized area/2 rounded down.
    Array<uint8_t, 2> board({3, 3});
    for(int r = 0; r < 3; ++r)
      for(int c = 0; c < 3; ++c)
        board[r][c] = ((r + c) % 2 == 0) ? 10 : 200;
    SegmentExtrema<uint8_t> segmentExtrema(1);
    CHECK_NOTHROW((void)segmentExtrema.apply(board));

    Array<uint8_t, 2> single({1, 1}, 50);
    SegmentExtrema<uint8_t> segmentSingle(1);
    CHECK_NOTHROW((void)segmentSingle.apply(single));
  }

  TEST_CASE("SegmentExtrema applyRegions gives apply's regions with their measurements")
  {
    // A dark ring (value 40) with a bright hole, on a bright background: one region with one hole.
    Array<uint8_t, 2> ring({32, 32}, 220);
    fill(clip(ring, IndexRange<2>({{5, 26}, {5, 26}})), 40);
    fill(clip(ring, IndexRange<2>({{12, 19}, {12, 19}})), 220);
    const auto check = [&ring](auto &engine, bool hasEuler) {
      const std::vector<Boundary> plain = engine.apply(ring);
      const auto records = engine.applyRegions(ring);
      REQUIRE(records.size() == plain.size());
      REQUIRE(!records.empty());
      for(size_t i = 0; i < records.size(); ++i) {
        const auto &r = records[i];
        CHECK(r.boundary.area() == plain[i].area());
        CHECK(r.boundary.area() == int(r.area));
        CHECK(r.boundary.size() == size_t(r.perimeter));
        CHECK(r.margin > engine.minMargin());
        CHECK(r.minValue <= r.threshold);
        CHECK(r.threshold < r.mergeValue);
        CHECK(!r.touchesImageBorder);
      }
      const auto &r = records.front();
      CHECK(r.minValue == 40);
      CHECK(r.area == 22u * 22u - 8u * 8u);
      CHECK(r.boundary.orderEdges().size() == 2);// the outline and the hole
      if(hasEuler) {
        CHECK(r.euler == 0);// 1 - one hole
      }
    };
    SegmentExtrema<uint8_t> matas(16, 5);
    check(matas, false);
    SegmentExtremaLinear<uint8_t> linear(16, 5);
    check(linear, false);
    SegmentExtremaER<uint8_t> er(16, 5);
    check(er, true);
  }

  TEST_CASE("SegmentExtrema threshold thinning options")
  {
    // Smoothed noise: many regions, each stable over several levels.
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> noise(0, 255);
    Array<int, 2> raw({64, 64});
    for(auto &v : raw)
      v = noise(rng);
    Array<uint8_t, 2> img({64, 64});
    for(int r = 0; r < 64; ++r)
      for(int c = 0; c < 64; ++c) {
        int sum = 0;
        int n = 0;
        for(int dr = -3; dr <= 3; ++dr)
          for(int dc = -3; dc <= 3; ++dc)
            if(raw.range().contains(toIndex(r + dr, c + dc))) {
              sum += raw[r + dr][c + dc];
              ++n;
            }
        img[r][c] = uint8_t(std::clamp((sum / n - 128) * 4 + 128, 0, 255));
      }
    auto thresholds = [&img](SegmentExtrema<uint8_t> &segment) {
      std::vector<std::tuple<int, int, int, uint32_t>> found;// (seed row, seed col, threshold, area)
      segment.apply(img, [&found](const Index<2> &seed, int thresh, uint32_t area) { found.emplace_back(seed[0], seed[1], thresh, area); });
      return found;
    };
    SegmentExtrema<uint8_t> segment(10, 5);
    const auto all = thresholds(segment);
    REQUIRE(all.size() > 20);
    // No region is reported twice: thresholds with no pixels between them give the same pixels.
    for(size_t i = 0; i < all.size(); ++i)
      for(size_t j = i + 1; j < all.size(); ++j) {
        const auto &[r1, c1, t1, a1] = all[i];
        const auto &[r2, c2, t2, a2] = all[j];
        CHECK_FALSE((r1 == r2 && c1 == c2 && a1 == a2));
      }

    CHECK(segment.minAreaRatio() == 1.15);
    segment.setMinAreaRatio(1.5);
    const auto diverse = thresholds(segment);
    CHECK(diverse.size() < all.size());

    segment.setMinAreaRatio(1.15);
    segment.setStableLevelsOnly(true);
    CHECK(segment.stableLevelsOnly());
    const auto stable = thresholds(segment);
    CHECK(!stable.empty());
    CHECK(stable.size() < all.size());
  }

  TEST_CASE("SegmentExtremaLinear matches nested regions and flood-fill areas")
  {
    Array<uint8_t, 2> nested({32, 32}, 220);
    fill(clip(nested, IndexRange<2>({{5, 26}, {5, 26}})), 80);
    fill(clip(nested, IndexRange<2>({{10, 21}, {10, 21}})), 20);

    struct Candidate
    {
      Index<2> mSeed;
      int mThreshold;
      uint32_t mArea;
    };
    const auto collect = [](auto &segment, const auto &image) {
      std::vector<Candidate> found;
      segment.apply(image, [&](const Index<2> &seed, int threshold, uint32_t area) {
        found.push_back({seed, threshold, area});
      });
      return found;
    };
    const auto sortCandidates = [](std::vector<Candidate> &found) {
      std::sort(found.begin(), found.end(), [](const Candidate &a, const Candidate &b) {
        return std::tuple {a.mSeed[0], a.mSeed[1], a.mThreshold, a.mArea} <
               std::tuple {b.mSeed[0], b.mSeed[1], b.mThreshold, b.mArea};
      });
    };

    SegmentExtrema<uint8_t> reference(3, 2);
    SegmentExtremaLinear<uint8_t> linear(3, 2);
    auto referenceCandidates = collect(reference, nested);
    auto linearCandidates = collect(linear, nested);
    auto sortedReferenceCandidates = referenceCandidates;
    auto sortedLinearCandidates = linearCandidates;
    sortCandidates(sortedReferenceCandidates);
    sortCandidates(sortedLinearCandidates);
    REQUIRE_FALSE(linearCandidates.empty());
    REQUIRE(sortedLinearCandidates.size() == sortedReferenceCandidates.size());
    for(size_t i = 0; i < sortedLinearCandidates.size(); ++i) {
      CHECK(sortedLinearCandidates[i].mThreshold == sortedReferenceCandidates[i].mThreshold);
      CHECK(sortedLinearCandidates[i].mArea == sortedReferenceCandidates[i].mArea);
    }

    SegmentExtremaLinear<uint8_t> boundaryExtractor(3, 2);
    const auto boundaries = boundaryExtractor.apply(nested);
    REQUIRE(boundaries.size() == linearCandidates.size());
    FloodRegionC<uint8_t> flood(nested);
    for(size_t i = 0; i < linearCandidates.size(); ++i) {
      Boundary expected;
      REQUIRE(flood.GrowRegion(linearCandidates[i].mSeed,
                               FloodRegionLessThanThresholdC(linearCandidates[i].mThreshold),
                               expected));
      CHECK(uint32_t(expected.area()) == linearCandidates[i].mArea);
      CHECK(edgeSet(boundaries[i]) == edgeSet(expected));
    }
    const auto masks = boundaryExtractor.applyMask(nested);
    REQUIRE(masks.size() == linearCandidates.size());
    for(size_t i = 0; i < masks.size(); ++i) {
      uint32_t area = 0;
      for(auto pixel = masks[i].begin(); pixel.valid(); ++pixel)
        area += *pixel == 1 ? 1U : 0U;
      CHECK(area == linearCandidates[i].mArea);
    }

    const auto verifyRandomImage = []<typename PixelT>(const Array<PixelT, 2> &image, int valueLimit) {
      SegmentExtremaLinear<PixelT> extractor(2, 2, valueLimit);
      std::vector<Candidate> found;
      extractor.apply(image, [&](const Index<2> &seed, int threshold, uint32_t area) {
        found.push_back({seed, threshold, area});
      });
      REQUIRE_FALSE(found.empty());
      const auto actualBoundaries = extractor.apply(image);
      REQUIRE(actualBoundaries.size() == found.size());
      FloodRegionC<PixelT> floodFill(image);
      for(size_t i = 0; i < found.size(); ++i) {
        Boundary expected;
        REQUIRE(floodFill.GrowRegion(found[i].mSeed, FloodRegionLessThanThresholdC(found[i].mThreshold), expected));
        CHECK(uint32_t(expected.area()) == found[i].mArea);
        CHECK(edgeSet(actualBoundaries[i]) == edgeSet(expected));
      }
    };

    std::mt19937 random(0x5EED);
    std::uniform_int_distribution<int> random8(0, 40);
    Array<uint8_t, 2> image8({12, 12});
    for(int row = 0; row < 12; ++row)
      for(int col = 0; col < 12; ++col)
        image8[row][col] = uint8_t(random8(random));
    verifyRandomImage(image8, 40);

    std::uniform_int_distribution<int> random16(0, 511);
    Array<uint16_t, 2> image16({12, 12});
    for(int row = 0; row < 12; ++row)
      for(int col = 0; col < 12; ++col)
        image16[row][col] = uint16_t(random16(random));
    verifyRandomImage(image16, 511);
  }

  TEST_CASE("SegmentExtremaLinear handles 16-bit input, limits, and border rejection")
  {
    Array<uint16_t, 2> image16({14, 14}, 900);
    fill(clip(image16, IndexRange<2>({{2, 11}, {2, 11}})), 500);
    fill(clip(image16, IndexRange<2>({{5, 8}, {5, 8}})), 100);
    SegmentExtremaLinear<uint16_t> linear16(2, 2, 1023);
    size_t candidateCount = 0;
    linear16.apply(image16, [&](const Index<2> &, int, uint32_t) { ++candidateCount; });
    CHECK(candidateCount > 0);

    Array<uint8_t, 2> aboveLimit({8, 8}, 200);
    SegmentExtremaLinear<uint8_t> limited(1, 1, 100);
    CHECK(limited.apply(aboveLimit).empty());

    Array<uint8_t, 2> borderImage({24, 24}, 220);
    fill(clip(borderImage, IndexRange<2>({{0, 7}, {0, 7}})), 10);
    fill(clip(borderImage, IndexRange<2>({{10, 15}, {10, 15}})), 20);
    SegmentExtremaLinear<uint8_t> rejecting(2, 2);
    rejecting.setRejectBorderRegions(true);
    size_t kept = 0;
    rejecting.apply(borderImage, [&](const Index<2> &seed, int threshold, uint32_t) {
      Boundary boundary;
      FloodRegionC<uint8_t> floodFill(borderImage);
      REQUIRE(floodFill.GrowRegion(seed, FloodRegionLessThanThresholdC(threshold), boundary));
      const auto &box = boundary.boundingBox();
      CHECK(box.min(0) > borderImage.range().min(0));
      CHECK(box.max(0) < borderImage.range().max(0));
      CHECK(box.min(1) > borderImage.range().min(1));
      CHECK(box.max(1) < borderImage.range().max(1));
      ++kept;
    });
    CHECK(kept > 0);
  }

  TEST_CASE("SegmentExtrema value limits and image reuse")
  {
    SECTION("Byte and wider pixel types agree, including pixels equal to the limit")
    {
      Array<uint8_t, 2> img8({20, 20}, 255);
      Array<uint16_t, 2> img16({20, 20}, 255);
      fill(clip(img8, IndexRange<2>({{3, 8}, {3, 8}})), uint8_t(10));
      fill(clip(img16, IndexRange<2>({{3, 8}, {3, 8}})), uint16_t(10));
      fill(clip(img8, IndexRange<2>({{11, 16}, {11, 16}})), uint8_t(60));
      fill(clip(img16, IndexRange<2>({{11, 16}, {11, 16}})), uint16_t(60));

      SegmentExtrema<uint8_t> seg8(8);
      SegmentExtrema<uint16_t> seg16(8);
      std::vector<Boundary> bnd8 = seg8.apply(img8);
      std::vector<Boundary> bnd16 = seg16.apply(img16);
      REQUIRE(bnd8.size() == 2);
      REQUIRE(bnd16.size() == bnd8.size());
      for(size_t i = 0; i < bnd8.size(); ++i) {
        CHECK(bnd16[i].area() == bnd8[i].area());
        CHECK(bnd16[i].boundingBox() == bnd8[i].boundingBox());
      }
    }

    SECTION("Every pixel above the limit gives no regions")
    {
      Array<uint8_t, 2> img({10, 10}, 200);
      SegmentExtrema<uint8_t> seg(4, 10, 100);
      CHECK(seg.apply(img).empty());
      Array<uint16_t, 2> img16({10, 10}, 200);
      SegmentExtrema<uint16_t> seg16(4, 10, 100);
      CHECK(seg16.apply(img16).empty());
    }

    SECTION("Negative pixel values are rejected")
    {
      Array<int16_t, 2> img({5, 5}, -1);
      SegmentExtrema<int16_t> seg(4);
      CHECK_THROWS_AS(seg.apply(img), std::out_of_range);
    }

    SECTION("One instance handles a larger second image, and respects the size limit")
    {
      SegmentExtrema<uint8_t> seg(8);
      Array<uint8_t, 2> small({10, 10}, 100);
      fill(clip(small, small.range().shrink(2)), uint8_t(10));
      CHECK(seg.apply(small).size() == 1);

      Array<uint8_t, 2> large({40, 40}, 100);
      auto rng = large.range().shrink(5);
      fill(clip(large, rng), uint8_t(10));
      std::vector<Boundary> bnd = seg.apply(large);
      REQUIRE(bnd.size() == 1);
      CHECK(bnd[0].area() == rng.area());

      seg.apply(large, [&](const Index<2> &, int, uint32_t area) {
        CHECK(area <= seg.maxSize());
      });
      CHECK(seg.maxSize() == size_t(large.range().area()));
    }
  }

  TEST_CASE("SegmentExtrema counting sort respects ROI")
  {
    Array<uint8_t, 2> img({20, 20}, 200);
    const IndexRange<2> firstPatch({{1, 8}, {1, 8}});
    const IndexRange<2> firstCore({{3, 6}, {3, 6}});
    const IndexRange<2> secondPatch({{11, 18}, {11, 18}});
    const IndexRange<2> secondCore({{13, 16}, {13, 16}});
    fill(clip(img, firstPatch), uint8_t(80));
    fill(clip(img, firstCore), uint8_t(10));
    fill(clip(img, secondPatch), uint8_t(80));
    fill(clip(img, secondCore), uint8_t(10));

    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 100);
    const auto allRegions = segmentExtrema.apply(img);
    const auto roiRegions = segmentExtrema.apply(img, IndexRangeSet<2>(firstPatch));

    REQUIRE(allRegions.size() == 2);
    REQUIRE(roiRegions.size() == 1);
    CHECK((roiRegions[0].boundingBox() == allRegions[0].boundingBox()
           || roiRegions[0].boundingBox() == allRegions[1].boundingBox()));
    CHECK((roiRegions[0].area() == allRegions[0].area() || roiRegions[0].area() == allRegions[1].area()));
  }

  TEST_CASE("SegmentExtrema ROI output is clipped to the selected pixels")
  {
    Array<uint8_t, 2> img({24, 24}, 200);
    const IndexRange<2> blob({{4, 13}, {4, 13}});
    const IndexRange<2> roiRange({{7, 16}, {5, 16}});
    fill(clip(img, blob), uint8_t(10));

    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 200);
    const IndexRangeSet<2> roi(roiRange);
    const auto boundaries = segmentExtrema.apply(img, roi);
    REQUIRE_FALSE(boundaries.empty());
    CHECK(boundaries.front().area() == 63);
    CHECK(roiRange.contains(boundaries.front().boundingBox()));

    const auto masks = segmentExtrema.applyMask(img, roi);
    REQUIRE_FALSE(masks.empty());
    size_t maskArea = 0;
    for(auto it = masks.front().begin(); it.valid(); ++it) {
      if(*it == 1) {
        ++maskArea;
        CHECK(roiRange.contains(it.index()));
      }
    }
    CHECK(maskArea == 63);
    CHECK(segmentExtrema.maxSize() == size_t(roiRange.area()));
  }

  TEST_CASE("SegmentExtrema ROI sorting rejects overlapping rectangles")
  {
    Array<uint8_t, 2> img({24, 24}, 200);
    const IndexRange<2> roiRange({{2, 20}, {3, 21}});
    IndexRangeSet<2> overlappingRoi;
    overlappingRoi.push_back(roiRange);
    overlappingRoi.push_back(roiRange);
    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 100);
    CHECK_THROWS_AS(segmentExtrema.apply(img, overlappingRoi), std::invalid_argument);
  }

  TEST_CASE("SegmentExtrema ROI reuses a clean label image across calls")
  {
    Array<uint8_t, 2> img({32, 32}, 200);
    fill(clip(img, IndexRange<2>({{9, 22}, {9, 22}})), uint8_t(80));
    fill(clip(img, IndexRange<2>({{12, 19}, {12, 19}})), uint8_t(10));
    const IndexRangeSet<2> roi(IndexRange<2>({{4, 27}, {4, 27}}));
    const auto sameBoundaries = [](const std::vector<Boundary> &left, const std::vector<Boundary> &right) {
      if(left.size() != right.size())
        return false;
      for(size_t i = 0; i < left.size(); ++i) {
        if(left[i].area() != right[i].area() || edgeSet(left[i]) != edgeSet(right[i]))
          return false;
      }
      return true;
    };

    SegmentExtrema<uint8_t> reused(4, 10, 200);
    const auto fullResult = reused.apply(img);
    SegmentExtrema<uint8_t> fullReference(4, 10, 200);
    CHECK(sameBoundaries(fullResult, fullReference.apply(img)));

    const auto firstRoiResult = reused.apply(img, roi);
    SegmentExtrema<uint8_t> roiReference(4, 10, 200);
    const auto expectedRoiResult = roiReference.apply(img, roi);
    CHECK(sameBoundaries(firstRoiResult, expectedRoiResult));

    const auto secondRoiResult = reused.apply(img, roi);
    CHECK(sameBoundaries(secondRoiResult, expectedRoiResult));
  }

  TEST_CASE("SegmentExtrema ROI border rejection uses the ROI boundary")
  {
    Array<uint8_t, 2> img({40, 40}, 200);
    fill(clip(img, IndexRange<2>({{2, 11}, {2, 11}})), uint8_t(80));
    fill(clip(img, IndexRange<2>({{2, 6}, {2, 6}})), uint8_t(10));
    fill(clip(img, IndexRange<2>({{20, 33}, {20, 33}})), uint8_t(80));
    fill(clip(img, IndexRange<2>({{22, 31}, {22, 31}})), uint8_t(10));
    const IndexRange<2> roiRange({{4, 35}, {4, 35}});
    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 100);
    segmentExtrema.setRejectBorderRegions(true);

    const auto boundaries = segmentExtrema.apply(img, IndexRangeSet<2>(roiRange));
    REQUIRE_FALSE(boundaries.empty());
    for(const auto &boundary : boundaries)
      CHECK(roiRange.contains(boundary.boundingBox()));
    CHECK(std::ranges::all_of(boundaries, [&roiRange](const Boundary &boundary) {
      const auto box = boundary.boundingBox();
      return box.min(0) > roiRange.min(0) && box.min(1) > roiRange.min(1)
        && box.max(0) < roiRange.max(0) && box.max(1) < roiRange.max(1);
    }));
  }

  TEST_CASE("SegmentExtrema can reject regions touching the image boundary")
  {
    Array<uint8_t, 2> img({24, 24}, 200);
    fill(clip(img, IndexRange<2>({{0, 8}, {0, 8}})), uint8_t(80));
    fill(clip(img, IndexRange<2>({{0, 4}, {0, 4}})), uint8_t(10));
    fill(clip(img, IndexRange<2>({{12, 20}, {12, 20}})), uint8_t(80));
    fill(clip(img, IndexRange<2>({{14, 18}, {14, 18}})), uint8_t(10));

    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 100);
    const auto allRegions = segmentExtrema.apply(img);
    segmentExtrema.setRejectBorderRegions(true);
    const auto interiorRegions = segmentExtrema.apply(img);

    CHECK(segmentExtrema.rejectBorderRegions());
    CHECK(interiorRegions.size() < allRegions.size());
    REQUIRE_FALSE(interiorRegions.empty());
    for(const auto &boundary : interiorRegions) {
      const auto box = boundary.boundingBox();
      CHECK(box.min(0) > img.range().min(0));
      CHECK(box.min(1) > img.range().min(1));
      CHECK(box.max(0) < img.range().max(0));
      CHECK(box.max(1) < img.range().max(1));
    }
  }

  TEST_CASE("SegmentExtrema border rejection keeps interior thresholds")
  {
    // The blob is stable at area 100 until a line to the top edge joins at level 60.
    // The later border-touching candidate has a similar area and a bigger margin, so
    // it must not displace the interior threshold during de-duplication.
    Array<uint8_t, 2> img({30, 30}, 250);
    fill(clip(img, IndexRange<2>({{10, 19}, {10, 19}})), uint8_t(10));
    fill(clip(img, IndexRange<2>({{0, 9}, {15, 15}})), uint8_t(60));
    fill(clip(img, IndexRange<2>({{20, 20}, {10, 19}})), uint8_t(70));
    fill(clip(img, IndexRange<2>({{21, 21}, {10, 11}})), uint8_t(70));
    fill(clip(img, IndexRange<2>({{22, 25}, {10, 19}})), uint8_t(200));

    SegmentExtrema<uint8_t> segmentExtrema(4, 10, 255);
    segmentExtrema.setRejectBorderRegions(true);
    std::vector<std::pair<int, uint32_t>> found;
    segmentExtrema.apply(img, [&](const Index<2> &, int threshold, uint32_t area) {
      found.emplace_back(threshold, area);
    });

    REQUIRE(found.size() == 1);
    CHECK(found[0].first < 60);
    CHECK(found[0].second == 100);
  }

  TEST_CASE("SegmentExtrema contour tracing matches flood boundaries")
  {
    const auto compareTraceWithFlood = [](const Array<uint8_t, 2> &img, const Index<2> &seed) {
      FloodRegionC<uint8_t> flood(img);
      Boundary expected;
      REQUIRE(flood.GrowRegion(seed, FloodRegionLessThanThresholdC<uint8_t>(10), expected));

      SegmentExtremaTracerProbe tracer(1, 0, 10);
      Boundary actual;
      REQUIRE(tracer.trace(img, seed, 10, uint32_t(expected.area()), int32_t(expected.size()), actual));
      CHECK(actual.area() == expected.area());
      CHECK(actual.size() == expected.size());
      CHECK(edgeSet(actual) == edgeSet(expected));
    };

    SECTION("Solid component")
    {
      Array<uint8_t, 2> img({12, 12}, 200);
      fill(clip(img, IndexRange<2>({{2, 9}, {3, 8}})), uint8_t(10));
      compareTraceWithFlood(img, toIndex(5, 5));
    }

    SECTION("Hole and disconnected island")
    {
      Array<uint8_t, 2> img({12, 12}, 200);
      fill(clip(img, IndexRange<2>({{2, 9}, {2, 9}})), uint8_t(10));
      fill(clip(img, IndexRange<2>({{4, 7}, {4, 7}})), uint8_t(200));
      fill(clip(img, IndexRange<2>({{5, 6}, {5, 6}})), uint8_t(10));
      compareTraceWithFlood(img, toIndex(2, 2));
    }

    SECTION("Diagonal contacts and image border")
    {
      Array<uint8_t, 2> img({8, 8}, 200);
      img[0][0] = 10;
      img[0][1] = 10;
      img[1][1] = 10;
      img[1][2] = 10;
      img[2][2] = 10;
      img[2][1] = 10;
      img[3][1] = 10;
      compareTraceWithFlood(img, toIndex(0, 0));
    }

    SECTION("Deterministic small images")
    {
      std::mt19937 random(0x5E6D);
      std::uniform_int_distribution<int> value(0, 2);
      unsigned compared = 0;
      for(int imageIndex = 0; imageIndex < 40; ++imageIndex) {
        Array<uint8_t, 2> img({8, 9}, 200);
        for(auto pixel = img.begin(); pixel.valid(); ++pixel) {
          const int valueIndex = value(random);
          *pixel = valueIndex == 0 ? uint8_t(10) : valueIndex == 1 ? uint8_t(40) : uint8_t(200);
        }
        for(int row = img.range().min(0); row <= img.range().max(0); ++row) {
          for(int col = img.range().min(1); col <= img.range().max(1); ++col) {
            if(img[toIndex(row, col)] > 10)
              continue;
            FloodRegionC<uint8_t> flood(img);
            Boundary expected;
            REQUIRE(flood.GrowRegion(toIndex(row, col), FloodRegionLessThanThresholdC<uint8_t>(10), expected));
            SegmentExtremaTracerProbe tracer(1, 0, 10);
            Boundary actual;
            if(tracer.trace(img, toIndex(row, col), 10, uint32_t(expected.area()), int32_t(expected.size()), actual)) {
              CHECK(edgeSet(actual) == edgeSet(expected));
              ++compared;
            }
          }
        }
      }
      CHECK(compared >= 20);
    }
  }

  TEST_CASE("SegmentExtrema")
  {
#if 1
    SECTION("Basic test")
    {
      using PixelT = uint8_t;
      Array<PixelT, 2> img({10, 10}, 100);

      // Setup a square in the middle of the image.
      auto rng = img.range().shrink(2);
      fill(clip(img, rng), uint8_t(10));

      SegmentExtrema<PixelT> segmentExtrema(8);

      std::vector<Boundary> boundaries = segmentExtrema.apply(img);

      REQUIRE(!boundaries.empty());
      CHECK(boundaries.size() == 1);
      for ([[maybe_unused]] auto &boundary: boundaries) {
        SPDLOG_TRACE("Boundary: {} -> {}", boundary.boundingBox(), boundary);
      }

      {
        const Boundary &boundary = boundaries[0];

        CHECK(boundary.boundingBox() == rng);
        CHECK(boundary.area() == rng.area());

        for (auto it: boundary.edges()) {
          //SPDLOG_INFO("Edge: {}", it);
          REQUIRE(img.range().contains(it.leftPixel()));
          REQUIRE(img.range().contains(it.rightPixel()));
          CHECK(img[it.leftPixel()] <= 20);
          CHECK(img[it.rightPixel()] >= 20);
        }
      }
    }
#endif
    SECTION("Multi level")
    {
      using ByteT = uint8_t;
      Array<ByteT,2> img({100,100}, 196);
      DrawFilledFrame(img,ByteT(128),IndexRange<2>({{10,90},{10,90}}));
      DrawFilledFrame(img,ByteT(196),IndexRange<2>({{20,30},{20,30}}));
      DrawFilledFrame(img,ByteT(64),IndexRange<2>({{20,30},{40,50}}));
      DrawFilledFrame(img,ByteT(196),IndexRange<2>({{40,50},{40,50}}));

      SegmentExtrema<ByteT> segExt(5);
      std::vector<Boundary> bnd = segExt.apply(img);
      SPDLOG_TRACE("Bounds: {}", bnd.size());
      CHECK(bnd.size() == 2);

#if DODEBUG
      {
        cv::Mat cvImg = toCvMat(img);
        cv::imshow("Image", cvImg);

        Ravl2::Array<ByteT,2> imgAcc(img.range(),128);
        for(auto it : bnd) {
          for(auto eit : it.edges()) {
            imgAcc[eit.leftPixel()] = 255;
            imgAcc[eit.rightPixel()] = 0;
          }
          cv::Mat cvAcc = toCvMat(imgAcc);
          cv::imshow("Acc", cvAcc);
          cv::waitKey(0);
          fill(imgAcc,128);
        }
      };
#endif
    }
  }

  TEST_CASE("ConnectedComponents")
  {
    Array<unsigned,2> test({8,8},0);

    test[1][1] = 1;
    test[1][2] = 1;
    test[2][1] = 1;
    test[6][6] = 1;
    test[5][6] = 1;
    //cerr << test;
    // Default label table size. (This passed 'false' as the table size, which hid a wrong count.)
    ConnectedComponents<unsigned> conComp;
    auto [segMap, regionCount] = conComp.apply(test);

    // Background and two blobs, labelled 1..3, so 4 label values including the reserved 0.
    CHECK(regionCount == 4);
    CHECK(segMap[1][1] == segMap[1][2]);
    CHECK(segMap[1][2] == segMap[2][1]);
    CHECK(segMap[6][6] == segMap[5][6]);
    CHECK(segMap[6][6] != segMap[1][1]);
    CHECK(segMap[6][6] != segMap[0][0]);
    CHECK(segMap[1][2] != segMap[0][0]);
  }

  TEST_CASE("ConnectedComponents counts regions and handles thin images")
  {
    // U shape: one region plus the background.
    Array<unsigned, 2> u({5, 5}, 0);
    for(int r = 0; r < 5; ++r) {
      u[r][0] = 1;
      u[r][4] = 1;
    }
    for(int c = 0; c < 5; ++c)
      u[4][c] = 1;
    ConnectedComponents<unsigned> cc;
    auto [uMap, uCount] = cc.apply(u);
    CHECK(uCount == 3);// labels 1 and 2, plus 0
    CHECK(uMap[0][0] == uMap[0][4]);

    ConnectedComponents<unsigned> ccIgnore(10000, true);
    auto [iMap, iCount] = ccIgnore.apply(u);
    CHECK(iCount == 2);// the U only
    CHECK(iMap[2][2] == 0);

    // Single row and single column images used to assert.
    Array<unsigned, 2> row({1, 6});
    for(int c = 0; c < 6; ++c)
      row[0][c] = unsigned(c / 2);
    auto [rowMap, rowCount] = cc.apply(row);
    CHECK(rowCount == 4);
    CHECK(rowMap[0][0] == rowMap[0][1]);
    CHECK(rowMap[0][1] != rowMap[0][2]);

    Array<unsigned, 2> col({6, 1});
    for(int r = 0; r < 6; ++r)
      col[r][0] = unsigned(r / 3);
    auto [colMap, colCount] = cc.apply(col);
    CHECK(colCount == 3);
    CHECK(colMap[2][0] == colMap[0][0]);
    CHECK(colMap[3][0] != colMap[2][0]);
  }

  TEST_CASE("FloodRegion maxSize and small images")
  {
    Array<int, 2> img({10, 10}, 99);
    fill(clip(img, img.range().shrink(2)), 10);// 6x6 = 36 pixels below threshold
    FloodRegionC<int> flood(img);
    // maxSize stops the flood: it used to be ignored for boundaries and left masks partly unwritten.
    Boundary boundary;
    CHECK(flood.GrowRegion(toIndex(5, 5), FloodRegionLessThanThresholdC(15), boundary, 36));
    CHECK_FALSE(flood.GrowRegion(toIndex(5, 5), FloodRegionLessThanThresholdC(15), boundary, 35));
    Array<int, 2> mask;
    CHECK(flood.GrowRegion(toIndex(5, 5), FloodRegionLessThanThresholdC(15), mask, 0, 36) == 36);
    CHECK(flood.GrowRegion(toIndex(5, 5), FloodRegionLessThanThresholdC(15), mask, 0, 35) == 0);
    CHECK(mask.range().empty());

    // 1x1 images.
    Array<int, 2> one({1, 1}, 5);
    FloodRegionC<int> floodOne(one);
    CHECK(floodOne.GrowRegion(toIndex(0, 0), FloodRegionLessThanThresholdC(15), mask) == 1);
    Array<unsigned, 2> oneLabel({1, 1}, 3u);
    ConnectedComponents<unsigned> cc;
    auto [map, count] = cc.apply(oneLabel);
    CHECK(count == 2);
  }

  TEST_CASE("Convex hull of a boundary")
  {
    // An L shape: its hull cuts across the inner corner. (Boundary::ConvexHull() was declared but never defined.)
    Array<int, 2> img({8, 8}, 99);
    fill(clip(img, IndexRange<2>({{1, 5}, {1, 2}})), 10);
    fill(clip(img, IndexRange<2>({{4, 5}, {1, 5}})), 10);
    FloodRegionC<int> flood(img);
    Boundary boundary;
    REQUIRE(flood.GrowRegion(toIndex(2, 1), FloodRegionLessThanThresholdC(15), boundary));
    const auto outline = toPolygon<float>(boundary.orderEdges().front());
    const auto hull = convexHull<float>(boundary.orderEdges().front());
    CHECK(hull.size() < outline.size());
    CHECK(std::abs(hull.area()) > std::abs(outline.area()));
    CHECK((hull.isConvex(BoundaryOrientationT::INSIDE_LEFT) || hull.isConvex(BoundaryOrientationT::INSIDE_RIGHT)));
  }

  TEST_CASE("Segmentation adjacency and boundary lengths count every edge")
  {
    // Column of label 1 next to label 2: the first window of each row used to be skipped.
    Array<unsigned, 2> seg({3, 3}, 2);
    for(int r = 0; r < 3; ++r)
      seg[r][0] = 1;
    Segmentation s(seg, 3);
    auto adj = s.Adjacency(false);
    CHECK(adj[1].count(2) == 1);
    auto len = s.BoundaryLength(false);
    CHECK(len[1][2] == 3);
    auto lenBi = s.BoundaryLength(true);
    CHECK(lenBi[2][1] == 3);
    CHECK(s.Areas().size() == 3);

    // An isolated pixel has 4 boundary edges.
    Array<unsigned, 2> dot({3, 3}, 1);
    dot[1][1] = 2;
    Segmentation d(dot, 3);
    auto local = d.LocalBoundaryLength();
    CHECK(local[2] == 4);
    CHECK(local[1] == 4);
  }

  TEST_CASE("SegmentExtremaER per-level statistics match flood-filled regions")
  {
    const auto validate = [](const Array<uint8_t, 2> &img, int limit) {
      SegmentExtremaER<uint8_t> extractor(1, 0, limit);
      extractor.setRegionSelector([](const ExtremaRegionView &region, std::vector<int> &selected) {
        for(const auto &level : region.levels())
          selected.push_back(level.level);
      });
      size_t checked = 0;
      extractor.apply(img, [&](const Index<2> &seed, const ExtremaLevelInfo &info) {
        const auto expected = bruteRegionStats(img, seed, info.level);
        CHECK(info.area == expected.area);
        CHECK(info.perimeter == expected.perimeter);
        CHECK(info.euler == expected.euler);
        CHECK(info.holes() == 1 - expected.euler);
        ++checked;
      });
      CHECK(checked > 0);
    };

    Array<uint8_t, 2> ring({19, 19}, 250);
    for(int row = 5; row <= 13; ++row) {
      for(int col = 5; col <= 13; ++col) {
        if(row == 5 || row == 13 || col == 5 || col == 13)
          ring[row][col] = 40;
      }
    }
    fill(clip(ring, IndexRange<2>({{8, 10}, {8, 10}})), uint8_t(80));
    ring[9][9] = 20;
    validate(ring, 100);

    std::mt19937 random(91);
    std::uniform_int_distribution<int> value(0, 5);
    Array<uint8_t, 2> noise({11, 13});
    for(auto &pixel : noise)
      pixel = static_cast<uint8_t>(value(random));
    validate(noise, 5);

    Array<uint16_t, 2> highBitDepth({15, 17}, 1000);
    for(int row = 3; row <= 11; ++row) {
      for(int col = 4; col <= 12; ++col) {
        if(row == 3 || row == 11 || col == 4 || col == 12)
          highBitDepth[row][col] = 300;
      }
    }
    fill(clip(highBitDepth, IndexRange<2>({{6, 8}, {7, 9}})), uint16_t(600));
    highBitDepth[7][8] = 100;
    SegmentExtremaER<uint16_t> highBitDepthExtractor(1, 0, 800);
    highBitDepthExtractor.setRegionSelector([](const ExtremaRegionView &region, std::vector<int> &selected) {
      for(const auto &level : region.levels())
        selected.push_back(level.level);
    });
    size_t highBitDepthChecked = 0;
    highBitDepthExtractor.apply(highBitDepth, [&](const Index<2> &seed, const ExtremaLevelInfo &info) {
      const auto expected = bruteRegionStats(highBitDepth, seed, info.level);
      CHECK(info.area == expected.area);
      CHECK(info.perimeter == expected.perimeter);
      CHECK(info.euler == expected.euler);
      ++highBitDepthChecked;
    });
    CHECK(highBitDepthChecked > 0);
  }

  TEST_CASE("SegmentExtremaER filters by holes and preserves the MSER output")
  {
    Array<uint8_t, 2> img({25, 25}, 240);
    for(int row = 4; row <= 20; ++row) {
      for(int col = 4; col <= 20; ++col) {
        if(row == 4 || row == 20 || col == 4 || col == 20)
          img[row][col] = 50;
      }
    }
    fill(clip(img, IndexRange<2>({{10, 14}, {10, 14}})), uint8_t(100));
    img[12][12] = 25;
    fill(clip(img, IndexRange<2>({{1, 3}, {1, 3}})), uint8_t(30));

    SegmentExtrema<uint8_t> standard(1, 0, 120);
    SegmentExtremaER<uint8_t> er(1, 0, 120);
    const auto standardBoundaries = standard.apply(img);
    const auto erBoundaries = er.apply(img);
    REQUIRE(standardBoundaries.size() == erBoundaries.size());
    for(size_t i = 0; i < standardBoundaries.size(); ++i) {
      CHECK(standardBoundaries[i].area() == erBoundaries[i].area());
      CHECK(edgeSet(standardBoundaries[i]) == edgeSet(erBoundaries[i]));
    }

    SegmentExtrema<uint8_t> standardMaskExtractor(1, 0, 120);
    SegmentExtremaER<uint8_t> erMaskExtractor(1, 0, 120);
    const auto standardMasks = standardMaskExtractor.applyMask(img);
    const auto erMasks = erMaskExtractor.applyMask(img);
    REQUIRE(standardMasks.size() == erMasks.size());
    for(size_t i = 0; i < standardMasks.size(); ++i) {
      REQUIRE(standardMasks[i].range() == erMasks[i].range());
      auto standardPixel = standardMasks[i].begin();
      auto erPixel = erMasks[i].begin();
      for(; standardPixel.valid(); ++standardPixel, ++erPixel)
        CHECK(*standardPixel == *erPixel);
    }

    const auto allLevels = [](const ExtremaRegionView &region, std::vector<int> &selected) {
      for(const auto &level : region.levels())
        selected.push_back(level.level);
    };
    SegmentExtremaER<uint8_t> unfiltered(1, 0, 120);
    unfiltered.setRegionSelector(allLevels);
    size_t allCount = 0;
    size_t withHoles = 0;
    unfiltered.apply(img, [&](const Index<2> &, const ExtremaLevelInfo &info) {
      ++allCount;
      withHoles += info.holes() > 0;
    });
    CHECK(allCount > 0);
    CHECK(withHoles > 0);

    SegmentExtremaER<uint8_t> holeFiltered(1, 0, 120);
    holeFiltered.setRegionSelector(allLevels);
    holeFiltered.setLevelFilter([](const ExtremaLevelInfo &info) { return info.holes() == 0; });
    size_t holeFreeCount = 0;
    holeFiltered.apply(img, [&](const Index<2> &, const ExtremaLevelInfo &info) {
      CHECK(info.holes() == 0);
      ++holeFreeCount;
    });
    CHECK(holeFreeCount > 0);
    CHECK(holeFreeCount < allCount);

    SegmentExtremaER<uint8_t> borderFiltered(1, 0, 120);
    borderFiltered.setRejectBorderRegions(true);
    borderFiltered.setRegionSelector(allLevels);
    size_t borderCount = 0;
    borderFiltered.apply(img, [&](const Index<2> &, const ExtremaLevelInfo &info) {
      CHECK_FALSE(info.touchesBorder);
      ++borderCount;
    });
    CHECK(borderCount > 0);
  }

  TEST_CASE("SegmentExtremaER stable selector validates parameters")
  {
    SegmentExtremaER<uint8_t> extractor;
    CHECK_THROWS_AS(extractor.selectStableLevels(0, 0.2), std::invalid_argument);
    CHECK_THROWS_AS(extractor.selectStableLevels(2, -0.1), std::invalid_argument);
    CHECK_THROWS_AS(extractor.selectStableLevels(2, std::numeric_limits<double>::infinity()), std::invalid_argument);
  }

  TEST_CASE("SegmentExtremaER thins a selector's levels by area ratio, and refuses stable levels only")
  {
    // A dark cone: one region, its area growing level by level.
    Array<uint8_t, 2> img({64, 64});
    for(int r = 0; r < 64; ++r)
      for(int c = 0; c < 64; ++c)
        img[r][c] = uint8_t(std::min(250.0, 4.0 * std::hypot(r - 31.5, c - 31.5)));
    const auto allLevels = [](const ExtremaRegionView &region, std::vector<int> &selected) {
      for(const auto &level : region.levels())
        selected.push_back(level.level);
    };
    const auto areas = [&](double ratio) {
      SegmentExtremaER<uint8_t> extractor(1, 0, 255);
      if(ratio > 0)// else unset
        extractor.setMinAreaRatio(ratio);
      extractor.setRegionSelector(allLevels);
      std::vector<uint32_t> out;
      extractor.apply(img, [&](const Index<2> &, const ExtremaLevelInfo &info) { out.push_back(info.area); });
      std::sort(out.begin(), out.end());
      return out;
    };
    const auto all = areas(1.0);
    const auto thinned = areas(1.5);
    // Unset, a selector's levels aren't thinned (MSER selection's 1.15 is its own default).
    CHECK(areas(0) == all);
    CHECK(areas(1.15).size() < all.size());
    CHECK(thinned.size() > 2);
    CHECK(thinned.size() < all.size() / 2);
    for(size_t i = 1; i < thinned.size(); ++i)
      CHECK(double(thinned[i]) >= 1.5 * double(thinned[i - 1]));

    // Ratios that can't be meant are refused.
    SegmentExtremaER<uint8_t> extractor;
    CHECK_THROWS_AS(extractor.setMinAreaRatio(0.9), std::invalid_argument);
    CHECK_THROWS_AS(extractor.setMinAreaRatio(std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
    // Stable levels only, with a selector, whichever is set first.
    extractor.setStableLevelsOnly(true);
    CHECK_THROWS_AS(extractor.setRegionSelector(allLevels), std::invalid_argument);
    CHECK_THROWS_AS(extractor.selectStableLevels(2, 0.25), std::invalid_argument);
    extractor.setStableLevelsOnly(false);
    extractor.selectStableLevels(2, 0.25);
    extractor.setStableLevelsOnly(true);
    CHECK_THROWS_AS(extractor.apply(img), std::invalid_argument);
    extractor.setStableLevelsOnly(false);
    CHECK_NOTHROW(extractor.apply(img));
  }
}// namespace Ravl2
