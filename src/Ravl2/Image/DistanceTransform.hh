//! @file DistanceTransform.hh
//! @brief Exact Euclidean distance transforms of images and masks, unsigned and signed.
//!
//! Distances are in pixels, from pixel centre to pixel centre, exact (Felzenszwalb and Huttenlocher's lower envelope
//! of parabolas, one pass along rows and one along columns), in time linear in the number of pixels. They are
//! computed over the image's own range, which may start anywhere (a clipped view keeps its parent's coordinates),
//! and returned over the same range.
//!
//! "Set" pixels are those a predicate picks, or for a mask those that are non-zero.
//!
//! - squaredDistanceToSet(): 0 at set pixels, and infinite everywhere if none is set.
//! - distanceToSet(): its square root.
//! - signedDistance(): negative inside (the set), positive outside, measured as SignedDistanceT says. With
//!   SignedDistanceT::ToSurface (the default), zero on the edge between pixels: a pixel inside is
//!   0.5 - (distance to the nearest outside pixel), one outside (distance to the nearest inside pixel) - 0.5. Infinite
//!   everywhere if nothing is inside, minus infinity if everything is.
//!
//! The overloads that take an output array and a DistanceTransformWorkspace allocate nothing once both have the
//! image's range; the output is replaced if its range differs. A workspace is not thread-safe: use one per thread.
//!
//! @code
//! DistanceTransformWorkspace workspace;
//! Array<float, 2> field;
//! signedDistance(field, clip(silhouette, box), workspace); // negative inside, in pixels
//! @endcode

#pragma once

#include <cmath>
#include <concepts>
#include <limits>
#include <vector>
#include "Ravl2/Array.hh"
#include "Ravl2/Concepts.hh"
#include "Ravl2/DistanceTransform.hh"

namespace Ravl2
{
  //! Reusable buffers for the distance transforms. Not thread-safe.
  class DistanceTransformWorkspace
  {
  public:
    DistanceTransformWorkspace() = default;

    //! @cond internal
    Array<double, 2> mCost;//!< The squared distances along rows.
    Array<float, 2> mOther;//!< For signed distances: the squared distance to the outside.
    std::vector<double> mLine;
    std::vector<double> mOut;
    DistanceLineScratch mScratch;
    //! @endcond
  };

  namespace detail
  {
    //! A row of 0 (set) and infinity, in place: the squared distance along the row to the nearest 0.
    void rowSquaredDistances(double *row, size_t width);

    //! Fill workspace.mCost over the image's range with the squared distance along each row to the nearest pixel
    //! where isSet(pixel) == setValue (infinity if the row has none).
    template <typename ArrayT, typename SetT>
    void fillDistanceCost(DistanceTransformWorkspace &workspace, const ArrayT &image, SetT &&isSet, bool setValue)
    {
      const IndexRange<2> &range = image.range();
      if(workspace.mCost.range() != range)
        workspace.mCost = Array<double, 2>(range, uninitialised);
      if(range.empty())
        return;
      constexpr double inf = std::numeric_limits<double>::infinity();
      for(int r : range[0]) {
        const auto *in = &image[Index<2>(r, range[1].min())];// rows are contiguous
        double *cost = &workspace.mCost[r][range[1].min()];
        const auto width = static_cast<size_t>(range[1].size());
        for(size_t c = 0; c < width; c++)
          cost[c] = (static_cast<bool>(isSet(in[c])) == setValue) ? 0.0 : inf;
        rowSquaredDistances(cost, width);
      }
    }

    //! The squared distance transform from workspace.mCost (squared distances along rows) into out, over the
    //! same range.
    void squaredDistanceFromCost(Array<float, 2> &out, DistanceTransformWorkspace &workspace);

    //! Combine the squared distances to the inside (in out) and to the outside (in workspace.mOther) into signed
    //! distances, in out.
    void combineSignedDistance(Array<float, 2> &out, const DistanceTransformWorkspace &workspace, SignedDistanceT measure);

    //! A mask's set pixels: non-zero ones.
    struct NonZero {
      template <typename PixelT>
      bool operator()(const PixelT &value) const
      {
        return value != PixelT {};
      }
    };
  }// namespace detail

  //! @brief Squared distance, in pixels, from each pixel to the nearest pixel for which isSet(pixel) is true.
  //! 0 at set pixels; infinite everywhere if none is set.
  template <typename ArrayT, typename SetT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2> && std::predicate<SetT &, const typename ArrayT::value_type &>
  void squaredDistanceToSet(Array<float, 2> &out, const ArrayT &image, SetT &&isSet, DistanceTransformWorkspace &workspace)
  {
    detail::fillDistanceCost(workspace, image, isSet, true);
    detail::squaredDistanceFromCost(out, workspace);
  }

  //! @brief Squared distance, in pixels, from each pixel of a mask to the nearest non-zero pixel.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  void squaredDistanceToSet(Array<float, 2> &out, const ArrayT &mask, DistanceTransformWorkspace &workspace)
  {
    squaredDistanceToSet(out, mask, detail::NonZero {}, workspace);
  }

  //! @brief Squared distance, in pixels, from each pixel of a mask to the nearest non-zero pixel.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  [[nodiscard]] Array<float, 2> squaredDistanceToSet(const ArrayT &mask)
  {
    DistanceTransformWorkspace workspace;
    Array<float, 2> out;
    squaredDistanceToSet(out, mask, detail::NonZero {}, workspace);
    return out;
  }

  //! @brief Distance, in pixels, from each pixel to the nearest pixel for which isSet(pixel) is true.
  //! 0 at set pixels; infinite everywhere if none is set.
  template <typename ArrayT, typename SetT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2> && std::predicate<SetT &, const typename ArrayT::value_type &>
  void distanceToSet(Array<float, 2> &out, const ArrayT &image, SetT &&isSet, DistanceTransformWorkspace &workspace)
  {
    squaredDistanceToSet(out, image, isSet, workspace);
    const IndexRange<2> &range = out.range();
    if(range.empty())
      return;
    for(int r : range[0]) {
      float *row = &out[r][range[1].min()];
      for(int c = 0; c < range[1].size(); c++)
        row[c] = std::sqrt(row[c]);
    }
  }

  //! @brief Distance, in pixels, from each pixel of a mask to the nearest non-zero pixel.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  void distanceToSet(Array<float, 2> &out, const ArrayT &mask, DistanceTransformWorkspace &workspace)
  {
    distanceToSet(out, mask, detail::NonZero {}, workspace);
  }

  //! @brief Distance, in pixels, from each pixel of a mask to the nearest non-zero pixel.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  [[nodiscard]] Array<float, 2> distanceToSet(const ArrayT &mask)
  {
    DistanceTransformWorkspace workspace;
    Array<float, 2> out;
    distanceToSet(out, mask, detail::NonZero {}, workspace);
    return out;
  }

  //! @brief Signed distance, in pixels: negative inside (where isInside(pixel)), positive outside.
  //! See the top of this file for how it is measured, and for an empty or full inside.
  template <typename ArrayT, typename InsideT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2> && std::predicate<InsideT &, const typename ArrayT::value_type &>
  void signedDistance(Array<float, 2> &out, const ArrayT &image, InsideT &&isInside, DistanceTransformWorkspace &workspace,
                      SignedDistanceT measure = SignedDistanceT::ToSurface)
  {
    // To the outside first, kept in mOther, then to the inside, in out.
    detail::fillDistanceCost(workspace, image, isInside, false);
    detail::squaredDistanceFromCost(workspace.mOther, workspace);
    detail::fillDistanceCost(workspace, image, isInside, true);
    detail::squaredDistanceFromCost(out, workspace);
    detail::combineSignedDistance(out, workspace, measure);
  }

  //! @brief Signed distance of a mask, in pixels: negative inside (non-zero pixels), positive outside.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  void signedDistance(Array<float, 2> &out, const ArrayT &mask, DistanceTransformWorkspace &workspace,
                      SignedDistanceT measure = SignedDistanceT::ToSurface)
  {
    signedDistance(out, mask, detail::NonZero {}, workspace, measure);
  }

  //! @brief Signed distance of a mask, in pixels: negative inside (non-zero pixels), positive outside.
  template <typename ArrayT>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  [[nodiscard]] Array<float, 2> signedDistance(const ArrayT &mask, SignedDistanceT measure = SignedDistanceT::ToSurface)
  {
    DistanceTransformWorkspace workspace;
    Array<float, 2> out;
    signedDistance(out, mask, detail::NonZero {}, workspace, measure);
    return out;
  }

}// namespace Ravl2
