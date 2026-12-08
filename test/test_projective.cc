//
// Created by charles galambos on 07/09/2024.
//

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <catch2/catch_template_test_macros.hpp>
#include <spdlog/spdlog.h>
#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/Geometry/FitProjection.hh"
#include "Ravl2/Geometry/FitAffine.hh"
#include "Ravl2/Geometry/Polygon.hh"

namespace Ravl2
{
  TEST_CASE("Projection")
  {
    using RealT = double;

    SECTION("Basics")
    {
      // Simple sanity check that the projection is working.
      Projection<RealT, 2> proj(Projection<RealT, 2>::identity(2, 10)); // Create a unit projection with arbitrary iz & oz.

      // Check homography
      CHECK(sumOfSqr(proj.homography() - Matrix<RealT,3,3>::Identity()) < 0.001);
      CHECK(sumOfSqr(proj.affineApproximation().projectiveMatrix() - Matrix<RealT,3,3>::Identity()) < 0.001);

      std::vector<Point<RealT,2>> ipnt;
      ipnt.push_back(toPoint<RealT>(1, 1));
      ipnt.push_back(toPoint<RealT>(2, 1));
      ipnt.push_back(toPoint<RealT>(1, 3));

      std::vector<Point<RealT,2>> opnt = ipnt;

      // Check polygon transform.
      Polygon<RealT> poly(ipnt);

      Polygon<RealT> tpoly = poly;
      tpoly *= proj;

      // Check that the points are transformed correctly.
      for(size_t i = 0;i < ipnt.size(); i++) {
        CHECK(sumOfSqr(tpoly[i] - opnt[i])< 0.001);
      }

      // Check simple projection multiplication
      Projection<RealT, 2> proj2(Projection<RealT, 2>::identity(14, 3)); // Another arbitrary unit projection
      CHECK(((proj * proj2)(ipnt[1]) - ipnt[1]).cwiseAbs().sum() < 0.001);
    }

    SECTION("projectiveMatrix")
    {
      Matrix<RealT, 3, 3> tran { {1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
      Projection<RealT, 2> a1(tran,2,3); // Create a unit projection with arbitrary iz & oz.

      auto const projMat = a1.projectiveMatrix();
      //SPDLOG_INFO("ProjMat:{}", projMat);
      auto const testPnt = toPoint<RealT>(2,3);
      auto const pnt = a1(testPnt);
      Point<RealT,3> const projPoint = projMat * toHomogeneous(testPnt);
      auto const projPnt = fromHomogeneous(projPoint);
      //SPDLOG_INFO("Pnt:{} projPnt:{} ", pnt, projPnt);
      CHECK(euclidDistance(pnt, projPnt) < 1e-6);
    }
  }


  TEST_CASE("Conversion to projection")
  {
    using RealT = double;
    SECTION("Scaled")
    {
      ScaleTranslate<float, 2> st1(toVector<float>(2, 2), toVector<float>(1, 2));
      Projection<float, 2> a1(st1,3,7);
      Point<float, 2> p = toPoint<float>(3, 4);
      Point<float, 2> pnt1 = a1(p);
      Point<float, 2> pnt2 = st1(p);
      CHECK(euclidDistance(pnt1, pnt2) < 0.001f);
    }
    SECTION("Translate")
    {
      Vector<float,2> trans = toVector<float>(2, 3);
      ScaleTranslate<float, 2> st1(toVector<float>(1, 1), trans);
      Projection<float, 2> a1 = Projection<float, 2>::translation(trans, 3, 7);
      Point<float, 2> p = toPoint<float>(3, 4);
      Point<float, 2> pnt1 = a1(p);
      Point<float, 2> pnt2 = st1(p);
      CHECK(euclidDistance(pnt1, pnt2) < 0.001f);
    }

    SECTION("Affine Constructor")
    {
      // Check affine constructor, using arbitrary projective scale values
      auto affine = affineFromScaleAngleTranslation<RealT>(toVector<RealT>(3, 1),0.4, toVector<RealT>(2, 2));
      Projection<RealT, 2> proj3(affine, 2, 7);
      Point<RealT,2> testPnt = toPoint<RealT>(1, 3);

      Point<RealT,2> result = proj3(testPnt);
      auto direct = affine(testPnt);
      CHECK(sumOfSqr(result - direct) < 0.001);

      // Check affine approximation of the projection
      auto affineApprox = proj3.affineApproximation();
      CHECK(sumOfSqr(affineApprox(testPnt) - result) < 0.001);
    }

    SECTION("Affine Approximation")
    {
      Matrix<RealT, 3, 3> tran { {1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
      Projection<RealT, 2> proj(tran,2,3); // Create a unit projection with arbitrary iz & oz.
      auto affineApprox = proj.affineApproximation();

      Point<RealT,2> tp = toPoint<RealT>(0, 0);
      CHECK(sumOfSqr(affineApprox(tp) - proj(tp)) < 0.001);

      {
        const RealT offset = 1.0;
        std::vector<Point<RealT,2>> const ipnts = {
          toPoint<RealT>(offset, offset),
          toPoint<RealT>(offset, 0),
          toPoint<RealT>(offset, -offset),
          toPoint<RealT>(0, -offset),
          toPoint<RealT>(-offset, -offset),
          toPoint<RealT>(-offset, 0),
          toPoint<RealT>(-offset, offset),
          toPoint<RealT>(0, offset),
          toPoint<RealT>(0, 0) };
        std::vector<Point<RealT,2>> opnts;
        opnts.reserve(ipnts.size());
        for(auto p : ipnts) {
          opnts.push_back(proj(p));
        }
        Affine<RealT, 2> fittedAffineApprox;
        fit(fittedAffineApprox, opnts, ipnts);

        RealT errApprox = 0;
        RealT errFitted = 0;
        for(auto p : ipnts) {
          auto pnt = proj(p);
          auto pnt2 = affineApprox(p);
          auto error = sumOfSqr(pnt - pnt2);
          errApprox += error;
          CHECK(error < 1.1);

          auto pnt3 = fittedAffineApprox(p);
          auto error2 = sumOfSqr(pnt - pnt3);
          errFitted += error2;
          SPDLOG_INFO("Pnt: {} -> True: {} Approx:{} ({}) Fitted:{} ({}) ", p, pnt, pnt2, error, pnt3,error2);
        }
        errApprox /= RealT(ipnts.size());
        errFitted /= RealT(ipnts.size());
        SPDLOG_INFO("Approx: {}  Fitted:{} ", errApprox, errFitted);
        CHECK(errApprox < 0.26);
        CHECK(errFitted < 0.1);
      }

    }

  }

  TEST_CASE("FitProjection")
  {
    using RealT = float;

    SECTION("Solve 4 points")
    {
      PointSet<float, 2> poly({Point2f({396.887756f, 296.020416f}), {429.030609f, 538.367371f}, {243.31633f, 538.877563f},
                               {240.765305f, 297.040802f}}
                             );
      PointSet<float, 2> poly2({Point2f({-1.0, -1.0}), {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0}});

      Projection<RealT, 2> proj;
      CHECK(fit<RealT>(proj, poly, poly2));

      // Check that the points are transformed correctly.
      for(size_t i = 0; i < poly.size(); i++) {
        SPDLOG_TRACE("poly2: {} -> {} == {}", poly2[i], proj(poly2[i]), poly[i]);
        CHECK(sumOfSqr(proj(poly2[i]) - poly[i]) < 0.001f);
      }
      SPDLOG_TRACE("Projection: {}  Center:{} ", proj, proj(toPoint<RealT>(0,0)));

    }

    SECTION("Least squares 5 points")
    {
      PointSet<float, 2> poly({Point2f({396.887756f, 296.020416f}), {429.030609f, 538.367371f}, {243.31633f, 538.877563f},
                               {240.765305f, 297.040802f}, {326.636932f, 407.114777f}}
                             );
      PointSet<float, 2> poly2({Point2f({-1.0, -1.0}), {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0},{0,0}});
      Projection<RealT, 2> proj;
      CHECK(fit<RealT>(proj, poly, poly2));

      // Check that the points are transformed correctly.
      for(size_t i = 0; i < poly.size(); i++) {
        SPDLOG_TRACE("poly2: {} -> {} == {}", poly2[i], proj(poly2[i]), poly[i]);
        CHECK(sumOfSqr(proj(poly2[i]) - poly[i]) < 0.001f);
      }
    }

  }

  namespace
  {
    //! The projection as fit() used to find it: 8 equations, with the last element assumed to be 1.
    template <typename RealT>
    Projection<RealT, 2> solveProjection(const Quad<RealT, 2> &to, const Quad<RealT, 2> &from)
    {
      Matrix<RealT, 8, 8> A = Matrix<RealT, 8, 8>::Zero();
      Vector<RealT, 8> b = Vector<RealT, 8>::Zero();
      for(int i = 0; i < 4; ++i) {
        const auto x = from[size_t(i)];
        const auto y = to[size_t(i)];
        for(int k = 0; k < 2; ++k) {
          A.row(i * 2 + k).segment(k * 3, 3) << x[0], x[1], RealT(1);
          A.row(i * 2 + k).tail(2) << -x[0] * y[k], -x[1] * y[k];
          b[i * 2 + k] = y[k];
        }
      }
      const Vector<RealT, 8> v = A.colPivHouseholderQr().solve(b);
      Matrix<RealT, 3, 3> m;
      m << v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], RealT(1);
      return Projection<RealT, 2>(m);
    }

    template <typename RealT>
    Quad<RealT, 2> patchQuad()
    {
      return {toPoint<RealT>(-9.5, -9.5), toPoint<RealT>(9.5, -9.5), toPoint<RealT>(9.5, 9.5), toPoint<RealT>(-9.5, 9.5)};
    }
  }// namespace

  TEMPLATE_TEST_CASE("A projection through four points matches solving for it", "", float, double)
  {
    using RealT = TestType;
    const auto patch = patchQuad<RealT>();
    const QuadProjection<RealT> projection(patch);
    std::mt19937 rng(1);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    double worstCorner = 0, worstInside = 0, worstElement = 0;
    for(int k = 0; k < 2000; ++k) {
      // Quads 6 to 200 pixels across, turned and bent, anywhere in a 720p image.
      const double size = 3.0 + 97.0 * unit(rng) * unit(rng), angle = 6.283 * unit(rng), row = 720.0 * unit(rng), col = 1280.0 * unit(rng);
      Quad<RealT, 2> quad;
      for(size_t i = 0; i < 4; ++i) {
        const double a = angle + 1.5708 * double(i), r = size * (0.75 + 0.5 * unit(rng));
        quad[i] = toPoint<RealT>(row + r * std::cos(a), col + r * std::sin(a));
      }
      if(k % 2 == 1)
        std::swap(quad[1], quad[2]);// an outline that crosses itself
      const auto closed = projection.onto(quad);
      REQUIRE(closed.has_value());
      Projection<RealT, 2> fitted;
      REQUIRE(fit(fitted, quad, patch));
      CHECK(fitted.matrix() == closed->matrix());
      for(size_t i = 0; i < 4; ++i)
        worstCorner = std::max(worstCorner, double(euclidDistance((*closed)(patch[i]), quad[i])));
      if(k % 2 == 1)
        continue;// Points inside it can go to infinity
      const auto solved = solveProjection<double>({quad[0].template cast<double>(), quad[1].template cast<double>(), quad[2].template cast<double>(), quad[3].template cast<double>()}, patchQuad<double>());
      worstElement = std::max(worstElement, (closed->matrix().template cast<double>() - solved.matrix()).cwiseAbs().maxCoeff());
      for(double r = -9; r <= 9; r += 3)
        for(double c = -9; c <= 9; c += 3)
          worstInside = std::max(worstInside, euclidDistance(Point<double, 2>((*closed)(toPoint<RealT>(r, c)).template cast<double>()), solved(toPoint<double>(r, c))));
    }
    const double tolerance = std::is_same_v<RealT, float> ? 2e-3 : 1e-8;
    CHECK(worstCorner < tolerance);
    CHECK(worstInside < tolerance);
    CHECK(worstElement < tolerance);// the same scale too: the last element is 1
  }

  TEST_CASE("A projection can send the origin to infinity")
  {
    // (r, c) -> (1 / r, c / r). The last element is 0, so it can't be scaled to 1.
    Matrix<float, 3, 3> m;
    m << 0, 0, 1, 0, 1, 0, 1, 0, 0;
    const Projection<float, 2> expected(m);
    const Quad<float, 2> from {toPoint<float>(1, -1), toPoint<float>(2, -1), toPoint<float>(2, 1), toPoint<float>(1, 1)};
    Quad<float, 2> to;
    std::ranges::transform(from, to.begin(), expected);
    Projection<float, 2> fitted;
    REQUIRE(fit(fitted, to, from));
    for(float r : {1.0f, 1.3f, 4.0f})
      CHECK(euclidDistance(fitted(toPoint<float>(r, 0.5f)), expected(toPoint<float>(r, 0.5f))) < 1e-5f);
  }

  TEST_CASE("Four points with three in line have no projection")
  {
    const auto patch = patchQuad<float>();
    Projection<float, 2> proj;
    auto isRefused = [&](const Quad<float, 2> &quad) {
      return !fit(proj, quad, patch) && !fit(proj, patch, quad) && proj.matrix() == Projection<float, 2>().matrix();
    };
    for(size_t flat = 0; flat < 4; ++flat) {
      // Each corner in turn on the line between its neighbours, also where the coordinates are rounded.
      for(const auto &offset : {toPoint<float>(0, 0), toPoint<float>(701.3f, 1203.7f)}) {
        Quad<float, 2> quad = patch;
        for(auto &p : quad)
          p = Point<float, 2>(p * 1.37f + offset);
        quad[flat] = quad[(flat + 1) % 4] * 0.3f + quad[(flat + 3) % 4] * 0.7f;
        CHECK(isRefused(quad));
      }
    }
    Quad<float, 2> point;
    std::ranges::fill(point, toPoint<float>(3, 4));
    CHECK(isRefused(point));
    for(float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      Quad<float, 2> quad = patch;
      quad[2][1] = bad;
      CHECK(isRefused(quad));
    }
    CHECK_FALSE(QuadProjection<float>().onto(patch).has_value());
  }
}
