// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2004, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Charles Galambos"

#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>
#include "Ravl2/Geometry/Ellipse.hh"
#include "Ravl2/Image/DrawPolygon.hh"

namespace Ravl2
{
  namespace detail
  {
    //! An ellipse as a polygon whose edges are within 0.1 pixels of it. The number of points is a multiple of 4, so
    //! the polygon is symmetric about the centre and both axes.
    template <typename RealT>
    Polygon<RealT> ellipsePolygon(const Ellipse<RealT> &ellipse, RealT major)
    {
      // An edge spanning angle 'a' is at most major * (1 - cos(a / 2)) from the curve.
      const RealT halfStep = std::acos(std::max(RealT(0), 1 - RealT(0.1) / major));
      const int points = 4 * std::max(2, intCeil(std::numbers::pi_v<RealT> / (4 * halfStep)));
      Polygon<RealT> poly;
      poly.reserve(size_t(points));
      for(int i = 0; i < points; ++i)
        poly.push_back(ellipse.point(RealT(i) * 2 * std::numbers::pi_v<RealT> / RealT(points)));
      return poly;
    }
  }// namespace detail

  //! @brief Draw the outline of an ellipse.
  //! @param  image - Image to draw into.
  //! @param  value - Value to draw.
  //! @param  ellipse - Ellipse to draw, with pixel centres at whole numbers.
  //! The ellipse is drawn as a polygon. One with axes (radii) adding up to less than 3 pixels is drawn as a single pixel.

  template <class DataT, typename RealT>
  void DrawEllipse(Array<DataT, 2> &image, const DataT &value, const Ellipse<RealT> &ellipse)
  {
    const auto [major, minor] = ellipse.size();
    if((major + minor) < 3) {// Very small ?
      const auto at = toIndex<2>(ellipse.centre());
      if(image.range().contains(at))
        image[at] = value;
      return;
    }
    DrawPolygon(image, value, detail::ellipsePolygon(ellipse, major));
  }

  //! @brief Draw a filled ellipse.
  //! @param  image - Image to draw into.
  //! @param  value - Value to draw.
  //! @param  ellipse - Ellipse to draw, with pixel centres at whole numbers.
  //! The ellipse is drawn as a polygon. One with axes (radii) adding up to less than 3 pixels is drawn as a single pixel.

  template <class DataT, typename RealT>
  void DrawFilledEllipse(Array<DataT, 2> &image, const DataT &value, const Ellipse<RealT> &ellipse)
  {
    const auto [major, minor] = ellipse.size();
    if((major + minor) < 3) {// Very small ?
      const auto at = toIndex<2>(ellipse.centre());
      if(image.range().contains(at))
        image[at] = value;
      return;
    }
    DrawFilledPolygon(image, value, detail::ellipsePolygon(ellipse, major));
  }

}// namespace Ravl2
