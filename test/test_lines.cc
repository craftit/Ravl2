// This file is part of RAVL, Recognition And Vision Library 
// Copyright (C) 2001, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.Math.Geometry.2D"
//! author="Charles Galambos"

#include <numbers>
#include <random>
#include "Ravl2/Catch2checks.hh"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cereal/archives/json.hpp>
#include <spdlog/spdlog.h>

#include "Ravl2/Geometry/Line2Iter.hh"
#include "Ravl2/Math.hh"
#include "Ravl2/Geometry/Line2ABC.hh"
#include "Ravl2/Geometry/LinePP.hh"
#include "Ravl2/Geometry/LinePV.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Geometry/FitLine.hh"


#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{
  TEST_CASE("Line2dIter")
  {
    using RealT = float;
    Index<2> start(0, 0);
    Index<2> end(10, 5);
    auto rng = IndexRange<2>(start,start).expand(11);

    int c = 0;
    for (Line2IterC it(start, end); it.valid() && c < 20; it++, c++) {
      CHECK(rng.contains(it.Data()));
    }
    CHECK (c <= 19);
    RealT x = 0;
    RealT step = 0.1f;
    int countTo = intRound((std::numbers::pi_v<RealT> * 2) / step);
    for (int i = 0; i < countTo; ++i) {
      end = Index<2>(intRound(std::sin(x) * 10.0f), intRound(std::cos(x) * 10.0f));
      c = 0;
      for (Line2IterC it(start, end); it.valid() && c < 20; it++, c++) {
        CHECK(rng.contains(it.Data()));
      }
      CHECK (c <= 11);
      x += step;
    }

    rng = IndexRange<2>(start,start).expand(20);

    Line2PP<RealT> line(toPoint<RealT>(0.3, 0.7), toPoint<RealT>(10.3, 15.7));
    c = 0;
    for (Line2IterC it(line);it.valid() && c < 20; it++, c++) {
      CHECK(rng.contains(it.Data()));
    }
    CHECK (c <= 16);
  }


  TEST_CASE("LinePP")
  {
    using RealT = float;

    SECTION("Creation")
    {
      Line2PP<RealT> line1(toPoint<RealT>(0, 0), toPoint<RealT>(1, 1));
      CHECK(line1.P1() == toPoint<RealT>(0, 0));
      CHECK(line1.P2() == toPoint<RealT>(1, 1));
      Line2PP<RealT> line2 = Line2PP<RealT>::fromPoints(toPoint<RealT>(0, 0), toPoint<RealT>(1, 1));
      CHECK(line2.P1() == toPoint<RealT>(0, 0));
      CHECK(line2.P2() == toPoint<RealT>(1, 1));
      Line2PP<RealT> line3 = Line2PP<RealT>::fromStartAndDirection(toPoint<RealT>(0, 0), toVector<RealT>(1, 1));
      CHECK(line3.P1() == toPoint<RealT>(0, 0));
      CHECK(line3.P2() == toPoint<RealT>(1, 1));
      auto line4 = toLine(toPoint<RealT>(0, 0), toPoint<RealT>(1, 1));
      CHECK(line4.P1() == toPoint<RealT>(0, 0));
      CHECK(line4.P2() == toPoint<RealT>(1, 1));
    }

    SECTION("Orientation and intersection")
    {
      Line2PP line1(toPoint<RealT>(0, 0), toPoint<RealT>(1, 1));
      CHECK(line1.IsPointToRight(toPoint<RealT>(1, 0)));
      CHECK_FALSE(line1.IsPointToRight(toPoint<RealT>(0, 1)));

      Line2PP line2(toPoint<RealT>(0, 1), toPoint<RealT>(1, 0));
      CHECK(line2.IsPointToRight(toPoint<RealT>(0, 0)));
      CHECK_FALSE(line2.IsPointToRight(toPoint<RealT>(1, 1)));

      RealT cres;
      CHECK(line1.IntersectRow(0.5f, cres));
      CHECK_FALSE(std::abs(cres - 0.5f) > 0.000001f);

      CHECK(line2.IntersectRow(0.5f, cres));
      CHECK_FALSE(std::abs(cres - 0.5f) > 0.000001f);

      CHECK(line2.IntersectRow(0.2f, cres));
      CHECK_FALSE(std::abs(cres - 0.8f) > 0.000001f);

      RealT val = line2.ParIntersection(line1);
      CHECK(std::abs(val - 0.5f) < 0.0001f);

      auto pnt = line2.innerIntersection(line1);
      CHECK(pnt.has_value());
      CHECK(squaredEuclidDistance<RealT,2>(pnt.value(),toPoint<RealT>(0.5, 0.5)) < 0.0001f);

      // check that exception gets thrown for zero-length line
      Line2PP line3(toPoint<RealT>(0, 0), toPoint<RealT>(0, 0));
      RealT d = 0;
      CHECK_THROWS(d = line3.DistanceWithin(toPoint<RealT>(1, 1)));
      CHECK(d == 0);


    }
    SECTION("Clipping")
    {
      Range<float,2> rng({{0,15},{10,25}});
      Point<RealT,2> pnt0 = toPoint<RealT>(0,0);
      Point<RealT,2> pnt1 = toPoint<RealT>(5,15);
      Point<RealT,2> pnt2 = toPoint<RealT>(10,20);
      Point<RealT,2> pnt3 = toPoint<RealT>(35,30);
      Point<RealT,2> pnt4 = toPoint<RealT>(40,45);
      Point<RealT,2> pnt5 = toPoint<RealT>(5,30);
      Point<RealT,2> pnt6 = toPoint<RealT>(7.5,25);

      // This line shouldn't be clipped.
      Line2PP l1(pnt1,pnt2);
      CHECK(l1.clipBy(rng));
      CHECK_FALSE(sumOfSqr(pnt1 - l1.P1()) > 0.00001f);
      CHECK_FALSE(sumOfSqr(pnt2 - l1.P2()) > 0.00001f);

      // Should clip point 0.
      Line2PP l2(pnt0,pnt2);
      CHECK(l2.clipBy(rng));
      CHECK_FALSE(sumOfSqr(pnt0 - l2.P1()) < 0.00001f);
      CHECK_FALSE(sumOfSqr(pnt2 - l2.P2()) > 0.00001f);
      CHECK(rng.contains(l2.P1()));

      // Should clip point 1.
      Line2PP l3(pnt1,pnt3);
      CHECK(l3.clipBy(rng));
      CHECK_FALSE(sumOfSqr(pnt1 - l3.P1()) > 0.00001f);
      CHECK_FALSE(sumOfSqr(pnt3 - l3.P2()) < 0.00001f);
      CHECK(rng.contains(l3.P2()));

      // Line entirely outside region.
      Line2PP l4(pnt3,pnt4);
      CHECK_FALSE(l4.clipBy(rng));

      Range<float,2> rng2({{0.51f,239.49f},{0.51f,239.49f}});
      Line2PP l5(toPoint<RealT>(1.5,0.5),toPoint<RealT>(1.5,720.5));
      CHECK(l5.clipBy(rng2));
      CHECK(rng2.contains(l5.P1()));
      CHECK(rng2.contains(l5.P2()));

      // Test for bug now corrected - should clip point 2
      Line2PP l6(pnt2,pnt5);
      CHECK(l6.clipBy(rng));
      CHECK_FALSE((pnt6 - l6.P2()).norm() > 0.00001f);
    }

  }

  TEST_CASE("LineABC")
  {
    auto p1 = toPoint<float>(10, 2);
    auto p2 = toPoint<float>(20, 0);
    auto p3 = toPoint<float>(30, 0);
    auto p4 = toPoint<float>(40, 0);


    SECTION("Construct from points")
    {
      Line2ABC<float> line(p1, p4);
      CHECK(line.distance(p1) < 0.00001f);
      CHECK(line.distance(p2) > line.distance(p3));
      CHECK(line.distance(p4) < 0.00001f);

      Vector<float,2> dir = p4 - p1;
      auto line2 = Line2ABC<float>::fromDirection(p1, dir);
      CHECK(line2.distance(p1) < 0.00001f);
      CHECK(line2.distance(p2) > line2.distance(p3));
      CHECK(line2.distance(p4) < 0.00001f);
      auto line3 = Line2ABC<float>::fromNormal(perpendicular(dir), p1);
      CHECK(line3.distance(p1) < 0.00001f);
      CHECK(line3.distance(p2) > line2.distance(p3));
      CHECK(line3.distance(p4) < 0.00001f);
    }

    SECTION("makeUnitNormal")
    {
      auto line2 = Line2ABC<float>::fromPoints(p1, p4);

      CHECK(std::abs(line2.unitNormal().norm() - 1) < 0.00001f);
      line2.makeUnitNormal();
      CHECK(std::abs((line2.normal().norm()) - 1) < 0.00001f);
      CHECK(std::abs(line2.distance(p1)) < 0.00001f);
      CHECK(std::abs(line2.distance(p4)) < 0.00001f);
    }

    SECTION("isParallel")
    {
      auto line1 = Line2ABC<float>::fromPoints(p1, p4);
      auto line2 = Line2ABC<float>::fromPoints(p2, p3);
      auto line3 = Line2ABC<float>::fromPoints(p3, p4);
      CHECK(!line1.isParallel(line2));
      CHECK(line2.isParallel(line3));
    }
  }

  TEST_CASE("Fit LineABC")
  {
    using RealT = float;
    std::vector<Point<RealT,2>> points;
    points.reserve(10);
    RealT twoPi = std::numbers::pi_v<RealT> * 2;

    //std::random_device dev;
    std::mt19937 rng(42);// fixed seed: reproducible runs
    std::uniform_real_distribution<RealT> random50(-50.0, 50.0);
    std::normal_distribution<RealT> randomGauss(0.0, 1.0);

    RealT a = 0;
    RealT step = (twoPi/100);
    const auto iterCount = size_t(intRound(twoPi / step));
    for(size_t j = 0;j < iterCount;++j) {
      points.clear();
      RealT offx = random50(rng);
      RealT offy = random50(rng);
      RealT dx = std::cos(a) * 50;
      RealT dy = std::sin(a) * 50;
      //cerr << "Dx=" << dx << " Dy=" << dy << "\n";
      for(unsigned i = 0;i <10;++i)
        points.push_back(toPoint<RealT>(RealT(i) * dx + offx + randomGauss(rng), RealT(i) * dy + offy + randomGauss(rng)));

      Line2ABC<RealT> line;
      auto res = fit(line, points);
      REQUIRE(res.has_value());
      CHECK(*res >= 0);
      CHECK(*res < 5);
      //cerr << "Line=" << line << " Res=" << res <<"\n";
      for(unsigned i = 0;i < points.size();++i) {
        RealT dist = line.distance(points[i]);
        Point<RealT,2> at = line.projection(points[i]);
        RealT sep = euclidDistance(at, points[i]);
        CHECK(std::abs(sep - dist) < 0.0001f);
        //cerr << "Dist=" << dist << "\n";
        CHECK(dist < 5);
      }
      a += step;
    }
  }

  TEST_CASE("Fit LineABC far from the origin and degenerate input")
  {
    using RealT = float;
    // A vertical line at x = 1e5: the raw-moment fit lost every digit here.
    std::vector<Point<RealT,2>> points;
    for(int i = 0; i < 10; ++i)
      points.push_back(toPoint<RealT>(1e5f + ((i % 2) ? 0.01f : -0.01f), RealT(i)));
    Line2ABC<RealT> line;
    auto res = fit(line, points);
    REQUIRE(res.has_value());
    CHECK(*res < 0.02f);
    for(const auto &p : points)
      CHECK(line.distance(p) < 0.02f);

    std::vector<Point<RealT,2>> same(5, toPoint<RealT>(3, 4));
    CHECK_FALSE(fit(line, same).has_value());
    CHECK_FALSE(fit(line, std::vector<Point<RealT,2>> {toPoint<RealT>(1, 1)}).has_value());
  }

  TEST_CASE("Line2ABC Construction")
  {
    Vector2d const p1({0, 0});
    Vector2d const p2({2, 0});
    Vector2d const p3({6, 3});
    { std::array<Line2ABC<double>,4> l =
      {
        Line2ABC<double>::fromPoints(p1, p2),
        Line2ABC<double>::fromNormal(Vector2d({0, 1}), p2),
        Line2ABC<double>::fromDirection(p1, Vector2d({1, 0})),
        Line2ABC<double> (0, 1, 0)
      };
      for(size_t i = 0; i < 4; ++i) {
        //	SPDLOG_INFO("Line {} : {} {} {} ", i, l[i].A(), l[i].B(), l[i].C());
        //	SPDLOG_INFO("Line {} : Normal= {} {}  ", i, l[i].UnitNormal()(0), l[i].UnitNormal()(1));
        CHECK(isNearZero(euclidDistance(l[i].unitNormal(),Vector2d({0, 1})),0.001));
        CHECK_THAT(l[i].signedDistance(p3), Catch::Matchers::WithinRel(3.0,0.001));
        CHECK(isNearZero(euclidDistance(l[i].projection(p3),Vector2d({6, 0})),0.001));
      }
    }
  }

  TEST_CASE("A 2D line's distance is the same either side")
  {
    auto line = LinePV<float, 2>::fromPoints(toPoint<float>(0, 0), toPoint<float>(10, 0));
    CHECK(line.distance(toPoint<float>(5, 3)) == 3.0f);
    CHECK(line.distance(toPoint<float>(5, -3)) == 3.0f);
  }
}
