//
// Created by charles galambos on 06/08/2024.
//

#pragma once

#include <array>
#include <cmath>
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/ArrayIterZip.hh"

namespace Ravl2
{
  // Call to ensure that the conversion functions are registered
  extern void initColourConversion();

  //! Define a struct to handle color conversions
  //! This is here to work around the fact that we can't partially specialize functions in a namespace

  namespace ColorConversion
  {
    using WorkingT = float;

    //! Matrix to convert YUV values to RGB.
    extern const Matrix<float, 3, 3> mImageYUVtoRGBMatrix;

    //! Matrix to convert YUV values to RGB.
    extern const Matrix<float, 3, 3> mImageRGBtoYUVMatrixStd;

    //! Matrix to convert YUV values to RGB.
    extern const Matrix<float, 3, 3> mImageRGBtoYUVMatrix;

    //! Byte conversion tables for YUV to RGB
    extern const std::array<int, 256> mRGBcYUV_ubLookup;
    extern const std::array<int, 256> mRGBcYUV_vrLookup;
    extern const std::array<int, 256 * 256> mRGBcYUV_uvgLookup;

    // Specialization for Luminance conversion
    template <typename CompT, typename PixelType>
      requires std::is_same_v<typename PixelType::value_type, uint8_t> && std::is_same_v<CompT, uint8_t> && (PixelType::template hasChannels<ImageChannel::Luminance>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Red>)
    {
      int iy = pixel.template get<ImageChannel::Luminance, uint8_t>();
      int v = pixel.template get<ImageChannel::ChrominanceV, uint8_t>();
      // Since the chroma V value is offset by 128, we need to adjust it before looking up
      int tmp = iy + mRGBcYUV_vrLookup[std::size_t(v)];
      return get<ImageChannel::Red, CompT>(uint8_t(std::clamp(tmp, 0, 255)));
    }

    template <typename CompT, typename PixelType>
      requires std::is_same_v<typename PixelType::value_type, uint8_t> && std::is_same_v<CompT, uint8_t> && (PixelType::template hasChannels<ImageChannel::Luminance>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Green>)
    {
      int iy = pixel.template get<ImageChannel::Luminance, uint8_t>();
      int v = pixel.template get<ImageChannel::ChrominanceV, uint8_t>();
      int u = pixel.template get<ImageChannel::ChrominanceU, uint8_t>();
      // The UV values are offset by 128, which is accounted for in the lookup table
      int tmp = iy + mRGBcYUV_uvgLookup[std::size_t(u + 256 * v)];
      return get<ImageChannel::Green, CompT>(uint8_t(std::clamp(tmp, 0, 255)));
    }

    template <typename CompT, typename PixelType>
      requires std::is_same_v<typename PixelType::value_type, uint8_t> && std::is_same_v<CompT, uint8_t> && (PixelType::template hasChannels<ImageChannel::Luminance>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Blue>)
    {
      int iy = pixel.template get<ImageChannel::Luminance, uint8_t>();
      int u = pixel.template get<ImageChannel::ChrominanceU, uint8_t>();
      // Since the chroma U value is offset by 128, we need to adjust it before looking up
      auto tmp = iy + mRGBcYUV_ubLookup[std::size_t(u)];
      return get<ImageChannel::Blue, CompT>(uint8_t(std::clamp(tmp, 0, 255)));
    }

    //! Each byte value of a channel as float (get<channel, float>(uint8_t)), so converting bytes doesn't divide.
    template <ImageChannel channel>
    inline constexpr std::array<float, 256> byteAsFloat = [] {
      std::array<float, 256> table {};
      for(unsigned i = 0; i < 256; ++i)
        table[i] = get<channel, float>(uint8_t(i));
      return table;
    }();

    //! @brief A byte as float divided by 255, exactly (byteAsFloat's values) and without a divide where FMA exists.
    //! x * (1/255) is off in the last bit for 126 of the 256 bytes; one FMA correction step (Markstein) gives the
    //! correctly rounded quotient for all of them (checked by the tests). Vector divides are slow on some CPUs
    //! (Haswell: the divide version of rgbRowToGrey took 1.73 ms at 720p, against 0.67 ms without scaling).
    [[nodiscard]] inline float byteOver255(uint8_t v)
    {
      const float x = float(v);
#if defined(__FMA__) || defined(__aarch64__)
      constexpr float reciprocal = 1.0f / 255.0f;
      const float q = x * reciprocal;
      return std::fma(std::fma(-q, 255.0f, x), reciprocal, q);
#else
      return x / 255.0f;
#endif
    }

    //! @brief A row of 8-bit RGB pixels (any channel order) to 8-bit grey, as convert<uint8_t>(pixel, Luminance).
    //! The same float formula with each byte scaled by byteOver255() rather than byteAsFloat (the same values), so
    //! the loop vectorises where the compiler can split the channels: about 2-4x faster with AVX2 or NEON (slower
    //! with SSE2 alone, so convert() uses it only there). Bit-identical: the tests check every colour.
    template <typename PixelType>
      requires(sizeof(PixelType) == 3 && std::is_same_v<typename PixelType::value_type, uint8_t>
               && PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>())
    inline void rgbRowToGrey(uint8_t *out, const PixelType *in, int n)
    {
      constexpr auto red = PixelType::template channelIndex<ImageChannel::Red>();
      constexpr auto green = PixelType::template channelIndex<ImageChannel::Green>();
      constexpr auto blue = PixelType::template channelIndex<ImageChannel::Blue>();
      const auto *bytes = reinterpret_cast<const uint8_t *>(in);
      for(int i = 0; i < n; ++i) {
        const uint8_t *p = bytes + 3 * i;
        const float luma = 0.299f * byteOver255(p[red]) + 0.587f * byteOver255(p[green]) + 0.114f * byteOver255(p[blue]);
        out[i] = uint8_t(roundSmall(luma * 255.0f));
      }
    }

    //! A channel of a pixel as float: get<channel, float>(), from byteAsFloat for bytes (the same value, no divide).
    template <ImageChannel channel, typename PixelType>
    [[nodiscard]] constexpr float channelAsFloat(const PixelType &pixel)
    {
      if constexpr(std::is_same_v<typename PixelType::value_type, uint8_t>)
        return byteAsFloat<channel>[pixel[PixelType::template channelIndex<channel>()]];
      else
        return pixel.template get<channel, float>();
    }

    // Specialization for Luminance conversion
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Luminance>)
    {
      if constexpr(std::is_same_v<typename PixelType::value_type, uint8_t>) {
        // The same floats as below, from tables (as fast as EnkiVision's own; bit-identical results).
        // (The bytes are read directly: get<Red>() goes through the general scaling, (v * 255) / 255 in 64 bits.)
        const auto red = pixel[PixelType::template channelIndex<ImageChannel::Red>()];
        const auto green = pixel[PixelType::template channelIndex<ImageChannel::Green>()];
        const auto blue = pixel[PixelType::template channelIndex<ImageChannel::Blue>()];
        const float luma = 0.299f * byteAsFloat<ImageChannel::Red>[red] + 0.587f * byteAsFloat<ImageChannel::Green>[green]
                           + 0.114f * byteAsFloat<ImageChannel::Blue>[blue];
        if constexpr(std::is_same_v<CompT, uint8_t>) {
          // As get<Luminance, uint8_t>(luma), which scales by 255 and clamps: a weighted sum of bytes is already in
          // range (at most 255.00003), so no clamp. Every colour is checked against the general path in the tests.
          return uint8_t(roundSmall(luma * 255.0f));
        } else {
          return get<ImageChannel::Luminance, CompT>(luma);
        }
      }
      return get<ImageChannel::Luminance, CompT>(0.299f * pixel.template get<ImageChannel::Red, float>() + 0.587f * WorkingT(pixel.template get<ImageChannel::Green, float>()) + 0.114f * pixel.template get<ImageChannel::Blue, float>());
    }

    // Specialization for Intensity conversion
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Intensity>)
    {
      return get<ImageChannel::Intensity, CompT>(0.2126f * pixel.template get<ImageChannel::Red, float>() + 0.7152f * pixel.template get<ImageChannel::Green, float>() + 0.0722f * pixel.template get<ImageChannel::Blue, float>());
    }

    // Specialization for ChrominanceU conversion
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::ChrominanceU>)
    {
      // Cb = (B' - Y') / 1.772 (BT.601)
      return get<ImageChannel::ChrominanceU, CompT>(-0.168736f * channelAsFloat<ImageChannel::Red>(pixel) - 0.331264f * channelAsFloat<ImageChannel::Green>(pixel) + 0.5f * channelAsFloat<ImageChannel::Blue>(pixel));
    }

    // Specialization for ChrominanceV conversion
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::ChrominanceV>)
    {
      // Cr = (R' - Y') / 1.402 (BT.601)
      return get<ImageChannel::ChrominanceV, CompT>(0.5f * channelAsFloat<ImageChannel::Red>(pixel) - 0.418688f * channelAsFloat<ImageChannel::Green>(pixel) - 0.081312f * channelAsFloat<ImageChannel::Blue>(pixel));
    }

    // Specialization for recovering Red from YUV
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Luminance>()) && (!std::is_same_v<typename PixelType::value_type, uint8_t>)
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Red>)
    {
      return get<ImageChannel::Red, CompT>(1.0f * pixel.template get<ImageChannel::Luminance, float>() + 1.402f * pixel.template get<ImageChannel::ChrominanceV, float>());
    }

    // Specialization for recovering Green from YUV
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Luminance>()) && (!std::is_same_v<typename PixelType::value_type, uint8_t>)
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Green>)
    {
      return get<ImageChannel::Green, CompT>(1.0f * pixel.template get<ImageChannel::Luminance, float>() - 0.344136f * pixel.template get<ImageChannel::ChrominanceU, float>() - 0.714136f * pixel.template get<ImageChannel::ChrominanceV, float>());
    }

    // Specialization for recovering Blue from YUV
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannels<ImageChannel::Luminance>()) && (!std::is_same_v<typename PixelType::value_type, uint8_t>)
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Blue>)
    {
      return get<ImageChannel::Blue, CompT>(1.0f * pixel.template get<ImageChannel::Luminance, float>() + 1.772f * pixel.template get<ImageChannel::ChrominanceU, float>());
    }

    // If we have Luminance but no ChrominanceU, return default value
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannel<ImageChannel::Luminance>()) && (!PixelType::template hasChannel<ImageChannel::ChrominanceU>())
    constexpr CompT convert(const PixelType &, std::integral_constant<ImageChannel, ImageChannel::ChrominanceU>)
    {
      return PixelTypeTraits<CompT, ImageChannel::ChrominanceU>::defaultValue;
    }

    // If we have Luminance but no ChrominanceV, return default value
    template <typename CompT, typename PixelType>
      requires(PixelType::template hasChannel<ImageChannel::Luminance>()) && (!PixelType::template hasChannel<ImageChannel::ChrominanceV>())
    constexpr CompT convert(const PixelType &, std::integral_constant<ImageChannel, ImageChannel::ChrominanceV>)
    {
      return PixelTypeTraits<CompT, ImageChannel::ChrominanceV>::defaultValue;
    }

    // If we want Alpha, but there is non in the source.
    template <typename CompT, typename PixelType>
      requires  (!PixelType::template hasChannel<ImageChannel::Alpha>())
    constexpr CompT convert(const PixelType &, std::integral_constant<ImageChannel, ImageChannel::Alpha>)
    {
      return PixelTypeTraits<CompT, ImageChannel::Alpha>::defaultValue;
    }

    // If we want Intensity, but there is non in the source.
    template <typename CompT, typename PixelType>
      requires  (!PixelType::template hasChannel<ImageChannel::Intensity>() && PixelType::template hasChannel<ImageChannel::Luminance>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Intensity>)
    {
      return pixel.template get<ImageChannel::Luminance, CompT>();
    }

    template <typename CompT, typename PixelType>
    requires  (!PixelType::template hasChannel<ImageChannel::Luminance>() && PixelType::template hasChannel<ImageChannel::Intensity>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, ImageChannel::Luminance>)
    {
      return pixel.template get<ImageChannel::Intensity, CompT>();
    }

    // ---- The other YCbCr families (BT.709, limited range), through normalised R'G'B'. ----

    //! The YCbCr family of a pixel type, from its luma channel (std::nullopt if it has none).
    template <typename PixelType>
    [[nodiscard]] constexpr std::optional<YCbCrFamily> pixelYCbCrFamily()
    {
      if constexpr(PixelType::template hasChannel<ImageChannel::LumaBT709>())
        return YCbCrFamily::BT709;
      else if constexpr(PixelType::template hasChannel<ImageChannel::LumaBT601Limited>())
        return YCbCrFamily::BT601Limited;
      else if constexpr(PixelType::template hasChannel<ImageChannel::LumaBT709Limited>())
        return YCbCrFamily::BT709Limited;
      else if constexpr(PixelType::template hasChannel<ImageChannel::Luminance>())
        return YCbCrFamily::BT601;
      else
        return std::nullopt;
    }

    template <typename PixelType>
    constexpr bool hasRGB = PixelType::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>();

    //! Normalised R'G'B' (0-1) of a YCbCr pixel of the given family; missing chroma is grey.
    template <YCbCrFamily family, typename PixelType>
    [[nodiscard]] constexpr std::array<float, 3> ycbcrToRgb(const PixelType &pixel)
    {
      using T = YCbCrTraits<family>;
      float y = pixel.template get<T::luma, float>();
      float cb = pixel.template get<T::cb, float>();
      float cr = pixel.template get<T::cr, float>();
      if constexpr(T::limited) {
        // Stored as codes / 255: luma 16-235, chroma 128 +- 112.
        y = (y * 255.0f - 16.0f) / 219.0f;
        cb = cb * 255.0f / 224.0f;
        cr = cr * 255.0f / 224.0f;
      }
      const float r = y + 2.0f * (1.0f - T::kr) * cr;
      const float b = y + 2.0f * (1.0f - T::kb) * cb;
      const float g = (y - T::kr * r - T::kb * b) / (1.0f - T::kr - T::kb);
      return {r, g, b};
    }

    //! A YCbCr family's (luma, cb, cr), in each channel's float scale, for normalised R'G'B'.
    template <YCbCrFamily family>
    [[nodiscard]] constexpr std::array<float, 3> rgbToYCbCr(const std::array<float, 3> &rgb)
    {
      using T = YCbCrTraits<family>;
      const float y = T::kr * rgb[0] + (1.0f - T::kr - T::kb) * rgb[1] + T::kb * rgb[2];
      float cb = (rgb[2] - y) / (2.0f * (1.0f - T::kb));
      float cr = (rgb[0] - y) / (2.0f * (1.0f - T::kr));
      if constexpr(T::limited) {
        cb = cb * 224.0f / 255.0f;
        cr = cr * 224.0f / 255.0f;
        return {(16.0f + 219.0f * y) / 255.0f, cb, cr};
      }
      return {y, cb, cr};
    }

    //! Normalised R'G'B' of any pixel with RGB channels or a YCbCr family.
    template <typename PixelType>
    [[nodiscard]] constexpr std::array<float, 3> toNormalisedRgb(const PixelType &pixel)
    {
      if constexpr(hasRGB<PixelType>) {
        return {channelAsFloat<ImageChannel::Red>(pixel), channelAsFloat<ImageChannel::Green>(pixel), channelAsFloat<ImageChannel::Blue>(pixel)};
      } else {
        return ycbcrToRgb<*pixelYCbCrFamily<PixelType>()>(pixel);
      }
    }

    // R, G or B from a pixel of a YCbCr family other than BT.601 (BT.601 has the tuned overloads above).
    template <typename CompT, typename PixelType, ImageChannel channel>
      requires(channel == ImageChannel::Red || channel == ImageChannel::Green || channel == ImageChannel::Blue)
              && (!PixelType::template hasChannel<channel>()) && (pixelYCbCrFamily<PixelType>().has_value())
              && (pixelYCbCrFamily<PixelType>() != std::optional<YCbCrFamily>(YCbCrFamily::BT601))
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, channel>)
    {
      const auto rgb = ycbcrToRgb<*pixelYCbCrFamily<PixelType>()>(pixel);
      constexpr std::size_t index = channel == ImageChannel::Red ? 0 : (channel == ImageChannel::Green ? 1 : 2);
      return get<channel, CompT>(rgb[index]);
    }

    // A channel of one YCbCr family from RGB or from a pixel of another family. (BT.601 from RGB has its own
    // overloads above.)
    template <typename CompT, typename PixelType, ImageChannel channel>
      requires(ycbcrFamilyOf(channel).has_value()) && (!PixelType::template hasChannel<channel>())
              && ((ycbcrFamilyOf(channel) != std::optional<YCbCrFamily>(YCbCrFamily::BT601) && (hasRGB<PixelType> || pixelYCbCrFamily<PixelType>().has_value()))
                  || (ycbcrFamilyOf(channel) == std::optional<YCbCrFamily>(YCbCrFamily::BT601) && !hasRGB<PixelType>
                      && pixelYCbCrFamily<PixelType>().has_value() && pixelYCbCrFamily<PixelType>() != std::optional<YCbCrFamily>(YCbCrFamily::BT601)))
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, channel>)
    {
      constexpr YCbCrFamily family = *ycbcrFamilyOf(channel);
      using T = YCbCrTraits<family>;
      const auto ycc = rgbToYCbCr<family>(toNormalisedRgb(pixel));
      constexpr std::size_t index = channel == T::luma ? 0 : (channel == T::cb ? 1 : 2);
      return get<channel, CompT>(ycc[index]);
    }

    // Just change datatype as needed
    template <typename CompT, typename PixelType, ImageChannel channel>
      requires(PixelType::template hasChannel<channel>())
    constexpr CompT convert(const PixelType &pixel, std::integral_constant<ImageChannel, channel>)
    {
      return pixel.template get<channel, CompT>();
    }


  };

  //! Get the value of channel from the pixel, compute if possible
  template <ImageChannel target, typename CompT, typename SourceCompT, ImageChannel... Channels>
  [[nodiscard]] constexpr CompT get(const Pixel<SourceCompT, Channels...> &pixel)
  {
    return ColorConversion::convert<CompT>(pixel, std::integral_constant<ImageChannel, target> {});
  }

  //! Assign converted pixel value to another.
  template <typename TargetCompT, ImageChannel... TargetChannels,
            typename SourceCompT, ImageChannel... SourceChannels>
  constexpr void assign(Pixel<TargetCompT, TargetChannels...> &target,
                        const Pixel<SourceCompT, SourceChannels...> &source)
  {
    // Go through channel by channel converting as needed
    (target.template set<TargetChannels>(get<TargetChannels, TargetCompT>(source)), ...);
  }

  //! Assign a pixel value to a scalar, extract Luminance by default
  template<typename TargetTypeT, typename SourceCompT, ImageChannel... SourceChannels>
   requires std::is_integral_v<TargetTypeT> || std::is_floating_point_v<TargetTypeT>
  inline constexpr void assign(TargetTypeT &target,const Pixel<SourceCompT, SourceChannels...> &source)
  {
    target = ColorConversion::convert<TargetTypeT>(source, std::integral_constant<ImageChannel, ImageChannel::Luminance> {});
  }

  //! Copy data from a source array to destination array
  template <typename Array1T, typename Array2T, typename Data1T = typename Array1T::value_type, unsigned N = Array1T::dimensions>
    requires(WindowedArray<Array1T, typename Array1T::value_type, N> && WindowedArray<Array2T, typename Array2T::value_type, N>) && (N >= 2)
  constexpr void convert(Array1T &dest, const Array2T &src)
  {
    // Check if we can reallocate 'dest', that if it is an Array, and the size is different
    if constexpr(std::is_same_v<Array1T, Array<Data1T, N>>) {
      if(!dest.range().contains(src.range())) {
        dest = Array1T(src.range());
      }
    }
    // Convert over src's range only; dest may be larger.
    assert(dest.range().contains(src.range()));
    if constexpr(N == 2) {
      // Row by row through pointers when both rows are contiguous: the zip iterator costs as much as a cheap
      // conversion (RGB8 to grey took 1.03 ms at 720p that way, 0.6 ms this way).
      if(dest.stride(1) == 1 && src.stride(1) == 1) {
        if(src.range().empty())
          return;
        const int c0 = src.range(1).min();
        const int n = src.range(1).size();
#if defined(__AVX2__) || defined(__aarch64__)
        using SrcPixelT = typename Array2T::value_type;
        if constexpr(sizeof(Data1T) == 1 && (std::is_same_v<Data1T, uint8_t> || std::is_same_v<Data1T, PixelY8>)
                     && (std::is_same_v<SrcPixelT, PixelRGB8> || std::is_same_v<SrcPixelT, PixelBGR8>)) {
          // RGB to grey, vectorised (bit-identical to assign() below).
          for(int r : src.range(0))
            ColorConversion::rgbRowToGrey(reinterpret_cast<uint8_t *>(&dest[r][c0]), &src[r][c0], n);
          return;
        }
#endif
        for(int r : src.range(0)) {
          auto *out = &dest[r][c0];
          const auto *in = &src[r][c0];
          for(int i = 0; i < n; ++i)
            assign(out[i], in[i]);
        }
        return;
      }
    }
    ArrayView<Data1T, N> destView(dest.origin_address(), src.range(), dest.strides());
    auto iter = zip(destView, src);
    while(iter.valid()) {
      do {
        assign(iter.template data<0>(), iter.template data<1>());
      } while(iter.next());
    }
  }

  // Convert a return a new array
  template <typename DestT, typename SourceT>
  DestT convert(const SourceT &src)
  {
    DestT dest;
    convert(dest, src);
    return dest;
  }

  // Declare some common conversions
  extern template void convert(Array<PixelY8, 2> &dest, const Array<PixelYUV8, 2> &src);
  extern template void convert(Array<PixelY8, 2> &dest, const Array<PixelRGB8, 2> &src);
  extern template void convert(Array<PixelYUV8, 2> &dest, const Array<PixelY8, 2> &src);
  extern template void convert(Array<PixelYUV8, 2> &dest, const Array<PixelRGB8, 2> &src);
  extern template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelYUV8, 2> &src);
  extern template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelY8, 2> &src);

  extern template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelBGR8, 2> &src);
  extern template void convert(Array<PixelBGR8, 2> &dest, const Array<PixelRGB8, 2> &src);
  extern template void convert(Array<PixelBGR8, 2> &dest, const Array<PixelRGBA8, 2> &src);
  extern template void convert(Array<PixelBGRA8, 2> &dest, const Array<PixelRGBA8, 2> &src);
  extern template void convert(Array<PixelRGBA8, 2> &dest, const Array<PixelBGRA8, 2> &src);

  extern template void convert(Array<PixelZ32F, 2> &dest, const Array<PixelZ16, 2> &src);

}// namespace Ravl2