// Edges with sub-pixel positions: gradients, chains, segments and the search along a normal, on antialiased
// synthetic steps whose true position is known.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <random>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Image/EdgeDetector.hh"
#include "Ravl2/Pixel/Pixel.hh"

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

    //! A straight edge: brighter (by 100, on 50) where normal.(row, col) > offset, blurred by 'blur' (pixels), each
    //! pixel the mean over its area (8 x 8 samples), plus noise.
    Array<float, 2> stepImage(const IndexRange<2> &range, double angle, double offset, double blur, double noise, Noise &rng)
    {
      Array<float, 2> image(range);
      const double nr = std::sin(angle), nc = std::cos(angle);
      for(int r : range[0])
        for(int c : range[1]) {
          double sum = 0;
          for(int i = 0; i < 8; i++)
            for(int j = 0; j < 8; j++) {
              const double d = nr * (r + (i + 0.5) / 8 - 0.5) + nc * (c + (j + 0.5) / 8 - 0.5) - offset;
              sum += blur > 0 ? 0.5 * std::erfc(-d / (blur * std::numbers::sqrt2)) : (d > 0 ? 1.0 : 0.0);
            }
          image[r][c] = float(50 + 100 * sum / 64 + noise * rng.gauss());
        }
      return image;
    }

    struct Spread {
      double sum = 0, sumSq = 0;
      std::size_t n = 0;
      void add(double x)
      {
        sum += x;
        sumSq += x * x;
        n++;
      }
      [[nodiscard]] double mean() const { return sum / double(n); }
      [[nodiscard]] double sd() const { return std::sqrt(std::max(0.0, sumSq / double(n) - mean() * mean())); }
    };

    //! Edgels' and searches' distances from the true edge over orientations 0 to 45 degrees and sub-pixel offsets,
    //! on images whose range starts away from 0. The searches start up to 3 pixels either side of the edge.
    struct Accuracy {
      Spread edgels, search, predicted;
      std::size_t missed = 0;
    };

    Accuracy measure(float sigma, double blur, double noise, int orientations)
    {
      Noise rng(7);
      Accuracy result;
      const IndexRange<2> range({{10, 57}, {-20, 27}});
      const double cr = 34, cc = 4;// the edge passes near here
      for(int k = 0; k < orientations; k++) {
        const double angle = std::numbers::pi / 4 * k / std::max(1, orientations - 1);
        const double nr = std::sin(angle), nc = std::cos(angle);
        const double offset = nr * cr + nc * cc + rng.uniform();
        const auto gradient = gaussianGradient(stepImage(range, angle, offset, blur, noise, rng), sigma);
        for(const auto &chain : detectEdges(gradient, {.sigma = sigma, .lowThreshold = 5, .highThreshold = 10}))
          for(const auto &e : chain.edgels) {
            if(!range.shrink(8).contains(Index<2>(int(e.at[0]), int(e.at[1]))))
              continue;
            const double d = nr * double(e.at[0]) + nc * double(e.at[1]) - offset;
            if(std::abs(d) < 3)
              result.edgels.add(d);
          }
        for(int q = 0; q < 20; q++) {
          const double along = -12 + q * 1.2;
          const double start = (rng.uniform() * 2 - 1) * 3;// signed distance of the start from the edge
          const double base = offset - (nr * cr + nc * cc);
          const Point<float, 2> point(float(cr + nr * (base + start) - nc * along), float(cc + nc * (base + start) + nr * along));
          const auto found = searchAlongNormal(gradient, point, Vector<float, 2>(float(nr), float(nc)),
                                               {.minOffset = -6, .maxOffset = 6, .minStrength = 5, .noiseSigma = float(noise)});
          const EdgeCandidate *best = nullptr;
          for(const auto &edge : found)
            if(best == nullptr || std::abs(edge.strength) > std::abs(best->strength))
              best = &edge;
          if(best == nullptr) {
            result.missed++;
            continue;
          }
          result.search.add(start + double(best->offset));
          result.predicted.add(double(best->sigma));
        }
      }
      return result;
    }
  }// namespace

  TEST_CASE("Edges on clean steps are placed to a few hundredths of a pixel")
  {
    for(const double blur : {0.0, 0.7}) {
      const Accuracy a = measure(1.0f, blur, 0, 12);
      CAPTURE(blur, a.edgels.mean(), a.edgels.sd(), a.search.mean(), a.search.sd());
      CHECK(a.edgels.n > 300);
      CHECK(std::abs(a.edgels.mean()) < 0.005);
      CHECK(a.edgels.sd() < 0.03);
      CHECK(a.missed == 0);
      CHECK(std::abs(a.search.mean()) < 0.01);
      CHECK(a.search.sd() < (blur > 0 ? 0.005 : 0.04));
    }
  }

  TEST_CASE("A search finds the same edge wherever along the normal it starts")
  {
    // The gradient is interpolated only along the rows the samples are on, not across the edge's narrow profile,
    // which once moved the edge by up to 0.03 pixel with where the samples fell.
    Noise rng(1);
    const IndexRange<2> range({{0, 79}, {0, 79}});
    for(const double degrees : {0.0, 2.0, 30.0}) {
      const double angle = degrees * std::numbers::pi / 180;
      const double nr = std::cos(angle), nc = std::sin(angle);
      const double offset = 40 * nr + 40 * nc + 0.3;
      const auto gradient = gaussianGradient(stepImage(range, std::numbers::pi / 2 - angle, offset, 0.7, 0, rng), 1.0f);
      double lo = 1e9, hi = -1e9;
      for(int f = 0; f < 20; ++f) {
        const double start = 1 + 0.05 * f;// from the edge, along the normal
        const Point<float, 2> point(float(40 + 0.3 * nr + start * nr), float(40 + 0.3 * nc + start * nc));
        const auto found = searchAlongNormal(gradient, point, Vector<float, 2>(float(nr), float(nc)), {.minOffset = -6, .maxOffset = 6, .minStrength = 5});
        REQUIRE(found.size() == 1);
        const double error = start + double(found[0].offset);
        lo = std::min(lo, error);
        hi = std::max(hi, error);
      }
      CAPTURE(degrees, lo, hi);
      CHECK(hi - lo < 0.006);
      CHECK(std::abs(lo) < 0.01);
    }
  }

  TEST_CASE("The search's sigma matches the spread from noise")
  {
    // Noise 5 on a step of 100: the spread is mostly noise (clean steps spread about 0.02).
    for(const float sigma : {1.0f, 2.0f}) {
      const Accuracy a = measure(sigma, 0.7, 5, 12);
      CAPTURE(sigma, a.search.mean(), a.search.sd(), a.predicted.mean());
      CHECK(a.missed == 0);
      CHECK(std::abs(a.search.mean()) < 0.02);
      CHECK(a.predicted.mean() > 0.75 * a.search.sd());
      CHECK(a.predicted.mean() < 1.35 * a.search.sd());
    }
  }

  TEST_CASE("Edges along a normal are all found in order with their signs")
  {
    // A bright band from col 20 to 24 (print beside an outline at col 30, where it gets darker).
    const IndexRange<2> range({{-5, 34}, {0, 49}});
    Array<uint8_t, 2> image(range);
    for(int r : range[0])
      for(int c : range[1])
        image[r][c] = uint8_t(c < 20 ? 100 : c < 25 ? 200
                                : c < 30            ? 100
                                                    : 40);
    const auto gradient = gaussianGradient(image, 1.0f);
    const auto found = searchAlongNormal(gradient, toPoint<float>(10, 27), toVector<float>(0, 1), {.minOffset = -12, .maxOffset = 12, .minStrength = 10});
    REQUIRE(found.size() == 3);
    // Pixel edges between columns: 19.5, 24.5, 29.5.
    CHECK(std::abs(found[0].offset - (19.5f - 27)) < 0.05f);
    CHECK(found[0].strength > 0);
    CHECK(std::abs(found[1].offset - (24.5f - 27)) < 0.05f);
    CHECK(found[1].strength < 0);
    CHECK(std::abs(found[2].offset - (29.5f - 27)) < 0.05f);
    CHECK(found[2].strength < 0);
    CHECK(std::abs(found[2].strength) < std::abs(found[1].strength));// 60 grey levels against 100
    CHECK(found[2].cosine > 0.99f);
    CHECK(found[0].sigma == 0);// no noise given
    // Searching the other way flips the signs and offsets; outside the image finds nothing.
    const auto back = searchAlongNormal(gradient, toPoint<float>(10, 27), toVector<float>(0, -2), {.minOffset = -12, .maxOffset = 12, .minStrength = 10});
    REQUIRE(back.size() == 3);
    CHECK(std::abs(back[0].offset + found[2].offset) < 1e-4f);
    CHECK(back[0].strength > 0);
    CHECK(searchAlongNormal(gradient, toPoint<float>(-40, 27), toVector<float>(1, 0), {.minOffset = -3, .maxOffset = 3}).empty());
  }

  TEST_CASE("Edge chains close round a disc and segments follow a square")
  {
    // A disc of radius 12 in a crop that starts at (100, -30).
    const IndexRange<2> range({{100, 139}, {-30, 9}});
    Array<uint8_t, 2> disc(range);
    for(int r : range[0])
      for(int c : range[1]) {
        double inside = 0;
        for(int i = 0; i < 4; i++)
          for(int j = 0; j < 4; j++)
            inside += std::hypot(r + (i + 0.5) / 4 - 0.5 - 120, c + (j + 0.5) / 4 - 0.5 + 10) < 12 ? 1 : 0;
        disc[r][c] = uint8_t(std::lround(40 + 160 * inside / 16));
      }
    const auto chains = detectEdges(disc);
    REQUIRE(chains.size() == 1);
    CHECK(chains[0].closed);
    CHECK(chains[0].edgels.size() > 60);
    for(const auto &e : chains[0].edgels) {
      CHECK(std::abs(std::hypot(e.at[0] - 120.0f, e.at[1] + 10.0f) - 12.0f) < 0.15f);
      CHECK(e.grad.dot(toVector<float>(120 - e.at[0], -10 - e.at[1])) > 0);// brighter inwards
    }

    // A dark square on bright, rotated 20 degrees: four segments, normals outwards (to the bright side).
    const IndexRange<2> squareRange({{0, 79}, {0, 79}});
    const double angle = 20 * std::numbers::pi / 180;
    Array<float, 2> square(squareRange);
    for(int r : squareRange[0])
      for(int c : squareRange[1]) {
        double inside = 0;
        for(int i = 0; i < 4; i++)
          for(int j = 0; j < 4; j++) {
            const double y = r + (i + 0.5) / 4 - 0.5 - 40, x = c + (j + 0.5) / 4 - 0.5 - 40;
            const double u = std::cos(angle) * x + std::sin(angle) * y, v = -std::sin(angle) * x + std::cos(angle) * y;
            inside += std::abs(u) < 20 && std::abs(v) < 20 ? 1 : 0;
          }
        square[r][c] = float(200 - 150 * inside / 16);
      }
    const auto squareChains = detectEdges(square);
    REQUIRE(squareChains.size() == 1);
    CHECK(squareChains[0].closed);
    const auto segments = fitSegments(squareChains[0], 1.0f, 8);
    REQUIRE(segments.size() == 4);
    for(const auto &s : segments) {
      CHECK(s.length() > 30);// corners are rounded by the gradient's sigma
      CHECK(s.rms < 0.05f);
      CHECK(std::abs(std::abs(s.offset - s.normal.dot(toPoint<float>(40, 40))) - 20) < 0.05f);// 20 from the centre
      CHECK(s.normal.dot(s.start - toPoint<float>(40, 40)) > 0);                              // pointing out
      CHECK(std::abs(s.normal.norm() - 1) < 1e-5f);
    }
  }

  TEST_CASE("Edge detection is the same on uint8 uint16 and float images and finds nothing on a blank one")
  {
    const IndexRange<2> range({{0, 39}, {0, 39}});
    Array<uint8_t, 2> grey(range);
    Array<uint16_t, 2> grey16(range);
    Array<float, 2> greyFloat(range);
    for(int r : range[0])
      for(int c : range[1]) {
        const uint8_t v = uint8_t(c + r / 3 < 25 ? 30 : 220);
        grey[r][c] = v;
        grey16[r][c] = v;
        greyFloat[r][c] = float(v);
      }
    const auto a = detectEdges(grey);
    const auto b = detectEdges(grey16);
    const auto c = detectEdges(greyFloat);
    REQUIRE(a.size() == 1);
    REQUIRE(b.size() == 1);
    REQUIRE(c.size() == 1);
    REQUIRE(a[0].edgels.size() == c[0].edgels.size());
    CHECK_FALSE(a[0].closed);
    for(std::size_t i = 0; i < a[0].edgels.size(); i++) {
      CHECK(a[0].edgels[i].at == b[0].edgels[i].at);
      CHECK(a[0].edgels[i].at == c[0].edgels[i].at);
    }
    // The chain runs from border to border (the gradient's range is the image's).
    CHECK(a[0].edgels.size() > 35);

    Array<uint8_t, 2> blank(range, uint8_t(120));
    CHECK(detectEdges(blank).empty());
    CHECK(detectEdges(Array<uint8_t, 2>(IndexRange<2>({{0, 1}, {0, 1}}), uint8_t(0))).empty());
  }

  TEST_CASE("A grey image stored as colour gives its grey gradient")
  {
    Array<uint8_t, 2> grey(IndexRange<2>({{-12, 30}, {7, 60}}));
    Array<PixelRGB8, 2> rgb(grey.range());
    Array<PixelBGRA8, 2> bgra(grey.range());
    std::mt19937 rng(5);
    for(int r : grey.range(0))
      for(int c : grey.range(1)) {
        const auto v = uint8_t(unsigned((r * r + 3 * c) % 200) + rng() % 30);
        grey[r][c] = v;
        rgb[r][c] = PixelRGB8(v, v, v);
        bgra[r][c] = PixelBGRA8(v, v, v, uint8_t(rng() % 256));// alpha is left out
      }
    const auto g = gaussianGradient(grey, 1.2f);
    for(const auto &colour : {gaussianGradient(rgb, 1.2f), gaussianGradient(bgra, 1.2f)}) {
      REQUIRE(colour.range() == g.range());
      CHECK(colour.channelRow.size() == 3);
      float worst = 0;
      for(int r : g.range()[0])
        for(int c : g.range()[1])
          worst = std::max({worst, std::abs(colour.dRow[r][c] - g.dRow[r][c]), std::abs(colour.dCol[r][c] - g.dCol[r][c])});
      CHECK(worst < 1e-3f);
    }
    CHECK(g.channelRow.empty());
  }

  TEST_CASE("Colour edges of equal brightness are found and signed the same all along")
  {
    // Red (200, 0, 0) left of column 40.5, green (0, 102, 0) right of it: the same brightness (BT.601), so grey
    // sees nothing. With noise, the edge's sign must not flip from row to row.
    Array<PixelRGB8, 2> image(IndexRange<2>({{0, 59}, {0, 79}}));
    Array<uint8_t, 2> brightness(image.range());
    std::mt19937 rng(3);
    std::normal_distribution<float> noise(0.0f, 2.0f);
    auto noisy = [&](float v) { return uint8_t(std::clamp(std::lround(v + noise(rng)), 0L, 255L)); };
    for(int r : image.range(0))
      for(int c : image.range(1)) {
        const bool left = c <= 40;
        image[r][c] = PixelRGB8(noisy(left ? 200.0f : 0.0f), noisy(left ? 0.0f : 102.0f), noisy(0.0f));
        const PixelRGB8 p = image[r][c];
        brightness[r][c] = uint8_t(std::lround(0.299f * float(p[0]) + 0.587f * float(p[1]) + 0.114f * float(p[2])));
      }
    const auto colour = gaussianGradient(image, 1.5f);
    const auto grey = gaussianGradient(brightness, 1.5f);
    int flipped = 0;
    float colourMin = 1e9f, greyMax = 0;
    for(int r = 5; r <= 54; ++r)
      for(int c : {40, 41}) {
        flipped += colour.dCol[r][c] >= 0 ? 1 : 0;// red falls first: negative
        colourMin = std::min(colourMin, std::abs(colour.dCol[r][c]));
        greyMax = std::max(greyMax, std::hypot(grey.dRow[r][c], grey.dCol[r][c]));
      }
    CHECK(flipped == 0);
    CHECK(colourMin > 10 * greyMax);
    // detectEdges finds it as one straight chain down the image, near column 40.5.
    const auto chains = detectEdges(image, EdgeDetectorParams {.sigma = 1.5f});
    std::size_t longest = 0;
    float worstOff = 0;
    for(const auto &chain : chains)
      if(chain.edgels.size() > longest) {
        longest = chain.edgels.size();
        worstOff = 0;
        for(const auto &e : chain.edgels)
          if(e.at[0] > 5 && e.at[0] < 54)
            worstOff = std::max(worstOff, std::abs(e.at[1] - 40.5f));
      }
    CHECK(longest >= 50);
    CHECK(worstOff < 0.05f);
    // The search along a row finds it at 40.5, signed and unsigned.
    for(auto polarity : {EdgePolarity::Signed, EdgePolarity::Unsigned}) {
      const auto found = searchAlongNormal(colour, Point<float, 2>(30.0f, 36.0f), Vector<float, 2>(0.0f, 1.0f), EdgeSearchParams {.polarity = polarity});
      REQUIRE_FALSE(found.empty());
      const auto strongest = *std::max_element(found.begin(), found.end(), [](const auto &a, const auto &b) { return std::abs(a.strength) < std::abs(b.strength); });
      CHECK(std::abs(strongest.offset - 4.5f) < 0.02f);
      CHECK((polarity == EdgePolarity::Signed ? strongest.strength < 0 : strongest.strength > 0));
    }
  }

  TEST_CASE("The unsigned search measures the whole colour change where channels change different ways")
  {
    // Red steps up across row 30.5 and green across column 40.5: searched diagonally through the crossing, the
    // colour changes in both channels, but the single (Di Zenzo) gradient there is the same in every direction and
    // so counts only part of it.
    Array<PixelRGB32F, 2> image(IndexRange<2>({{0, 60}, {0, 80}}));
    for(int r : image.range(0))
      for(int c : image.range(1))
        image[r][c] = PixelRGB32F(r > 30 ? 100.0f : 0.0f, c > 40 ? 100.0f : 0.0f, 0.0f);
    const auto gradient = gaussianGradient(image, 1.5f);
    const Vector<float, 2> normal(1.0f, 1.0f);
    const Point<float, 2> crossing(30.5f, 40.5f);
    auto strongest = [&](EdgePolarity polarity) {
      const auto found = searchAlongNormal(gradient, crossing, normal, EdgeSearchParams {.minOffset = -6, .maxOffset = 6, .polarity = polarity});
      REQUIRE_FALSE(found.empty());
      return *std::max_element(found.begin(), found.end(), [](const auto &a, const auto &b) { return std::abs(a.strength) < std::abs(b.strength); });
    };
    const auto whole = strongest(EdgePolarity::Unsigned);
    const auto single = strongest(EdgePolarity::Signed);
    CHECK(std::abs(whole.offset) < 0.1f);
    CHECK(whole.strength > 1.3f * std::abs(single.strength));
    // On a grey step the unsigned search is the signed one's size.
    Array<float, 2> step(IndexRange<2>({{0, 40}, {0, 40}}));
    for(int r : step.range(0))
      for(int c : step.range(1))
        step[r][c] = c > 20 ? 0.0f : 90.0f;
    const auto stepGradient = gaussianGradient(step, 1.0f);
    const auto signedFound = searchAlongNormal(stepGradient, Point<float, 2>(20.0f, 17.0f), Vector<float, 2>(0.0f, 1.0f));
    const auto unsignedFound =
      searchAlongNormal(stepGradient, Point<float, 2>(20.0f, 17.0f), Vector<float, 2>(0.0f, 1.0f), EdgeSearchParams {.polarity = EdgePolarity::Unsigned});
    REQUIRE(signedFound.size() == 1);
    REQUIRE(unsignedFound.size() == 1);
    CHECK(std::abs(signedFound[0].offset - unsignedFound[0].offset) < 1e-4f);
    CHECK(std::abs(-signedFound[0].strength - unsignedFound[0].strength) < 1e-3f);
  }

}// namespace Ravl2
