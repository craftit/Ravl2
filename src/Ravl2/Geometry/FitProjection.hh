// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2001, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here

#pragma once

#include <algorithm>

#include "Ravl2/Assert.hh"
#include "Ravl2/Concepts.hh"
#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/Geometry/QuadProjection.hh"
#include "Ravl2/Math/LeastSquares.hh"

namespace Ravl2
{
  template <typename RealT, unsigned N>
  Matrix<RealT,N+1,N+1> projectiveNormalisationMatrix(Point<RealT,N> mean, RealT scale)
  {
    Matrix<RealT,N+1,N+1> normMat = Matrix<RealT,N+1,N+1>::Identity() * scale;
    for(unsigned i = 0; i < N; i++)
      normMat(i,N) = -mean[i] * scale;
    normMat(N,N) = 1;
    return normMat;
  }

  //! Fit projection to a set of points.  4 or point correspondences are required

  template <typename RealT, SimpleContainer DataContainer1T,SimpleContainer DataContainer2T> // assumed to be a container of Point<RealT,2>
   requires std::is_floating_point_v<RealT>
  bool fitProjection(Matrix<RealT,3,3> &proj, const DataContainer1T &to, const DataContainer2T &from)
  {
    RavlAssert(from.size() == to.size());
    auto neq = from.size();
    if(neq < 4) return false;

    // Normalise 'from' points.
    auto [fromMean,fromScale] =  meanAndScale<RealT,2>(from);
    auto [toMean,toScale] =  meanAndScale<RealT,2>(to);

    // Build matrix.
    MatrixT<RealT> A(neq * 2, 9);

    IndexT i = 0;
    auto toIt = to.begin();
    auto toEnd = to.end();
    auto frIt = from.begin();
    auto frEnd = from.end();

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnull-dereference"

    for(;toIt != toEnd && frIt!=frEnd;++toIt,++frIt) {
      const Point<RealT,2> x = normalisePoint<RealT,2>(*frIt,fromMean,fromScale);
      const Point<RealT,2> y = normalisePoint<RealT,2>(*toIt,toMean,toScale);

      //auto row1 = A[i++];
      auto row1 = A.row(i++);

      RealT r = y[0];
      RealT c = y[1];

      row1[0] = 0;
      row1[1] = 0;
      row1[2] = 0;

      row1[3] = x[0] * -1;
      row1[4] = x[1] * -1;
      row1[5] = -1;

      row1[6] = x[0] * c;
      row1[7] = x[1] * c;
      row1[8] = c;

      //auto row2 = A[i++];
      auto row2 = A.row(i++);

      row2[0] = x[0];
      row2[1] = x[1];
      row2[2] = 1;

      row2[3] = 0;
      row2[4] = 0;
      row2[5] = 0;

      row2[6] = x[0] * -r;
      row2[7] = x[1] * -r;
      row2[8] = -r;
    }
#pragma GCC diagnostic pop
    // Should check the rank of A?

    VectorT<RealT> v;
    if(!LeastSquaresEq0Mag1(A,v))
      return false;
    //cerr << "A=" << A << " V=" << v << "\n";
    Matrix<RealT,3,3> mat({{v[0],v[1],v[2]},
			   {v[3],v[4],v[5]},
			   {v[6],v[7],v[8]}});

    auto fromNorm = projectiveNormalisationMatrix<RealT,2>(fromMean,fromScale);
    auto toNorm = inverse(projectiveNormalisationMatrix<RealT,2>(toMean,toScale));
    if(!toNorm.has_value()) {
      SPDLOG_ERROR("Failed to invert normalisation matrix. {} from mean {} scale {} ",projectiveNormalisationMatrix<RealT,2>(toMean,toScale),toMean,toScale);
      return false;
    }
    proj =  toNorm.value() * mat * fromNorm;
    return true;
  }


  //! @brief Fit a projection taking the points 'org' to 'newPos'.
  //! Four points are mapped exactly (see QuadProjection, which is faster for mapping one set onto many); more are fitted
  //! by least squares.
  //! @return False for fewer than four points, or four of which three are in line (in either set). 'proj' is then unchanged.
  template <typename RealT,SimpleContainer DataContainer1T,SimpleContainer DataContainer2T> // DataContainer1/2T must be a container of Point<RealT,2>
   requires std::is_floating_point_v<RealT>
  bool fit(Projection<RealT,2> &proj, const DataContainer2T &newPos, const DataContainer1T &org)
  {
    //for some containers it is slow to find size so cache it here
    const auto orgSize = org.size();

    RavlAssertMsg(orgSize == newPos.size(),"fit(Projection), Point arrays must have the same size.");
    // we need at least four points to fit a 2D homography
    if(orgSize < 4)
      return false;
    if(orgSize == 4) {
      Quad<RealT,2> from;
      Quad<RealT,2> to;
      std::copy_n(org.begin(), 4, from.begin());
      std::copy_n(newPos.begin(), 4, to.begin());
      const auto exact = QuadProjection<RealT>(from).onto(to);
      if(!exact)
        return false;
      proj = *exact;
      return true;
    }

    Matrix<RealT,3,3> P = Matrix<RealT,3,3>::Identity();
    if(!fitProjection(P,newPos,org))
      return false;
    proj = Projection<RealT,2>(P);
    return true;
  }

}
