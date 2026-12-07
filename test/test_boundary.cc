// This file is part of RAVL, Recognition And Vision Library 
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Radek Marik and Charles Galambos"

#include <cmath>
#include <functional>
#include <vector>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Image/Segmentation/CrackCode.hh"
#include "Ravl2/Image/Segmentation/Crack.hh"
#include "Ravl2/Image/Segmentation/Boundary.hh"
#include "Ravl2/Image/Segmentation/BoundaryMoments.hh"
#include "Ravl2/Geometry/Moments2.hh"
#include "Ravl2/Array.hh"

#define DODEBUG	0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{
  TEST_CASE("CrackCode following")
  {

    CrackCode xcc(CrackCodeT::CR_UP);
    CrackCode ycc(CrackCodeT::CR_RIGHT);
    RelativeCrackCodeT rcc = xcc.relative(ycc);
    EXPECT_EQ(rcc, RelativeCrackCodeT::CR_TO_RIGHT);

    for(int i = 0;i < 4;i++) {
      CrackCode cc(i);
      int ip = i + 1;
      if(ip >= 4)
        ip -= 4;
      rcc = cc.relative(cc);
      EXPECT_EQ(rcc, RelativeCrackCodeT::CR_AHEAD);
      CrackCode ipcc(ip);
      rcc = cc.relative(ipcc);
      //std::cerr <<"CodeLeft=" << (int)rcc << "\n";
      EXPECT_EQ(rcc,RelativeCrackCodeT::CR_TO_LEFT);
      rcc = ipcc.relative(cc);
      //std::cerr <<"CodeRight=" << (int)rcc << "\n";
      EXPECT_EQ(rcc,RelativeCrackCodeT::CR_TO_RIGHT);

      int ipp = i + 2;
      if(ipp >= 4)
        ipp -= 4;;
      CrackCode ippcc(ipp);
      rcc = ippcc.relative(cc);
      EXPECT_EQ(rcc,RelativeCrackCodeT::CR_BACK);
      rcc = cc.relative(ippcc);
      EXPECT_EQ(rcc,RelativeCrackCodeT::CR_BACK);
    }
  }

  TEST_CASE("CrackCode relative directions")
  {

    Index<2> start(5,6);
    CrackC edge(start,CrackCodeT::CR_DOWN);
    Index<2> at = edge.rightPixel();
    ONDEBUG(std::cerr <<"iAt=" << at << " Start=" << start << "\n");
    EXPECT_EQ(at, (start + Index<2>(0,-1)));
    EXPECT_EQ(start, edge.leftPixel());
    // Go around a pixel clockwise.
    for(int i = 0;i < 5;i++) {
      edge.vertexBegin() = edge.vertexEnd();
      edge.turnClock();
      ONDEBUG(std::cerr << "At=" << edge.rightPixel() << " code:" << edge.Code() << "\n");
      EXPECT_NE(at, edge.leftPixel());
    }
    // Go around a pixel counter clockwise.
    edge = CrackC(start,CrackCodeT::CR_DOWN);
    at = edge.leftPixel();
    EXPECT_EQ(at,start)
    ONDEBUG(std::cerr <<"iAt=" << at << "\n");
    for(int i = 0;i < 5;i++) {
      edge.vertexBegin() = edge.vertexEnd();
      edge.turnCClock();
      ONDEBUG(std::cerr << "At=" << edge.leftPixel() << " code:" << edge.Code() << "\n");
      EXPECT_EQ(at, edge.leftPixel());
    }
    //                               DOWN          RIGHT              UP                LEFT               None
    Index<2> offsets[5] = { Index<2>(0,-1),Index<2>(1,0),Index<2>(0,1),Index<2>(-1,0),Index<2>(0,0) };
    for(int i = 0;i < 5;i++) {
      edge = CrackC::fromPixel(start, CrackCode(i));
      //std::cerr <<" " << i << " RPixel=" << edge.RPixel() << "\n";
      EXPECT_EQ(edge.leftPixel(), start);
      EXPECT_EQ(edge.rightPixel(), (start + offsets[i]));
    }
  }


  TEST_CASE("CrackCode properties")
  {

    SECTION("Bounding box and areas")
    {
      IndexRange<2> rect(IndexRange<1>({1, 3}), IndexRange<1>({2, 4}));
      Boundary bnd = toBoundary(rect, BoundaryOrientationT::INSIDE_LEFT);
      //SPDLOG_INFO("Rect: {}  Bounds:{} ", rect, bnd);

      // Check the edges are closed and ordered
      {
        auto prevCode = bnd.edges().back();
        for(auto it : bnd.edges()) {
          //SPDLOG_INFO("Crack: {} ", it);
          CHECK(crackStep(prevCode.at(), prevCode.crackCode()) == it.at());
          prevCode = it;
        }
      }

      //cout << "Bounds:\n " << bnd << "\n";
      CHECK(bnd.size() == 12);
      ONDEBUG(std::cout << "Area=" << bnd.area() << "\n");
      CHECK(bnd.area() == rect.area());
      IndexRange<2> tmpbb = bnd.boundingBox();
      EXPECT_EQ(tmpbb, rect);
      bnd.BReverse();
      EXPECT_EQ(tmpbb, bnd.boundingBox());
      EXPECT_EQ(bnd.area(), rect.area());
      bnd.invert();
      ONDEBUG(cout << "RArea=" << bnd.area() << "\n");
      CHECK(-bnd.area() == rect.area());

      IndexRange<2> bb = bnd.boundingBox();
      ONDEBUG(std::cerr << "Bounding box=" << bb << " Inv=" << tmpbb << "\n");
      CHECK(bb == rect.expand(1));
    }
    SECTION("Edge mid point")
    {
      for(int i =0;i < 5;i++) {
        BoundaryVertex start({5, 5});
        CrackC edge(start, CrackCode(i));
        Point<float,2> m1 = ((toPoint<float>(edge.rightPixel()) + toPoint<float>(edge.leftPixel())) * 0.5f) + Point<float,2>({0.5, 0.5});
        CHECK(isNearZero<float>(euclidDistance(m1,edge.midPoint<float>()),1e-5f));
      }
    }
    SECTION("Tracing a labeled region")
    {
      using PixelT = int;
      Array<PixelT,2> img({10,10}, 99);

      // Setup a square in the middle of the image.
      auto rng = img.range().shrink(2);
      Ravl2::fill(clip(img,rng),10);
      SPDLOG_TRACE("Image: {}", img);

      auto bounds = Boundary::traceBoundary(img, 10);

      for(auto it : bounds.edges()) {
        //SPDLOG_INFO("Edge: {}  Left:{} ", it,it.LPixel());
        CHECK(img[it.leftPixel()] == 10);
        CHECK(img[it.rightPixel()] != 10);
      }

      //SPDLOG_INFO("Bounds Lengths: {}  ({})", bounds.size(), size_t((rng.range(0).size() + rng.range(1).size()) * 2));
      //SPDLOG_INFO("Bounds: {} ", bounds);

      // Check the boundary is the same as the image.
      CHECK(bounds.size() == size_t((rng.range(0).size() + rng.range(1).size()) * 2));
      CHECK(bounds.area() == rng.area());
    }
  }


  TEST_CASE("Boundary order edges")
  {

    {
      Array<int, 2> emask({5, 5}, 0);

      emask[1][1] = 1;
      emask[1][2] = 1;
      emask[1][3] = 1;
      emask[2][2] = 1;
      emask[2][1] = 1;
      emask[3][1] = 1;
      emask[2][3] = 1;
      emask[3][2] = 1;

      //SPDLOG_INFO("Mask: {}", emask);

      Boundary bnds = Boundary::traceBoundary(emask, 1);
      CHECK(bnds.area() == 8);
      CHECK(bnds.edges().size() == 12);
      auto lst = bnds.orderEdges();

      CHECK(lst.size() == 1);
      CHECK(lst.front().size() == 12);
    }
#if 1
    {
      Array<int, 2> emask({5, 5}, 0);

      emask[1][1] = 1;
      emask[1][2] = 1;
      emask[1][3] = 1;
      emask[2][1] = 1;
      emask[3][1] = 1;
      emask[2][3] = 1;
      emask[3][2] = 1;

      //SPDLOG_INFO("Mask 1: {}", emask);

      Boundary bnds = Boundary::traceBoundary(emask, 1);
      CHECK(bnds.edges().size() == 16);
      auto lst = bnds.orderEdges();

      CHECK(lst.size() == 2);
      CHECK((lst.front().size() + lst.back().size()) == 16);
    }

{
  // Check it's not a fluke, try a different orientation.
  Array<int, 2> emask({5, 5}, 0);

  emask[1][2] = 1;
  emask[1][3] = 1;
  emask[2][1] = 1;
  emask[3][1] = 1;
  emask[2][3] = 1;
  emask[3][2] = 1;
  emask[3][3] = 1;

  //SPDLOG_INFO("Mask 2: {}", emask);

  Boundary bnds2 = Boundary::traceBoundary(emask, 1);
  auto lst = bnds2.orderEdges();
  CHECK(lst.size() == 2);
  CHECK((lst.front().size() + lst.back().size()) == 16);
}

{
  std::vector<CrackC> bnds3;
  bnds3.push_back(CrackC(BoundaryVertex(2, 2), CrackCodeT::CR_RIGHT));
  bnds3.push_back(CrackC(BoundaryVertex(2, 3), CrackCodeT::CR_DOWN));
  bnds3.push_back(CrackC(BoundaryVertex(3, 3), CrackCodeT::CR_LEFT));
  auto lst = Boundary(bnds3).orderEdges();
  REQUIRE(lst.size() == 1);
  CHECK(lst.front().size() == 3);
}

{
  std::vector<CrackC> bnds4;
  bnds4.push_back(CrackC(BoundaryVertex(2, 2), CrackCodeT::CR_RIGHT));
  //bnds4.push_back(CrackC(BoundaryVertex(2,3),0));
  bnds4.push_back(CrackC(BoundaryVertex(3, 3), CrackCodeT::CR_LEFT));
  bnds4.push_back(CrackC(BoundaryVertex(3, 2), CrackCodeT::CR_UP));
  auto lst = Boundary(bnds4).orderEdges();
  REQUIRE(lst.size() == 1);
  CHECK(lst.front().size() == 3);
}
#endif

  }


  TEST_CASE("Boundary mean and covariance are those of the region's pixels")
  {
    // A disc, an asymmetric region and one with a hole, at positive and negative coordinates.
    const auto disc = [](int r, int c) { return r * r + c * c <= 64; };
    const auto lShape = [](int r, int c) { return r >= -8 && r <= 9 && c >= -7 && (c <= -4 || (r >= 6 && c <= 10)); };
    const auto holed = [](int r, int c) { return r >= -9 && r <= 8 && c >= -10 && c <= 9 && !(r >= -6 && r <= -2 && c >= 1 && c <= 7); };
    const std::vector<std::function<bool(int, int)>> shapes {disc, lShape, holed};
    for(const auto &at : {toIndex(64, 60), toIndex(-40, 25)}) {
      for(std::size_t shape = 0; shape < shapes.size(); ++shape) {
        CAPTURE(at[0], at[1], shape);
        Array<int, 2> mask(IndexRange<2>({{at[0] - 15, at[0] + 15}, {at[1] - 15, at[1] + 15}}), 0);
        double n = 0;
        Vector<double, 2> sum = Vector<double, 2>::Zero();
        Matrix<double, 2, 2> sum2 = Matrix<double, 2, 2>::Zero();
        for(int r = -15; r <= 15; ++r)
          for(int c = -15; c <= 15; ++c)
            if(shapes[shape](r, c)) {
              mask[at[0] + r][at[1] + c] = 1;
              const Vector<double, 2> p = toVector<double>(at[0] + r, at[1] + c);
              n += 1;
              sum += p;
              sum2 += p * p.transpose();
            }
        const Vector<double, 2> expectedMean = sum / n;
        const Matrix<double, 2, 2> expectedCovariance = sum2 / n - expectedMean * expectedMean.transpose();

        const Boundary boundary = Boundary::traceBoundary(mask, 1);
        const auto [area, mean, covariance] = meanCovariance<double>(boundary);
        CHECK(std::abs(area - n) < 1e-9);
        CHECK((mean - expectedMean).norm() < 1e-9);
        CHECK((covariance - expectedCovariance).norm() < 1e-6);
        if(shape != 2) {// One outline: its polygon has the same centre
          const auto outlines = boundary.orderEdges();// traceBoundary()'s edges are in raster order
          REQUIRE(outlines.size() == 1);
          CHECK((toPolygon<double>(outlines.front()).centroid() - mean).norm() < 1e-6);
        }
      }
    }
  }

  TEST_CASE("Boundary Moments")
  {

    {
      Array<int, 2> emask({5, 5}, 0);
      emask[1][1] = 1;

      Boundary bnds = Boundary::traceBoundary(emask, 1);

      //SPDLOG_INFO("Boundary 1: {} ", bnds);

      Moments2<int> momentsSimple;
      for(auto at : emask.range()) {
        if(emask[at] == 1) {
          momentsSimple.addPixel(at);
        }
      }

      auto moments = moments2<int>(bnds);
      //SPDLOG_INFO("1 Simple: {}  Moments: {}  ", momentsSimple, moments);

      CHECK(momentsSimple == moments);
    }

    {
      Array<int, 2> emask({5, 5}, 0);
      emask[1][2] = 1;

      Boundary bnds = Boundary::traceBoundary(emask, 1);

      Moments2<int> momentsSimple;
      for(auto at : emask.range()) {
        if(emask[at] == 1) {
          momentsSimple.addPixel(at);
        }
      }

      auto moments = moments2<int>(bnds);
      //SPDLOG_INFO("1a Simple: {}  Moments: {}  ", momentsSimple, moments);

      CHECK(momentsSimple == moments);
    }

    {
      Array<int, 2> emask({5, 5}, 0);
      emask[2][1] = 1;

      Boundary bnds = Boundary::traceBoundary(emask, 1);

      Moments2<int> momentsSimple;
      for(auto at : emask.range()) {
        if(emask[at] == 1) {
          momentsSimple.addPixel(at);
        }
      }

      auto moments = moments2<int>(bnds);
      //SPDLOG_INFO("1b Simple: {}  Moments: {}  ", momentsSimple, moments);
      CHECK(momentsSimple == moments);

    }

    {
      Array<int, 2> emask({5, 5}, 0);

      emask[1][1] = 1;
      emask[1][2] = 1;
      emask[1][3] = 1;
      emask[2][1] = 1;
      emask[3][1] = 1;
      emask[2][3] = 1;
      emask[3][2] = 1;

      //SPDLOG_INFO("Mask 1: {}", emask);

      Boundary bnds = Boundary::traceBoundary(emask, 1);

      // Compute the moments
      Moments2<int> momentsSimple;
      for(auto at : emask.range()) {
        if(emask[at] == 1) {
          momentsSimple.addPixel(at);
        }
      }

      auto moments = moments2<int>(bnds);
      //SPDLOG_INFO("2 Simple: {}  Moments: {}  ", momentsSimple, moments);
      CHECK(momentsSimple == moments);
    }

    {
      Array<int, 2> emask({5, 5}, 0);

      emask[1][1] = 1;
      emask[1][2] = 1;
      emask[1][3] = 1;
      emask[2][1] = 1;
      emask[2][2] = 1;

      //SPDLOG_INFO("Mask 3: {}", emask);

      Boundary bnds = Boundary::traceBoundary(emask, 1);

      // Compute the moments
      Moments2<int> momentsSimple;
      for(auto at : emask.range()) {
        if(emask[at] == 1) {
          momentsSimple.addPixel(at);
        }
      }

      auto moments = moments2<int>(bnds);
      //SPDLOG_INFO("3 Simple: {}  Moments: {}  ", momentsSimple, moments);
      CHECK(momentsSimple == moments);
    }

  }
}
