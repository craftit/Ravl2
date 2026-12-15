// This file is part of RAVL, Recognition And Vision Library
// file-header-ends-here

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include "Ravl2/Image/PatchCorrelation.hh"
#include "Ravl2/Image/Warp.hh"

namespace Ravl2
{
  double CorrelationSums::zncc() const
  {
    if(n == 0)
      return 0;
    const auto count = double(n);
    const double covariance = count * ab - a * b;
    const double varianceA = count * aa - a * a;
    const double varianceB = count * bb - b * b;
    if(varianceA <= 0 || varianceB <= 0)
      return 0;
    return std::clamp(covariance / std::sqrt(varianceA * varianceB), -1.0, 1.0);
  }

  namespace
  {
    constexpr int gLanes = CorrelationPatch::lanes();

    //! The homography as rows of floats: point (r, c) maps to (row0 . (r,c,1), row1 . (r,c,1)) / (row2 . (r,c,1)).
    struct Homography {
      float m[3][3];
    };

    //! Whether every patch pixel maps inside the area the source can be bilinearly sampled in.
    //! Like warp()'s fast-path test, with slack for the kernel evaluating each row from its start.
    bool insideSource(const Range<float, 2> &sampleRange, const IndexRange<2> &sourceRange)
    {
      Range<float, 2> bounds;
      for(unsigned i = 0; i < 2; ++i)
        bounds[i] = Range<float, 1>(float(sourceRange[i].min()), float(sourceRange[i].max()));
      bounds = bounds.shrinkMax(std::numeric_limits<float>::epsilon() * 4096);
      float magnitude = 1;
      for(unsigned i = 0; i < 2; ++i) {
        if(!std::isfinite(sampleRange.min(i)) || !std::isfinite(sampleRange.max(i)))
          return false;
        magnitude = std::max({magnitude, std::abs(sampleRange.min(i)), std::abs(sampleRange.max(i))});
      }
      // Only the upper side needs slack: a position a rounding error below the first row or column truncates to
      // it, with a fraction of about 0.
      const float slack = magnitude * std::numeric_limits<float>::epsilon() * 16;
      return bounds.shrinkMax(slack).contains(sampleRange);
    }

#if defined(__GNUC__)
    // GCC and Clang vector extensions: NEON, SSE or AVX code from one source.
    typedef float FloatV __attribute__((vector_size(gLanes * sizeof(float))));
    typedef int IntV __attribute__((vector_size(gLanes * sizeof(int))));

    float horizontalSum(FloatV v)
    {
      float total = 0;
      for(int k = 0; k < gLanes; ++k)
        total += v[k];
      return total;
    }
#endif

    //! The kernel. Source positions are taken relative to the source's first pixel.
    //! Unmasked, every position is known to be inside (insideSource()): non-negative, so truncation is floor, and
    //! the patch's own sums are the prepared ones. Masked, each pixel is used only if its position is inside the
    //! area warp() samples (the first to the last pixel centre, less warp()'s epsilon at the top), and the patch's
    //! sums and n count those pixels. Both do the same arithmetic per pixel, and a patch's float row sums of its
    //! bytes and squares are exact, so a wholly inside patch gives identical sums either way: no seam at the edge.
    template <bool projective, bool masked>
    CorrelationSums correlate(const CorrelationPatch &patch, const detail::CorrelationSource &source, const Homography &h)
    {
      const IndexRange<2> &range = patch.range();
      [[maybe_unused]] const int width = int(range.range(1).size());
      const int padded = patch.paddedWidth();
      const auto stride = int(source.stride);
      const uint8_t *first = source.first;
      const float rowOrigin = float(source.range.min(0));
      const float colOrigin = float(source.range.min(1));
      // As interpolationBounds() for bilinear sampling, relative to the first pixel.
      const float edge = std::numeric_limits<float>::epsilon() * 4096;
      [[maybe_unused]] const float rowLimit = (float(source.range.max(0)) - edge) - rowOrigin;
      [[maybe_unused]] const float colLimit = (float(source.range.max(1)) - edge) - colOrigin;
      const int c0 = range.min(1);

      const float *steps = patch.steps().data();
      [[maybe_unused]] const float *weights = patch.weights().data();

      CorrelationSums sums;
      if constexpr(!masked) {
        sums.n = patch.size();
        sums.a = patch.sum();
        sums.aa = patch.sumOfSquares();
      }
      double count = 0;
      const float *values = patch.values().data();
      for(int r : range.range(0)) {
        const auto fr = float(r);
        const auto fc = float(c0);
        // Source position of the row's first pixel, and the step along the row.
        const float hr0 = h.m[0][0] * fr + h.m[0][1] * fc + h.m[0][2] - (projective ? 0.0f : rowOrigin);
        const float hc0 = h.m[1][0] * fr + h.m[1][1] * fc + h.m[1][2] - (projective ? 0.0f : colOrigin);
        const float hw0 = h.m[2][0] * fr + h.m[2][1] * fc + h.m[2][2];
        const float hr1 = h.m[0][1], hc1 = h.m[1][1], hw1 = h.m[2][1];
#if defined(__GNUC__)
        FloatV sumA = {}, sumAA = {}, sumB = {}, sumBB = {}, sumAB = {}, sumN = {};
        for(int base = 0; base < padded; base += gLanes) {
          FloatV step, weight, av;
          std::memcpy(&step, steps + base, sizeof(step));
          std::memcpy(&weight, weights + base, sizeof(weight));
          std::memcpy(&av, values + base, sizeof(av));
          FloatV sr, sc;
          if constexpr(projective) {
            const FloatV w = hw0 + step * hw1;
            sr = (hr0 + step * hr1) / w - rowOrigin;
            sc = (hc0 + step * hc1) / w - colOrigin;
          } else {
            sr = hr0 + step * hr1;
            sc = hc0 + step * hc1;
          }
          if constexpr(masked) {
            // Outside (or NaN): weight 0, and the first pixel read in its place.
            const IntV inside = (sr >= 0.0f) & (sr <= rowLimit) & (sc >= 0.0f) & (sc <= colLimit);
            sr = std::bit_cast<FloatV>(std::bit_cast<IntV>(sr) & inside);
            sc = std::bit_cast<FloatV>(std::bit_cast<IntV>(sc) & inside);
            weight = std::bit_cast<FloatV>(std::bit_cast<IntV>(weight) & inside);
            av *= weight;
          }
          const IntV ir = __builtin_convertvector(sr, IntV);
          const IntV ic = __builtin_convertvector(sc, IntV);
          const FloatV u = sr - __builtin_convertvector(ir, FloatV);
          const FloatV v = sc - __builtin_convertvector(ic, FloatV);
#if defined(__SSE4_1__) || defined(__ARM_NEON)
          const IntV offset = ir * stride + ic;
#endif
          IntV q00, q01, q10, q11;
          for(int k = 0; k < gLanes; ++k) {
#if defined(__SSE4_1__) || defined(__ARM_NEON)
            const uint8_t *p = first + offset[k];
#else
            // Scalar offsets: SSE2 has no 32-bit vector multiply.
            const uint8_t *p = first + std::ptrdiff_t(ir[k]) * stride + ic[k];
#endif
            assert(ir[k] >= 0 && ir[k] + 1 < source.range.range(0).size() && ic[k] >= 0 && ic[k] + 1 < source.range.range(1).size());
            q00[k] = p[0];
            q01[k] = p[1];
            q10[k] = p[stride];
            q11[k] = p[stride + 1];
          }
          const FloatV p00 = __builtin_convertvector(q00, FloatV), p01 = __builtin_convertvector(q01, FloatV);
          const FloatV p10 = __builtin_convertvector(q10, FloatV), p11 = __builtin_convertvector(q11, FloatV);
          const FloatV upper = p00 + v * (p01 - p00);
          const FloatV lower = p10 + v * (p11 - p10);
          const FloatV b = (upper + u * (lower - upper)) * weight;
          if constexpr(masked) {
            sumA += av;
            sumAA += av * av;
            sumN += weight;
          }
          sumB += b;
          sumBB += b * b;
          sumAB += av * b;
        }
        if constexpr(masked) {
          sums.a += double(horizontalSum(sumA));
          sums.aa += double(horizontalSum(sumAA));
          count += double(horizontalSum(sumN));
        }
        sums.b += double(horizontalSum(sumB));
        sums.bb += double(horizontalSum(sumBB));
        sums.ab += double(horizontalSum(sumAB));
#else
        float sumA = 0, sumAA = 0, sumB = 0, sumBB = 0, sumAB = 0, sumN = 0;
        for(int i = 0; i < width; ++i) {
          const float step = steps[i];
          float sr, sc;
          if constexpr(projective) {
            const float w = hw0 + step * hw1;
            sr = (hr0 + step * hr1) / w - rowOrigin;
            sc = (hc0 + step * hc1) / w - colOrigin;
          } else {
            sr = hr0 + step * hr1;
            sc = hc0 + step * hc1;
          }
          if constexpr(masked) {
            if(!(sr >= 0.0f && sr <= rowLimit && sc >= 0.0f && sc <= colLimit))
              continue;
          }
          const int ir = int(sr), ic = int(sc);
          const float u = sr - float(ir), v = sc - float(ic);
          const uint8_t *p = first + std::ptrdiff_t(ir) * stride + ic;
          const float upper = float(p[0]) + v * (float(p[1]) - float(p[0]));
          const float lower = float(p[stride]) + v * (float(p[stride + 1]) - float(p[stride]));
          const float b = upper + u * (lower - upper);
          const float av = values[i];
          sumA += av;
          sumAA += av * av;
          sumN += 1;
          sumB += b;
          sumBB += b * b;
          sumAB += av * b;
        }
        if constexpr(masked) {
          sums.a += double(sumA);
          sums.aa += double(sumAA);
          count += double(sumN);
        }
        sums.b += double(sumB);
        sums.bb += double(sumBB);
        sums.ab += double(sumAB);
#endif
        values += padded;
      }
      if constexpr(masked)
        sums.n = std::size_t(count);
      return sums;
    }

    //! Wholly inside: the unmasked kernel; otherwise the masked one; nothing inside: nullopt.
    template <bool projective>
    std::optional<CorrelationSums> correlateAny(const CorrelationPatch &patch, const detail::CorrelationSource &source, const Homography &h, bool whollyInside)
    {
      if(whollyInside)
        return correlate<projective, false>(patch, source, h);
      auto sums = correlate<projective, true>(patch, source, h);
      if(sums.n == 0)
        return std::nullopt;
      return sums;
    }
  }// namespace

  namespace detail
  {
    std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const CorrelationSource &source, const Projection<float, 2> &transform)
    {
      if(patch.size() == 0)
        return CorrelationSums {};
      if(source.range.range(0).size() < 2 || source.range.range(1).size() < 2)
        return std::nullopt;// Nothing can be bilinearly sampled.
      const Matrix<float, 3, 3> m = transform.homography();
      Homography h {};
      for(int i = 0; i < 3; ++i)
        for(int j = 0; j < 3; ++j)
          h.m[i][j] = m(i, j);
      return correlateAny<true>(patch, source, h, insideSource(projectedBounds(transform, patch.range()), source.range));
    }

    std::optional<CorrelationSums> warpCorrelationSums(const CorrelationPatch &patch, const CorrelationSource &source, const Affine<float, 2> &transform)
    {
      if(patch.size() == 0)
        return CorrelationSums {};
      if(source.range.range(0).size() < 2 || source.range.range(1).size() < 2)
        return std::nullopt;// Nothing can be bilinearly sampled.
      const Matrix<float, 2, 2> &sr = transform.SRMatrix();
      const Vector<float, 2> &t = transform.translation();
      const Homography h {{{sr(0, 0), sr(0, 1), t[0]}, {sr(1, 0), sr(1, 1), t[1]}, {0.0f, 0.0f, 1.0f}}};
      return correlateAny<false>(patch, source, h, insideSource(projectedBounds<Affine<float, 2>, 2, float>(transform, patch.range()), source.range));
    }
  }// namespace detail

}// namespace Ravl2
