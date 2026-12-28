// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2001, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Radek Marik"
//! docentry="Ravl.API.Math.Geometry.3D"
//! date="06/08/1995"

#pragma once

#include "Ravl2/Types.hh"
#include "Ravl2/Geometry/Geometry.hh"

namespace Ravl2
{

  //! @brief Line determined by one point and a direction vector in N-D space

  template <typename RealT, unsigned int N>
  class LinePV
  {
  public:
    //! Creates the non-existing line (0,0,0) [0,0,0].
    LinePV() = default;

    //! Creates the line passing through the point 'a' and with
    //! the direction 'v'.
    inline LinePV(const Point<RealT, N> &a, const Vector<RealT, N> &v)
        : mPoint(a), mDirection(v)
    {}

    //! Creates the line passing through the points 'first' and
    //! second.
    [[nodiscard]] static LinePV<RealT, N> fromPoints(const Point<RealT, N> &first, const Point<RealT, N> &second)
    {
      return LinePV<RealT, N>(first, second - first);
    }

    //! Returns the point of the line.
    [[nodiscard]] inline const Point<RealT, N> &FirstPoint() const
    {
      return mPoint;
    }

    //! Returns the point which is the end point of the direction
    //! vector placed in the first point of the line.
    [[nodiscard]] inline Point<RealT, N> SecondPoint() const
    {
      return mPoint + mDirection;
    }

    //! Returns the point which is in the middle of the FirstPoint()
    //! and the SecondPoint() of the line segment.
    [[nodiscard]] inline Point<RealT, N> MiddlePoint() const
    {
      return PointT(0.5);
    }

    //! Returns the point FirstPoint() + lambda * direction.
    // Obsolete, use Point(l)
    [[nodiscard]] Point<RealT, N> PointT(RealT lambda) const
    {
      return mPoint + mDirection * lambda;
    }

    //! Returns the point FirstPoint() + lambda * direction.
    [[nodiscard]] Point<RealT, N> at(RealT lambda) const
    {
      return mPoint + mDirection * lambda;
    }

    //! Return the parameter of the closest point on the line to 'pnt'.
    // Use at() to get to the corresponding point on the line.
    [[nodiscard]] RealT ParClosest(const Point<RealT, N> &pnt) const
    {
      return (mDirection.dot(pnt - mPoint)) / sum(mDirection.array() * mDirection.array());
    }

    //! Returns the direction vector of this line.
    [[nodiscard]] inline const Vector<RealT, N> &lineDirection() const
    {
      return mDirection;
    }

    //! Returns the direction vector of this line.
    [[nodiscard]] inline const Vector<RealT, N> &Direction() const
    {
      return mDirection;
    }

    //! Make the direction part of the line a unit vector.
    void MakeDirectionUnitDirection()
    {
      mDirection /= mDirection.norm();
    }

    //! Returns the shortest distance between the lines.
    [[nodiscard]] RealT distance(const LinePV<RealT, N> &line) const
    {
      if constexpr(N == 3) {
        // more information in Rektorys:
        // Prehled uzite matematiky, SNTL, Praha 1988, p. 205
        auto axb = cross(Direction(), line.Direction());
        auto modul = axb.norm();
        if(isNearZero(modul)) {
          return line.distance(FirstPoint());
        }
        return std::abs(RealT((line.FirstPoint() - FirstPoint()).dot(axb))) / modul;
      } else {
        return 0;
      }
    }

    //! Returns the distance of the point 'p' from this line (never negative).
    [[nodiscard]] RealT distance(const Point<RealT, N> &p) const
    {
      if constexpr(N == 3) {
	return cross<RealT>(Direction(), Point<RealT, N>(FirstPoint() - p)).norm() / Direction().norm();
      }
      if constexpr(N == 2) {
	return std::abs(cross<RealT>(Direction(), Point<RealT, N>(FirstPoint() - p))) / Direction().norm();
      }
      throw std::runtime_error("Not implemented for N != 2, 3");
    }

    //! IO Handling
    template <class Archive>
    void serialize(Archive &archive)
    {
      archive(cereal::make_nvp("point", mPoint), cereal::make_nvp("direction", mDirection));
    }

  protected:
    Point<RealT, N> mPoint;     // the first point of the line
    Vector<RealT, N> mDirection;// the direction of the line
  };

  //! Transform a line by a point transformation
  template <typename RealT, unsigned int N,typename TransformT>
    requires PointTransform<TransformT, RealT, N>
  [[nodiscard]] constexpr inline LinePV<RealT, N> operator*(const TransformT &trans, const LinePV<RealT, N> &line)
  {
    return LinePV<RealT, N>::fromPoints(trans(line.FirstPoint()),trans(line.SecondPoint()));
  }

  //! Saves the 'line' into the output stream.
  template <typename RealT, unsigned int N>
  std::ostream &operator<<(std::ostream &outS, const LinePV<RealT, N> &line)
  {
    outS << "{ P:" << Eigen::WithFormat(line.FirstPoint(),defaultEigenFormat()) << " V:" << Eigen::WithFormat(line.lineDirection(),defaultEigenFormat()) << " }";
    return outS;
  }

  //! Sets the 'line' according to data read from the input stream.
  template <typename RealT, unsigned int N>
  std::istream &operator>>(std::istream &inS, LinePV<RealT, N> &line)
  {
    // Read what operator<< writes: a point and a direction (this read two points).
    Point<RealT, N> point;
    Vector<RealT, N> direction;
    expectText(inS, "{ P:");
    readEigen(inS, point);
    expectText(inS, "V:");
    readEigen(inS, direction);
    expectText(inS, "}");
    if(inS)
      line = LinePV<RealT, N>(point, direction);
    return inS;
  }

  // Let everyone know there's an implementation already generated for common cases
  extern template class LinePV<float, 2>;
  extern template class LinePV<float, 3>;

}// namespace Ravl2

#if FMT_VERSION >= 90000
template <>
struct fmt::formatter<Ravl2::LinePV<float, 2>> : fmt::ostream_formatter {
};
template <>
struct fmt::formatter<Ravl2::LinePV<float, 3>> : fmt::ostream_formatter {
};
#endif
