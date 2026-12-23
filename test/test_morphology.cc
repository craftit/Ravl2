// This file is part of RAVL2, Recognition And Vision Library 2
// MIT licence.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Image/Morphology.hh"

namespace Ravl2
{
  namespace
  {
    //! The element as rows of '0' and '1' over its range.
    std::vector<std::string> picture(const StructuringElement &element)
    {
      const IndexRange<2> range = element.range();
      std::vector<std::string> rows;
      for(int r : range[0]) {
        std::string row(std::size_t(range[1].size()), '0');
        for(const auto &run : element.runs())
          if(run.row == r)
            for(int c = run.colMin; c <= run.colMax; ++c)
              row[std::size_t(c - range[1].min())] = '1';
        rows.push_back(row);
      }
      return rows;
    }

    //! The definitions, directly.
    template <typename PixelT>
    Array<PixelT, 2> bruteForce(const Array<PixelT, 2> &image, const StructuringElement &element, bool dilation)
    {
      Array<PixelT, 2> out(image.range());
      for(int r : image.range(0))
        for(int c : image.range(1)) {
          PixelT best = dilation ? std::numeric_limits<PixelT>::lowest() : std::numeric_limits<PixelT>::max();
          for(const auto &run : element.runs())
            for(int d = run.colMin; d <= run.colMax; ++d) {
              const Index<2> at = dilation ? Index<2>(r - run.row, c - d) : Index<2>(r + run.row, c + d);
              if(!image.range().contains(at))
                continue;
              best = dilation ? std::max(best, image[at]) : std::min(best, image[at]);
            }
          out[r][c] = best;
        }
      return out;
    }

    template <typename ArrayA, typename ArrayB>
    bool same(const ArrayA &a, const ArrayB &b)
    {
      if(a.range() != b.range())
        return false;
      for(int r : a.range(0))
        for(int c : a.range(1))
          if(a[Index<2>(r, c)] != b[Index<2>(r, c)])
            return false;
      return true;
    }
  }// namespace

  TEST_CASE("Structuring elements have OpenCV's shapes")
  {
    // From cv::getStructuringElement(MORPH_ELLIPSE, size), OpenCV 4.6.
    using Rows = std::vector<std::string>;
    CHECK(picture(StructuringElement::ellipse(3, 3)) == Rows {"010", "111", "010"});
    CHECK(picture(StructuringElement::ellipse(5, 5)) == Rows {"00100", "11111", "11111", "11111", "00100"});
    CHECK(picture(StructuringElement::ellipse(7, 5)) == Rows {"00100", "01110", "11111", "11111", "11111", "01110", "00100"});
    CHECK(picture(StructuringElement::ellipse(9, 9))
          == Rows {"000010000", "011111110", "011111110", "111111111", "111111111", "111111111", "011111110", "011111110", "000010000"});
    CHECK(picture(StructuringElement::ellipse(4, 6)) == Rows {"000100", "111111", "111111", "111111"});
    CHECK(StructuringElement::ellipse(4, 6).range() == IndexRange<2>({{-2, 1}, {-3, 2}}));
    CHECK(picture(StructuringElement::cross(3, 5)) == Rows {"00100", "11111", "00100"});
    CHECK(StructuringElement::rectangle(4, 3).range() == IndexRange<2>({{-2, 1}, {-1, 1}}));
    CHECK(picture(StructuringElement::disc(2)) == Rows {"00100", "01110", "11111", "01110", "00100"});
    CHECK(StructuringElement::disc(2).size() == 13);
    // Runs that touch merge; a mask's runs keep their gaps.
    CHECK(StructuringElement({{0, 0, 1}, {0, 2, 3}}).runs().size() == 1);
    Array<uint8_t, 2> mask({3, 3});
    fill(mask, uint8_t(0));
    mask[0][0] = mask[0][2] = mask[2][1] = 1;
    CHECK(picture(StructuringElement::fromMask(mask, Index<2>(1, 1))) == Rows {"101", "000", "010"});
    CHECK(picture(StructuringElement::fromMask(mask, Index<2>(1, 1)).reflected()) == Rows {"010", "000", "101"});
  }

  TEST_CASE("Dilation and erosion match their definitions on any element and origin")
  {
    std::mt19937 rng(11);
    Array<uint8_t, 2> image(IndexRange<2>({{-7, 30}, {5, 46}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image[r][c] = uint8_t(rng() % 256);
    Array<uint8_t, 2> mask({5, 4});
    for(int r : mask.range(0))
      for(int c : mask.range(1))
        mask[r][c] = uint8_t((r * 7 + c * 3) % 3 == 0);
    for(const auto &element : {StructuringElement::rectangle(1, 1), StructuringElement::rectangle(IndexRange<2>({{-1, 2}, {0, 3}})),
                               StructuringElement::ellipse(9, 7), StructuringElement::disc(3.5f), StructuringElement::cross(5, 3),
                               StructuringElement::fromMask(mask, Index<2>(4, -2)), StructuringElement::rectangle(1, 60),
                               // Tall: running bests down the rows too, also clear of (0, 0) and taller than the image.
                               StructuringElement::rectangle(11, 3), StructuringElement::rectangle(IndexRange<2>({{2, 9}, {-1, 1}})),
                               StructuringElement::rectangle(IndexRange<2>({{-50, -6}, {3, 9}})), StructuringElement::ellipse(25, 31)}) {
      CHECK(same(dilate(image, element), bruteForce(image, element, true)));
      CHECK(same(erode(image, element), bruteForce(image, element, false)));
    }
    // Floats, and a single bright point growing into the element's shape.
    Array<float, 2> point(IndexRange<2>({{0, 10}, {0, 10}}));
    fill(point, 0.0f);
    point[5][5] = 1;
    const auto element = StructuringElement::fromMask(mask, Index<2>(2, 1));
    const auto grown = dilate(point, element);
    std::size_t count = 0;
    for(int r : grown.range(0))
      for(int c : grown.range(1))
        count += grown[r][c] > 0;
    CHECK(count == element.size());
    CHECK(same(erode(point, element), bruteForce(point, element, false)));
    CHECK_THROWS_AS(dilate(point, StructuringElement()), std::invalid_argument);
  }

  TEST_CASE("Iterations repeat the operation, as OpenCV's do")
  {
    Array<uint8_t, 2> image(IndexRange<2>({{-4, 25}, {3, 40}}));
    std::mt19937 rng(7);
    for(int r : image.range(0))
      for(int c : image.range(1))
        image(r, c) = uint8_t(rng() % 4 == 0 ? 255 : rng() % 60);
    const auto cross = StructuringElement::ellipse(3, 3);
    auto same = [](const Array<uint8_t, 2> &a, const Array<uint8_t, 2> &b) {
      if(a.range() != b.range())
        return false;
      for(int r : a.range(0))
        for(int c : a.range(1))
          if(a(r, c) != b(r, c))
            return false;
      return true;
    };
    CHECK(same(dilate(image, cross, 2), dilate(dilate(image, cross), cross)));
    CHECK(same(erode(image, cross, 3), erode(erode(erode(image, cross), cross), cross)));
    CHECK(same(close(image, cross, 2), erode(erode(dilate(dilate(image, cross), cross), cross), cross)));
    CHECK(same(open(image, cross, 2), dilate(dilate(erode(erode(image, cross), cross), cross), cross)));
    CHECK(same(dilate(image, cross, 0), image));
    CHECK_THROWS_AS(erode(image, cross, -1), std::invalid_argument);
  }

  TEST_CASE("Morphology writes into a given array, reusing it and a workspace")
  {
    std::mt19937 rng(11);
    auto randomImage = [&](const IndexRange<2> &range) {
      Array<uint8_t, 2> image(range);
      for(int r : range[0])
        for(int c : range[1])
          image[r][c] = uint8_t(rng() % 5 == 0 ? 200 + rng() % 56 : rng() % 80);
      return image;
    };
    auto same = [](const Array<uint8_t, 2> &a, const Array<uint8_t, 2> &b) {
      if(a.range() != b.range())
        return false;
      for(int r : a.range(0))
        for(int c : a.range(1))
          if(a[r][c] != b[r][c])
            return false;
      return true;
    };
    using Returning = Array<uint8_t, 2> (*)(const Array<uint8_t, 2> &, const StructuringElement &, int);
    using Into = void (*)(Array<uint8_t, 2> &, const Array<uint8_t, 2> &, const StructuringElement &, MorphologyWorkspace<uint8_t> &, int);
    const std::vector<std::pair<Returning, Into>> ops = {{&dilate<uint8_t>, &dilate<uint8_t>},
                                                         {&erode<uint8_t>, &erode<uint8_t>},
                                                         {&open<uint8_t>, &open<uint8_t>},
                                                         {&close<uint8_t>, &close<uint8_t>}};
    const std::vector<StructuringElement> elements = {StructuringElement::ellipse(3, 3), StructuringElement::rectangle(IndexRange<2>({{-1, 2}, {0, 6}})),
                                                      StructuringElement::ellipse(15, 9), StructuringElement::rectangle(1, 1)};
    // One workspace through every size, element, operation and iteration count: nothing carries over.
    MorphologyWorkspace<uint8_t> workspace;
    for(const IndexRange<2> &range : {IndexRange<2>({{-6, 30}, {4, 47}}), IndexRange<2>({{0, 9}, {0, 4}}), IndexRange<2>({{10, 52}, {-20, 15}})}) {
      const auto image = randomImage(range);
      for(const auto &element : elements)
        for(const auto &[returning, into] : ops)
          for(int iterations : {1, 2, 0}) {
            const auto expected = returning(image, element, iterations);
            // Into an empty array, then into the same one again: its pixels are reused.
            Array<uint8_t, 2> out;
            into(out, image, element, workspace, iterations);
            CHECK(same(out, expected));
            const uint8_t *pixels = &out[range[0].min()][range[1].min()];
            into(out, image, element, workspace, iterations);
            CHECK(&out[range[0].min()][range[1].min()] == pixels);
            CHECK(same(out, expected));
            // Into a view of a larger array: only the view's pixels change.
            Array<uint8_t, 2> big(range.expand(3), uint8_t(77));
            Array<uint8_t, 2> view = big;
            view.clipBy(range);
            into(view, image, element, workspace, iterations);
            CHECK(same(view, expected));
            bool borderKept = true;
            for(int r : big.range(0))
              for(int c : big.range(1))
                if(!range.contains(Index<2>(r, c)))
                  borderKept = borderKept && big[r][c] == 77;
            CHECK(borderKept);
            // In place.
            auto inPlace = clone(image);
            into(inPlace, inPlace, element, workspace, iterations);
            CHECK(same(inPlace, expected));
            // An output of another range is replaced.
            Array<uint8_t, 2> wrong(IndexRange<2>({{0, 2}, {0, 2}}));
            into(wrong, image, element, workspace, iterations);
            CHECK(same(wrong, expected));
          }
    }
    // Without a workspace, and in float.
    Array<uint8_t, 2> out;
    const auto image = randomImage(IndexRange<2>({{-3, 20}, {2, 30}}));
    close(out, image, StructuringElement::ellipse(5, 5), 2);
    CHECK(same(out, close(image, StructuringElement::ellipse(5, 5), 2)));
    Array<float, 2> grey(image.range());
    for(int r : image.range(0))
      for(int c : image.range(1))
        grey[r][c] = float(image[r][c]) * 0.5f;
    MorphologyWorkspace<float> floatWorkspace;
    Array<float, 2> greyOut;
    open(greyOut, grey, StructuringElement::ellipse(7, 7), floatWorkspace);
    const auto greyExpected = open(grey, StructuringElement::ellipse(7, 7));
    bool greySame = true;
    for(int r : grey.range(0))
      for(int c : grey.range(1))
        greySame = greySame && greyOut[r][c] == greyExpected[r][c];
    CHECK(greySame);
  }

  TEST_CASE("Opening removes specks and closing fills gaps in a mask")
  {
    Array<uint8_t, 2> mask(IndexRange<2>({{0, 39}, {0, 39}}));
    fill(mask, uint8_t(0));
    for(int r = 10; r < 30; ++r)
      for(int c = 10; c < 30; ++c)
        mask[r][c] = 255;
    mask[20][20] = 0;// a hole
    mask[20][21] = 0;
    mask[3][3] = 255;// a speck
    const auto element = StructuringElement::ellipse(5, 5);
    const auto opened = open(mask, element);
    CHECK(opened[3][3] == 0);
    CHECK(opened[15][15] == 255);
    const auto closed = close(mask, element);
    CHECK(closed[20][20] == 255);
    CHECK(closed[3][3] == 255);
    // The square's corners stay: an opening by a 5 x 5 square keeps a 20 x 20 square whole (but for the hole).
    const auto squareOpened = open(mask, StructuringElement::rectangle(5, 5));
    CHECK(squareOpened[10][10] == 255);
    CHECK(squareOpened[29][29] == 255);
    // Nothing grows in from beyond the image's edge: a mask full to the edge stays full when closed.
    Array<uint8_t, 2> full(IndexRange<2>({{0, 9}, {0, 9}}));
    fill(full, uint8_t(255));
    const auto fullClosed = close(full, element);
    const auto fullEroded = erode(full, element);
    CHECK(fullClosed[0][0] == 255);
    CHECK(fullEroded[0][0] == 255);
  }

  TEST_CASE("Rectangle sets dilate and erode as their pixels do")
  {
    std::mt19937 rng(3);
    for(int trial = 0; trial < 20; ++trial) {
      IndexRangeSet<2> set;
      for(int k = 0; k < 4; ++k) {
        const int r = int(rng() % 30) - 10, c = int(rng() % 30), h = int(rng() % 8), w = int(rng() % 8);
        set = set.add(IndexRange<2>({{r, r + h}, {c, c + w}}));
      }
      // Offsets anywhere, not always round (0, 0).
      const int r0 = int(rng() % 6) - 3, c0 = int(rng() % 6) - 3;
      const IndexRange<2> offsets({{r0, r0 + int(rng() % 4)}, {c0, c0 + int(rng() % 4)}});
      // The same on a mask, compared away from its edge (where a mask erodes by ignoring what's beyond it).
      const IndexRange<2> canvas({{-45, 65}, {-35, 75}});
      const IndexRange<2> inner = canvas.shrink(14);
      Array<uint8_t, 2> mask(canvas);
      fill(mask, uint8_t(0));
      for(const auto &rect : set)
        for(int r : rect[0])
          for(int c : rect[1])
            mask[r][c] = 1;
      const auto element = StructuringElement::rectangle(offsets);
      const auto check = [&](const char *what, const IndexRangeSet<2> &result, const Array<uint8_t, 2> &expected) {
        CAPTURE(what, trial, offsets);
        Array<uint8_t, 2> drawn(canvas);
        fill(drawn, uint8_t(0));
        for(const auto &rect : result)
          for(int r : rect[0])
            for(int c : rect[1]) {
              REQUIRE(canvas.contains(Index<2>(r, c)));
              CHECK(drawn[r][c] == 0);// no overlaps
              drawn[r][c] = 1;
            }
        CHECK(same(clip(drawn, inner), clip(expected, inner)));
      };
      check("dilate", dilate(set, offsets), dilate(mask, element));
      check("erode", erode(set, offsets), erode(mask, element));
      check("close", close(set, offsets), close(mask, element));
      check("open", open(set, offsets), open(mask, element));
    }
  }

}// namespace Ravl2
