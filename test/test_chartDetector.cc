// Tests of the chart detector (ChartDetector.hh), on rendered charts with regions from SegmentExtremaER.

#include <array>
#include <chrono>
#include <cmath>
#include <tuple>
#include <numbers>
#include <random>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Image/ChartDetector.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaER.hh"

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

    //! A camera: chart to image by a homography, then radial distortion about 'centre'.
    struct Camera {
      Eigen::Matrix3d h;
      Eigen::Vector2d centre;
      double k = 0;// relative radial distortion at a radius of 300 pixels

      [[nodiscard]] Eigen::Vector2d project(const Point<float, 2> &chart) const
      {
        const Eigen::Vector3d v = h * Eigen::Vector3d(double(chart[0]), double(chart[1]), 1);
        const Eigen::Vector2d u(v[0] / v[2], v[1] / v[2]);
        return centre + (u - centre) * (1 + k * (u - centre).squaredNorm() / (300.0 * 300.0));
      }
    };

    //! A camera looking at the chart from the side a little: rows foreshortened towards the top, a slight turn.
    Camera obliqueCamera(double turn, double offsetRow, double offsetCol, double k)
    {
      Camera cam;
      const double c = std::cos(turn), s = std::sin(turn);
      Eigen::Matrix3d similarity;
      similarity << 3 * c, -3 * s, offsetRow, 3 * s, 3 * c, offsetCol, 0, 0, 1;
      Eigen::Matrix3d tilt = Eigen::Matrix3d::Identity();
      tilt(2, 0) = 0.0015;
      tilt(2, 1) = -0.0008;
      cam.h = similarity * tilt;
      cam.centre = Eigen::Vector2d(240, 320);
      cam.k = k;
      return cam;
    }

    using Poly = std::vector<Eigen::Vector2d>;

    //! The area of a polygon inside the pixel at (r, c), by clipping it to the pixel (Sutherland-Hodgman).
    double areaInPixel(const Poly &poly, int r, int c)
    {
      Poly in = poly, out;
      // Keep the side where sign * (p[axis] - bound) <= 0.
      const std::array<std::tuple<int, double, double>, 4> planes {{{0, r - 0.5, -1.0}, {0, r + 0.5, 1.0}, {1, c - 0.5, -1.0}, {1, c + 0.5, 1.0}}};
      for(const auto &[axis, bound, sign] : planes) {
        out.clear();
        for(std::size_t k = 0; k < in.size(); ++k) {
          const Eigen::Vector2d &a = in[k];
          const Eigen::Vector2d &b = in[(k + 1) % in.size()];
          const double da = sign * (a[axis] - bound), db = sign * (b[axis] - bound);
          if(da <= 0)
            out.push_back(a);
          if((da < 0 && db > 0) || (da > 0 && db < 0))
            out.push_back(a + (b - a) * (da / (da - db)));
        }
        in.swap(out);
        if(in.empty())
          return 0;
      }
      double area = 0;
      for(std::size_t k = 0; k < in.size(); ++k)
        area += in[k][0] * in[(k + 1) % in.size()][1] - in[(k + 1) % in.size()][0] * in[k][1];
      return std::abs(area) / 2;
    }

    //! Gaussian blur, separable, borders clamped.
    Array<double, 2> blur(const Array<double, 2> &in, double sigma)
    {
      std::array<double, 7> kernel {};
      double sum = 0;
      for(int k = -3; k <= 3; ++k)
        sum += kernel[std::size_t(k + 3)] = std::exp(-k * k / (2 * sigma * sigma));
      for(auto &k : kernel)
        k /= sum;
      const IndexRange<2> range = in.range();
      Array<double, 2> across(range), out(range);
      for(int r : range[0])
        for(int c : range[1]) {
          double v = 0;
          for(int k = -3; k <= 3; ++k)
            v += kernel[std::size_t(k + 3)] * in[r][std::clamp(c + k, range[1].min(), range[1].max())];
          across[r][c] = v;
        }
      for(int r : range[0])
        for(int c : range[1]) {
          double v = 0;
          for(int k = -3; k <= 3; ++k)
            v += kernel[std::size_t(k + 3)] * across[std::clamp(r + k, range[0].min(), range[0].max())][c];
          out[r][c] = v;
        }
      return out;
    }

    //! A chart rectangle (chart units) as seen, 16 points an edge so the lens's curves are kept.
    Poly seen(const Camera &cam, double r0, double c0, double r1, double c1)
    {
      Poly poly;
      const std::array<Eigen::Vector2d, 4> corners {Eigen::Vector2d(r0, c0), Eigen::Vector2d(r0, c1), Eigen::Vector2d(r1, c1), Eigen::Vector2d(r1, c0)};
      for(std::size_t k = 0; k < 4; ++k)
        for(int t = 0; t < 16; ++t) {
          const Eigen::Vector2d p = corners[k] + (corners[(k + 1) % 4] - corners[k]) * (t / 16.0);
          poly.push_back(cam.project(toPoint<float>(float(p[0]), float(p[1]))));
        }
      return poly;
    }

    //! The grid chart's dark squares, size 'size' and 'pitch' apart, with a light hole a third of the size in the
    //! middle of squares with holes; background 200, squares 40, each pixel by the exact area of it covered; 'hidden'
    //! painted background; blurred by 0.7 pixel, as a lens and demosaicing do (a perfectly sharp edge aliases); plus
    //! noise.
    Array<uint8_t, 2> renderGrid(const IndexRange<2> &range, const ChartModel &model, int cols, float size, float pitch,
                                 const Camera &cam, double noise, Noise &rng, const IndexRange<2> &hidden = {}, double inset = 0)
    {
      Array<double, 2> dark(range);
      fill(dark, 0.0);
      for(std::size_t q = 0; q < model.squares.size(); ++q) {
        const double r0 = double(int(q) / cols) * double(pitch), c0 = double(int(q) % cols) * double(pitch);
        // The square as printed: its edges 'inset' inside the model's.
        std::vector<std::pair<Poly, double>> parts {{seen(cam, r0 + inset, c0 + inset, r0 + double(size) - inset, c0 + double(size) - inset), 1.0}};
        if(model.squares[q].holes > 0)
          parts.push_back({seen(cam, r0 + double(size) / 3, c0 + double(size) / 3, r0 + 2 * double(size) / 3, c0 + 2 * double(size) / 3), -1.0});
        for(const auto &[poly, weight] : parts) {
          Eigen::Vector2d lo = poly[0], hi = poly[0];
          for(const auto &p : poly) {
            lo = lo.cwiseMin(p);
            hi = hi.cwiseMax(p);
          }
          for(int r = std::max(range[0].min(), int(std::floor(lo[0]))); r <= std::min(range[0].max(), int(std::ceil(hi[0]))); ++r)
            for(int c = std::max(range[1].min(), int(std::floor(lo[1]))); c <= std::min(range[1].max(), int(std::ceil(hi[1]))); ++c)
              dark[r][c] += weight * areaInPixel(poly, r, c);
        }
      }
      for(int r : range[0])
        for(int c : range[1])
          if(hidden.contains(Index<2>(r, c)))
            dark[r][c] = 0;
      dark = blur(dark, 0.7);
      Array<uint8_t, 2> image(range);
      for(int r : range[0])
        for(int c : range[1]) {
          const double d = dark[r][c];
          image[r][c] = uint8_t(std::clamp(std::lround(200 - 160 * d + noise * rng.gauss()), 0L, 255L));
        }
      return image;
    }

    //! Dark regions of the image, with their hole counts.
    std::vector<ChartRegion> darkRegions(const Array<uint8_t, 2> &image)
    {
      SegmentExtremaER<uint8_t> extrema(30, 10);
      std::vector<ChartRegion> regions;
      for(const auto &region : extrema.applyRegions(image)) {
        const auto loops = region.boundary.orderEdges();
        const Boundary *outer = nullptr;
        for(const auto &loop : loops)
          if(outer == nullptr || std::abs(loop.area()) > std::abs(outer->area()))
            outer = &loop;
        if(outer == nullptr)
          continue;
        const auto polygon = toPolygon<float>(*outer);
        regions.push_back({std::vector<Point<float, 2>>(polygon.begin(), polygon.end()), true, 1 - region.euler});
      }
      return regions;
    }

    //! Squares with a hole where a fixed pseudo-random code says, so no part of the chart looks like another.
    ChartModel codedGrid(int rows, int cols, float size, float pitch)
    {
      ChartModel model = ChartModel::grid(rows, cols, size, pitch);
      std::mt19937 rng(4);
      for(auto &square : model.squares)
        square.holes = (rng() & 1U) != 0 ? 1 : 0;
      return model;
    }

    double distance(const Point<float, 2> &p, const Eigen::Vector2d &q) { return std::hypot(double(p[0]) - q[0], double(p[1]) - q[1]); }
  }// namespace

  TEST_CASE("A homography is fitted exactly to four or more exact pairs")
  {
    const Camera cam = obliqueCamera(0.3, 50, 60, 0);
    std::vector<Point<float, 2>> chart, image;
    for(const auto &p : {toPoint<float>(0, 0), toPoint<float>(0, 100), toPoint<float>(80, 100), toPoint<float>(80, 0), toPoint<float>(40, 30)}) {
      chart.push_back(p);
      const Eigen::Vector2d q = cam.project(p);
      image.push_back(toPoint<float>(float(q[0]), float(q[1])));
    }
    const auto h = fitHomography(chart, image);
    REQUIRE(h.has_value());
    for(std::size_t i = 0; i < chart.size(); ++i) {
      const Eigen::Vector3f v = *h * Eigen::Vector3f(chart[i][0], chart[i][1], 1);
      CHECK(std::hypot(v[0] / v[2] - image[i][0], v[1] / v[2] - image[i][1]) < 1e-3f);
    }
    // Three points on a line and one off: degenerate.
    CHECK_FALSE(fitHomography({toPoint<float>(0, 0), toPoint<float>(0, 1), toPoint<float>(0, 2), toPoint<float>(1, 0)},
                              {toPoint<float>(0, 0), toPoint<float>(0, 1), toPoint<float>(0, 2), toPoint<float>(1, 0)})
                  .has_value());
  }

  TEST_CASE("A plain grid is found with its corners to a few hundredths and its half turn reported")
  {
    Noise rng(1);
    const ChartModel model = ChartModel::grid(4, 6, 10, 15);
    const Camera cam = obliqueCamera(0.2, 60, 70, 0);
    const IndexRange<2> range({{0, 359}, {0, 479}});
    const auto image = renderGrid(range, model, 6, 10, 15, cam, 2.0, rng);
    const auto match = detectChart(model, darkRegions(image), gaussianGradient(image, 1.5f));
    REQUIRE(match.has_value());
    CHECK(match->squares == 24);
    CHECK(match->corners.size() == 96);
    // Turned by half a turn it looks the same: the ids can't be told.
    CHECK(match->ambiguous);
    CHECK_FALSE(match->alternatives.empty());
    // Every corner is near some true corner, whatever its id.
    double worst = 0, sumSq = 0;
    for(const auto &corner : match->corners) {
      double nearest = 1e9;
      for(std::size_t id = 0; id < model.squares.size() * 4; ++id)
        nearest = std::min(nearest, distance(corner.image, cam.project(model.squares[id / 4].corners[id % 4])));
      worst = std::max(worst, nearest);
      sumSq += nearest * nearest;
      CHECK(corner.sigma > 0);
      CHECK(corner.sigma < 0.1f);
    }
    CHECK(worst < 0.1);
    CHECK(std::sqrt(sumSq / double(match->corners.size())) < 0.04);

    // Light squares on dark: the same chart in negative, its regions from the negative image (which are light).
    Array<uint8_t, 2> negative(range);
    for(int r : range[0])
      for(int c : range[1])
        negative[r][c] = uint8_t(255 - image[r][c]);
    ChartModel lightModel = model;
    for(auto &square : lightModel.squares)
      square.dark = false;
    auto lightRegions = darkRegions(image);
    for(auto &region : lightRegions)
      region.dark = false;
    const auto light = detectChart(lightModel, lightRegions, gaussianGradient(negative, 1.5f));
    REQUIRE(light.has_value());
    REQUIRE(light->corners.size() == match->corners.size());
    for(std::size_t k = 0; k < light->corners.size(); ++k)
      CHECK((light->corners[k].image - match->corners[k].image).norm() < 1e-3f);
  }

  TEST_CASE("A coded chart is identified under lens distortion and its corners placed")
  {
    Noise rng(2);
    const ChartModel model = codedGrid(5, 7, 10, 15);
    // Barrel distortion moves the chart's outer corners several pixels from where a homography puts them.
    const Camera cam = obliqueCamera(-0.15, 50, 60, -0.06);
    const IndexRange<2> range({{0, 359}, {0, 479}});
    const auto image = renderGrid(range, model, 7, 10, 15, cam, 2.0, rng);
    // Clutter: 40 more quadrilaterals of the squares' size anywhere, some with a hole.
    auto regions = darkRegions(image);
    const std::size_t found = regions.size();
    for(int k = 0; k < 40; ++k) {
      const double r = 360 * rng.uniform(), c = 480 * rng.uniform(), side = 20 + 20 * rng.uniform(), turn = 3 * rng.uniform();
      ChartRegion clutter;
      for(int i = 0; i < 4; ++i) {
        const double a = turn + i * std::numbers::pi / 2 + 0.2 * rng.uniform();
        clutter.outline.push_back(toPoint<float>(float(r + side * 0.7 * std::sin(a)), float(c + side * 0.7 * std::cos(a))));
      }
      clutter.holes = rng.uniform() < 0.5 ? 1 : 0;
      regions.push_back(clutter);
    }
    // Trapezoids: matched to a square, they give homographies with strong perspective, which put squares near
    // their vanishing line millions of pixels across.
    for(int k = 0; k < 20; ++k) {
      const double r = 100 + 880 * rng.uniform(), c = 100 + 1720 * rng.uniform(), side = 20 + 30 * rng.uniform();
      const double narrow = 0.3 + 0.3 * rng.uniform();
      regions.push_back({{toPoint<float>(float(r), float(c)), toPoint<float>(float(r), float(c + side)),
                          toPoint<float>(float(r + side), float(c + side * (1 + narrow) / 2)), toPoint<float>(float(r + side), float(c + side * (1 - narrow) / 2))},
                         true,
                         -1});
    }
    // MSER gives the background too, its outline the image's edge, and big quadrilaterals inside it are possible.
    regions.push_back({{toPoint<float>(-0.5f, -0.5f), toPoint<float>(-0.5f, 1919.5f), toPoint<float>(1079.5f, 1919.5f), toPoint<float>(1079.5f, -0.5f)}, true, -1});
    regions.push_back({{toPoint<float>(100, 300), toPoint<float>(150, 1100), toPoint<float>(950, 1000), toPoint<float>(900, 250)}, true, -1});
    const auto gradient = gaussianGradient(image, 1.5f);
    const auto start = std::chrono::steady_clock::now();
    const auto match = detectChart(model, regions, gradient);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    UNSCOPED_INFO(found << " regions found, " << regions.size() << " with clutter; " << ms << " ms");
    REQUIRE(match.has_value());
    CHECK_FALSE(match->ambiguous);
    CHECK(match->squares == 35);
    for(std::size_t j = 0; j < model.squares.size(); ++j)
      CHECK(match->regions[j] < int(found));
    CHECK(match->corners.size() == 140);
    CHECK(match->rms > 0.5f);    // the homography can't follow the lens
    CHECK(match->lensRms < 0.1f);// the lens model can
    double worst = 0, sumSq = 0, sumSigma = 0;
    for(const auto &corner : match->corners) {
      const double error = distance(corner.image, cam.project(model.squares[std::size_t(corner.id / 4)].corners[std::size_t(corner.id % 4)]));
      worst = std::max(worst, error);
      sumSq += error * error;
      sumSigma += 2 * double(sqr(corner.sigma));// the distance's variance: sigma each way
    }
    CHECK(worst < 0.1);
    CHECK(std::sqrt(sumSq / double(match->corners.size())) < 0.04);
    // The sigmas say how far off the corners are.
    CHECK(std::sqrt(sumSq / sumSigma) > 0.6);
    CHECK(std::sqrt(sumSq / sumSigma) < 1.6);
  }

  TEST_CASE("Part of a coded chart hidden still gives the corners seen with their ids")
  {
    Noise rng(3);
    const ChartModel model = codedGrid(5, 7, 10, 15);
    const Camera cam = obliqueCamera(0.1, 50, 60, 0);
    const IndexRange<2> range({{0, 359}, {0, 479}});
    // Paint over the right third.
    const auto image = renderGrid(range, model, 7, 10, 15, cam, 2.0, rng, IndexRange<2>({{0, 359}, {280, 479}}));
    const auto match = detectChart(model, darkRegions(image), gaussianGradient(image, 1.5f));
    REQUIRE(match.has_value());
    CHECK_FALSE(match->ambiguous);
    CHECK(match->squares >= 15);
    CHECK(match->squares < 35);
    // Squares cut by the edge are dropped, unless cut by less than ChartParams::consistency.
    double worst = 0, worstClear = 0;
    for(const auto &corner : match->corners) {
      const Eigen::Vector2d truth = cam.project(model.squares[std::size_t(corner.id / 4)].corners[std::size_t(corner.id % 4)]);
      CHECK(truth[1] < 280.3);
      const double error = distance(corner.image, truth);
      worst = std::max(worst, error);
      if(truth[1] < 279)
        worstClear = std::max(worstClear, error);
    }
    CHECK(worstClear < 0.1);
    CHECK(worst < double(ChartParams().consistency));
    CHECK(match->lensRms < 0.1f);
  }

  TEST_CASE("Squares printed thinner than the chart's are all kept, and how much thinner measured")
  {
    // Black squares commonly print thinner (ink, toner) or come out so in video (blur, then gamma); here by 0.06 of
    // the 10 unit square each side, about 0.2 pixel. With no inset in the model every square looks inconsistent.
    Noise rng(5);
    const ChartModel model = codedGrid(5, 7, 10, 15);
    const Camera cam = obliqueCamera(0.25, 90, 60, -0.04);
    const IndexRange<2> range({{0, 359}, {0, 479}});
    const auto image = renderGrid(range, model, 7, 10, 15, cam, 2.0, rng, {}, 0.06);
    const auto match = detectChart(model, darkRegions(image), gaussianGradient(image, 1.5f));
    REQUIRE(match.has_value());
    CHECK(match->squares == 35);
    CHECK(std::abs(match->inset - 0.06f) < 0.01f);
    CHECK(match->lensRms < 0.1f);
    // The corners are the printed squares', where chartPosition() puts them.
    double worst = 0;
    for(const auto &corner : match->corners) {
      const auto p = chartPosition(model, corner.id, 0.06f);
      worst = std::max(worst, distance(corner.image, cam.project(p)));
    }
    CHECK(worst < 0.1);
    CHECK(std::abs(insetDirection(model, 0)[0] - 1) < 1e-5f);
    CHECK(std::abs(insetDirection(model, 2)[1] + 1) < 1e-5f);
  }

  TEST_CASE("A large chart is found quickly among many regions")
  {
    // 108 squares at 1080p, from MSER. A wrong match seeded from one square mapped others millions of pixels across,
    // and looking those up took minutes.
    Noise rng(9);
    const ChartModel model = codedGrid(9, 12, 10, 15);
    Camera cam = obliqueCamera(0.1, 50, 60, 0);
    Eigen::Matrix3d scale = Eigen::Matrix3d::Identity();
    scale(0, 0) = scale(1, 1) = 1.5;
    cam.h = scale * cam.h;
    const IndexRange<2> range({{0, 1079}, {0, 1919}});
    const auto image = renderGrid(range, model, 12, 10, 15, cam, 2.0, rng);
    const auto regions = darkRegions(image);
    const auto gradient = gaussianGradient(image, 1.5f);
    const auto start = std::chrono::steady_clock::now();
    const auto match = detectChart(model, regions, gradient);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    UNSCOPED_INFO("detectChart: " << ms << " ms for " << regions.size() << " regions");
    REQUIRE(match.has_value());
    CHECK_FALSE(match->ambiguous);
    CHECK(match->squares >= 100);
    // It once took minutes. Optimised it takes well under 0.2 s; a debug build with sanitizers, seconds.
#ifdef NDEBUG
    CHECK(ms < 2000);
#else
    CHECK(ms < 60000);
#endif
  }

}// namespace Ravl2
