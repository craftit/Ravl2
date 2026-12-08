//! @file
//! @brief The projection that takes one set of four points onto another, in closed form.

#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/Geometry/Quad.hh"

namespace Ravl2
{
  //! @brief The projection through four points, for mapping one quad onto many others.
  //! @details Four pairs of points fix a projection exactly. The unit square goes onto a quad by a matrix whose entries are
  //! ratios of the corners' differences, and one quad goes onto another through the unit square (P. Heckbert,
  //! "Fundamentals of Texture Mapping and Image Warping", 1989, 2.2.3). The fixed quad's half is worked out once, by the
  //! constructor. For a single mapping fit(Projection, to, from) does the same.
  //!
  //! The points can be in any order (the outline may cross itself), but no three of them may be in line.
  //! Calculations are in double, whatever RealT is.
  //! @code
  //! const QuadProjection<float> patch(toQuad<float>(patchRange));
  //! if(auto toImage = patch.onto(corners))
  //!   warp(out, image, *toImage);
  //! @endcode
  template <typename RealT>
    requires std::is_floating_point_v<RealT>
  class QuadProjection
  {
  public:
    //! No quad: onto() is always empty.
    QuadProjection() = default;

    //! @param from The fixed quad.
    explicit QuadProjection(const Quad<RealT, 2> &from)
    {
      if(const auto m = fromUnitSquare(from))
        mToUnitSquare = m->inverse();
    }

    //! @brief The projection taking the fixed quad's corners onto those of 'to', in order.
    //! @return Empty if three corners of either quad are in line (to within the rounding of RealT) or one isn't finite.
    [[nodiscard]] std::optional<Projection<RealT, 2>> onto(const Quad<RealT, 2> &to) const
    {
      if(!mToUnitSquare)
        return std::nullopt;
      const auto m = fromUnitSquare(to);
      if(!m)
        return std::nullopt;
      Matrix<double, 3, 3> h = *m * *mToUnitSquare;
      // The scale is free. Make the last element 1, unless the origin goes to (or very near) infinity.
      const double largest = h.cwiseAbs().maxCoeff();
      h /= std::abs(h(2, 2)) > 1e-6 * largest ? h(2, 2) : largest;
      return Projection<RealT, 2>(Matrix<RealT, 3, 3>(h.template cast<RealT>()));
    }

  private:
    //! The matrix taking (0,0), (1,0), (1,1), (0,1) onto the quad's corners.
    static std::optional<Matrix<double, 3, 3>> fromUnitSquare(const Quad<RealT, 2> &quad)
    {
      using Vec = Vector<double, 2>;
      const Vec p0 = quad[0].template cast<double>();
      const Vec p1 = quad[1].template cast<double>();
      const Vec p2 = quad[2].template cast<double>();
      const Vec p3 = quad[3].template cast<double>();
      const double furthest = std::max({p0.cwiseAbs().maxCoeff(), p1.cwiseAbs().maxCoeff(), p2.cwiseAbs().maxCoeff(), p3.cwiseAbs().maxCoeff()});
      if(!p0.allFinite() || !p1.allFinite() || !p2.allFinite() || !p3.allFinite())
        return std::nullopt;

      const auto cross = [](const Vec &a, const Vec &b) { return a[0] * b[1] - a[1] * b[0]; };
      const Vec d1 = p1 - p2;
      const Vec d2 = p3 - p2;
      const Vec s = p0 - p1 + p2 - p3;// 0 for a parallelogram
      const double denominator = cross(d1, d2);
      // Twice the area of the triangle each three corners make, against what rounding of the coordinates can give it.
      const double smallest = std::min({std::abs(denominator), std::abs(cross(p1 - p0, p3 - p0)), std::abs(cross(p0 - p1, p2 - p1)), std::abs(cross(p0 - p3, p2 - p3))});
      const double size = std::sqrt(std::max({d1.squaredNorm(), d2.squaredNorm(), (p1 - p0).squaredNorm(), (p3 - p0).squaredNorm()}));
      const double rounding = 2.0 * double(std::numeric_limits<RealT>::epsilon()) * furthest;
      if(!(smallest > size * std::max(1e-9 * size, rounding)))
        return std::nullopt;

      const double g = cross(s, d2) / denominator;
      const double h = cross(d1, s) / denominator;
      const Vec u = p1 - p0 + g * p1;
      const Vec v = p3 - p0 + h * p3;
      Matrix<double, 3, 3> m;
      m << u[0], v[0], p0[0],
        u[1], v[1], p0[1],
        g, h, 1.0;
      return m;
    }

    std::optional<Matrix<double, 3, 3>> mToUnitSquare;
  };

}// namespace Ravl2
