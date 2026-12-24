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
#include "Ravl2/Image/BilinearInterpolation.hh"
#include "Ravl2/Image/Convolve.hh"
#include "Ravl2/Image/DrawPolygon.hh"
#include "Ravl2/Image/EdgeDetector.hh"
#include "Ravl2/Image/EdgeSobel.hh"
#include "Ravl2/Image/ChartDetector.hh"
#include "Ravl2/Image/Morphology.hh"
#include "Ravl2/Image/DistanceTransform.hh"
#include "Ravl2/Image/Remap.hh"
#include "Ravl2/Image/PPHT.hh"
#include "Ravl2/Image/PatchCorrelation.hh"
#include "Ravl2/Image/SummedAreaTable2.hh"
#include "Ravl2/Image/WarpScale.hh"
#include "Ravl2/Image/ZigZagIter.hh"
#include "Ravl2/Image/Segmentation/Boundary.hh"
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Geometry/PointSet.hh"
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/3D/Rasterise.hh"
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

  TEST_CASE("YUYV converts to RGB from a view not starting at column 0 as through planar 4:2:2")
  {
    // Rows from -2, pairs from 3: RGB starts at column 6. Colour interpolated where RAVL2's 4:2:2 has it (centred).
    Array<PixelYUYV8, 2> src(IndexRange<2>({{-2, 1}, {3, 11}}));
    for(int r : src.range(0))
      for(int c : src.range(1))
        src(r, c) = PixelYUYV8(uint8_t(20 * c + r), uint8_t(c % 2 == 0 ? 40 : 220), uint8_t(20 * c + 7), uint8_t(100 + 9 * c));
    auto toRgb = typeConverterMap().find(typeid(Array<PixelRGB8, 2>), typeid(Array<PixelYUYV8, 2>));
    auto to422 = typeConverterMap().find(typeid(YUV422Image<uint8_t>), typeid(Array<PixelYUYV8, 2>));
    REQUIRE(toRgb.has_value());
    REQUIRE(to422.has_value());
    const auto rgb = std::any_cast<Array<PixelRGB8, 2>>((*toRgb)(std::any(src)));
    const auto expected = convertToPacked<PixelRGB8>(std::any_cast<YUV422Image<uint8_t>>((*to422)(std::any(src))));
    REQUIRE(rgb.range() == expected.range());
    CHECK(rgb.range(1).min() == 6);
    int worst = 0;
    for(int r : rgb.range(0))
      for(int c : rgb.range(1))
        for(unsigned k = 0; k < 3; ++k)
          worst = std::max(worst, std::abs(int(rgb[r][c][k]) - int(expected[r][c][k])));
    CHECK(worst <= 1);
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

  TEST_CASE("warpCorrelationSums gives the same sums whatever the patch and image origins")
  {
    // The same pixels and the same mapping between them, with both arrays indexed from zero and from elsewhere.
    Array<uint8_t, 2> image(IndexRange<2>({{0, 59}, {0, 79}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image[r][c] = uint8_t((r * 37 + c * 11 + (r * c) % 23) % 256);
    Array<uint8_t, 2> patch(IndexRange<2>({{0, 6}, {0, 4}}));
    for(int r : patch.range(0))
      for(int c : patch.range(1))
        patch[r][c] = uint8_t((r * 13 + c * 29) % 200);
    const Index<2> imageShift(-17, 5), patchShift(3, -8);
    Array<uint8_t, 2> movedImage(IndexRange<2>({{-17, 42}, {5, 84}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        movedImage[r + imageShift[0]][c + imageShift[1]] = image[r][c];
    Array<uint8_t, 2> movedPatch(IndexRange<2>({{3, 9}, {-8, -4}}));
    for(int r : patch.range(0))
      for(int c : patch.range(1))
        movedPatch[r + patchShift[0]][c + patchShift[1]] = patch[r][c];
    Matrix<float, 2, 2> sr;
    sr << 1.1f, -0.2f, 0.25f, 0.9f;
    const Vector<float, 2> t(20.3f, 30.6f);
    const auto atZeroSums = warpCorrelationSums(CorrelationPatch(patch), image, Affine<float, 2>(sr, t));
    // movedPatch p maps to image sr (p - patchShift) + t, which is movedImage index plus imageShift.
    const Vector<float, 2> shiftedT = t - sr * Vector<float, 2>(float(patchShift[0]), float(patchShift[1])) + Vector<float, 2>(float(imageShift[0]), float(imageShift[1]));
    const auto movedSums = warpCorrelationSums(CorrelationPatch(movedPatch), movedImage, Affine<float, 2>(sr, shiftedT));
    REQUIRE(atZeroSums.has_value());
    REQUIRE(movedSums.has_value());
    CHECK(movedSums->n == 35);
    CHECK(movedSums->a == atZeroSums->a);
    CHECK(std::abs(movedSums->ab - atZeroSums->ab) <= 1e-4 * atZeroSums->ab);
    CHECK(std::abs(movedSums->zncc() - atZeroSums->zncc()) < 1e-4);
  }

  TEST_CASE("Edge chains and searches are the same on a view with an offset origin")
  {
    // A bright square: every chain, edgel and search in the view at (-17, 33) is the one from zero, moved.
    Array<float, 2> image(IndexRange<2>({{-17, 22}, {33, 72}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image(r, c) = (r >= -7 && r < 12 && c >= 43 && c < 61) ? 200.0f : 50.0f;
    const auto zero = atZero(image);
    const Vector<float, 2> shift(-17, 33);
    const auto gradient = gaussianGradient(image, 1.5f);
    const auto gradientZero = gaussianGradient(zero, 1.5f);
    checkSameRelative(gradient.dRow, gradientZero.dRow, Index<2>(-17, 33));
    checkSameRelative(gradient.dCol, gradientZero.dCol, Index<2>(-17, 33));
    const auto chains = detectEdges(gradient);
    const auto chainsZero = detectEdges(gradientZero);
    REQUIRE(chains.size() == chainsZero.size());
    REQUIRE_FALSE(chains.empty());
    for(std::size_t i = 0; i < chains.size(); ++i) {
      CHECK(chains[i].closed == chainsZero[i].closed);
      REQUIRE(chains[i].edgels.size() == chainsZero[i].edgels.size());
      for(std::size_t j = 0; j < chains[i].edgels.size(); ++j)
        CHECK((chains[i].edgels[j].at - chainsZero[i].edgels[j].at - shift).norm() < 1e-4f);
    }
    const auto found = searchAlongNormal(gradient, Point<float, 2>(2, 52), Vector<float, 2>(0, 1), {.minOffset = -12, .maxOffset = 12, .minStrength = 1});
    const auto foundZero = searchAlongNormal(gradientZero, Point<float, 2>(19, 19), Vector<float, 2>(0, 1), {.minOffset = -12, .maxOffset = 12, .minStrength = 1});
    REQUIRE(found.size() == foundZero.size());
    REQUIRE(found.size() == 2);
    for(std::size_t i = 0; i < found.size(); ++i)
      CHECK(std::abs(found[i].offset - foundZero[i].offset) < 1e-4f);
  }

  TEST_CASE("Hough lines are the same on a view with an offset origin")
  {
    // A bright square 40 across: its four sides from the view at (-37, 21) are those from zero, moved.
    Array<float, 2> image(IndexRange<2>({{-37, 32}, {21, 90}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image(r, c) = (r >= -22 && r < 18 && c >= 36 && c < 76) ? 200.0f : 50.0f;
    const auto zero = atZero(image);
    const Vector<float, 2> shift(-37, 21);
    const auto lines = houghSegments(detectEdges(gaussianGradient(image, 1.0f)), image.range());
    const auto linesZero = houghSegments(detectEdges(gaussianGradient(zero, 1.0f)), zero.range());
    REQUIRE(lines.size() == 4);
    REQUIRE(linesZero.size() == lines.size());
    for(std::size_t i = 0; i < lines.size(); ++i) {
      CHECK((lines[i].start - linesZero[i].start - shift).norm() < 1e-3f);
      CHECK((lines[i].end - linesZero[i].end - shift).norm() < 1e-3f);
    }
  }

  TEST_CASE("A chart is found the same on a view with an offset origin")
  {
    // A 3 x 4 grid of dark squares 9 pixels across, 15 apart, drawn from (-40, 25): the corners from that view are
    // those from zero, moved.
    Array<uint8_t, 2> image(IndexRange<2>({{-40, 39}, {25, 104}}));
    for(int r : image.range(0))
      for(int c : image.range(1)) {
        const int lr = r + 30, lc = c - 37;
        const bool dark = lr >= 0 && lc >= 0 && lr < 45 && lc < 60 && lr % 15 < 9 && lc % 15 < 9;
        image(r, c) = dark ? 40 : 200;
      }
    const auto zero = atZero(image);
    const Vector<float, 2> shift(-40, 25);
    const ChartModel model = ChartModel::grid(3, 4, 9, 15);
    auto regionsOf = [](const Array<uint8_t, 2> &img) {
      SegmentExtrema<uint8_t> extrema(20, 10);
      std::vector<ChartRegion> regions;
      for(const auto &boundary : extrema.apply(img)) {
        const auto polygon = toPolygon<float>(boundary);
        regions.push_back({std::vector<Point<float, 2>>(polygon.begin(), polygon.end()), true, -1});
      }
      return regions;
    };
    const auto match = detectChart(model, regionsOf(image), gaussianGradient(image, 1.5f));
    const auto matchZero = detectChart(model, regionsOf(zero), gaussianGradient(zero, 1.5f));
    REQUIRE(match.has_value());
    REQUIRE(matchZero.has_value());
    REQUIRE(match->corners.size() == 48);
    REQUIRE(matchZero->corners.size() == match->corners.size());
    // A plain grid's ids are ambiguous, so compare positions.
    for(const auto &corner : match->corners) {
      float nearest = 1e9f;
      for(const auto &other : matchZero->corners)
        nearest = std::min(nearest, (corner.image - other.image - shift).norm());
      CHECK(nearest < 1e-3f);
    }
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
    // The input's chroma samples are centred (JPEG style): 60 up to image column 9.5, 200 after (sample 4 at 8.5,
    // sample 5 at 10.5). Moved to the frame's grid (frame column x is image column x + 1), centred samples j are at
    // image column 2j + 1.5: j = 4 halfway (130). Then video's positions, left co-sited at frame column 2j, each a
    // quarter of the way back: j = 4 is 112, j = 5 is 182. The same on every row. (Two interpolations, a little
    // softer than one would be; only for images starting on an odd column. Limited range: 60 -> 68, 112 -> 114,
    // 182 -> 176.)
    for(int r : outU.range(0)) {
      CHECK(std::abs(int(outU(r, 3)) - 68) <= 2);
      CHECK(std::abs(int(outU(r, 4)) - 114) <= 2);
      CHECK(std::abs(int(outU(r, 5)) - 176) <= 2);
    }
    std::filesystem::remove(path);
  }

  TEST_CASE("Video read as RGB puts chroma where the file has it as RAVL2 conversion does")
  {
    // A sharp chroma edge in limited range (video) 4:2:0, whose chroma is left co-sited. swscale took chroma as
    // centred unless told, so RGB from the reader put colour edges half a pixel left of RAVL2's conversion.
    YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited> image(IndexRange<2>({{0, 15}, {0, 31}}));
    fill(image.plane<0>().data(), uint8_t(126));
    auto &u = image.plane<1>().data();
    for(int r : u.range(0))
      for(int c : u.range(1))
        u(r, c) = c < 7 ? 40 : 216;
    fill(image.plane<2>().data(), uint8_t(128));
    const auto path = (std::filesystem::temp_directory_path() / "ravl2_chroma_position.mkv").string();
    {
      auto writer = Video::FfmpegMediaWriter::open(path, nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      REQUIRE(writer.value()->writeVideo(image));
      REQUIRE(writer.value()->close());
    }
    Video::FfmpegMediaContainer::FileOptions rgbOptions;
    rgbOptions.deliverRgb = true;
    auto rgbContainer = Video::FfmpegMediaContainer::openFile(path, rgbOptions).value();
    auto rgbIterator = rgbContainer->createIterator(std::size_t(0));
    REQUIRE(rgbIterator.isSuccess());
    auto rgbFrame = std::dynamic_pointer_cast<Video::FrameData<Array<PixelRGB8, 2>>>(rgbIterator.value()->currentFrame());
    REQUIRE(rgbFrame);
    const auto expected = convertToPacked<PixelRGB8>(image);
    // Blue across the edge (pixels 12 to 15: chroma sample 6 at 12, 7 at 14).
    int worst = 0;
    for(int r = 2; r < 14; ++r)
      for(int c = 10; c < 18; ++c)
        worst = std::max(worst, std::abs(int(rgbFrame->data()[r][c][2]) - int(expected[r][c][2])));
    CAPTURE(int(rgbFrame->data()[8][13][2]), int(expected[8][13][2]));
    CHECK(worst <= 12);
    std::filesystem::remove(path);
  }

  TEST_CASE("Video tagged with another chroma location is delivered with the samples moved")
  {
    // data/chroma_center_limited.mkv: 32x16 limited range FFV1 tagged chroma_location=center, a blue box from
    // column 14 (chroma sample 7) on, made with
    //   ffmpeg -f lavfi -i color=c=0x7e7e7e:s=32x16:d=0.04 -vf "drawbox=x=14:y=0:w=18:h=16:color=0x2a5cff@1:t=fill,
    //     format=yuv420p" -c:v ffv1 -color_range tv -colorspace smpte170m -chroma_sample_location center out.mkv
    // Delivered as BT.601 limited, whose chroma is left co-sited, sample j at column 2j: centred samples were at
    // 2j + 0.5, so sample 7 is a quarter of the way from the old 6 (U 128) to the old 7 (U 207).
    const std::string path = std::string(RAVL_SOURCE_DIR) + "/../data/chroma_center_limited.mkv";
    auto container = Video::FfmpegMediaContainer::openFile(path).value();
    auto iterator = container->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    auto frame = std::dynamic_pointer_cast<Video::FrameData<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>>(iterator.value()->currentFrame());
    REQUIRE(frame);
    const auto &u = frame->data().plane<1>().data();
    for(int r : u.range(0)) {
      CHECK(int(u(r, 6)) == 128);
      CHECK(std::abs(int(u(r, 7)) - 187) <= 1);
      CHECK(int(u(r, 8)) == 207);
    }

    // As RGB (swscale, told where the samples are) it matches RAVL2's conversion of the delivered image: the edge
    // in the same place, though swscale repeats centred chroma across its two pixels where RAVL2 interpolates.
    Video::FfmpegMediaContainer::FileOptions rgbOptions;
    rgbOptions.deliverRgb = true;
    auto rgbContainer = Video::FfmpegMediaContainer::openFile(path, rgbOptions).value();
    auto rgbIterator = rgbContainer->createIterator(std::size_t(0));
    REQUIRE(rgbIterator.isSuccess());
    auto rgbFrame = std::dynamic_pointer_cast<Video::FrameData<Array<PixelRGB8, 2>>>(rgbIterator.value()->currentFrame());
    REQUIRE(rgbFrame);
    const auto expected = convertToPacked<PixelRGB8>(frame->data());
    int worst = 0;
    for(int r = 2; r < 14; ++r)
      for(int c = 10; c < 20; ++c)
        for(unsigned k = 0; k < 3; ++k)
          worst = std::max(worst, std::abs(int(rgbFrame->data()[r][c][k]) - int(expected[r][c][k])));
    CHECK(worst <= 30);
  }

TEST_CASE("Bilinear sampling with a gradient: offset origins, edges, holes and empty images")
{
  // value = 3 * row + 2 * col + 0.5 * row * col: bilinear, so interpolation is exact and the gradient is known.
  const IndexRange<2> range({{-7, 4}, {20, 31}});
  Array<float, 2> img(range);
  for(int r : img.range(0)) {
    for(int c : img.range(1))
      img[r][c] = 3.0f * float(r) + 2.0f * float(c) + 0.5f * float(r) * float(c);
  }
  auto expect = [](double r, double c) { return 3.0 * r + 2.0 * c + 0.5 * r * c; };

  BilinearSample<double> s;
  // Inside, at the first pixel, on the last row and column (where there is no cell beyond), and on a pixel.
  for(const Point<double, 2> &p : {Point<double, 2>(-2.25, 25.75), Point<double, 2>(-7.0, 20.0), Point<double, 2>(4.0, 31.0),
                                  Point<double, 2>(4.0, 22.5), Point<double, 2>(-0.5, 31.0), Point<double, 2>(0.0, 24.0)}) {
    REQUIRE(sampleBilinear(s, img, p));
    CHECK(std::abs(s.value - expect(p[0], p[1])) < 1e-4);
    CHECK(std::abs(s.gradient[0] - (3.0 + 0.5 * p[1])) < 1e-4);
    CHECK(std::abs(s.gradient[1] - (2.0 + 0.5 * p[0])) < 1e-4);
  }
  // The unchecked form agrees.
  const auto u = interpolateBilinearGradient<double>(img, Point<double, 2>(-2.25, 25.75));
  REQUIRE(sampleBilinear(s, img, Point<double, 2>(-2.25, 25.75)));
  CHECK(u.value == s.value);
  CHECK(u.gradient == s.gradient);
  CHECK(std::abs(interpolateBilinear<double>(img, Point<double, 2>(-2.25, 25.75)) - s.value) < 1e-9);

  // Outside, by a little and by a lot, and not a number: refused, and the sample left alone.
  s.value = 42.0;
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(-7.01, 25.0)));
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(4.01, 25.0)));
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(0.0, 19.99)));
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(0.0, 31.01)));
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(0.0, 0.0)));// Inside an image that started at (0, 0).
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(1e12, -1e12)));
  CHECK_FALSE(sampleBilinear(s, img, Point<double, 2>(std::nan(""), 25.0)));
  CHECK(s.value == 42.0);

  // A clipped view keeps its parent's coordinates.
  const auto view = clip(img, IndexRange<2>({{-3, 0}, {24, 28}}));
  REQUIRE(sampleBilinear(s, view, Point<double, 2>(-1.5, 26.5)));
  CHECK(std::abs(s.value - expect(-1.5, 26.5)) < 1e-4);
  CHECK_FALSE(sampleBilinear(s, view, Point<double, 2>(-3.5, 26.5)));

  // A depth image with a hole: no sample from a cell that touches it, even where its weight is zero.
  Array<float, 2> depth(range);
  fill(depth, 1.5f);
  depth[0][25] = 0.0f;
  auto hasReading = [](float d) { return d > 0.0f; };
  CHECK(sampleBilinear(s, depth, Point<double, 2>(-2.5, 25.5), hasReading));
  CHECK(s.value == 1.5);
  CHECK_FALSE(sampleBilinear(s, depth, Point<double, 2>(-0.5, 24.5), hasReading));
  CHECK_FALSE(sampleBilinear(s, depth, Point<double, 2>(0.5, 25.5), hasReading));
  CHECK_FALSE(sampleBilinear(s, depth, Point<double, 2>(-1.0, 24.5), hasReading));
  CHECK(sampleBilinear(s, depth, Point<double, 2>(-1.5, 23.5), hasReading));

  // Bytes, with a float result.
  Array<uint8_t, 2> bytes(IndexRange<2>({{10, 12}, {-5, -3}}));
  for(int r : bytes.range(0)) {
    for(int c : bytes.range(1))
      bytes[r][c] = static_cast<uint8_t>(10 * (r - 10) + 100 * (c + 5));
  }
  BilinearSample<float> fs;
  REQUIRE(sampleBilinear(fs, bytes, Point<float, 2>(10.5f, -4.25f)));
  CHECK(std::abs(fs.value - 80.0f) < 1e-4f);
  CHECK(std::abs(fs.gradient[0] - 10.0f) < 1e-4f);
  CHECK(std::abs(fs.gradient[1] - 100.0f) < 1e-4f);

  // Nothing to sample from: an empty image, and a single row.
  const Array<float, 2> none;
  CHECK_FALSE(sampleBilinear(s, none, Point<double, 2>(0.0, 0.0)));
  const Array<float, 2> row(IndexRange<2>({{3, 3}, {0, 9}}));
  CHECK_FALSE(sampleBilinear(s, row, Point<double, 2>(3.0, 4.0)));
}

TEST_CASE("Morphology is the same on a view with an offset origin")
{
  Array<uint8_t, 2> image(IndexRange<2>({{-17, 22}, {9, 52}}));
  for(int r : image.range(0))
    for(int c : image.range(1))
      image(r, c) = uint8_t((r * 37 + c * 91) % 251);
  const auto zero = atZero(image);
  for(const auto &element : {StructuringElement::ellipse(7, 5), StructuringElement::rectangle(IndexRange<2>({{1, 9}, {-3, 0}}))}) {
    const auto opened = open(image, element);
    const auto closed = close(image, element);
    const auto openedZero = open(zero, element);
    const auto closedZero = close(zero, element);
    REQUIRE(opened.range() == image.range());
    bool same = true;
    for(int r : image.range(0))
      for(int c : image.range(1)) {
        const Index<2> z(r - image.range(0).min(), c - image.range(1).min());
        same = same && opened(r, c) == openedZero[z] && closed(r, c) == closedZero[z];
      }
    CHECK(same);
  }
}

TEST_CASE("Distance transforms are the same on a view with an offset origin")
{
  // A silhouette's box grown by a margin, as a clipped view of a larger mask: the result keeps its coordinates.
  Array<uint8_t, 2> whole(IndexRange<2>({{-20, 60}, {-5, 90}}));
  for(int r : whole.range(0))
    for(int c : whole.range(1))
      whole(r, c) = (r - 20) * (r - 20) + 2 * (c - 40) * (c - 40) < 200 ? 1 : 0;
  Array<uint8_t, 2> view = whole;
  REQUIRE(view.clipBy(IndexRange<2>({{-3, 45}, {11, 70}})));
  const auto zero = atZero(view);
  const auto field = signedDistance(view);
  const auto fieldZero = signedDistance(zero);
  const auto squared = squaredDistanceToSet(view);
  const auto squaredZero = squaredDistanceToSet(zero);
  REQUIRE(field.range() == view.range());
  // A clipped view, without making an array of it, gives the same.
  const auto fromView = signedDistance(clip(whole, view.range()));
  bool same = true;
  for(int r : view.range(0))
    for(int c : view.range(1)) {
      const Index<2> z(r - view.range(0).min(), c - view.range(1).min());
      same = same && field(r, c) == fieldZero[z] && squared(r, c) == squaredZero[z] && fromView(r, c) == field(r, c);
    }
  CHECK(same);
}

TEST_CASE("Remap is the same on a source with an offset origin, its map shifted to match")
{
  Array<uint8_t, 2> source(IndexRange<2>({{-9, 30}, {13, 60}}));
  for(int r : source.range(0))
    for(int c : source.range(1))
      source(r, c) = uint8_t((r * 37 + c * 91) % 251);
  const auto zero = atZero(source);
  // The same points in each source's own coordinates (Ravl2 row, col).
  const IndexRange<2> outRange({{-3, 20}, {-5, 40}});
  RemapMap map(outRange);
  RemapMap mapZero(outRange);
  for(int r : outRange[0])
    for(int c : outRange[1]) {
      const Point<float, 2> p = toPoint<float>(float(r) * 1.3f + 2.2f, float(c) * 1.1f + 15.7f);
      map(r, c) = p;
      mapZero(r, c) = toPoint<float>(p[0] - float(source.range(0).min()), p[1] - float(source.range(1).min()));
    }
  for(const auto sampling : {RemapSampling::Bilinear, RemapSampling::Nearest}) {
    const auto out = remap(source, map, sampling, uint8_t(3));
    const auto outZero = remap(zero, mapZero, sampling, uint8_t(3));
    REQUIRE(out.range() == outRange);
    bool same = true;
    for(int r : outRange[0])
      for(int c : outRange[1])
        same = same && out(r, c) == outZero(r, c);
    CHECK(same);
  }
}

TEST_CASE("Rasterise into an image range away from zero draws the same pixels as the whole frame")
{
  // A camera whose frame starts at negative rows and cols (Ravl2 row, col), and a window of it.
  const IndexRange<2> frame({{-40, 79}, {-60, 99}});
  const auto camera = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
    15.0f, 12.0f, 140.0f, 140.0f, Matrix<float, 3, 3>::Identity(), Vector<float, 3>(0.0f, 0.0f, 0.8f), frame);
  const auto sphere = createTriMeshSphere(8, 12, 0.25f);
  MeshRender whole, window;
  rasterise(whole, sphere, camera, frame);
  const IndexRange<2> part({{-25, 30}, {-37, 20}});
  rasterise(window, sphere, camera, part);
  REQUIRE(!whole.region.empty());
  REQUIRE(window.region == whole.region.clip(part));
  bool same = true;
  for(int r : window.region[0])
    for(int c : window.region[1])
      same = same && window.face[r][c] == whole.face[r][c] && window.depth[r][c] == whole.depth[r][c];
  CHECK(same);
}

}// namespace Ravl2
