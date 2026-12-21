// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2003, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Charles Galambos"
//! date="24/01/2001"

#pragma once

#include <concepts>
#include <cstdint>
#include <type_traits>
#include "Ravl2/Math.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Geometry/Range.hh"

namespace Ravl2
{

  //! @brief Bilinear interpolation
  //! This function performs bi-linear interpolation on a 2D image, it does not perform any bounds checking.
  //! It also assumes the image is continuous in memory, with the first index being the row and the second index being the column.
  //! \param img - The input image
  //! \param pnt - The point in the i/p image coord system for which the interpolated value is required.
  //! \return The interpolated value.

  template < typename WorkT = float, typename ArrayT, typename Point2T = Point<WorkT,2> >
    requires WindowedArray<ArrayT, typename ArrayT::value_type, ArrayT::dimensions>
  [[nodiscard]] constexpr auto interpolateBilinear(const ArrayT &img, Point2T pnt)
  {
    const auto px = pnt[0];
    const auto py = pnt[1];
    const auto [ix, u] = floorAndFraction(px);// Row
    const auto [iy, t] = floorAndFraction(py);// Col
    const auto *pixel1 = &((img)[ix][iy]);
    const auto *pixel2 = &((img)[ix + 1][iy]);
    const auto onemu = (1 - u);
    const auto onemt = (1 - t);
    return (WorkT(pixel1[0]) * (onemt * onemu)) + (WorkT(pixel1[1]) * (t * onemu)) + (WorkT(pixel2[0]) * (onemt * u)) + (WorkT(pixel2[1]) * (t * u));
  }

  //! @brief A bilinear sample of an image together with how it changes as the point moves.
  template <typename WorkT>
  struct BilinearSample {
    WorkT value = 0;//!< The interpolated value.
    //! The change in value per pixel of movement down the rows and along the columns: (d/drow, d/dcol).
    //! It is that of the interpolated surface, constant along each axis within a cell of four pixels and
    //! stepping at pixel centres. Smooth the image first if a term needs it to change slowly.
    Vector<WorkT, 2> gradient = Vector<WorkT, 2>::Zero();
  };

  //! @brief Bilinear interpolation, with the gradient of the interpolated value. No bounds checking.
  //! For terms of a fit that compare an image with a prediction (photometric or outline alignment): the
  //! Jacobian of such a term is gradient^T times the Jacobian of the point.
  //! @param img An image of numbers (uint8_t, float, a depth image, ...).
  //! @param pnt The point, (row, col), in the image's own coordinates: its range need not start at 0. The four
  //!        pixels around it are read, so floor(pnt) + 1 must be inside the image; see sampleBilinear() for a
  //!        checked form.
  template <typename WorkT = float, typename ArrayT, typename Point2T = Point<WorkT, 2>>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, ArrayT::dimensions> && std::is_arithmetic_v<typename ArrayT::value_type>
  [[nodiscard]] constexpr BilinearSample<WorkT> interpolateBilinearGradient(const ArrayT &img, Point2T pnt)
  {
    const auto [ix, uf] = floorAndFraction(pnt[0]);// Row
    const auto [iy, tf] = floorAndFraction(pnt[1]);// Col
    const auto u = static_cast<WorkT>(uf);
    const auto t = static_cast<WorkT>(tf);
    const auto *pixel1 = &((img)[ix][iy]);
    const auto *pixel2 = &((img)[ix + 1][iy]);
    const auto p00 = static_cast<WorkT>(pixel1[0]);
    const auto p01 = static_cast<WorkT>(pixel1[1]);
    const auto p10 = static_cast<WorkT>(pixel2[0]);
    const auto p11 = static_cast<WorkT>(pixel2[1]);
    const WorkT onemu = WorkT(1) - u;
    const WorkT onemt = WorkT(1) - t;
    BilinearSample<WorkT> sample;
    sample.value = p00 * (onemt * onemu) + p01 * (t * onemu) + p10 * (onemt * u) + p11 * (t * u);
    sample.gradient[0] = (p10 - p00) * onemt + (p11 - p01) * t;
    sample.gradient[1] = (p01 - p00) * onemu + (p11 - p10) * u;
    return sample;
  }

  //! @brief Bilinear interpolation with the gradient, where the point may be outside the image or on pixels
  //! that hold no reading.
  //! @param sample The value and gradient. Unchanged when false is returned.
  //! @param img An image of numbers. Its range may start anywhere, and may be empty.
  //! @param pnt The point, (row, col). Anywhere from the first pixel's centre to the last's, both included.
  //! @param valid Called on each of the four pixels read; the sample is refused if it is false for any. For a
  //!        depth image: [](float d) { return d > 0; }, so that a depth is never made from a hole and a
  //!        reading. (A pixel of weight zero still counts: the gradient there depends on it.)
  //! @return False if the point is outside the image, not finite, or a pixel is not valid.
  template <typename WorkT, typename ArrayT, typename Point2T, typename ValidT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, ArrayT::dimensions> && std::is_arithmetic_v<typename ArrayT::value_type>
             && std::predicate<ValidT, typename ArrayT::value_type>
  [[nodiscard]] constexpr bool sampleBilinear(BilinearSample<WorkT> &sample, const ArrayT &img, const Point2T &pnt, ValidT &&valid)
  {
    const auto &rows = img.range(0);
    const auto &cols = img.range(1);
    // At least two pixels each way; the comparisons are false for a NaN.
    if(rows.max() <= rows.min() || cols.max() <= cols.min())
      return false;
    using CoordT = std::decay_t<decltype(pnt[0])>;
    if(!(pnt[0] >= static_cast<CoordT>(rows.min()) && pnt[0] <= static_cast<CoordT>(rows.max()) && pnt[1] >= static_cast<CoordT>(cols.min())
         && pnt[1] <= static_cast<CoordT>(cols.max())))
      return false;
    auto [ix, uf] = floorAndFraction(pnt[0]);
    auto [iy, tf] = floorAndFraction(pnt[1]);
    // On the last row or column, take the cell before it.
    if(ix >= rows.max()) {
      ix = rows.max() - 1;
      uf = 1;
    }
    if(iy >= cols.max()) {
      iy = cols.max() - 1;
      tf = 1;
    }
    const auto *pixel1 = &((img)[ix][iy]);
    const auto *pixel2 = &((img)[ix + 1][iy]);
    if(!valid(pixel1[0]) || !valid(pixel1[1]) || !valid(pixel2[0]) || !valid(pixel2[1]))
      return false;
    const auto u = static_cast<WorkT>(uf);
    const auto t = static_cast<WorkT>(tf);
    const auto p00 = static_cast<WorkT>(pixel1[0]);
    const auto p01 = static_cast<WorkT>(pixel1[1]);
    const auto p10 = static_cast<WorkT>(pixel2[0]);
    const auto p11 = static_cast<WorkT>(pixel2[1]);
    const WorkT onemu = WorkT(1) - u;
    const WorkT onemt = WorkT(1) - t;
    sample.value = p00 * (onemt * onemu) + p01 * (t * onemu) + p10 * (onemt * u) + p11 * (t * u);
    sample.gradient[0] = (p10 - p00) * onemt + (p11 - p01) * t;
    sample.gradient[1] = (p01 - p00) * onemu + (p11 - p10) * u;
    return true;
  }

  //! @brief As above, with every pixel taken as valid.
  //! @code
  //! BilinearSample<double> s;
  //! if(sampleBilinear(s, image, z)) {                 // z: where the model point projects, (row, col)
  //!   const Matrix<double, 1, 6> J = s.gradient.transpose() * Jz;   // Jz: the 2 x 6 Jacobian of z
  //!   acc.add(0, s.value - expectedBrightness, J, sigma);
  //! }
  //! @endcode
  template <typename WorkT, typename ArrayT, typename Point2T>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, ArrayT::dimensions> && std::is_arithmetic_v<typename ArrayT::value_type>
  [[nodiscard]] constexpr bool sampleBilinear(BilinearSample<WorkT> &sample, const ArrayT &img, const Point2T &pnt)
  {
    return sampleBilinear(sample, img, pnt, [](const typename ArrayT::value_type &) { return true; });
  }

  //! @brief Bilinear interpolation
  //! This operation is used to assign the pixel value from the source to the target
  //! This does not perform any bounds checking.
  //! @param Source The target pixel to assign to
  //! @param pnt The source pixel to assign from
  template <typename SourceT, typename PointT>
    requires WindowedArray<SourceT, typename SourceT::value_type, SourceT::dimensions>
  struct InterpolateBilinear {
    constexpr auto operator()(const SourceT &source, const PointT &pnt) const
    {
      // In double if the position is.
      using WorkT = std::conditional_t<std::is_same_v<typename PointT::value_type, double>, double, float>;
      return interpolateBilinear<WorkT>(source, pnt);
    }
  };

  //! @brief Compute the bounds we can actually interpolate over
  //! @param targetRange The range iterate over in a grid
  //! @param interpolator The interpolator to use
  //! @return The range of real points we can sample from
  template <typename CoordTypeT, unsigned N, typename SourceT, typename PointT>
  Range<CoordTypeT, N> interpolationBounds(const IndexRange<N> &indexRange, [[maybe_unused]] const InterpolateBilinear<SourceT, PointT> &interpolator)
  {
    // Between the first and last pixel centres, less the machine epsilon times the maximum image size to avoid
    // sampling outside the image.
    Range<CoordTypeT, N> bounds;
    for(unsigned i = 0; i < N; ++i)
      bounds[i] = Range<CoordTypeT, 1>(CoordTypeT(indexRange[i].min()), CoordTypeT(indexRange[i].max()));
    return bounds.shrinkMax(std::numeric_limits<CoordTypeT>::epsilon() * 4096);
  }


}// namespace Ravl2
