
#include <numbers>
#include <random>
#include <spdlog/spdlog.h>
#include <cereal/archives/json.hpp>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/IO/Cereal.hh"
#include "Ravl2/Math.hh"
#include "Ravl2/Angle.hh"
#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Geometry/Moments2.hh"
#include "Ravl2/Geometry/Circle.hh"
#include "Ravl2/Geometry/FitCircle.hh"
#include "Ravl2/Geometry/CircleIter.hh"
#include "Ravl2/Geometry/Conic2.hh"
#include "Ravl2/Geometry/FitConic.hh"
#include "Ravl2/Geometry/Quaternion.hh"
#include "Ravl2/Geometry/Affine.hh"
#include "Ravl2/Geometry/ScaleTranslate.hh"
#include "Ravl2/Geometry/VectorOffset.hh"
#include "Ravl2/Geometry/FitVectorOffset.hh"
#include "Ravl2/Geometry/FitSimilarity.hh"
#include "Ravl2/Geometry/Plane3PVV.hh"
#include "Ravl2/Geometry/FitAffine.hh"
#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/Geometry/Line2ABC.hh"
#include "Ravl2/Geometry/LinePP.hh"
#include "Ravl2/Geometry/Polygon.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Math/FastFourierTransform.hh"


namespace Ravl2
{
  TEST_CASE("Moments")
  {

    SECTION("AddPixel")
    {
      Moments2<double> moments;
      moments.addPixel(Index<2>(0, 0));
      moments.addPixel(Index<2>(1, 0));
      moments.addPixel(Index<2>(0, 1));
      moments.addPixel(Index<2>(1, 1));

      auto principal_axis = moments.principalAxisSize();
      ASSERT_DOUBLE_EQ(principal_axis[0], 0.25);
      ASSERT_DOUBLE_EQ(principal_axis[1], 0.25);
      ASSERT_DOUBLE_EQ(Moments2<double>::elongatedness(principal_axis), 0.0);
      ASSERT_DOUBLE_EQ(moments.centroid()[0], 0.5);
      ASSERT_DOUBLE_EQ(moments.centroid()[1], 0.5);
    }
    SECTION("Shift")
    {
      Moments2<int> momentsA;
      momentsA.addPixel(Index<2>(1,1));

      Moments2<int> momentsB;
      std::vector<Index<2>> pnts {
        {1,1},
        {1,2},
        {2,2}
      };
      for(auto p : pnts)
        momentsB.addPixel(p);

      std::vector<Index<2>> offsets {
        {0,0},
        {1,0},
        {0,1},
        {1,1},
        {2,1},
        {1,2},
        {2,2}
      };

      for(auto offset : offsets) {
        {
          Moments2<int> moments;
          moments.addPixel(Index<2>(1, 1) + offset);
          moments.shift(-offset);
          //SPDLOG_INFO("A Offset {} : {}  shifted ", offset, moments);
          CHECK(momentsA == moments);
        }
        {
          Moments2<int> moments;
          for(auto p : pnts) {
            moments.addPixel(p + offset);
          }
          moments.shift(-offset);
          //SPDLOG_INFO("B Offset {} : {}  shifted ", offset, moments);
          CHECK(momentsB == moments);
        }
      }
    }

    SECTION("Cereal IO")
    {
      Moments2<double> moments(1,2,3,4,5,6);

      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(moments);
      }
      SPDLOG_TRACE("Json: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Moments2<double> moments2;
        iarchive(moments2);
        ASSERT_DOUBLE_EQ(moments2.M00(), 1);
        ASSERT_DOUBLE_EQ(moments2.M10(), 2);
        ASSERT_DOUBLE_EQ(moments2.M01(), 3);
        ASSERT_DOUBLE_EQ(moments2.M20(), 4);
        ASSERT_DOUBLE_EQ(moments2.M11(), 5);
        ASSERT_DOUBLE_EQ(moments2.M02(), 6);
      }
    }
  }

  TEST_CASE("Vector and Matrix")
  {
    SECTION( "Point<float,2> Cereal. ")
    {
      Point<float,2> p1({1,2});
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        //serialize(oarchive, p1);
        oarchive(p1);
      }
      SPDLOG_TRACE("Point<float,2>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Point<float,2> p2;
        //serialize(iarchive, p2);
        iarchive(p2);
        CHECK(isNearZero(p1(0) - p2(0)));
        CHECK(isNearZero(p1(1) - p2(1)));
      }
    }
    SECTION( "Matrix<float,2,3> Cereal. ")
    {
      Matrix<float,2,3> m1({{1,2,3},{4,5,6}});
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(m1);
      }
      // SPDLOG_INFO("Matrix<float,2,3>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Matrix<float,2,3> m2;
        iarchive(m2);
        CHECK(isNearZero(m1(0,0) - m2(0,0)));
        CHECK(isNearZero(m1(0,1) - m2(0,1)));
        CHECK(isNearZero(m1(0,2) - m2(0,2)));
        CHECK(isNearZero(m1(1,0) - m2(1,0)));
        CHECK(isNearZero(m1(1,1) - m2(1,1)));
        CHECK(isNearZero(m1(1,2) - m2(1,2)));
      }
    }
  }

  TEST_CASE("Affine")
  {
    SECTION("Core")
    {
      Affine<float, 2>
        a1 = affineFromScaleAngleTranslation(toVector<float>(2, 2), std::numbers::pi_v<float> / 2, toVector<float>(0, 0));

      Point<float, 2> p = a1(toPoint<float>(0, 0));
      //Point<float, 2> p = a1 * toPoint<float>(0, 0);
      CHECK(euclidDistance(p, toPoint<float>(0, 0)) < 0.001f);
    }
    SECTION("Composition")
    {
      Affine<float, 2>
        a1 = affineFromScaleAngleTranslation(toVector<float>(2, 2), std::numbers::pi_v<float> / 2, toVector<float>(0, 0));
      Affine<float, 2> a2 = affineFromScaleAngleTranslation(toVector<float>(1, 1), 0.0f, toVector<float>(10, 20));
      Point<float, 2> p = toPoint<float>(0, 0);
      Point<float, 2> pnt0 = a2(a1(p));
      //SPDLOG_INFO("At: {} {} ", pnt0(0), pnt0(1));
      CHECK(euclidDistance(pnt0, toPoint<float>(10, 20)) < 0.001f);
      Point<float, 2> pnt = a1(a2(p));
      //SPDLOG_INFO("At: {} {} ", pnt(0), pnt(1));
      CHECK(euclidDistance(pnt, toPoint<float>(-40, 20)) < 0.001f);
      Point<float, 2> q = toPoint<float>(5, 4);
      CHECK(Ravl2::euclidDistance(a2(a1)(q), a2(a1(q))) < 0.001f);
    }

    SECTION("ConvertToAffine")
    {
      ScaleTranslate<float, 2> st1(toVector<float>(2, 2), toVector<float>(1, 2));
      Affine<float, 2> a1 = toAffine(st1);
      Point<float, 2> p = toPoint<float>(3, 4);
      Point<float, 2> pnt1 = a1(p);
      Point<float, 2> pnt2 = st1(p);
      CHECK(euclidDistance(pnt1, pnt2) < 0.001f);
    }

    SECTION("Inverse")
    {
      Affine<float, 2> const
        a1 = affineFromScaleAngleTranslation(toVector<float>(2, 2), std::numbers::pi_v<float> / 2, toVector<float>(1, 2));
      auto const a2 = a1.inverse();
      REQUIRE(a2.has_value());
      Point<float, 2> const p = toPoint<float>(3, 4);
      Point<float, 2> const pnt = a1((*a2)(p));
      CHECK(euclidDistance(pnt, p) < 0.001f);

      // Singular transforms have no inverse.
      CHECK_FALSE(Affine<float, 2>(Matrix<float, 2, 2>::Zero(), toVector<float>(1, 2)).inverse().has_value());
      CHECK_FALSE(ScaleTranslate<float, 2>(toVector<float>(0, 1), toVector<float>(1, 2)).inverse().has_value());
      CHECK(ScaleTranslate<float, 2>(toVector<float>(2, 4), toVector<float>(1, 2)).inverse().has_value());
      CHECK_FALSE(Line2ABC<float>(1, 0, 0).intersection(Line2ABC<float>(2, 0, 1)).has_value());
      CHECK(Line2ABC<float>(1, 0, -1).intersection(Line2ABC<float>(0, 1, -2)).value() == toPoint<float>(1, 2));
    }

    SECTION("projectiveMatrix")
    {
      using RealT = float;
      Affine<RealT, 2> const
        a1 = affineFromScaleAngleTranslation<RealT>(toVector<RealT>(2, 2), std::numbers::pi_v<RealT> / 2, toVector<RealT>(1, 2));

      auto const projMat = a1.projectiveMatrix();
      SPDLOG_INFO("ProjMat:{}", projMat);
      auto const testPnt = toPoint<RealT>(2,3);
      auto const pnt = a1(testPnt);
      Point<RealT,3> const projPoint = projMat * toHomogeneous(testPnt);
      auto const projPnt = fromHomogeneous(projPoint);
      SPDLOG_INFO("Pnt:{} projPnt:{} ", pnt, projPnt);
      CHECK(euclidDistance(pnt, projPnt) < 1e-6f);
    }

    SECTION("Cereal")
    {
      Affine<float, 2>
        a1 = affineFromScaleAngleTranslation(toVector<float>(1, 2), std::numbers::pi_v<float> / 3, toVector<float>(4, 5));
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(a1);
      }
      //SPDLOG_INFO("Affine<float, 2>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Affine<float, 2> a2;
        iarchive(a2);
        CHECK(isNearZero(a1.translation()[0] - a2.translation()[0]));
        CHECK(isNearZero(a1.translation()[1] - a2.translation()[1]));
        CHECK(isNearZero(a1.SRMatrix()(0,0) - a2.SRMatrix()(0,0)));
        CHECK(isNearZero(a1.SRMatrix()(0,1) - a2.SRMatrix()(0,1)));
        CHECK(isNearZero(a1.SRMatrix()(1,0) - a2.SRMatrix()(1,0)));
        CHECK(isNearZero(a1.SRMatrix()(1,1) - a2.SRMatrix()(1,1)));
      }
    }
    SECTION("FitPoints")
    {
      using RealT = float;
      std::vector<Point<RealT,2>> ipnt;
      ipnt.push_back(toPoint<RealT>(1,1));
      ipnt.push_back(toPoint<RealT>(2,1));
      ipnt.push_back(toPoint<RealT>(1,3));

      std::vector<Point<RealT,2>> opnt;
      opnt.push_back(toPoint<RealT>(2,2));
      opnt.push_back(toPoint<RealT>(3,2));
      opnt.push_back(toPoint<RealT>(2,3));

      Affine<RealT,2> aff;
      CHECK(fit(aff,
          opnt[0], ipnt[0],
          opnt[1], ipnt[1],
          opnt[2], ipnt[2]));

      for(size_t i=0;i < ipnt.size();i++) {
        CHECK(euclidDistance(aff(ipnt[i]), opnt[i]) < 0.001f);
      }
    }
    SECTION("Fit")
    {
      using RealT = float;
      std::vector<Point<RealT,2>> ipnt;
      ipnt.push_back(toPoint<RealT>(1,1));
      ipnt.push_back(toPoint<RealT>(2,1));
      ipnt.push_back(toPoint<RealT>(1,3));

      std::vector<Point<RealT,2>> opnt;
      opnt.push_back(toPoint<RealT>(2,2));
      opnt.push_back(toPoint<RealT>(3,2));
      opnt.push_back(toPoint<RealT>(2,3));

      Affine<RealT,2> aff;
      auto residual = fit(aff, opnt, ipnt);
      CHECK(isNearZero(residual));

      SPDLOG_TRACE("Affine: {} Residual:{}", aff,residual);

      for(size_t i=0;i < ipnt.size();i++) {
        CHECK(euclidDistance(aff(ipnt[i]), opnt[i]) < 0.001f);
      }
    }
    SECTION("FitLSQ")
    {
      using RealT = float;

      // By providing 4 points we switch to a least squares fit, we're duplicating a point though so it should still fit exactly.

      std::vector<Point<RealT,2>> ipnt;
      ipnt.push_back(toPoint<RealT>(1,1));
      ipnt.push_back(toPoint<RealT>(2,1));
      ipnt.push_back(toPoint<RealT>(1,3));
      ipnt.push_back(toPoint<RealT>(1,3));

      std::vector<Point<RealT,2>> opnt;
      opnt.push_back(toPoint<RealT>(2,2));
      opnt.push_back(toPoint<RealT>(3,2));
      opnt.push_back(toPoint<RealT>(2,3));
      opnt.push_back(toPoint<RealT>(2,3));

      Affine<RealT,2> aff;
      auto residual = fit(aff, opnt, ipnt);

      //SPDLOG_INFO("Affine: {} Residual:{}", aff,residual);
      CHECK(isNearZero(residual));

      for(size_t i=0;i < ipnt.size();i++) {
        CHECK(euclidDistance(aff(ipnt[i]), opnt[i]) < 0.001f);
      }
    }
  }

  TEST_CASE("CircleIter")
  {
    using RealT = float;

    int i = 0;
    unsigned rad = 20;
    RealT maxDist = 0;
    Point<float,2> origin({0,0});
    Point<float,2> at;
    for(CircleIterC it(rad);it.valid();it.next(),i++) {
      at[0] = float(it.Data()[0]);
      at[1] = float(it.Data()[1]);
      RealT dst =  euclidDistance<float,2>(at,origin);
      RealT diff = std::abs(RealT(rad) - dst);
      //cerr << "Dst:" << std::abs((RealT) rad - dst) << " ";
      CHECK(diff < 0.5f); // Should never be greater than 0.5 !
      if(diff > maxDist)
        maxDist = diff;
      //cout << it.Data() << std::endl;
    }
    //SPDLOG_INFO("Points:{} Largest error:{}", i, maxDist);
    EXPECT_EQ(i,112);
  }

  TEST_CASE("Circle")
  {

    std::vector<Point<float,2>> pnts(5);
    pnts[0] = Point<float,2>({1,0});
    pnts[1] = Point<float,2>({-1,2});
    pnts[2] = Point<float,2>({3,2});
    pnts[3] = Point<float,2>({1,4});
    pnts[4] = Point<float,2>({1,4.01f}); // Just to add a slight error.

    SECTION("Fit 3 points.")
    {
      auto res = Circle<float>::fit(pnts[0], pnts[1], pnts[2]);
      EXPECT_TRUE(res.has_value());
      Circle<float> circle2 = res.value();
      SPDLOG_TRACE("Center={} Radius={}", circle2.Centre(), circle2.Radius());
      float sqrMag = Point<float, 2>(circle2.Centre() - Point<float, 2>({1, 2})).squaredNorm();
      CHECK(sqrMag < 0.01f);
      CHECK(std::abs(circle2.Radius() - 2) < 0.01f);
    }

    SECTION("Fit N points.")
    {
      Circle<float> circle;
      auto residual = Ravl2::fit(circle, pnts);
      CHECK(residual.has_value());
      SPDLOG_TRACE("Center={} Radius={} Residual={}", circle.Centre(), circle.Radius(), residual.value());
      CHECK(sumOfSqr(Point<float, 2>(circle.Centre() - toPoint<float>(1, 2))) < 0.01f);
      CHECK(std::abs(circle.Radius() - 2) < 0.01f);
    }
  }

  TEST_CASE("Conic")
  {
    std::vector<Point<float,2>> pnts;
    pnts.reserve(5);
    pnts.push_back(Point<float,2>({1,0}));
    pnts.push_back(Point<float,2>({2,-1}));
    pnts.push_back(Point<float,2>({3,0}));
    pnts.push_back(Point<float,2>({3,1}));
    pnts.push_back(Point<float,2>({2,4}));
    Ravl2::Conic2<float> conic {};
    auto residual = fit(conic, pnts);
    CHECK(residual.has_value());
    SPDLOG_TRACE("Conic: {}", conic);
    //=-0.264764 -0.132382 -0.066191 1.05906 0.463337 -0.794292
    Ravl2::Conic2<float> conic2(-0.264764f, -0.132382f, -0.066191f, 1.05906f, 0.463337f, -0.794292f);

    for(auto p : pnts) {
      //SPDLOG_INFO("Point {} is on curve: {} 2:{} ", p, conic.Residue(p), conic2.Residue(p));
      CHECK(conic.isOnCurve(p, 1e-4f));
      CHECK(conic2.isOnCurve(p, 1e-4f));
    }
  }

  TEST_CASE("Ellipse")
  {
    SECTION("Simple Fit")
    {
      std::vector<Point<float, 2>> pnts;
      pnts.reserve(5);
      pnts.push_back(Point<float, 2>({1, 0}));
      pnts.push_back(Point<float, 2>({2, -1}));
      pnts.push_back(Point<float, 2>({3, 0}));
      pnts.push_back(Point<float, 2>({3, 1}));
      pnts.push_back(Point<float, 2>({2, 4}));
#if 1
      Conic2<float> conic {};
      auto residual = fit(conic, pnts);
      //auto residual = fitEllipse(conic, pnts);
      CHECK(residual.has_value());
      //SPDLOG_INFO("Ellipse: {}", conic);

      auto optEllipse = toEllipse(conic);
      REQUIRE(optEllipse.has_value());

      auto ellipse = optEllipse.value();
      for(auto p : pnts) {
        //SPDLOG_INFO("Point {} is on curve: {} ", p, ellipse.residue(p));
        CHECK(ellipse.isOnCurve(p, 1e-4f));
      }
#endif
    }
    SECTION("Mean Covariance")
    {
      using RealT = float;
      Matrix<RealT,2,2> covar({{4,0},
        {0,1}});
      Vector<RealT,2> mean = toVector<RealT>(50,50);

      Ellipse<RealT> ellipse = ellipseMeanCovariance(covar, mean, 1.0f);
      //SPDLOG_INFO("Ellipse: {}", ellipse);
      Point<RealT,2> centre;
      RealT min,maj,ang;
      ellipse.ellipseParameters(centre,maj,min,ang);
      //SPDLOG_INFO("Parameters={} {} {} {} ", centre, maj, min, ang);

      CHECK((std::abs(maj - RealT(2))) < 0.0000001f);
      CHECK(std::abs(min - 1) < 0.0000001f);
      CHECK(std::abs(Angle<RealT, 1>(ang).diff(Angle<RealT, 1>(0))) < 1e-5f);

    }
    SECTION("Fitting Orientations")
    {
      using RealT = double;
      // Ellipses with orientations from 0 to pi; points on part of each, with and without noise.
      std::mt19937 rng(3);
      std::normal_distribution<RealT> noise(0.0, 0.05);
      for(int j = 0; j < 10; j++) {
        const RealT tangle = RealT(j) * std::numbers::pi_v<RealT> / 10;
        const Point<RealT,2> gtc = toPoint<RealT>(50, 50);
        Ellipse<RealT> ellipse(gtc, RealT(40), RealT(20), tangle);
        std::vector<Point<RealT,2>> exact, noisy;
        for(int i = 0; i < 12; i++) {
          const auto p = ellipse.point(RealT(i) * std::numbers::pi_v<RealT> / 8);// three quarters of the ellipse
          exact.push_back(p);
          noisy.push_back(p + toPoint<RealT>(noise(rng), noise(rng)));
        }
        Conic2<RealT> conic;
        REQUIRE(fitEllipse(conic, exact).has_value());
        for(const auto &p : exact)
          CHECK(conic.isOnCurve(p, 1e-6));
        auto fitted = toEllipse(conic);
        REQUIRE(fitted.has_value());
        Point<RealT,2> centre;
        RealT maj, min, ang;
        fitted->ellipseParameters(centre, maj, min, ang);
        CHECK((centre - gtc).norm() < 1e-6);
        CHECK(std::abs(maj - 40) < 1e-6);
        CHECK(std::abs(min - 20) < 1e-6);

        // With noise it is still an ellipse, close to the original.
        REQUIRE(fitEllipse(conic, noisy).has_value());
        fitted = toEllipse(conic);
        REQUIRE(fitted.has_value());
        fitted->ellipseParameters(centre, maj, min, ang);
        CHECK((centre - gtc).norm() < 1.0);
        CHECK(std::abs(maj - 40) < 1.0);
        CHECK(std::abs(min - 20) < 1.0);
      }
      // Collinear points have no ellipse.
      std::vector<Point<RealT,2>> line;
      for(int i = 0; i < 6; i++)
        line.push_back(toPoint<RealT>(i, 2 * i));
      Conic2<RealT> conic;
      CHECK_FALSE(fitEllipse(conic, line).has_value());
      CHECK_FALSE(fit(conic, line).has_value());
      Circle<RealT> circle;
      CHECK_FALSE(fit(circle, line).has_value());
      CHECK_THROWS_AS(Circle<float>(std::vector<Point<float,2>> {toPoint<float>(0, 0), toPoint<float>(1, 1), toPoint<float>(2, 2)}), std::invalid_argument);
    }
  }



  TEST_CASE("ScaleTranslate")
  {
    SECTION( "Basic ops ")
    {
      ScaleTranslate<float, 2> a1(toVector<float>(2, 2), toVector<float>(1, 2));
      CHECK(euclidDistance(a1(toPoint<float>(0, 0)), toPoint<float>(1, 2)) < 0.001f);
      CHECK(euclidDistance(a1(toPoint<float>(1, 1)), toPoint<float>(3, 4)) < 0.001f);
      ScaleTranslate<float, 2> a2(toVector<float>(2, 1), toVector<float>(1, 2));
      CHECK(euclidDistance(a2(toPoint<float>(1, 1)), toPoint<float>(3, 3)) < 0.001f);
    }

    SECTION("projectiveMatrix")
    {
      using RealT = float;
      ScaleTranslate<float, 2> a1(toVector<RealT>(1, 2), toVector<RealT>(3, 4));

      auto const projMat = a1.projectiveMatrix();
      SPDLOG_INFO("ProjMat:{}", projMat);
      auto const testPnt = toPoint<RealT>(2,3);
      auto const pnt = a1(testPnt);
      Point<RealT,3> const projPoint = projMat * toHomogeneous(testPnt);
      auto const projPnt = fromHomogeneous(projPoint);
      SPDLOG_INFO("Pnt:{} projPnt:{} ", pnt, projPnt);
      CHECK(euclidDistance(pnt, projPnt) < 1e-6f);
    }

    SECTION( "Cereal. ")
    {
      ScaleTranslate<float, 2> a1(toVector<float>(1, 2), toVector<float>(3, 4));
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(a1);
      }
      //SPDLOG_INFO("ScaleTranslate<float, 2>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        ScaleTranslate<float, 2> a2;
        iarchive(a2);
        CHECK(isNearZero(a1.translation()[0] - a2.translation()[0]));
        CHECK(isNearZero(a1.translation()[1] - a2.translation()[1]));
        CHECK(isNearZero(a1.scaleVector()[0] - a2.scaleVector()[0]));
        CHECK(isNearZero(a1.scaleVector()[1] - a2.scaleVector()[1]));
      }
    }
  }

  TEST_CASE("Translate")
  {
    SECTION( "Basic ops ")
    {
      Translate<float, 2> a1(toVector<float>(1, 2));
      CHECK(euclidDistance(a1(toPoint<float>(0, 0)), toPoint<float>(1, 2)) < 0.001f);
      CHECK(euclidDistance(a1(toPoint<float>(1, 1)), toPoint<float>(2, 3)) < 0.001f);
      Translate<float, 2> a2(toVector<float>(2, 1));
      CHECK(euclidDistance(a2(toPoint<float>(1, 1)), toPoint<float>(3, 2)) < 0.001f);
    }

    SECTION("projectiveMatrix")
    {
      using RealT = float;
      Translate<float, 2> a1(toVector<RealT>(1, 2));

      auto const projMat = a1.projectiveMatrix();
      //SPDLOG_INFO("ProjMat:{}", projMat);
      auto const testPnt = toPoint<RealT>(2,3);
      auto const pnt = a1(testPnt);
      Point<RealT,3> const projPoint = projMat * toHomogeneous(testPnt);
      auto const projPnt = fromHomogeneous(projPoint);
      //SPDLOG_INFO("Pnt:{} projPnt:{} ", pnt, projPnt);
      CHECK(euclidDistance(pnt, projPnt) < 1e-6f);
    }

    SECTION( "Cereal. ")
    {
      Translate<float, 2> a1(toVector<float>(1, 2));
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(a1);
      }
      //SPDLOG_INFO("Translate<float, 2>: {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        Translate<float, 2> a2;
        iarchive(a2);
        CHECK(isNearZero(a1.translation()[0] - a2.translation()[0]));
        CHECK(isNearZero(a1.translation()[1] - a2.translation()[1]));
      }
    }
  }




  TEST_CASE("FitSimilarity scale with noise matches Eigen::umeyama")
  {
    using RealT = double;
    std::mt19937 rng(7);
    std::normal_distribution<RealT> noise(0.0, 0.3);
    std::uniform_real_distribution<RealT> coord(-5.0, 5.0);
    std::vector<Point<RealT,3>> from, to;
    Eigen::Matrix<RealT, 3, Eigen::Dynamic> src(3, 30), dst(3, 30);
    const auto rot = Eigen::AngleAxis<RealT>(0.4, Vector<RealT,3>(1, 2, 3).normalized()).toRotationMatrix();
    for(int i = 0; i < 30; ++i) {
      Point<RealT,3> p(coord(rng), coord(rng), coord(rng));
      Point<RealT,3> q = rot * p * 2.0 + Point<RealT,3>(1, -2, 3) + Point<RealT,3>(noise(rng), noise(rng), noise(rng));
      from.push_back(p);
      to.push_back(q);
      src.col(i) = p;
      dst.col(i) = q;
    }
    Matrix<RealT,3,3> rotation;
    Vector<RealT,3> translation;
    RealT scale = 0;
    REQUIRE(fitSimilarity<RealT,3>(rotation, translation, scale, to, from, false));
    const Eigen::Matrix<RealT, 4, 4> reference = Eigen::umeyama(src, dst, true);
    const RealT referenceScale = reference.block<3, 3>(0, 0).col(0).norm();
    CHECK(std::abs(scale - referenceScale) < 1e-9);
    CHECK((rotation * scale - reference.block<3, 3>(0, 0)).cwiseAbs().maxCoeff() < 1e-9);
    CHECK((translation - reference.block<3, 1>(0, 3)).cwiseAbs().maxCoeff() < 1e-9);
  }

  TEST_CASE("FitSimilarity")
  {
    using RealT = float;

    std::vector<Point<RealT,3>> points;
    points.reserve(16);

    points.push_back(toPoint<RealT>(1,4,6));
    points.push_back(toPoint<RealT>(3,2,9));
    points.push_back(toPoint<RealT>(7,3,3));
    points.push_back(toPoint<RealT>(9,7,2));
    points.push_back(toPoint<RealT>(5,3,2));

    // Generate a random rotation.
    std::mt19937 rng(42);// fixed seed: reproducible runs
    std::uniform_real_distribution<RealT> randomAngle(-std::numbers::pi_v<RealT>,std::numbers::pi_v<RealT>);
    std::uniform_real_distribution<RealT> randomTranslation(-5.0, 5.0);


    Vector<RealT,3> rotAngle = toVector<RealT>(randomAngle(rng),randomAngle(rng),randomAngle(rng));
    Vector<RealT,3> offset = toVector<RealT>(randomTranslation(rng),randomTranslation(rng),randomTranslation(rng));
    Matrix<RealT,3,3> rot = Quaternion<RealT>::fromEulerAnglesXYZ(rotAngle).toMatrix();

    RealT scale = 0.75;

    std::vector<Point<RealT,3>> transformedPoints;
    transformedPoints.reserve(points.size());
    for(auto p : points) {
      transformedPoints.push_back((rot * p) * scale  + offset);
    }

    //! Fit a rigid transform between the two point sets.
    SECTION("Fit direct parameters.")
    {
      Vector<RealT, 3> fittedTranslation;
      Matrix<RealT, 3, 3> fittedRotation;
      RealT fittedScaling = -1;

      CHECK(fitSimilarity<RealT,3>(
        fittedRotation,
        fittedTranslation,
        fittedScaling,
        transformedPoints,
        points,
        false
                                ));

#if 0
      SPDLOG_INFO("Rotation={} ", rot);
      SPDLOG_INFO("Translation={} ", offset);
      SPDLOG_INFO("Scaling={} ", scale);
      SPDLOG_INFO("Fitted Rotation={} ", fittedRotation);
      SPDLOG_INFO("Fitted Translation={} ", fittedTranslation);
      SPDLOG_INFO("Fitted Scaling={} ", fittedScaling);
#endif
      CHECK(std::abs(fittedScaling - scale) < 0.0001f);
      CHECK((fittedRotation - rot).cwiseAbs().sum() < 0.0001f);
      CHECK((fittedTranslation - offset).cwiseAbs().sum() < 0.0001f);
    }


    SECTION("Fit an affine transform")
    {
      // Check the affine version.

      Affine<RealT, 3> aff;
      CHECK(fitSimilarity(aff, transformedPoints, points));

      for(auto p : points) {
        Point<RealT, 3> affP = aff(p);
        Point<RealT, 3> rotP = (rot * p) * scale + offset;
        CHECK((affP - rotP).cwiseAbs().sum() < 0.0001f);
      }
    }

  }

  TEST_CASE("FitIsometry")
  {
    using RealT = float;

    std::vector<Point<RealT,3>> points;
    points.reserve(16);

    points.push_back(toPoint<RealT>(1,4,6));
    points.push_back(toPoint<RealT>(3,2,9));
    points.push_back(toPoint<RealT>(7,3,3));
    points.push_back(toPoint<RealT>(9,7,2));
    points.push_back(toPoint<RealT>(5,3,2));

    // Generate a random rotation.
    std::mt19937 rng(42);// fixed seed: reproducible runs
    std::uniform_real_distribution<RealT> randomAngle(-std::numbers::pi_v<RealT>,std::numbers::pi_v<RealT>);
    std::uniform_real_distribution<RealT> randomTranslation(-5.0, 5.0);


    Vector<RealT,3> rotAngle = toVector<RealT>(randomAngle(rng),randomAngle(rng),randomAngle(rng));
    Vector<RealT,3> offset = toVector<RealT>(randomTranslation(rng),randomTranslation(rng),randomTranslation(rng));
    Matrix<RealT,3,3> rot = Quaternion<RealT>::fromEulerAnglesXYZ(rotAngle).toMatrix();

    RealT scale = 1.0f;

    std::vector<Point<RealT,3>> transformedPoints;
    transformedPoints.reserve(points.size());
    for(auto p : points) {
      transformedPoints.push_back((rot * p) * scale  + offset);
    }

    //! Fit a rigid transform between the two point sets.
    SECTION("Fit direct parameters.")
    {
      Vector<RealT, 3> fittedTranslation;
      Matrix<RealT, 3, 3> fittedRotation;
      RealT fittedScaling = -1;

      CHECK(fitSimilarity<RealT,3>(
        fittedRotation,
        fittedTranslation,
        fittedScaling,
        transformedPoints,
        points,
        true));

#if 0
      SPDLOG_INFO("Rotation={} ", rot);
      SPDLOG_INFO("Translation={} ", offset);
      SPDLOG_INFO("Scaling={} ", scale);
      SPDLOG_INFO("Fitted Rotation={} ", fittedRotation);
      SPDLOG_INFO("Fitted Translation={} ", fittedTranslation);
      SPDLOG_INFO("Fitted Scaling={} ", fittedScaling);
#endif
      CHECK(std::abs(fittedScaling - scale) < 0.0001f);
      CHECK((fittedRotation - rot).cwiseAbs().sum() < 0.0001f);
      CHECK((fittedTranslation - offset).cwiseAbs().sum() < 0.0001f);
    }


    SECTION("Fit an affine transform")
    {
      // Check the affine version.

      Affine<RealT, 3> aff;
      CHECK(fitIsometry(aff, transformedPoints, points));

      for(auto p : points) {
        Point<RealT, 3> affP = aff(p);
        Point<RealT, 3> rotP = (rot * p) * scale + offset;
        CHECK((affP - rotP).cwiseAbs().sum() < 0.0001f);
      }
    }

  }

  TEST_CASE("Range, Circle and Line2ABC edge cases")
  {
    // mostEmpty() then involving only negative values: max used to stay at the smallest positive float.
    auto r = Range<float, 1>::mostEmpty();
    r.involve(-5.0f);
    r.involve(-3.0f);
    CHECK(r.min() == -5.0f);
    CHECK(r.max() == -3.0f);
    CHECK(Range<float, 1>::largest().contains(-1e30f));

    // Three points on the circle centred (1,2) radius 2. The constructor used to discard its fit.
    Circle<float> c(toPoint<float>(3, 2), toPoint<float>(1, 4), toPoint<float>(-1, 2));
    CHECK(std::abs(c.Centre()[0] - 1.0f) < 1e-5f);
    CHECK(std::abs(c.Centre()[1] - 2.0f) < 1e-5f);
    CHECK(std::abs(c.Radius() - 2.0f) < 1e-5f);
    CHECK(std::abs(c.Angle(c.Value(0.7f)) - 0.7f) < 1e-5f);
    CHECK_THROWS_AS(Circle<float>(toPoint<float>(0, 0), toPoint<float>(1, 1), toPoint<float>(2, 2)), std::invalid_argument);

    // Line through (15,-10) with slope 1 misses the box [10,20]^2; the box edges had the wrong sign.
    Range<float, 2> box({Range<float, 1>(10, 20), Range<float, 1>(10, 20)});
    CHECK_FALSE(intersects(Line2ABC<float>(toPoint<float>(15, -10), toPoint<float>(16, -9)), box));
    CHECK(intersects(Line2ABC<float>(toPoint<float>(15, 15), toPoint<float>(16, 16)), box));
  }

  TEST_CASE("Projection line at infinity and affine detection")
  {
    // A pure translation is affine: nothing maps to infinity.
    Matrix<float, 3, 3> t = Matrix<float, 3, 3>::Identity();
    t(0, 2) = 100;
    t(1, 2) = 100;
    Projection<float, 2> shift(t);
    CHECK(shift.isNearAffine());
    CHECK(shift.atInfinity().normal().norm() == 0.0f);

    // x + 2 = 0 maps to infinity for this one.
    Matrix<float, 3, 3> p = Matrix<float, 3, 3>::Identity();
    p(2, 0) = 1;
    p(2, 2) = 2;
    Projection<float, 2> proj(p);
    CHECK_FALSE(proj.isNearAffine());
    auto inf = proj.atInfinity();
    CHECK(std::abs(inf.residuum(toPoint<float>(-2, 7))) < 1e-6f);
  }

  TEST_CASE("Affine division and isometry fitting")
  {
    Affine<float, 2> a(Matrix<float, 2, 2> {{2, 1}, {0, 1}}, toVector<float>(3, 4));
    Affine<float, 2> b(Matrix<float, 2, 2> {{1, 0}, {1, 2}}, toVector<float>(-1, 2));
    const auto q = a / b;
    const auto pnt = toPoint<float>(2, 1);
    CHECK((q(b(pnt)) - a(pnt)).norm() < 1e-5f);
    const Affine<float, 2> singular(Matrix<float, 2, 2>::Zero(), toVector<float>(0, 0));
    CHECK_THROWS_AS(a / singular, std::domain_error);

    // Points scaled by 2: the isometry must keep unit scale and the translation consistent with it.
    std::vector<Point<float, 2>> from {toPoint<float>(0, 0), toPoint<float>(1, 0), toPoint<float>(0, 1), toPoint<float>(1, 1)};
    std::vector<Point<float, 2>> to;
    for(const auto &f : from)
      to.push_back(toPoint<float>(5, 5) + 2.0f * f);
    Affine<float, 2> iso;
    REQUIRE(fitIsometry(iso, to, from));
    CHECK(std::abs(iso.SRMatrix().determinant() - 1.0f) < 1e-5f);
    // Means: from (0.5,0.5), to (6,6); a unit-scale fit maps one onto the other.
    CHECK((iso(toPoint<float>(0.5f, 0.5f)) - toPoint<float>(6, 6)).norm() < 1e-4f);
  }

  TEST_CASE("Polygon containment and self-intersection on concave shapes")
  {
    // U shape: two prongs joined at the bottom, open at the top between x = 1 and x = 2.
    Polygon<float> u;
    for(auto pt : {toPoint<float>(0, 0), toPoint<float>(3, 0), toPoint<float>(3, 3), toPoint<float>(2, 3), toPoint<float>(2, 1),
                   toPoint<float>(1, 1), toPoint<float>(1, 3), toPoint<float>(0, 3)})
      u.push_back(pt);
    CHECK_FALSE(u.isSelfIntersecting());// a simple concave polygon used to report true
    CHECK(u.contains(toPoint<float>(0.5f, 2.0f)));
    CHECK(u.contains(toPoint<float>(1.5f, 0.5f)));
    CHECK_FALSE(u.contains(toPoint<float>(1.5f, 2.0f)));
    // On the ray along the top edges: outside, then inside a prong.
    CHECK_FALSE(u.contains(toPoint<float>(-0.5f, 3.0f)));
    CHECK_FALSE(u.contains(toPoint<float>(1.5f, 3.0f)));
    CHECK(u.contains(toPoint<float>(0.5f, 3.0f)));// on the boundary

    Polygon<float> bowtie;
    for(auto pt : {toPoint<float>(0, 0), toPoint<float>(2, 2), toPoint<float>(2, 0), toPoint<float>(0, 2)})
      bowtie.push_back(pt);
    CHECK(bowtie.isSelfIntersecting());

    Polygon<float> twoPoints;
    twoPoints.push_back(toPoint<float>(0, 0));
    twoPoints.push_back(toPoint<float>(1, 0));
    CHECK_FALSE(twoPoints.isSelfIntersecting());
  }

  TEST_CASE("Small geometry helpers")
  {
    CHECK(sumOfSqr(3.0f) == 9.0f);
    // Parallel vectors: rounding used to give acos(1.0000001) == NaN.
    const auto v = toVector<float>(0.1f, 0.7f, 0.3f);
    CHECK_FALSE(std::isnan(angle<float, 3>(v, v * 3.0f)));
    // A line along z: ParClosest used to ignore the third dimension (and throw).
    LinePP<float, 3> line(toPoint<float>(0, 0, 0), toPoint<float>(0, 0, 2));
    CHECK(std::abs(line.ParClosest(toPoint<float>(1, 1, 1)) - 0.5f) < 1e-6f);
    // A non-unit axis gives the same rotation as the unit one.
    auto qa = Quaternion<float>::fromAngleAxis(0.6f, toVector<float>(0, 0, 3));
    auto qb = Quaternion<float>::fromAngleAxis(0.6f, toVector<float>(0, 0, 1));
    CHECK((qa.toMatrix() - qb.toMatrix()).norm() < 1e-6f);
  }

  TEST_CASE("affineFromScaleAngleTranslation scales axis i by scale[i]")
  {
    auto a = affineFromScaleAngleTranslation(toVector<float>(3, 1), 0.0f, toVector<float>(0, 0));
    CHECK((a(toPoint<float>(1, 1)) - toPoint<float>(3, 1)).norm() < 1e-6f);
    // Scale, then rotate by 90 degrees: (1,0) -> (3,0) -> (0,3).
    auto b = affineFromScaleAngleTranslation(toVector<float>(3, 1), std::numbers::pi_v<float> / 2, toVector<float>(1, 2));
    CHECK((b(toPoint<float>(1, 0)) - toPoint<float>(1, 5)).norm() < 1e-5f);
  }
}

