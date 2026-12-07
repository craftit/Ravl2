//
// Created by charles on 16/07/24.
//

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <type_traits>

#include "Ravl2/Types.hh"

namespace Ravl2
{
  //! Define the concept of a point transform
  //! It is any class/function that takes a point and returns a point
  template <typename TransformT, typename RealT = typename TransformT::value_type, unsigned N = TransformT::dimension>
  concept PointTransform = requires(TransformT a, Point<RealT, N> pnt) {
    { a(pnt) } -> std::convertible_to<Point<RealT, N>>;
  };

  //! What inverse() returns: a point transform for transforms that are always invertible (Translate,
  //! Isometry3), or std::optional of one for those that can be singular (Affine, Projection, ScaleTranslate).
  //! (The optional case is tested first: PointTransform's default arguments need TransformT::dimension.)
  template <typename InverseT>
  concept InverseOfPointTransform = requires(InverseT inv) {
    { inv.has_value() } -> std::convertible_to<bool>;
    requires PointTransform<std::remove_cvref_t<decltype(*inv)>>;
  } || PointTransform<std::remove_cvref_t<InverseT>>;

  //! Define the concept of a transform
  //! It is any class/function that takes a point and returns a point
  template <typename TransformT, typename RealT = typename TransformT::value_type, unsigned N = TransformT::dimension>
  concept GeometryTransform = requires(TransformT a, Point<RealT, N> pnt) {
    { a(pnt) } -> std::convertible_to<Point<RealT, N>>;
    { a.projectiveMatrix() } -> std::convertible_to<Matrix<RealT, N+1, N+1>>;
    { a.isReal() } -> std::convertible_to<bool>;
    { a.inverse() } -> InverseOfPointTransform; // (Not GeometryTransform, to avoid a recursive definition.)
    { TransformT::identity() } -> PointTransform;
  };

  //! Operator to transform a point
  template <typename TransformT, typename RealT = typename TransformT::value_type, unsigned N = TransformT::dimension>
   requires PointTransform<TransformT, RealT, N>
  [[nodiscard]] constexpr auto operator*(const TransformT &a, const Point<RealT, N> &pnt)
  {
    return a(pnt);
  }

  //! Concept of an array of N-d points
  template <typename DataT, IndexSizeT N, typename RealT = typename DataT::value_type::value_type>
  concept PointArray = requires(DataT a) {
    { a.size() } -> std::convertible_to<size_t>;
    { a[0] } -> std::convertible_to<Point<RealT,N> >;
    { a.empty() } -> std::convertible_to<bool>;
    { a.begin() } -> std::convertible_to<typename DataT::iterator>;
    { a.end() } -> std::convertible_to<typename DataT::iterator>;
  };
  
  //! Get a perpendicular vector in 2d space
  template <typename DataT>
  [[nodiscard]] constexpr Vector<DataT, 2> perpendicular(const Vector<DataT, 2> &v)
  {
    return {-v(1), v(0)};
  }

  //! Convert to a span
  template <typename T>
  [[nodiscard]] constexpr auto span(T t)
  {
    return std::span(t);
  }

  //! Convert to a span
  template <typename RealT, int N>
  [[nodiscard]] constexpr auto span(Vector<RealT, N> &b)
  {
    return std::span(b.data(), N);
  }

  //! Convert to a span
  template <typename RealT, int N>
  [[nodiscard]] constexpr auto span(const Vector<RealT, N> &b)
  {
    return std::span<RealT const>(b.data(), N);
  }

  template <typename RealT, int N>
  auto dot(const Vector<RealT, N> &a, const Vector<RealT, N> &b)
  {
    return a.dot(b);
  }

  template <typename RealT, int N, int M>
    requires (N > 1) && (M > 1)
  auto dot(const Matrix<RealT, N, M> &a, const Vector<RealT, N> &b)
  {
    return a * b;
  }


  template <typename RealT, int N>
  auto sum(const Vector<RealT, N> &a)
  {
    return a.sum();
  }

  //! Compute the angle between two vectors
  template <typename RealT, IndexSizeT N>
  [[nodiscard]] constexpr RealT angle(const Vector<RealT, N> &a, const Vector<RealT, N> &b)
  {
    // Rounding can push the cosine just outside [-1, 1], which acos turns into NaN.
    return std::acos(std::clamp(a.dot(b) / (a.norm() * b.norm()), RealT(-1), RealT(1)));
  }

  template <typename RealT>
    requires std::is_floating_point<RealT>::value
  [[nodiscard]] RealT norm_l2(RealT v)
  {
    return std::abs(v);
  }

  //! Compute the l2 norm of a vector
  template <typename RealT, int N>
  [[nodiscard]] RealT norm_l2(const Vector<RealT, N> &v)
  {
    RealT sum = 0;
    for(unsigned i = 0; i < N; i++) {
      sum += sqr(v(i));
    }
    return std::sqrt(sum);
  }

  template <typename RealT, int N>
  [[nodiscard]] constexpr RealT squaredEuclidDistance(const Point<RealT, N> &a, const Point<RealT, N> &b)
  { return (a - b).squaredNorm(); }

  template <typename RealT, int N>
  [[nodiscard]] constexpr auto euclidDistance(const Point<RealT, N> &a, const Point<RealT, N> &b)
  { return (a - b).norm(); }

  //! Define types that can be used as an index
  template <typename DataT>
  concept VectorWithNorm = requires(DataT data){
    { data.norm() } -> std::convertible_to<typename DataT::value_type>;
  };

  template <VectorWithNorm Pnt1T>
  [[nodiscard]] constexpr auto norm(Pnt1T a)
  { return a.norm(); }

  template <typename Pnt1T, typename Pnt2T>
  [[nodiscard]] constexpr auto euclidDistance(Pnt1T a, Pnt2T b)
  {
    return Ravl2::norm(a - b);
  }

  template <typename RealT = float, IndexSizeT N>
  [[nodiscard]] constexpr auto euclidDistance(const Index<N> &a, const Index<N> &b)
  {
    int sum = 0;
    for(unsigned i = 0; i < N; i++) {
      sum += sqr(a[i] - b[i]);
    }
    return std::sqrt(RealT(sum));
  }

  template <typename DataTypeT, typename RealT = DataTypeT::value_type>
  [[nodiscard]] constexpr RealT sum(const DataTypeT &a)
  {
    return a.sum();
  }

  template <typename DataTypeT, typename RealT = DataTypeT::value_type>
  [[nodiscard]] constexpr RealT sumOfSqr(const DataTypeT &ae)
  {
    return ae.cwiseProduct(ae).sum();
  }

  template <typename RealT>
    requires std::is_floating_point<RealT>::value
  [[nodiscard]] constexpr RealT sumOfSqr(RealT a)
  {
    return a * a;
  }

  template <unsigned N>
  [[nodiscard]] constexpr auto cityBlockDistance(const Index<N> &a, const Index<N> &b)
  {
    int sum = 0;
    for(unsigned i = 0; i < N; i++) {
      sum += std::abs(a[i] - b[i]);
    }
    return sum;
  }

  //! @brief Compute twice the area contained by the three 2d points.
  //! Area of triangle (*this, second, third) is equal to the area
  //! of the triangle which the first point represents the origin
  //! of the coordinate system. In fact the points 'aa' and 'bb'
  //! represents two vectors and the computed area is equal to
  //! the size of the cross product of these two vectors.
  //!
  //! It implements the following:
  //!   Point<RealT,2> aa(second - *this);   // O'Rourke 1.2
  //!   Point<RealT,2> bb(third  - *this);
  //!   return aa[0]*bb[1] - aa[1]*bb[0];
  template <typename RealT>
  [[nodiscard]] constexpr RealT triangleArea2(const Point<RealT, 2> &first, const Point<RealT, 2> &second, const Point<RealT, 2> &third)
  {
    return (second[0] - first[0]) * (third[1] - first[1]) - (second[1] - first[1]) * (third[0] - first[0]);
  }

  //! @brief Compute the area of a polygon from a container of  2d points
  //! Assumes the points are in order and the last point is connected to the first.
  //! @param points The points of the polygon
  //! @return The area of the polygon
  template <typename PointContainerT, typename RealT = PointContainerT::value_type::value_type>
   requires PointArray<PointContainerT,2,RealT>
  RealT area(const PointContainerT &points)
  {
    RealT sum = 0;
    if(!points.empty()) {
      auto pLast = points.back();
      for(auto const &ptr : points) {
        sum += pLast[0] * ptr[1] - ptr[0] * pLast[1];
        pLast = ptr;
      }
    }
    return sum * RealT(0.5);
  }


  //! Cross product of two 2d vectors
  template <typename RealT>
  [[nodiscard]] RealT cross(const Point<RealT, 2> &a, const Point<RealT, 2> &b)
  {
    return a[0] * b[1] - a[1] * b[0];
  }

  //! Cross product of two 2d vectors
  template <typename RealT>
  [[nodiscard]] Point<RealT, 3> cross(const Point<RealT, 3> &a, const Point<RealT, 3> &b)
  {
    return {a[1] * b[2] - a[2] * b[1],
            a[2] * b[0] - a[0] * b[2],
            a[0] * b[1] - a[1] * b[0]};
  }

  //! Convert a point to the closest integer index
  template <int N, typename RealT>
    requires std::is_floating_point<RealT>::value
  [[nodiscard]] constexpr Index<unsigned(N)> toIndex(const Point<RealT, N> &pnt)
  {
    Index<unsigned(N)> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = intRound(pnt[i]);
    }
    return ret;
  }

  template <int N, typename RealT>
  [[nodiscard]] constexpr Index<unsigned(N)> toIndex(const Eigen::Array<RealT, N, 1> &pnt)
  {
    Index<unsigned(N)> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = intRound(pnt[i]);
    }
    return ret;
  }

  //! Get the closest integer index from an integer point
  template <int N, typename NumberT>
    requires std::is_integral<NumberT>::value
  [[nodiscard]] constexpr Index<unsigned (N)> toIndex(const Point<NumberT, N> &pnt)
  {
    Index<unsigned (N)> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = NumberT(pnt[IndexT(i)]);
    }
    return ret;
  }

  //! @brief Convert an index to a point.
  //! @par Pixel coordinates
  //! A pixel's position on its image is its index: whole numbers are pixel centres, pixel (i, j) covers
  //! [i - 0.5, i + 0.5) x [j - 0.5, j + 0.5), and its corners are at half numbers. Interpolation, warps, drawing,
  //! pyramid level transforms, boundary moments and polygons, and the range, polygon or quad of an IndexRange
  //! (toRange() etc.) all use this. Only boundary vertices, which are indices of pixel corners, differ
  //! (BoundaryVertex; toPolygon(const Boundary &) converts them). test/test_pixel_convention.cc checks these against each other; add
  //! new ways of getting a position there.
  template <typename RealT, unsigned N>
    requires std::is_convertible<int, RealT>::value
  [[nodiscard]] constexpr Point<RealT, N> toPoint(const Index<N> &idx)
  {
    Point<RealT, N> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[IndexT(i)] = RealT(idx[i]);
    }
    return ret;
  }

  //! Convert a parameter list of RealT to a point
  template <typename RealT, typename... DataT, IndexSizeT N = sizeof...(DataT)>
    requires(std::is_convertible_v<DataT, RealT> && ...)
  [[nodiscard]] constexpr Point<RealT, N> toPoint(DataT... data)
  {
    return Point<RealT, N>({RealT(data)...});
  }

  //! Convert a parameter list of RealT to a point
  template <typename RealT, typename SourceT, int N>
    requires(std::is_convertible_v<SourceT, RealT>)
  [[nodiscard]] constexpr Point<RealT, N> toPoint(const Point<SourceT, N> &pnt)
  {
    Point<RealT, N> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = RealT(pnt[i]);
    }
    return ret;
  }

  //! Convert a parameter list of RealT to a point
  template <typename RealT, typename... DataT, IndexSizeT N = sizeof...(DataT)>
    requires(std::is_convertible_v<DataT, RealT> && ...)
  [[nodiscard]] constexpr Vector<RealT, N> toVector(DataT... data)
  {
    return Vector<RealT, N>({RealT(data)...});
  }

  //! Convert a parameter list of RealT to a point
  template <typename RealT, typename SourceT, IndexSizeT N>
    requires(std::is_convertible_v<SourceT, RealT>)
  [[nodiscard]] constexpr Point<RealT, N> toVector(const Point<SourceT, N> &pnt)
  {
    Vector<RealT, N> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = RealT(pnt[i]);
    }
    return ret;
  }

  //! Linear interpolation between two points
  template <typename RealT, IndexSizeT N>
  [[nodiscard]] constexpr Point<RealT, N> lerp(const Point<RealT, N> &a, const Point<RealT, N> &b, RealT t)
  {
    Point<RealT, N> ret;
    for(unsigned i = 0; i < N; i++) {
      ret[i] = std::lerp(a[i], b[i], t);
    }
    return ret;
  }

  //! Check all elements of a matrix are real
  //! That is not nan or infinite
  template <typename RealT, IndexSizeT N, IndexSizeT M>
  [[nodiscard]] bool isReal(Matrix<RealT, N, M> const &m)
  {
    for(auto x : m) {
      if(std::isinf(x) || std::isnan(x))
        return false;
    }
    return true;
  }

  //! Check all elements of a vector are real
  //! That is not nan or infinite
  template <typename RealT, IndexSizeT N>
  [[nodiscard]] bool isReal(Vector<RealT, N> const &v)
  {
    for(auto x : v) {
      if(std::isinf(x) || std::isnan(x))
        return false;
    }
    return true;
  }

  //! Convert to homogeneous coordinates
  template <typename RealT, int N>
  [[nodiscard]] constexpr Point<RealT, N + 1> toHomogeneous(const Point<RealT, N> &pnt)
  {
    Point<RealT, N + 1> ret;
    ret.template head<N>() = pnt;
    ret[N] = RealT(1);
    return ret;
  }

  //! Convert from homogeneous coordinates
  template <typename RealT, int N>
  [[nodiscard]] constexpr Point<RealT, N - 1> fromHomogeneous(const Point<RealT, N> &pnt)
  {
    return pnt.template head<N - 1>() / pnt[N-1];
  }


}// namespace Ravl2
