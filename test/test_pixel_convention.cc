// One convention for positions on images: whole numbers are pixel centres (see "Pixel coordinates" at
// toPoint(const Index &) in Geometry/Geometry.hh).
// Each route from pixels to a position (or back) is checked against a shape whose centre is known from its pixel
// indices. The shapes are asymmetric, the images don't start at (0, 0), and each case is repeated turned by 180
// degrees, so an offset fixed to the image axes can't cancel out.

#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Geometry/Affine.hh"
#include "Ravl2/Geometry/Polygon.hh"
#include "Ravl2/Geometry/Quad.hh"
#include "Ravl2/Geometry/ScaleTranslate.hh"
#include "Ravl2/Image/BilinearInterpolation.hh"
#include "Ravl2/Image/DrawCircle.hh"
#include "Ravl2/Image/DrawEllipse.hh"
#include "Ravl2/Image/DrawPolygon.hh"
#include "Ravl2/Image/ImagePyramid.hh"
#include "Ravl2/Image/NormalisedPatch.hh"
#include "Ravl2/Image/PeakDetector.hh"
#include "Ravl2/Image/Segmentation/Boundary.hh"
#include "Ravl2/Image/Segmentation/BoundaryMoments.hh"
#include "Ravl2/Image/Warp.hh"
#include "Ravl2/Image/WarpScale.hh"

namespace Ravl2
{
  namespace
  {
    using PointT = Point<double, 2>;

    //! Centroid of an image's values over its pixel indices: the definition the rest is checked against.
    template <typename PixelT>
    PointT centroidOf(const Array<PixelT, 2> &img)
    {
      double sum = 0;
      PointT moment = PointT::Zero();
      for(int r : img.range(0))
        for(int c : img.range(1)) {
          sum += double(img[r][c]);
          moment += double(img[r][c]) * toPoint<double>(r, c);
        }
      return moment / sum;
    }

    //! An L in an image that starts at 'origin', upright or turned by 180 degrees.
    Array<float, 2> lShape(Index<2> origin, bool turned)
    {
      const int rows = 96;
      const int cols = 128;
      Array<float, 2> img(IndexRange<2>({{origin[0], origin[0] + rows - 1}, {origin[1], origin[1] + cols - 1}}), 0.0f);
      for(int r = 24; r < 64; ++r)
        for(int c = 32; c < 88; ++c)
          if(c < 48 || r >= 52)
            img[origin[0] + (turned ? rows - 1 - r : r)][origin[1] + (turned ? cols - 1 - c : c)] = 1.0f;
      return img;
    }

    bool near(const PointT &a, const PointT &b, double tolerance)
    {
      INFO("got " << a[0] << "," << a[1] << " expected " << b[0] << "," << b[1]);
      CHECK((a - b).norm() < tolerance);
      return (a - b).norm() < tolerance;
    }
  }// namespace

  TEST_CASE("Whole numbers are pixel centres by every route")
  {
    for(const Index<2> origin : {toIndex(0, 0), toIndex(-37, 21)}) {
      for(const bool turned : {false, true}) {
        CAPTURE(origin[0], origin[1], turned);
        const Array<float, 2> img = lShape(origin, turned);
        const PointT truth = centroidOf(img);
        const Boundary traced = Boundary::traceBoundary(img, 1.0f);
        const std::vector<Boundary> outlines = traced.orderEdges();
        REQUIRE(outlines.size() == 1);
        const Boundary &boundary = outlines.front();

        SECTION("boundary mean " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          near(std::get<1>(meanCovariance<double>(boundary)), truth, 1e-6);
        }
        SECTION("boundary polygon " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          near(toPolygon<double>(boundary).centroid(), truth, 1e-6);
        }
        SECTION("filled polygon " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          Array<float, 2> drawn(img.range(), 0.0f);
          DrawFilledPolygon(drawn, 1.0f, toPolygon<float>(boundary));
          near(centroidOf(drawn), truth, 1e-3);
        }
        SECTION("rectangle " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          const IndexRange<2> rect({{origin[0] + 10, origin[0] + 20}, {origin[1] + 30, origin[1] + 33}});
          const PointT centre = toPoint<double>(origin[0] + 15, origin[1] + 31.5);
          near(toPolygon<double>(toBoundary(rect)).centroid(), centre, 1e-6);
          near(convexHull<double>(toBoundary(rect)).centroid(), centre, 1e-6);
          near(toPolygon<double>(rect).centroid(), centre, 1e-6);
          near(toRange<double>(rect).center(), centre, 1e-6);
          near(Range<double, 2>(rect).center(), centre, 1e-6);
          const auto quad = toQuad<double>(rect);
          near((quad[0] + quad[1] + quad[2] + quad[3]) / 4, centre, 1e-6);
          CHECK(std::abs(toRange<double>(rect).area() - double(rect.area())) < 1e-6);
          CHECK(toInnerIndexRange(toRange<double>(rect)) == rect);
          // The same rectangle drawn from its polygon, and a camera looking at its centre.
          Array<float, 2> drawn(img.range(), 0.0f);
          DrawFilledPolygon(drawn, 1.0f, toPolygon<float>(rect));
          near(centroidOf(drawn), centre, 1e-6);
          Point<float, 2> pixel;
          PinholeCamera0<float>::fromFrame(rect, 1.0f, 1.0f).project(pixel, toPoint<float>(0, 0, 1));
          near(pixel.cast<double>(), centre, 1e-4);
        }
        SECTION("filled circle " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          Array<float, 2> drawn(img.range(), 0.0f);
          const Point<float, 2> centre = toPoint<float>(origin[0] + 40, origin[1] + 50);
          DrawFilledCircle(drawn, 1.0f, centre, 9.3f);
          near(centroidOf(drawn), centre.cast<double>(), 0.05);// Drawn as a polygon, so not quite symmetric
        }
        SECTION("warp " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          Array<float, 2> shifted(img.range(), 0.0f);
          // target -> source
          warp(shifted, img, ScaleTranslate<float, 2>(toVector<float>(1, 1), toVector<float>(2.25, -3.5)));
          near(centroidOf(shifted), truth - toPoint<double>(2.25, -3.5), 1e-3);
        }
        SECTION("subsample " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          // Output pixel i is the mean of image cells [2i, 2i + 2), centred at 2i + 0.5.
          Array<float, 2> half;
          warpSubsample(half, img, Vector2f(2, 2));
          near(2 * centroidOf(half) + toPoint<double>(0.5, 0.5), truth, 1e-3);
        }
        SECTION("pyramid " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          auto pyramid = buildImagePyramid(img, 3, toVector<float>(2, 2));
          REQUIRE(pyramid.numLevels() == 3u);
          for(size_t i = 0; i < pyramid.numLevels(); ++i) {
            const auto &level = pyramid.level(i);
            near(level.transformFrom()(centroidOf(level.image()).cast<float>()).template cast<double>(), truth, 0.02);
          }
        }
        SECTION("peak and interpolation " + std::to_string(origin[0]) + (turned ? " turned" : ""))
        {
          const PointT at = toPoint<double>(origin[0] + 30.3, origin[1] + 40.8);
          Array<float, 2> blob(img.range(), 0.0f);
          for(int r : blob.range(0))
            for(int c : blob.range(1))
              blob[r][c] = float(1000 - (toPoint<double>(r, c) - at).squaredNorm());
          near(LocatePeakSubPixel(blob, toIndex(origin[0] + 30, origin[1] + 41)).cast<double>(), at, 1e-2);
          const Index<2> pixel = toIndex(origin[0] + 30, origin[1] + 41);
          CHECK(std::abs(interpolateBilinear(blob, toPoint<float>(pixel)) - blob[pixel]) < 1e-3f);
        }
      }
    }
  }

  TEST_CASE("Filled ellipses have the ellipse's centre, area and shape")
  {
    const IndexRange<2> frame({{-30, 69}, {20, 139}});
    for(const float angle : {0.0f, 0.6f, 2.0f}) {
      CAPTURE(angle);
      const Point<float, 2> centre = toPoint<float>(20.3f, 80.6f);
      const Ellipse<float> ellipse(centre, 30.0f, 12.0f, angle);
      Array<float, 2> drawn(frame, 0.0f);
      DrawFilledEllipse(drawn, 1.0f, ellipse);
      near(centroidOf(drawn), centre.cast<double>(), 0.1);
      double area = 0;
      int wrong = 0;
      for(int r : frame.range(0))
        for(int c : frame.range(1)) {
          area += double(drawn[r][c]);
          // Pixels clearly inside or outside: the residue is (distance / radius)^2 - 1.
          const float residue = ellipse.residue(toPoint<float>(r, c));
          if((residue < -0.15f && drawn[r][c] == 0.0f) || (residue > 0.15f && drawn[r][c] != 0.0f))
            ++wrong;
        }
      CHECK(wrong == 0);
      CHECK(std::abs(area / double(ellipse.area()) - 1.0) < 0.03);

      Array<float, 2> outline(frame, 0.0f);
      DrawEllipse(outline, 1.0f, ellipse);
      near(centroidOf(outline), centre.cast<double>(), 0.5);
    }

    // One pixel when very small; clipped at, or missing beyond, the edge of the image.
    Array<uint8_t, 2> img(frame, uint8_t(0));
    DrawFilledEllipse(img, uint8_t(1), Ellipse<double>(toPoint<double>(5.4, 50.6), 1.0, 0.5, 0.0));
    CHECK(centroidOf(img) == toPoint<double>(5, 51));
    DrawFilledEllipse(img, uint8_t(2), Ellipse<double>(toPoint<double>(-30, 20), 10.0, 6.0, 0.3));
    CHECK(img[-30][20] == 2);
    CHECK(img[-10][60] == 0);
    DrawFilledEllipse(img, uint8_t(3), Ellipse<double>(toPoint<double>(500, 500), 10.0, 6.0, 0.3));
    for(const auto v : img)
      REQUIRE(v != 3);
  }

  TEST_CASE("Normalised patches are centred on the region whatever their size")
  {
    // A blob at the region's centre must be at the patch's centre: for an even size that is between two pixels.
    const Point<double, 2> at = toPoint<double>(-3.3, 70.8);
    Array<float, 2> img(IndexRange<2>({{-50, 49}, {20, 129}}));
    for(int r : img.range(0))
      for(int c : img.range(1))
        img[r][c] = float(std::exp(-(toPoint<double>(r, c) - at).squaredNorm() / (2 * 4.0 * 4.0)));
    for(const auto &size : {IndexRange<2>({{-16, 16}, {-16, 16}}), IndexRange<2>({{0, 31}, {0, 31}}),
                            IndexRange<2>({{-16, 15}, {-16, 15}}), IndexRange<2>({{5, 36}, {-40, 0}})}) {
      for(const float angle : {0.0f, 0.7f, std::numbers::pi_v<float>}) {
        CAPTURE(size.min(0), size.max(0), size.min(1), size.max(1), angle);
        Matrix<float, 2, 2> turn;
        turn << std::cos(angle), -std::sin(angle), std::sin(angle), std::cos(angle);
        Array<float, 2> patch(size, 0.0f);
        REQUIRE(warpNormalisedPatch(patch, img, Affine<float, 2>(Matrix<float, 2, 2>(turn * 20.0f), at.cast<float>())));
        near(centroidOf(patch), toRange<double>(size).center(), 0.02);
      }
    }
  }

  TEST_CASE("Cameras project to positions with pixel centres at whole numbers")
  {
    // A blob on a plane facing the camera, seen by taking each pixel back to the plane. Its centre in the image must be
    // where the camera projects its centre on the plane, for a camera upright and turned by 180 degrees.
    const IndexRange<2> frame({{-20, 59}, {30, 129}});
    const float distance = 2.0f;
    const auto upright = PinholeCamera0<float>::fromFrame(frame, 1.0f, distance);
    const Point<float, 2> centre = toRange<float>(frame).center();
    const float f = float(frame.range(1).size()) * distance;
    const auto turned = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::Native>(
      f, centre, Isometry3<float>(Quaternion<float>::fromAngleAxis(std::numbers::pi_v<float>, toVector<float>(0, 0, 1)), toVector<float>(0, 0, 0)), frame);
    const Point<float, 3> blob = toPoint<float>(0.083f, -0.117f, distance);
    std::vector<PointT> seen;
    for(const auto &camera : {upright, turned}) {
      Array<double, 2> img(frame);
      for(int r : frame.range(0))
        for(int c : frame.range(1))
          img[r][c] = std::exp(-double((camera.unprojectZ(toPoint<float>(r, c), distance) - blob).squaredNorm()) / (2 * 0.04 * 0.04));
      Point<float, 2> projected;
      camera.project(projected, blob);
      near(centroidOf(img), projected.cast<double>(), 1e-2);
      seen.push_back(centroidOf(img));
    }
    REQUIRE((seen[0] - seen[1]).norm() > 10.0);
    near((seen[0] + seen[1]) / 2, centre.cast<double>(), 1e-2);
  }

  TEST_CASE("The boundary of a rectangle is closed and has its size")
  {
    for(const auto &rect : {IndexRange<2>({{10, 12}, {30, 31}}), IndexRange<2>({{-4, -3}, {5, 11}})}) {
      const Boundary boundary = toBoundary(rect);
      CHECK(boundary.area() == rect.area());
      const auto &edges = boundary.edges();
      REQUIRE(edges.size() == size_t(2 * (rect.range(0).size() + rect.range(1).size())));
      for(size_t i = 0; i < edges.size(); ++i)
        CHECK(edges[i].vertexEnd() == edges[(i + 1) % edges.size()].vertexBegin());
    }
  }

  TEST_CASE("Range subtracts an offset")
  {
    Range<float, 2> range(toPoint<float>(1, 2), toPoint<float>(5, 8));
    range -= toVector<float>(1, 3);
    CHECK((range.min() - toPoint<float>(0, -1)).norm() < 1e-6f);
    CHECK((range.max() - toPoint<float>(4, 5)).norm() < 1e-6f);
  }
}// namespace Ravl2
