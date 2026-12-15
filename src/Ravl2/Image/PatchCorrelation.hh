// This file is part of RAVL, Recognition And Vision Library
// file-header-ends-here
//! @file
//! @brief Normalised correlation of a small patch with a warped image, without making the warped patch.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include "Ravl2/Array.hh"
#include "Ravl2/Geometry/Affine.hh"
#include "Ravl2/Geometry/Projection.hh"

namespace Ravl2
{
  //! @brief The sums a normalised cross-correlation of pairs (a, b) needs.
  //! a is the patch, b the image sampled under the transform.
  struct CorrelationSums {
    std::size_t n = 0;//!< Number of pairs.
    double a = 0;     //!< Sum of a.
    double b = 0;     //!< Sum of b.
    double aa = 0;    //!< Sum of a squared.
    double bb = 0;    //!< Sum of b squared.
    double ab = 0;    //!< Sum of a times b.

    //! Add a pair.
    constexpr void add(double x, double y)
    {
      ++n;
      a += x;
      b += y;
      aa += x * x;
      bb += y * y;
      ab += x * y;
    }

    //! Combine with another set of sums.
    constexpr CorrelationSums &operator+=(const CorrelationSums &other)
    {
      n += other.n;
      a += other.a;
      b += other.b;
      aa += other.aa;
      bb += other.bb;
      ab += other.ab;
      return *this;
    }

    //! @brief Zero-mean normalised cross-correlation, in [-1, 1].
    //! @return 0 when there are no pairs or either side has no variance.
    [[nodiscard]] double zncc() const;
  };

  //! @brief A uint8 patch laid out for warpCorrelationSums.
  //! Make one per patch and reuse it: the layout and the patch's own sums are worked out once.
  //! It copies the patch's values when made, so make it after the patch's contents are final: a patch filled in
  //! afterwards (arrays share buffers, so through any handle) leaves it with the old values, and no error.
  class CorrelationPatch
  {
  public:
    CorrelationPatch() = default;

    //! Lay out a patch. Its index range is kept: transforms map patch coordinates to image coordinates.
    template <typename ArrayT>
      requires WindowedArray<ArrayT, uint8_t, 2>
    explicit CorrelationPatch(const ArrayT &patch)
        : mRange(patch.range()),
          mPadded((int(patch.range(1).size()) + mLanes - 1) / mLanes * mLanes)
    {
      if(mRange.empty())
        return;
      const int width = int(patch.range(1).size());
      mSteps.resize(std::size_t(mPadded));
      mWeights.resize(std::size_t(mPadded));
      for(int i = 0; i < mPadded; ++i) {
        mSteps[std::size_t(i)] = float(std::min(i, width - 1));
        mWeights[std::size_t(i)] = i < width ? 1.0f : 0.0f;
      }
      mValues.assign(std::size_t(mPadded) * std::size_t(patch.range(0).size()), 0.0f);
      std::size_t row = 0;
      for(int r : patch.range(0)) {
        for(int c : patch.range(1)) {
          const auto v = double(patch[r][c]);
          mValues[row + std::size_t(c - patch.range(1).min())] = float(v);
          mSumA += v;
          mSumAA += v * v;
        }
        row += std::size_t(mPadded);
      }
    }

    //! The patch's index range.
    [[nodiscard]] const IndexRange<2> &range() const { return mRange; }

    //! Number of pixels.
    [[nodiscard]] std::size_t size() const { return mRange.empty() ? 0 : std::size_t(mRange.area()); }

    //! Sum of the patch's values.
    [[nodiscard]] double sum() const { return mSumA; }

    //! Sum of the squares of the patch's values.
    [[nodiscard]] double sumOfSquares() const { return mSumAA; }

    //! Values row by row, each row padded with zeros to a whole number of lanes.
    [[nodiscard]] const std::vector<float> &values() const { return mValues; }

    //! Row length in values(), a multiple of lanes().
    [[nodiscard]] int paddedWidth() const { return mPadded; }

    //! Column offset of each value in a row from the row's start; past the row's end, the last pixel's.
    [[nodiscard]] const std::vector<float> &steps() const { return mSteps; }

    //! Weight of each value in a row: 1, or 0 past the row's end.
    [[nodiscard]] const std::vector<float> &weights() const { return mWeights; }

    //! Number of pixels worked on together.
    [[nodiscard]] static constexpr int lanes() { return mLanes; }

  private:
    static constexpr int mLanes = 4;
    IndexRange<2> mRange;
    int mPadded = 0;
    std::vector<float> mValues;
    std::vector<float> mSteps;
    std::vector<float> mWeights;
    double mSumA = 0;
    double mSumAA = 0;
  };

  namespace detail
  {
    //! A uint8 image as the kernel reads it.
    struct CorrelationSource {
      const uint8_t *first = nullptr;//!< The pixel at the range's minimum.
      IndexRange<2> range;
      std::ptrdiff_t stride = 0;//!< Between rows, in pixels.
    };

    [[nodiscard]] std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const CorrelationSource &source, const Projection<float, 2> &transform);
    [[nodiscard]] std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const CorrelationSource &source, const Affine<float, 2> &transform);

    template <typename ArrayT>
    [[nodiscard]] CorrelationSource correlationSource(const ArrayT &image)
    {
      if(image.range().empty())
        return {nullptr, image.range(), 0};
      return {&image[image.range(0).min()][image.range(1).min()], image.range(), image.stride(0)};
    }
  }// namespace detail

  //! @brief Correlation sums between a patch and an image sampled under a transform.
  //! For each patch pixel p, pairs patch[p] with source sampled bilinearly at transform(p); transform maps patch
  //! coordinates to source coordinates, as in warp(). The warped patch is never made.
  //!
  //! Agrees with warp<WarpWrapMode::Leave>(patch, source, transform, 0, op), where op adds each (patch, sample) pair
  //! to a CorrelationSums, to float rounding: ZNCC within 1e-4 of sampling in double. (warp() steps positions along
  //! a row in float and is itself up to ~1.5e-4 off, so the two can differ by that much.) Pixels are worked on 4 at a time
  //! (NEON, SSE, AVX), with float sums within a row and double sums across rows.
  //! @param patch The patch, laid out once with CorrelationPatch.
  //! @param source A uint8 image.
  //! @param transform Maps patch coordinates to source coordinates.
  //! @return The sums over the patch pixels that map inside the area the source can be bilinearly sampled in (as
  //! warp() with WarpWrapMode::Leave): n counts them, and a and aa are the patch's sums over them. std::nullopt if
  //! none does (including degenerate transforms). A patch partly outside takes a slower, masked path with the same
  //! arithmetic per pixel, so its sums change smoothly as it crosses the image's edge.
  //!
  //! Thread-safe: reads only its arguments.
  template <typename SourceArrayT>
    requires WindowedArray<SourceArrayT, uint8_t, 2>
  [[nodiscard]] std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const SourceArrayT &source, const Projection<float, 2> &transform)
  {
    return detail::warpCorrelationSums(patch, detail::correlationSource(source), transform);
  }

  //! @brief Correlation sums between a patch and an image sampled under an affine transform.
  //! As the Projection version.
  template <typename SourceArrayT>
    requires WindowedArray<SourceArrayT, uint8_t, 2>
  [[nodiscard]] std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const SourceArrayT &source, const Affine<float, 2> &transform)
  {
    return detail::warpCorrelationSums(patch, detail::correlationSource(source), transform);
  }

}// namespace Ravl2
