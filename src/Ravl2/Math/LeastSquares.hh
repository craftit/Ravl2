// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2001, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! rcsid="$Id$"
//! lib=RavlMath
//! docentry="Ravl.API.Math.Linear Algebra.Equation Solvers"
//! userlevel=Normal
//! file="Ravl/Math/LinearAlgebra/General/LeastSquares.hh"

#pragma once
#include <algorithm>
#include <limits>
#include <optional>
#include "Ravl2/Math/LinearAlgebra.hh"

namespace Ravl2
{
  //! @brief Compute the normalisation for an array of points.
  //! This finds the mean and variation of euclidean point position. It corrects the mean to zero
  //! and the average variation to 1.
  //! @param: raw - Points to be normalised
  //! @return The mean to be subtracted from the points, and scale they should be multiplied by.
  template <typename RealT, IndexSizeT N, typename Container1T>
    requires std::is_floating_point_v<RealT>
  std::tuple<Point<RealT, N>, RealT> meanAndScale(const Container1T &raw)
  {
    Point<RealT, N> mean = Point<RealT, N>::Zero();
    for(auto it : raw) {
      mean += it;
    }
    size_t pnts = raw.size();
    if(pnts == 0) {
      const Point<RealT, N> zero = Point<RealT, N>::Zero();
      return {zero, 1};
    }
    auto realSize = static_cast<RealT>(pnts);
    mean /= realSize;
    RealT d = 0;
    for(auto it : raw) {
      if constexpr(N == 2) {
	d += std::hypot(it[0] - mean[0], it[1] - mean[1]);
      } else {
	d +=  (it - mean).norm();
      }
    }
    d = isNearZero(d) ? RealT(1) : (realSize / d);
    return {mean, d};
  }

  template <typename RealT, IndexSizeT N>
  Point<RealT, N> normalisePoint(const Point<RealT, N> &pnt, const Point<RealT, N> &mean, RealT scale)
  {
    return (pnt - mean) * scale;
  }

  //! @brief Normalise an array of points.
  //! This finds the mean and variation of euclidean point position. It corrects the mean to zero
  //! and the average variation to 1.
  //! @param: raw - Points to be normalised
  //! @param: func - Function/lambda to accept normalised point.
  //! @return The mean subtracted from the points, and scale applied.
  template <typename RealT, IndexSizeT N, typename Container1T, typename FuncT>
    requires std::is_floating_point_v<RealT>
  std::tuple<Point<RealT, N>, RealT> normalise(const Container1T &raw, FuncT func)
  {
    auto [mean, scale] = meanAndScale<RealT,N>(raw);
    for(auto it : raw) {
      Point<RealT, N> pnt = normalisePoint<RealT,N>(it, mean, scale);
      func(pnt);
    }
    return {mean, scale};
  }


  //! @brief Find least squares solution to X * v = 0, constraining the solutions to |V] == 1
  //! @param: X - Equation matrix.
  //! @param: rv - Result vector.
  //! @return: true if solution found.
  template <typename RealT>
  bool LeastSquaresEq0Mag1(const MatrixT<RealT> &X, VectorT<RealT> &rv)
  {
    // The solution is the right singular vector of the smallest singular value. It's only unique if X has
    // rank cols - 1: fewer rows than that, or a second near-zero singular value (degenerate data, such as
    // collinear points for a conic), leaves a family of solutions, and we return false.
    const auto cols = X.cols();
    if(cols == 0 || X.rows() < cols - 1)
      return false;
    auto svd = X.template jacobiSvd<Eigen::ComputeFullV>();
    const auto &sv = svd.singularValues();// descending
    const RealT tol = std::numeric_limits<RealT>::epsilon() * RealT(std::max(X.rows(), cols)) * RealT(8) * sv[0];
    if(cols >= 2 && (sv[0] <= RealT(0) || sv[cols - 2] <= tol))
      return false;
    auto V = svd.matrixV();
    rv = V.col(cols - 1);
    return true;
  }

  //! @brief Least squares solution of A * x = b by column-pivoted QR.
  //! @param residual Set to |A * x - b|^2.
  //! @return std::nullopt if A has fewer independent columns than unknowns (rank deficient, judged relative to
  //! the largest pivot), or if A and b don't match.
  template <typename RealT>
  [[nodiscard]] std::optional<VectorT<RealT>> leastSquaresQR(const MatrixT<RealT> &A, const VectorT<RealT> &b, RealT &residual)
  {
    if(A.rows() != b.size() || A.rows() < A.cols() || A.cols() == 0)
      return std::nullopt;
    Eigen::ColPivHouseholderQR<MatrixT<RealT>> qr(A);
    qr.setThreshold(std::numeric_limits<RealT>::epsilon() * RealT(std::max(A.rows(), A.cols())) * RealT(8));
    if(qr.rank() < A.cols())
      return std::nullopt;
    VectorT<RealT> x = qr.solve(b);
    residual = (A * x - b).squaredNorm();
    return x;
  }

  //! @brief Least squares solution of A * x = b by column-pivoted QR; see the overload with a residual.
  template <typename RealT>
  [[nodiscard]] std::optional<VectorT<RealT>> leastSquaresQR(const MatrixT<RealT> &A, const VectorT<RealT> &b)
  {
    RealT residual = 0;
    return leastSquaresQR(A, b, residual);
  }

  //! @brief Least squares solution of A * x = b, restricted to the 'rank' largest singular directions of A.
  //! The smaller singular values are treated as zero, so noise in a matrix known to have that rank doesn't
  //! dominate the solution. From Appendix 5 of Multiple View Geometry (2nd edition), Hartley and Zisserman.
  //! @return std::nullopt if A and b don't match, or rank exceeds A's dimensions or its numerical rank.
  template <typename RealT>
  [[nodiscard]] std::optional<VectorT<RealT>> leastSquaresFixedRank(const MatrixT<RealT> &A, const VectorT<RealT> &b, Eigen::Index rank)
  {
    if(A.rows() != b.size() || rank < 0 || rank > std::min(A.rows(), A.cols()))
      return std::nullopt;
    Eigen::JacobiSVD<MatrixT<RealT>> svd(A, Eigen::ComputeThinU | Eigen::ComputeThinV);
    const auto &d = svd.singularValues();
    VectorT<RealT> b1 = svd.matrixU().transpose() * b;
    VectorT<RealT> y = VectorT<RealT>::Zero(svd.matrixV().cols());
    for(Eigen::Index i = 0; i < rank; ++i) {
      if(d[i] <= std::numeric_limits<RealT>::epsilon() * d[0] * RealT(A.cols()))
        return std::nullopt;
      y[i] = b1[i] / d[i];
    }
    return VectorT<RealT>(svd.matrixV() * y);
  }

}// namespace Ravl2
