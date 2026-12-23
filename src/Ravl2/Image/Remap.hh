//! @file Remap.hh
//! @brief Resampling an image through a map of source positions, and the map that undistorts a camera's images.
//!
//! A map holds, for each pixel of the result, the point of the source image it is taken from, in the source's own
//! coordinates. remap() samples the source there; undistortMap() makes the map that removes a camera's lens
//! distortion, keeping its intrinsics, as OpenCV's initUndistortRectifyMap(K, dist, no rotation, K, ...).
//!
//! Coordinates: everything here is in Ravl2's order, (row, col), with pixel centres at whole numbers. OpenCV's
//! maps hold the same positions in the other order: its mapX is our col, its mapY our row (OpenCV's (x, y) is
//! (col, row)). Pixel centres are at whole numbers in both, so the order is the only difference. A
//! PinholeCamera4 made with fromParameters<CameraCoordinateSystemT::OpenCV>(cx, cy, fx, fy, ...) takes OpenCV's
//! intrinsics (x horizontal) and still projects to Ravl2 (row, col) points.
//!
//! remap() samples through a RemapTable: the map prepared for speed, with each point as its top-left pixel and
//! the fractions in 1/2048 of a pixel (truncated, so a sample is at most 1/2048 pixel up or left of the map's
//! point; OpenCV's fixed-point maps use 1/32). remap() with a RemapMap makes the table each call; for live
//! video make it once, and remap each frame into the same output array: nothing is then allocated.
//!
//! Speed: images of 1 to 4 one-byte channels (bilinear) and pixels of 1, 2, 3, 4 or 8 bytes (nearest) go through
//! loops that work a block of pixels at a time, which compilers vectorise (on x86-64, AVX2 is chosen at run time
//! where the CPU has it). They use integer arithmetic only, so every build and instruction set gives the same
//! bytes. On one core they take about as long as cv::remap with OpenCV's fixed-point maps.
//! @code
//! const RemapTable undistort(undistortMap(camera, frame.range()));// camera: PinholeCamera4 (k1 k2 p1 p2 k3)
//! Array<PixelRGB8, 2> colour;
//! remap(colour, frame, undistort, RemapSampling::Bilinear);
//! remap(depthOut, depth, undistort, RemapSampling::Nearest);// depth is never blended across an edge
//! @endcode
//! Undistorting a camera without distortion still resamples (to the same pixels); skipping it is the caller's
//! choice.

#pragma once

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>
#include "Ravl2/Array.hh"
#include "Ravl2/Concepts.hh"
#include "Ravl2/Geometry/Geometry.hh"

namespace Ravl2
{
  //! How remap() takes a value from the source.
  enum class RemapSampling
  {
    //! Bilinear: from the four pixels around the point. Where some of them are outside the source, they count as
    //! the outside value (as OpenCV's BORDER_CONSTANT). Integer pixels are rounded to the nearest value.
    Bilinear,
    //! The pixel whose centre is nearest the point (a point exactly half way rounds up). Values are never blended:
    //! for depth, labels and masks.
    Nearest
  };

  //! A map of source points for each pixel of a result: Ravl2 (row, col), in the source's coordinates; NaN for
  //! none. (OpenCV's mapY is the row, its mapX the col.)
  using RemapMap = Array<Point<float, 2>, 2>;

  //! @brief A RemapMap prepared for remap(): for each output pixel, the source pixel at or above and left of its
  //! point (Ravl2 row, col), and how far beyond it the point is, in 1/2048 of a pixel (truncated).
  //! Read-only once made, so one table can be used by several threads at once.
  class RemapTable
  {
  public:
    //! Fractions are in units of 1 / fractionScale of a pixel.
    static constexpr int fractionBits = 11;
    static constexpr int fractionScale = 1 << fractionBits;

    struct Entry {
      int32_t row = noPoint;//!< Source row at or above the point; noPoint for none (NaN, or far outside)
      int32_t col = 0;      //!< Source col at or left of the point
      uint16_t rowFraction = 0;
      uint16_t colFraction = 0;
    };
    static constexpr int32_t noPoint = std::numeric_limits<int32_t>::min();

    RemapTable() = default;

    //! Prepare a map.
    explicit RemapTable(const RemapMap &map);

    //! The output pixels.
    [[nodiscard]] const IndexRange<2> &range() const
    {
      return mEntries.range();
    }

    [[nodiscard]] const Array<Entry, 2> &entries() const
    {
      return mEntries;
    }

  private:
    Array<Entry, 2> mEntries;
  };

  namespace detail
  {
    //! The number of channels in a pixel: 1 for numbers.
    template <typename PixelT>
    constexpr size_t remapChannels()
    {
      if constexpr(std::is_arithmetic_v<PixelT>)
        return 1;
      else
        return PixelT::channel_count;
    }

    template <typename PixelT>
    constexpr auto &remapChannel(PixelT &pixel, [[maybe_unused]] size_t channel)
    {
      if constexpr(std::is_arithmetic_v<PixelT>)
        return pixel;
      else
        return pixel[static_cast<Eigen::Index>(channel)];
    }

    template <typename PixelT>
    using RemapChannelT = std::remove_cvref_t<decltype(remapChannel(std::declval<PixelT &>(), 0))>;

    //! A blend of four pixels, top-left, top-right, bottom-left, bottom-right, at fractions u (down) and t
    //! (across) in 1/2048 of a pixel; integer channels rounded to the nearest value (half up).
    template <typename PixelT>
    PixelT remapBlend(const PixelT &a, const PixelT &b, const PixelT &c, const PixelT &d, int u, int t)
    {
      constexpr int scale = RemapTable::fractionScale;
      using ChannelT = RemapChannelT<PixelT>;
      PixelT result {};
      if constexpr(std::is_integral_v<ChannelT> && sizeof(ChannelT) == 1) {
        // Exact in 32 bits: 255 * 2^22 < 2^31.
        constexpr int shift = 2 * RemapTable::fractionBits;
        for(size_t k = 0; k < remapChannels<PixelT>(); k++) {
          const int top = int(remapChannel(a, k)) * (scale - t) + int(remapChannel(b, k)) * t;
          const int bottom = int(remapChannel(c, k)) * (scale - t) + int(remapChannel(d, k)) * t;
          remapChannel(result, k) = static_cast<ChannelT>((top * (scale - u) + bottom * u + (1 << (shift - 1))) >> shift);
        }
      } else if constexpr(std::is_integral_v<ChannelT>) {
        constexpr int shift = 2 * RemapTable::fractionBits;
        for(size_t k = 0; k < remapChannels<PixelT>(); k++) {
          const int64_t top = int64_t(remapChannel(a, k)) * (scale - t) + int64_t(remapChannel(b, k)) * t;
          const int64_t bottom = int64_t(remapChannel(c, k)) * (scale - t) + int64_t(remapChannel(d, k)) * t;
          remapChannel(result, k) = static_cast<ChannelT>((top * (scale - u) + bottom * u + (int64_t(1) << (shift - 1))) >> shift);
        }
      } else {
        const float fu = float(u) / float(scale);
        const float ft = float(t) / float(scale);
        for(size_t k = 0; k < remapChannels<PixelT>(); k++) {
          const float top = float(remapChannel(a, k)) * (1 - ft) + float(remapChannel(b, k)) * ft;
          const float bottom = float(remapChannel(c, k)) * (1 - ft) + float(remapChannel(d, k)) * ft;
          remapChannel(result, k) = static_cast<ChannelT>(top * (1 - fu) + bottom * fu);
        }
      }
      return result;
    }
    //! Whether a pixel is 1 to 4 one-byte channels with nothing else (laid out as the bytes themselves, as Ravl2's
    //! pixels, which aren't trivially copyable only because Eigen declares their copies): these go through
    //! remapRowBilinearBytes().
    template <typename PixelT>
    constexpr bool remapBytePixel()
    {
      using ChannelT = RemapChannelT<PixelT>;
      constexpr size_t channels = remapChannels<PixelT>();
      return std::is_integral_v<ChannelT> && sizeof(ChannelT) == 1 && channels >= 1 && channels <= 4 && sizeof(PixelT) == channels
        && std::is_standard_layout_v<PixelT>;
    }

    //! A source image of one-byte channels, by address.
    struct RemapBytes {
      const uint8_t *base = nullptr;//!< The pixel at (rowMin, colMin)
      std::ptrdiff_t rowStride = 0; //!< Bytes from one row to the next
      int rowMin = 0;
      int rowMax = 0;
      int colMin = 0;
      int colMax = 0;
      int channels = 1;//!< Channels of one byte each (bilinear); bytes per pixel (nearest)
    };

    //! One output row of bilinear samples of one-byte channels: the same values as remapBlend(), computed a block of
    //! pixels at a time so the arithmetic vectorises (with AVX2 where the CPU has it). Integer arithmetic, so the
    //! same bytes on every instruction set.
    void remapRowBilinearBytes(uint8_t *out, const RemapTable::Entry *entries, size_t width, const RemapBytes &source, const uint8_t *outside);

    //! Whether nearest sampling can copy a pixel as its bytes: 1, 2, 3, 4 or 8 of them, laid out as the bytes themselves.
    template <typename PixelT>
    constexpr bool remapNearestBytes()
    {
      constexpr size_t n = sizeof(PixelT);
      return (n == 1 || n == 2 || n == 3 || n == 4 || n == 8) && std::is_standard_layout_v<PixelT> && !std::is_polymorphic_v<PixelT>;
    }

    //! One output row of nearest samples, copying source.channels bytes per pixel (1, 2, 3, 4 or 8): the same as the
    //! generic loop, with the positions worked out a block at a time so they vectorise.
    void remapRowNearestBytes(uint8_t *out, const RemapTable::Entry *entries, size_t width, const RemapBytes &source, const uint8_t *outside);
  }// namespace detail

  //! @brief Resample an image through a prepared map: out[i] is the source sampled at the table's point i.
  //! The output takes the table's range (replaced if its range differs). Points outside the source give 'outside'.
  //! Thread-safe for different outputs.
  //! @param out The result, over the table's range.
  //! @param source The image sampled; its range may start anywhere.
  //! @param table For each output pixel, the source point (Ravl2 row, col).
  //! @param sampling Bilinear or nearest.
  //! @param outside The value for points outside the source.
  template <typename ArrayT, typename PixelT = typename ArrayT::value_type>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  void remap(Array<PixelT, 2> &out, const ArrayT &source, const RemapTable &table, RemapSampling sampling, const PixelT &outside = PixelT {})
  {
    const IndexRange<2> &range = table.range();
    if(out.range() != range)
      out = Array<PixelT, 2>(range, uninitialised);
    if(range.empty())
      return;
    const IndexRange<2> &from = source.range();
    if(from.empty()) {
      fill(out, outside);
      return;
    }
    const int rowMin = from[0].min();
    const int rowMax = from[0].max();
    const int colMin = from[1].min();
    const int colMax = from[1].max();
    const auto width = static_cast<size_t>(range[1].size());
    constexpr int half = RemapTable::fractionScale / 2;
    // Pixels by address: rows are contiguous, rowStride elements apart.
    const PixelT *base = &source[Index<2>(rowMin, colMin)];
    const std::ptrdiff_t rowStride = source.strides()[0];
    const auto at = [&](int r, int c) -> const PixelT & {
      return base[std::ptrdiff_t(r - rowMin) * rowStride + std::ptrdiff_t(c - colMin)];
    };
    // In 64 bits, so noPoint and its neighbours can't overflow.
    const auto inside = [&](int64_t r, int64_t c) { return r >= rowMin && r <= rowMax && c >= colMin && c <= colMax; };
    if constexpr(detail::remapNearestBytes<PixelT>()) {
      // Byte offsets within 32 bits, for the block-wise positions.
      if(sampling == RemapSampling::Nearest && int64_t(from[0].size()) * rowStride * int64_t(sizeof(PixelT)) < int64_t(1) << 31) {
        const detail::RemapBytes bytes {reinterpret_cast<const uint8_t *>(base), rowStride * std::ptrdiff_t(sizeof(PixelT)), rowMin, rowMax, colMin, colMax,
                                        int(sizeof(PixelT))};
        for(int r : range[0])
          detail::remapRowNearestBytes(reinterpret_cast<uint8_t *>(&out[r][range[1].min()]), &table.entries()[r][range[1].min()], width, bytes,
                                       reinterpret_cast<const uint8_t *>(&outside));
        return;
      }
    }
    if constexpr(detail::remapBytePixel<PixelT>()) {
      if(sampling == RemapSampling::Bilinear) {
        const detail::RemapBytes bytes {reinterpret_cast<const uint8_t *>(base), rowStride * std::ptrdiff_t(sizeof(PixelT)), rowMin, rowMax, colMin, colMax,
                                        int(detail::remapChannels<PixelT>())};
        for(int r : range[0])
          detail::remapRowBilinearBytes(reinterpret_cast<uint8_t *>(&out[r][range[1].min()]), &table.entries()[r][range[1].min()], width, bytes,
                                        reinterpret_cast<const uint8_t *>(&outside));
        return;
      }
    }
    for(int r : range[0]) {
      const RemapTable::Entry *entries = &table.entries()[r][range[1].min()];
      PixelT *row = &out[r][range[1].min()];
      if(sampling == RemapSampling::Nearest) {
        for(size_t c = 0; c < width; c++) {
          const RemapTable::Entry &e = entries[c];
          // floor(p + 0.5): the next pixel when the fraction is at least a half.
          const int64_t nr = int64_t(e.row) + int64_t(e.rowFraction >= half);
          const int64_t nc = int64_t(e.col) + int64_t(e.colFraction >= half);
          row[c] = inside(nr, nc) ? at(int(nr), int(nc)) : outside;
        }
        continue;
      }
      for(size_t c = 0; c < width; c++) {
        const RemapTable::Entry &e = entries[c];
        const int r0 = e.row;
        const int c0 = e.col;
        if(r0 >= rowMin && r0 < rowMax && c0 >= colMin && c0 < colMax) {
          const PixelT *top = &at(r0, c0);
          const PixelT *bottom = top + rowStride;
          row[c] = detail::remapBlend(top[0], top[1], bottom[0], bottom[1], e.rowFraction, e.colFraction);
        } else if(e.row != RemapTable::noPoint && int64_t(r0) >= int64_t(rowMin) - 1 && r0 <= rowMax && int64_t(c0) >= int64_t(colMin) - 1
                  && c0 <= colMax) {
          // At the source's edge: neighbours outside count as 'outside'.
          auto value = [&](int64_t rr, int64_t cc) -> const PixelT & { return inside(rr, cc) ? at(int(rr), int(cc)) : outside; };
          row[c] = detail::remapBlend(value(r0, c0), value(r0, int64_t(c0) + 1), value(int64_t(r0) + 1, c0),
                                      value(int64_t(r0) + 1, int64_t(c0) + 1), e.rowFraction, e.colFraction);
        } else {
          row[c] = outside;
        }
      }
    }
  }

  //! @brief Resample an image through a map, preparing the table for this call (see the RemapTable overload).
  template <typename ArrayT, typename PixelT = typename ArrayT::value_type>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2>
  void remap(Array<PixelT, 2> &out, const ArrayT &source, const RemapMap &map, RemapSampling sampling, const PixelT &outside = PixelT {})
  {
    remap(out, source, RemapTable(map), sampling, outside);
  }

  //! @brief Resample an image through a map or table, returning the result.
  template <typename ArrayT, typename MapT, typename PixelT = typename ArrayT::value_type>
    requires WindowedArray<ArrayT, typename ArrayT::value_type, 2> && (std::same_as<MapT, RemapMap> || std::same_as<MapT, RemapTable>)
  [[nodiscard]] Array<PixelT, 2> remap(const ArrayT &source, const MapT &map, RemapSampling sampling, const PixelT &outside = PixelT {})
  {
    Array<PixelT, 2> out;
    remap(out, source, map, sampling, outside);
    return out;
  }

  //! @brief The map that removes a camera's lens distortion, keeping its intrinsics.
  //! map[i] = camera.distort(i): the point of the camera's own (distorted) image that the undistorted pixel i shows,
  //! both Ravl2 (row, col). The same as OpenCV's initUndistortRectifyMap(K, dist, no rotation, K, size, CV_32FC1)
  //! for a PinholeCamera4 (positions computed in the camera's precision, stored as float).
  //! @param camera Any camera with distort(), from undistorted to distorted image points (row, col).
  //! @param range The undistorted image's pixels, usually the camera's frame.
  template <typename CameraT>
  void undistortMap(RemapMap &map, const CameraT &camera, const IndexRange<2> &range)
  {
    using RealT = typename CameraT::ValueT;
    if(map.range() != range)
      map = RemapMap(range, uninitialised);
    if(range.empty())
      return;
    for(int r : range[0]) {
      Point<float, 2> *row = &map[r][range[1].min()];
      for(int c : range[1]) {
        const auto z = camera.distort(toVector<RealT>(RealT(r), RealT(c)));
        *row++ = toPoint<float>(float(z[0]), float(z[1]));
      }
    }
  }

  //! @brief The map that removes a camera's lens distortion (see the other overload), returned.
  template <typename CameraT>
  [[nodiscard]] RemapMap undistortMap(const CameraT &camera, const IndexRange<2> &range)
  {
    RemapMap map;
    undistortMap(map, camera, range);
    return map;
  }

}// namespace Ravl2
