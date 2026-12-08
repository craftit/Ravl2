//
// Created by charles galambos on 08/08/2024.
//

#pragma once

#include "Ravl2/Array.hh"
#include "Ravl2/Math.hh"
#include "Ravl2/Geometry/Affine.hh"
#include "Ravl2/Geometry/Line2ABC.hh"
#include "Ravl2/Geometry/Line2PP.hh"
#include "Ravl2/Geometry/Projection.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Image/BilinearInterpolation.hh"
#include "Ravl2/Image/WarpIter.hh"

namespace Ravl2
{
  //! @brief Compute the bounds we can actually interpolate over
  //! This is a genetic method, used when we don't know the interpolator
  //! @param indexRange The range iterate over in a grid
  //! @param interpolator The interpolator to use
  //! @return The range of real points we can sample from
  template <typename CoordTypeT, unsigned N, typename SamplerT>
  Range<CoordTypeT, N> interpolationBounds(const IndexRange<N> &indexRange, [[maybe_unused]] const SamplerT &interpolator)
  {
    return toRange<CoordTypeT>(indexRange);
  }

  //! @brief Assignment pixel operation
  //! This operation is used to assign the pixel value from the source to the target
  //! @param target The target pixel to assign to
  //! @param source The source pixel to assign from
  template <typename TargetT>
  struct AssignOp {
    template <typename SourceT>
    constexpr void operator()(TargetT &target, const SourceT &source) const
    {
      if constexpr (std::is_integral_v<TargetT> && std::is_floating_point_v<SourceT>) {
        target = intRound<SourceT,TargetT>(source);
      } else {
        target = TargetT(source);
      }
    }
  };

  //! @brief Get the range of pixels the transformed points will sample from
  //! @param targetRange The range to iterate over in a grid
  //! @param transform The point-to-point mapping to use
  //! @return The range of pixels the transformed points will sample from
  template <typename TransformT, unsigned N, typename CoordTypeT = float>
   requires PointTransform<TransformT, CoordTypeT, N>
  Range<CoordTypeT, N> projectedBounds(const TransformT &transform, const IndexRange<N> &targetRange)
  {
    Range<CoordTypeT, N> transformedRange = Range<CoordTypeT,N>::mostEmpty();
    for(unsigned i = 0; i < (1u << N); i++) {
      Point<CoordTypeT, N> pnt;
      for(unsigned j = 0; j < N; j++) {
        pnt[j] = CoordTypeT((i & (1u << j)) ? targetRange.max(j) : targetRange.min(j));
      }
      transformedRange.involve(transform(pnt));
    }
    return transformedRange;
  }

  //! @brief Get the range of pixels the transformed points will sample from
  //! @param targetRange The range to iterate over in a grid
  //! @param transform The point-to-point mapping to use
  //! @return The range of pixels the transformed points will sample from
  template <typename CoordTypeT = float>
  Range<CoordTypeT, 2> projectedBounds(const Projection<CoordTypeT,2> &transform, const IndexRange<2> &targetRange)
  {
    Line2ABC<CoordTypeT> line(transform.atInfinity());
    if(intersects(line, toRange<CoordTypeT>(targetRange))) {
      return Range<CoordTypeT,2>::largest();
    }

    Range<CoordTypeT, 2> transformedRange = Range<CoordTypeT,2>::mostEmpty();
    for(unsigned i = 0; i < (1u << 2); i++) {
      Point<CoordTypeT, 2> pnt;
      for(unsigned j = 0; j < 2; j++) {
        pnt[j] = CoordTypeT((i & (1u << j)) ? targetRange.max(j) : targetRange.min(j));
      }
      transformedRange.involve(transform(pnt));
    }
    return transformedRange;
  }


  //! @brief Wrap a point coordinate to the source image (periodic tiling).
  //! @param sourcePoint The point to wrap
  //! @param realSourceRange The range of the source image
  //! @return The wrapped point, in [min, max) on each axis
  template <typename CoordTypeT, unsigned N>
  Point<CoordTypeT, N> wrapPoint(const Point<CoordTypeT, N> &sourcePoint, const Range<CoordTypeT, N> &realSourceRange)
  {
    Point<CoordTypeT, N> wrappedPoint = sourcePoint;
    for(unsigned i = 0; i < N; i++) {
      const CoordTypeT size = realSourceRange.size(i);
      if(size <= 0) {
        wrappedPoint[i] = realSourceRange.min(i);
        continue;
      }
      CoordTypeT t = std::fmod(sourcePoint[i] - realSourceRange.min(i), size);
      if(t < 0)
        t += size;
      wrappedPoint[i] = realSourceRange.min(i) + t;
    }
    return wrappedPoint;
  }

  //! @brief Mirror a point coordinate in the source image (reflect at each edge).
  //! @param sourcePoint The point to mirror
  //! @param realSourceRange The range of the source image
  //! @return The mirrored point, in [min, max] on each axis
  template <typename CoordTypeT, unsigned N>
  Point<CoordTypeT, N> mirrorPoint(const Point<CoordTypeT, N> &sourcePoint, const Range<CoordTypeT, N> &realSourceRange)
  {
    Point<CoordTypeT, N> mirroredPoint = sourcePoint;
    for(unsigned i = 0; i < N; i++) {
      const CoordTypeT size = realSourceRange.size(i);
      if(size <= 0) {
        mirroredPoint[i] = realSourceRange.min(i);
        continue;
      }
      // Reflection repeats with period 2*size; fold into [0, 2*size) then reflect the upper half.
      CoordTypeT t = std::fmod(sourcePoint[i] - realSourceRange.min(i), 2 * size);
      if(t < 0)
        t += 2 * size;
      if(t > size)
        t = 2 * size - t;
      mirroredPoint[i] = realSourceRange.min(i) + t;
    }
    return mirroredPoint;
  }

  //! @brief Enum for the strategy to use for points outside the source image
  enum class WarpWrapMode
  {
    Stop, //!< Stop the warp operation
    Leave,//!< Leave the target image unchanged, points are not filled or processed
    Fill, //!< Fill the target image with a fill value
    Clamp,//!< Clamp the point to the source image
    Wrap, //!< Wrap the point to the source image (experimental)
    Mirror//!< Mirror the point in the source image (experimental)
  };

  //! @brief Warp an image using a point transform.
  //! Iterates over every pixel in @p target. For each target pixel position p,
  //! computes source_p = transform(p), samples @p source at source_p, and writes
  //! the result to target[p]. The transform maps **target → source** coordinates.
  //!
  //! This function assumes the transform is projective, so straight lines
  //! are preserved to avoid pixel-by-pixel bounds checks.
  //! @param target The output image to fill (iterated on a grid).
  //! @param source The input image to sample from.
  //! @param transform Maps target pixel coordinates to source pixel coordinates.
  //! @param fillValue Value to use for out-of-bounds source pixels (WarpWrapMode::Fill).
  //! @param operation The operation to apply (default: assign source pixel to target).
  //! @param sampler Interpolation method for sub-pixel source positions (default: bilinear).
  //! @return True if all target pixels were filled from within the source bounds.
  template <
    WarpWrapMode wrapMode = WarpWrapMode::Fill,
    typename CoordTypeT = float,
    typename TargetArrayT,
    typename SourceArrayT,
    typename TransformT,
    typename FillTypeT = typename TargetArrayT::value_type,
    typename PointT = Point<CoordTypeT, SourceArrayT::dimensions>,
    typename SamplerT = InterpolateBilinear<SourceArrayT, PointT>,
    typename OperationT = AssignOp<typename TargetArrayT::value_type>,
    unsigned N = SourceArrayT::dimensions>
    requires WindowedArray<TargetArrayT, typename TargetArrayT::value_type, TargetArrayT::dimensions> &&
             WindowedArray<SourceArrayT, typename SourceArrayT::value_type, SourceArrayT::dimensions>
  bool warp(TargetArrayT &target,
            const SourceArrayT &source,
            const TransformT &transform,
            const FillTypeT &fillValue = {},
            OperationT &&operation = OperationT(),
            SamplerT &&sampler = SamplerT())
  {
    // Get the range of pixels the transformed points will sample from
    // Check if it is a projective transform
    auto realSourceRange = interpolationBounds<CoordTypeT>(source.range(), sampler);
    {
      const auto realSampleRange = [&]() {
        if constexpr(std::is_same_v<TransformT, Projection<CoordTypeT, 2>>)
          return projectedBounds(transform, target.range());// Allows for the line at infinity
        else
          return projectedBounds<TransformT, N, CoordTypeT>(transform, target.range());
      }();
      // Drift slack for the fast-path gate: projectedBounds evaluates target
      // corners directly, but WarpAffineIter / WarpProjectiveIter reach the
      // same corners by accumulating column-vector additions and drift by
      // O(eps * sampleRangeSize) per dim.  Without slack the assert below
      // can fire (and a release build would silently read out-of-bounds).
      CoordTypeT driftMargin = 0;
      for(unsigned j = 0; j < N; ++j) {
        driftMargin = std::max(driftMargin, realSampleRange.size(j));
      }
      driftMargin *= std::numeric_limits<CoordTypeT>::epsilon() * CoordTypeT(4);
      if(realSourceRange.shrink(driftMargin).contains(realSampleRange)) {
        // Iterate over the target image, no need for bounds check.
        for(auto it = beginWarpAs<CoordTypeT>(target, transform); it.valid();) {
          do {
            // Get the pixel value from the source image
            auto sourcePoint = it.warpedIndex();

            assert(realSourceRange.contains(sourcePoint));

            // Get the pixel value from the source image
            auto sourcePixel = sampler(source, sourcePoint);

            // Assign the pixel value to the target image
            operation(*it, sourcePixel);
          } while(it.next());
        }
        return true;
      }
    }
    {
      if constexpr(wrapMode == WarpWrapMode::Stop) {
        return false;
      } else {
        // Iterate over the target image
        // We could project the polygon and iterate over that.
        for(auto it = beginWarpAs<CoordTypeT>(target, transform); it.valid();) {
          do {
            // Get the point in the source image
            auto sourcePoint = it.warpedIndex();

            // Check if the source point is within the source image
            if constexpr(wrapMode == WarpWrapMode::Clamp || wrapMode == WarpWrapMode::Wrap || wrapMode == WarpWrapMode::Mirror) {
              // Bring the point into the source image, then sample it.
              // Explicit template arguments: Point's dimension is Eigen::Index but Eigen's own is int, so they
              // can't be deduced.
              if constexpr(wrapMode == WarpWrapMode::Clamp) {
                sourcePoint = clamp<CoordTypeT, IndexSizeT(N)>(sourcePoint, realSourceRange);
              } else if constexpr(wrapMode == WarpWrapMode::Wrap) {
                sourcePoint = wrapPoint<CoordTypeT, N>(sourcePoint, realSourceRange);
              } else {
                sourcePoint = mirrorPoint<CoordTypeT, N>(sourcePoint, realSourceRange);
              }
              operation(*it, sampler(source, sourcePoint));
            } else if constexpr(wrapMode == WarpWrapMode::Leave || wrapMode == WarpWrapMode::Fill) {
              // Check if the source point is within the source image
              if(realSourceRange.contains(sourcePoint)) {
                // Get the pixel value from the source image
                auto sourcePixel = sampler(source, sourcePoint);

                // Assign the pixel value to the target image
                operation(*it, sourcePixel);
              } else {
                if(wrapMode == WarpWrapMode::Fill) {
                  // Assign the fill value to the target image
                  operation(*it, fillValue);
                }
                // Otherwise WarpWrapMode::Leave, to leave the target image unchanged
              }
            }
          } while(it.next());
        }
      }
      return false;
    }
  }

}// namespace Ravl2
