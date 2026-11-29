// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! date="3/5/1997"
//! author="Charles Galambos"

#pragma once

#include <spdlog/spdlog.h>
#include "Ravl2/Geometry/Circle.hh"
#include "Ravl2/Math/LeastSquares.hh"

#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

#include <limits>

namespace Ravl2
{

  //! @brief Fit points to a circle.
  //! @param circle Circle to fit.
  //! @param points Points to fit.
  //! @return The RMS distance of the points from the fitted circle; std::nullopt for fewer than 3 points or
  //! points with no unique circle (collinear or coincident).
  template <typename RealT>
  std::optional<RealT> fit(Circle<RealT> &circle, const std::vector<Point<RealT, 2>> &points)
  {
    size_t numSamples = points.size();
    if(numSamples < 3)// Under determined.
      return std::nullopt;

    MatrixT<RealT> A(numSamples, 3);
    VectorT<RealT> B(numSamples);
    IndexT i = 0;
    auto [mean, scale] = normalise<RealT, 2>(points, [&i, &A, &B](const Point<RealT, 2> &pnt) {
      const RealT X = pnt[0];
      const RealT Y = pnt[1];
      A(i, 0) = X;
      A(i, 1) = Y;
      A(i, 2) = 1;
      B(i) = -X * X - Y * Y;
      i++;
    });

    auto solver = A.template bdcSvd<Eigen::ComputeThinU | Eigen::ComputeThinV>();
    // Collinear (or coincident) points leave A rank deficient: no unique circle.
    solver.setThreshold(std::numeric_limits<RealT>::epsilon() * RealT(numSamples) * RealT(8));
    if(solver.rank() < 3)
      return std::nullopt;
    auto x = solver.solve(B);

    const RealT X = x[0] / -2;
    const RealT Y = x[1] / -2;
    const RealT radiusSqr = ((X * X) + (Y * Y)) - x[2];
    if(!(radiusSqr > 0))
      return std::nullopt;
    const RealT radius = std::sqrt(radiusSqr);
    scale = 1 / scale;
    circle = Circle<RealT>((toPoint<RealT>(X, Y) * scale) + mean, radius * scale);
    // RMS distance of the points from the circle, in the points' units.
    RealT sumSq = 0;
    for(const auto &p : points)
      sumSq += sqr((p - circle.Centre()).norm() - circle.Radius());
    return std::sqrt(sumSq / RealT(numSamples));
  }

}// namespace Ravl2

#undef DODEBUG
#undef ONDEBUG
