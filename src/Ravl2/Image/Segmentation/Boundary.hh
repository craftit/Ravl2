// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Radek Marik"
//! date="26/10/1992"

#pragma once

#include <iostream>
#include <array>
#include <unordered_map>
#include "Ravl2/IndexRange.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Image/Segmentation/Crack.hh"
#include "Ravl2/Image/Array2Sqr2Iter.hh"
#include "Ravl2/Index.hh"
#include "Ravl2/Geometry/Polygon.hh"// toPolygon() returns one

namespace Ravl2
{
  template <typename RealT>
  class Polygon;

  //! @brief Crack code boundary

  //! The class Boundary represents the 4-connected oriented boundary of an
  //! image/array region. If the image is interpreted as an array of pixels in
  //! the form of square tiles, the boundary follows the edges of the tiles.
  //!
  //! If the region has holes in it, or several regions are labelled with the
  //! same label, the object will include all the relevant boundaries. These
  //! can be separated using the <code>OrderEdges()</code> method.

  class Boundary
  {
  public:
    //! Create the boundary from the list of edges with an appropriate orientation.
    //! The 'edgeList' will be a part of boundary.  If orient is true, the object
    //! is on the left of the boundary.
    explicit Boundary(const std::vector<CrackC> &edgeList, BoundaryOrientationT orient = BoundaryOrientationT::INSIDE_LEFT)
        : orientation(orient), mEdges(edgeList)
    {}

    //! Create the boundary from the list of edges with an appropriate orientation.
    //! The 'edgeList' will be a part of boundary.  If orient is true, the object
    //! is on the left of the boundary.
    explicit Boundary(std::vector<CrackC> &&edgeList, BoundaryOrientationT orient = BoundaryOrientationT::INSIDE_LEFT)
        : orientation(orient), mEdges(std::move(edgeList))
    {}

    //! Empty boundary with orientation 'orient'.
    //! @param orient - orientation of the boundary.
    explicit Boundary(BoundaryOrientationT orient)
        : orientation(orient)
    {}

    Boundary() = default;
    Boundary(const Boundary &) = default;
    Boundary(Boundary &&) = default;
    Boundary &operator=(const Boundary &) = default;
    Boundary &operator=(Boundary &&) = default;

    //! Creates an unsorted list of boundary elements (CrackC) from the edges between 'inLabel' pixels and other values

    template <typename ArrayT, typename DataT = typename ArrayT::value_type>
      requires WindowedArray<ArrayT, DataT, 2>
    [[nodiscard]] static Boundary traceBoundary(const ArrayT &emask, DataT inLabel);

    //BoundaryC(const std::vector<DLIterC<CrackC> > & edgeList, bool orient = true);
    //: Creates the boundary from the list of pointers to the elementary edges.
    // If orient is true, the object is on the left of the boundary.

    //! @brief Get the area of the region which is determined by the 'boundary'.
    //! Note: The area of the region can be negative, if it is a 'hole' in
    //! a plane. This can be inverted with the BReverse() method.
    [[nodiscard]] int area() const;

    //! @brief Generate a list of boundaries.
    //! Each item in the list corresponds to a single complete boundary contour.<br>
    //! The edges in each boundary are ordered along the boundary.<br>
    //! The direction of the boundaries is determined by the constructor.<br>
    //! Boundaries that terminate at the edge of the array/image are left open.
    [[nodiscard]] std::vector<Boundary> orderEdges() const;

    //! @brief Return the orientation of the boundary.
    //! @return true: object is on the left side of edges relative to their direction;<br> false: on the right.
    [[nodiscard]] auto Orient() const
    {
      return orientation;
    }

    //! In place invert the boundary.
    void invert()
    {
      orientation = Ravl2::reverse(orientation);
    }

    //! reverse the order of the edges.
    [[nodiscard]] Boundary reverse() const;

    //! reverse the order of the edges.
    Boundary &BReverse();

    //! Get the bounding box around all pixels on the inside edge of the boundary.
    [[nodiscard]] IndexRange<2> boundingBox() const;

    //! Get number of edges in the boundary
    [[nodiscard]] auto size() const
    {
      return mEdges.size();
    }

    //! Check if the boundary is empty.
    [[nodiscard]] bool empty() const
    {
      return mEdges.empty();
    }

    //! Get edges
    [[nodiscard]] const std::vector<CrackC> &edges() const
    {
      return mEdges;
    }

    //! Get Begin iterator
    [[nodiscard]] auto begin() const
    { return mEdges.begin(); }

    //! Get End iterator
    [[nodiscard]] auto end() const
    { return mEdges.end(); }
  private:
    //! Orientation of the boundary.
    BoundaryOrientationT orientation = BoundaryOrientationT::INSIDE_LEFT;

    std::vector<CrackC> mEdges;

    //! Returns the hash table for the boundary; all end points which are only
    //! connected to one other point will have at least one invalid
    //! neighbour (-1, -1).
    [[nodiscard]] std::unordered_map<BoundaryVertex, std::array<BoundaryVertex, 2>> CreateHashtable() const;

    //! Returns a continuous boundary; if the boundary is open, 'orient' will be
    //! ignored and 'firstCrack' must be one of the end points of the boundary.
    [[nodiscard]] static Boundary OrderContinuous(const std::unordered_map<BoundaryVertex, std::array<BoundaryVertex, 2>> &hashtable, const CrackC &firstCrack);

    //! Returns the endpoints of the boundary, i.e. if the boundary is closed,
    //! the list will be empty.
    [[nodiscard]] static std::vector<BoundaryVertex> findEndpoints(const std::unordered_map<BoundaryVertex, std::array<BoundaryVertex, 2>> &hashtable);
  };

  //! Write out the boundary to a stream.
  std::ostream &operator<<(std::ostream &os, const Boundary &bnd);

  //! Creates a boundary which connects both boundary vertexes.
  [[maybe_unused]] Boundary line2Boundary(const BoundaryVertex &startVertex, const BoundaryVertex &endVertex);

  //! @brief Creates a boundary around the rectangle.
  //! @param rect - the rectangle defining the boundary.
  //! @param type - the orientation of the boundary, this doesn't change the order of the points.
  //! @return the boundary.
  [[nodiscard]] Boundary toBoundary(IndexRange<2> rect, BoundaryOrientationT type = BoundaryOrientationT::INSIDE_LEFT);

  template <typename ArrayT, typename DataT>
    requires WindowedArray<ArrayT, DataT, 2>
  Boundary Boundary::traceBoundary(const ArrayT &emask, DataT inLabel)
  {
    // Pixels outside the mask count as outside the region, so a region touching the mask's edge gets a closed
    // boundary. (Only 2x2 windows inside the mask were visited, so cracks on the mask's own edges were never made
    // and an unpadded mask gave an open or empty boundary; masks under 3x3 were refused.)
    std::vector<CrackC> mEdges;
    const auto range = emask.range();
    if(range.empty())
      return {};
    auto inside = [&emask, &range, &inLabel](int r, int c) {
      return range.contains(toIndex(r, c)) && emask[toIndex(r, c)] == inLabel;
    };
    auto const reserveSize = static_cast<std::size_t>((range.range(0).size() + range.range(1).size()) * 3);
    mEdges.reserve(reserveSize);
    // Every 2x2 window whose bottom-right pixel is in the mask or one past its bottom or right edge.
    for(int r = range.min(0); r <= range.max(0) + 1; ++r) {
      for(int c = range.min(1); c <= range.max(1) + 1; ++c) {
        const Index<2> br = toIndex(r, c);
        const bool inBR = inside(r, c);
        const bool inTR = inside(r - 1, c);
        const bool inBL = inside(r, c - 1);
        if(inBR) {
          // TL       TR(0)
          //          <-
          // BL(0) \/ BR(1)
          if(!inTR)
            mEdges.emplace_back(br + toIndex(0, 1), CrackCodeT::CR_LEFT);
          if(!inBL)
            mEdges.emplace_back(br, CrackCodeT::CR_DOWN);
        } else {
          // TL       TR(1)
          //           ->
          // BL(1) /\ BR(0)
          if(inTR)
            mEdges.emplace_back(br, CrackCodeT::CR_RIGHT);
          if(inBL)
            mEdges.emplace_back(br + toIndex(1, 0), CrackCodeT::CR_UP);
        }
      }
    }
    return Boundary(std::move(mEdges), BoundaryOrientationT::INSIDE_LEFT);
  }

  //! @brief Convert a boundary to a polygon.
  //! This assumes 'bnd' is a single ordered boundary (See BoundryC::OrderEdges();).
  //! Straight edges are compressed into a single segment. The points are the pixels' corners as image positions, i.e.
  //! boundary vertices less half a pixel (see BoundaryVertex).

  template <typename RealT>
  Polygon<RealT> toPolygon(const Boundary &bnd)
  {
    Polygon<RealT> polygon;

    auto et = bnd.edges().begin();
    auto endAt = bnd.edges().end();
    if(et == endAt) {
      return polygon;
    }
    auto const halfPixelOffset = toPoint<RealT>(-0.5, -0.5);
    polygon.push_back(toPoint<RealT>(et->vertexBegin()) + halfPixelOffset);
    auto lastCode = et->code();
    for(++et; et != endAt; ++et) {
      if(et->code() == lastCode)
        continue;
      lastCode = et->code();
      polygon.push_back(toPoint<RealT>(et->vertexBegin()) + halfPixelOffset);
    }
    return polygon;
  }

  //! @brief Convex hull of a boundary, as a polygon through its pixel corners (like toPolygon()).
  //! 'bnd' must be a single ordered boundary. (Replaces Boundary::ConvexHull(), which was declared but never
  //! implemented, so calls failed to link.)
  template <typename RealT = float>
  [[nodiscard]] Polygon<RealT> convexHull(const Boundary &bnd)
  {
    const Polygon<RealT> outline = toPolygon<RealT>(bnd);
    std::vector<Point<RealT, 2>> points(outline.begin(), outline.end());
    return ConvexHull<RealT>(std::move(points));
  }

}// namespace Ravl2

namespace fmt
{
  template <>
  struct formatter<Ravl2::Boundary> : ostream_formatter {
  };
}// namespace fmt
