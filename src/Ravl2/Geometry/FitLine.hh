//
// Created by charles on 11/08/24.
//

#pragma once

#include "Ravl2/Geometry/Line2ABC.hh"
#include <cmath>
#include <limits>
#include <optional>

namespace Ravl2
{
  //! @brief Fit a line to a set of 2D points by total least squares (minimising perpendicular distances).
  //! The points are centred on their centroid first, so large coordinates don't cost precision, and the line
  //! is the principal axis of the centred scatter, so every orientation (vertical included) is treated alike.
  //! @param line Set to the fitted line, with a unit normal.
  //! @param points The points to fit the line to.
  //! @return The RMS perpendicular distance of the points from the line; std::nullopt if the line isn't
  //! defined (fewer than two points, or all the points coincide).
  template <typename RealT, typename ContainerT>
    requires std::is_same_v<typename ContainerT::value_type, Point<RealT, 2>>
  std::optional<RealT> fit(Line2ABC<RealT> &line, const ContainerT &points)
  {
    const auto n = points.size();
    if(n < 2)
      return std::nullopt;
    Point<RealT, 2> centroid = Point<RealT, 2>::Zero();
    for(const Point<RealT, 2> &p : points)
      centroid += p;
    centroid /= RealT(n);
    RealT sxx = 0, syy = 0, sxy = 0;
    for(const Point<RealT, 2> &p : points) {
      const RealT dx = p[0] - centroid[0];
      const RealT dy = p[1] - centroid[1];
      sxx += dx * dx;
      syy += dy * dy;
      sxy += dx * dy;
    }
    const RealT spread = sxx + syy;
    if(spread <= std::numeric_limits<RealT>::min())
      return std::nullopt;
    // Direction of the principal axis, and the scatter across it (the smaller eigenvalue).
    const RealT theta = std::atan2(2 * sxy, sxx - syy) / 2;
    const Vector<RealT, 2> normal(-std::sin(theta), std::cos(theta));
    const RealT across = std::max(RealT(0), spread / 2 - std::hypot((sxx - syy) / 2, sxy));
    line = Line2ABC<RealT>(normal[0], normal[1], -normal.dot(centroid));
    return std::sqrt(across / RealT(n));
  }

}// namespace Ravl2
