//
// Images that don't start at (0, 0), and empty or tiny ones (review item IMP-1).
//
// The rule: an array's index range can start anywhere, including negative values (a view clipped from a larger
// image keeps the parent's coordinates). Functions index with absolute coordinates and treat an empty range as
// "nothing to do". Each test either checks a function that got this wrong, or compares a function's result on a
// view with an offset origin against the same pixels indexed from zero.
//

#include <any>
#include <cmath>
#include <filesystem>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Image/Convolve.hh"
#include "Ravl2/Image/DrawPolygon.hh"
#include "Ravl2/Image/EdgeSobel.hh"
#include "Ravl2/Image/SummedAreaTable2.hh"
#include "Ravl2/Image/WarpScale.hh"
#include "Ravl2/Image/ZigZagIter.hh"
#include "Ravl2/Image/Segmentation/Boundary.hh"
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Geometry/PointSet.hh"
#include "Ravl2/Geometry/Polygon.hh"
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/Frame.hh"

namespace Ravl2
{
  namespace
  {
    //! A test image with distinct values, over 'range'.
    Array<float, 2> rampImage(const IndexRange<2> &range)
    {
      Array<float, 2> img(range);
      for(int r : range[0])
        for(int c : range[1])
          img(r, c) = float((r * 7 + c * 3) % 23) + float(r - c) * 0.25f;
      return img;
    }

    //! The same pixels as 'img', copied into an array indexed from (0, 0).
    template <typename DataT>
    Array<DataT, 2> atZero(const Array<DataT, 2> &img)
    {
      const auto size = img.range().size();
      Array<DataT, 2> out(IndexRange<2>::fromSize(size[0], size[1]));
      for(int r = 0; r < size[0]; ++r)
        for(int c = 0; c < size[1]; ++c)
          out(r, c) = img(img.range().min(0) + r, img.range().min(1) + c);
      return out;
    }

    //! Check 'a' (any origin) and 'b' (from zero) hold the same values at corresponding positions.
    template <typename DataT>
    void checkSameRelative(const Array<DataT, 2> &a, const Array<DataT, 2> &b, const Index<2> &aOffset, double tolerance = 1e-5)
    {
      for(int r : b.range(0))
        for(int c : b.range(1))
          CHECK(std::abs(double(a(r + aOffset[0], c + aOffset[1])) - double(b(r, c))) <= tolerance);
    }
  }// namespace

  TEST_CASE("Filled polygons are clipped to the image's columns")
  {
    // A wide, short image: the row's column span used to be clipped to the rows (0..9), filling only 10 columns.
    Array<uint8_t, 2> img({10, 100}, 0);
    const auto poly = toPolygon(Range<float, 2>({{2.0f, 7.0f}, {0.0f, 50.0f}}));
    DrawFilledPolygon(img, uint8_t(1), poly);
    int filled = 0;
    for(int c = 0; c < 100; ++c)
      filled += img(5, c);
    CHECK(filled >= 45);
    // A narrow, tall image: clipping to the rows let the fill run past the end of each row.
    Array<uint8_t, 2> narrow({100, 10}, 0);
    DrawFilledPolygon(narrow, uint8_t(1), poly);
    int narrowFilled = 0;
    for(int c = 0; c < 10; ++c)
      narrowFilled += narrow(5, c);
    CHECK(narrowFilled == 10);
    // An empty polygon draws nothing (it read poly.back()).
    DrawPolygon(img, uint8_t(2), Polygon<float>());
  }

  TEST_CASE("YUYV converts to planar 4:2:2 and 4:4:4 from a view not starting at column 0")
  {
    Array<PixelYUYV8, 2> src(IndexRange<2>({{3, 4}, {5, 8}}));
    for(int r : src.range(0))
      for(int c : src.range(1))
        src(r, c) = PixelYUYV8(uint8_t(10 * c), uint8_t(100 + c), uint8_t(10 * c + 1), uint8_t(150 + c));
    auto to422 = typeConverterMap().find(typeid(YUV422Image<uint8_t>), typeid(Array<PixelYUYV8, 2>));
    REQUIRE(to422.has_value());
    const auto planar = std::any_cast<YUV422Image<uint8_t>>((*to422)(std::any(src)));
    const auto &y = planar.plane<0>().data();
    const auto &u = planar.plane<1>().data();
    // YUYV pixel c holds luma columns 2c, 2c+1 and chroma column c (it wrote from column 0, outside the row).
    CHECK(y(4, 2 * 6) == 60);
    CHECK(y(4, 2 * 6 + 1) == 61);
    CHECK(u(4, 6) == 106);
    auto to444 = typeConverterMap().find(typeid(YUV444Image<uint8_t>), typeid(Array<PixelYUYV8, 2>));
    REQUIRE(to444.has_value());
    const auto full = std::any_cast<YUV444Image<uint8_t>>((*to444)(std::any(src)));
    CHECK(full.plane<0>().data()(3, 2 * 8 + 1) == 81);
    CHECK(full.plane<2>().data()(3, 2 * 8 + 1) == 158);
  }

  TEST_CASE("warpScale maps a whole image onto a whole result whatever their origins")
  {
    const auto img = rampImage(IndexRange<2>({{10, 19}, {10, 19}}));
    Array<float, 2> result(IndexRange<2>({{0, 4}, {0, 4}}));
    REQUIRE(warpScale(result, img));
    // The result keeps the caller's range (it used to be reallocated, or the call threw).
    CHECK(result.range() == IndexRange<2>({{0, 4}, {0, 4}}));
    Array<float, 2> expected(IndexRange<2>({{0, 4}, {0, 4}}));
    REQUIRE(warpScale(expected, atZero(img)));
    checkSameRelative(result, expected, Index<2>(0, 0));

    Array<float, 2> enlarged(IndexRange<2>({{-5, 14}, {3, 22}}));
    REQUIRE(warpScale(enlarged, img));
    CHECK(enlarged.range() == IndexRange<2>({{-5, 14}, {3, 22}}));
  }

  TEST_CASE("ZigZag order is the same whatever the block's origin")
  {
    auto order = [](const IndexRange<2> &rect) {
      std::vector<Index<2>> out;
      for(ZigZagIterC it(rect); it.valid(); ++it)
        out.push_back(*it - rect.min());
      return out;
    };
    const auto reference = order(IndexRange<2>({{0, 3}, {0, 3}}));
    CHECK(reference.size() == 16);
    CHECK(order(IndexRange<2>({{0, 3}, {1, 4}})) == reference);// corner sum odd: used to scan transposed
    CHECK(order(IndexRange<2>({{-3, 0}, {-2, 1}})) == reference);
  }

  TEST_CASE("SummedAreaTable2C works for thin and offset images")
  {
    for(const auto &range : {IndexRange<2>({{0, 0}, {0, 6}}), IndexRange<2>({{0, 6}, {0, 0}}), IndexRange<2>({{-3, 4}, {7, 12}})}) {
      const auto img = rampImage(range);
      const auto table = SummedAreaTable2C<double>::BuildTable(img);
      double sum = 0;
      double sumSq = 0;
      for(int r : range[0])
        for(int c : range[1]) {
          sum += double(img(r, c));
          sumSq += double(img(r, c)) * double(img(r, c));
        }
      const auto got = table.Sum(range);
      CHECK(std::abs(got[0] - sum) < 1e-6);
      CHECK(std::abs(got[1] - sumSq) < 1e-6);
    }
  }

  TEST_CASE("Boundaries close at the edge of an unpadded mask")
  {
    // Every pixel is in the region: the boundary is the mask's outline (it used to be empty).
    Array<int, 2> mask(IndexRange<2>({{4, 6}, {-1, 1}}), 1);
    CHECK(Boundary::traceBoundary(mask, 1).size() == 12);
    Array<int, 2> one(IndexRange<2>({{0, 0}, {0, 0}}), 1);
    CHECK(Boundary::traceBoundary(one, 1).size() == 4);
  }

  TEST_CASE("Point set centroid")
  {
    PointSet<float, 2> points;
    points.push_back(toPoint<float>(1, 2));
    points.push_back(toPoint<float>(3, 6));
    CHECK(points.pointCentroid() == toPoint<float>(2, 4));// was uninitialised
    CHECK(PointSet<float, 2>().pointCentroid() == toPoint<float>(0, 0));
  }

  TEST_CASE("SegmentExtrema on an empty image finds nothing")
  {
    SegmentExtrema<uint8_t> segment(1, 1);
    CHECK(segment.apply(Array<uint8_t, 2>()).empty());
  }

  TEST_CASE("Filters give the same result on a view with an offset origin")
  {
    auto big = rampImage(IndexRange<2>({{0, 39}, {0, 39}}));
    const IndexRange<2> window({{10, 25}, {5, 24}});
    const Array<float, 2> view(big, window);// a sub-array keeping the parent's coordinates
    const auto zero = atZero(view);
    {
      Array<float, 2> blurred, blurredZero;
      gaussianBlur(blurred, view, 1.5f);
      gaussianBlur(blurredZero, zero, 1.5f);
      CHECK(blurred.range() == view.range());
      checkSameRelative(blurred, blurredZero, window.min());
    }
    {
      Array<float, 2> rows, cols, rowsZero, colsZero;
      edgeSobel(view, rows, cols);
      edgeSobel(zero, rowsZero, colsZero);
      checkSameRelative(rows, rowsZero, window.min());
      checkSameRelative(cols, colsZero, window.min());
    }
  }

  TEST_CASE("YCbCr family conversion with odd and negative origins")
  {
    for(const auto &range : {IndexRange<2>({{1, 8}, {3, 12}}), IndexRange<2>({{-5, 2}, {-7, 2}})}) {
      YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> src(range);
      for(int r : src.plane<0>().data().range(0))
        for(int c : src.plane<0>().data().range(1))
          src.plane<0>().data()(r, c) = uint8_t(40 + ((r * 5 + c * 3) & 63));
      fill(src.plane<1>().data(), uint8_t(90));
      fill(src.plane<2>().data(), uint8_t(170));
      YUV420Image<uint8_t> fast;
      convertYCbCrFamily<uint8_t, YCbCrFamily::BT601, YCbCrFamily::BT709Limited>(fast, src);
      YUV420Image<uint8_t> slow;
      convert(slow, src);// the general per-pixel path
      for(int r : range[0])
        for(int c : range[1]) {
          INFO("pixel " << r << "," << c);
          CHECK(std::abs(int(fast.plane<0>().data()(r, c)) - int(slow.plane<0>().data()(r, c))) <= 1);
        }
      CHECK(std::abs(int(fast.plane<1>().data()(range.min(0) / 2, range.min(1) / 2)) - int(slow.plane<1>().data()(range.min(0) / 2, range.min(1) / 2))) <= 1);
    }
  }

  TEST_CASE("The video writer takes 4:2:0 images starting on an odd row and column")
  {
    // Chroma differs between the left and right of the image; packing the chroma plane as it is skewed every row
    // by one sample (its stride didn't match what was sent), so the split drifted.
    YUV420Image<uint8_t> image(IndexRange<2>({{1, 16}, {1, 16}}));
    fill(image.plane<0>().data(), uint8_t(128));
    auto &u = image.plane<1>().data();// samples 0..8: sample k covers columns 2k, 2k+1
    for(int r : u.range(0))
      for(int c : u.range(1))
        u(r, c) = c <= 4 ? 60 : 200;
    fill(image.plane<2>().data(), uint8_t(128));
    const auto path = (std::filesystem::temp_directory_path() / "ravl2_odd_origin.mkv").string();
    {
      auto writer = Video::FfmpegMediaWriter::open(path, nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      REQUIRE(writer.value()->writeVideo(image));
      REQUIRE(writer.value()->close());
    }
    auto container = Video::FfmpegMediaContainer::openFile(path).value();
    auto iterator = container->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    auto frame = std::dynamic_pointer_cast<Video::FrameData<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>>(iterator.value()->currentFrame());
    REQUIRE(frame);
    const auto &outU = frame->data().plane<1>().data();
    // Output chroma j covers image columns 1+2j, 2+2j: sample j of the input, so the split is between j = 4 and 5,
    // on every row. (Limited range: 60 -> 68, 200 -> 191.)
    for(int r : outU.range(0)) {
      CHECK(std::abs(int(outU(r, 4)) - 68) <= 2);
      CHECK(std::abs(int(outU(r, 5)) - 191) <= 2);
    }
    std::filesystem::remove(path);
  }

}// namespace Ravl2
