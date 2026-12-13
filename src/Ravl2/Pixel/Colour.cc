// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2001, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Radek Marik,Bill Christmas,Charles Galambos"

#include "Ravl2/Pixel/Colour.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/Pixel/PixelPlane.hh"

namespace Ravl2
{
  void initColourConversion()
  {
    // This is a no-op function to ensure that the colour conversion tables are initialised.
  }

  /*
   RAVL2's "YUV" is full-range BT.601 YCbCr, as JPEG/JFIF and video use (not analogue PAL YUV, whose
   U = 0.492 (B-Y), V = 0.877 (R-Y) it used to be, giving wrong colours for every file's YUV):

   Y  = 0.299 R + 0.587 G + 0.114 B
   Cb = (B - Y) / 1.772
   Cr = (R - Y) / 1.402
  */

  const Matrix<float, 3, 3> ColorConversion::mImageRGBtoYUVMatrixStd(
    {{0.299f, 0.587f, 0.114f},
     {-0.168736f, -0.331264f, 0.5f},
     {0.5f, -0.418688f, -0.081312f}});

  // And back:

  const Matrix<float, 3, 3> ColorConversion::mImageYUVtoRGBMatrix(
    {{1.0f, 0.0f, 1.402f},
     {1.0f, -0.344136f, -0.714136f},
     {1.0f, 1.772f, 0.0f}});

  const Matrix<float, 3, 3> ColorConversion::mImageRGBtoYUVMatrix = ColorConversion::mImageRGBtoYUVMatrixStd * ((1. / 1.175));

  namespace
  {
    constexpr auto
    UBLookup()
    {
      std::array<int, 256> values {};
      for(int i = 0; i < 256; i++) {
        // U - 128 to get the signed value, then apply coefficient
        values[static_cast<std::size_t>(i)] = intRound(float(i - 128) * 1.772f);
      }
      return values;
    }

    constexpr auto VRLookup()
    {
      std::array<int, 256> values {};
      for(int i = 0; i < 256; i++) {
        // V - 128 to get the signed value, then apply coefficient
        values[static_cast<std::size_t>(i)] = intRound(float(i - 128) * 1.402f);
      }
      return values;
    }

    constexpr auto UVGLookup()
    {
      std::array<int, 256 * 256> values {};
      for(int u = 0; u < 256; u++) {
        for(int v = 0; v < 256; v++) {
          values[unsigned(u + 256 * v)] = intRound(float(u - 128) * -0.344136f + float(v - 128) * -0.714136f);
        }
      }
      return values;
    }


    //! This is a special case as 1 pixel in the source image unpacks to 2 in the destination.
    template<typename PixelT,typename SrcPixelT = PixelYUYV8>
    Array<PixelT, 2> convertFromYUYV( const Array<SrcPixelT, 2> &src)
    {
      // Check if we can reallocate 'dest', that if it is an Array, and the size is different
      Array<PixelT, 2> dest(Ravl2::IndexRange<2>({src.range(0),src.range(1) * 2}));
      SPDLOG_DEBUG("Converting frame {} to {} ",src.range(),dest.range());
      using CompT = uint8_t;
      for(auto atRow : src.range(0)) {
        auto srcRow = src[atRow];
        // The row's first column, not column 0 (which isn't in the row when src doesn't start at 0).
        PixelT *destPix = &dest[atRow][dest.range(1).min()];
        for(const auto &srcPix : srcRow) {
          {
            PixelYUV8 p1(srcPix.template get<ImageChannel::Luminance,CompT>(),
                        srcPix.template get<ImageChannel::ChrominanceU,CompT>(),
                        srcPix.template get<ImageChannel::ChrominanceV,CompT>()
            );
            assign(*destPix,p1);
            ++destPix;
          }
          {
            PixelYUV8 p2(srcPix.template get<ImageChannel::Luminance2,CompT>(),
                        srcPix.template get<ImageChannel::ChrominanceU,CompT>(),
                        srcPix.template get<ImageChannel::ChrominanceV,CompT>()
            );
            assign(*destPix,p2);
            ++destPix;
          }
        }
      }
      return dest;
    }

    //! Packed 4:2:2 (RAVL2's full range BT.601, chroma centred on each pair) to packed RGB, a row at a time.
    template <typename PixelT, typename SrcPixelT>
    Array<PixelT, 2> convertPacked422ToRgb(const Array<SrcPixelT, 2> &src)
    {
      static_assert(sizeof(SrcPixelT) == 4, "two pixels in four bytes");
      Array<PixelT, 2> dest(IndexRange<2>({src.range(0), src.range(1) * 2}));
      if(src.range().empty())
        return dest;
      const auto *first = reinterpret_cast<const uint8_t *>(&src[src.range(0).min()][src.range(1).min()]);
      const auto stride = std::ptrdiff_t(src.stride(0)) * 4;
      const std::size_t bytes = std::size_t(src.range(0).size() - 1) * std::size_t(stride) + std::size_t(src.range(1).size()) * 4;
      constexpr auto order = std::is_same_v<SrcPixelT, PixelYUYV8> ? Packed422Order::YUYV : Packed422Order::UYVY;
      packed422ToRgb<YCbCrFamily::BT601>(dest, std::span<const uint8_t>(first, bytes), stride, order);
      return dest;
    }

    [[maybe_unused]] bool g_reg1 = registerConversion(convert<Array<PixelY8, 2>, Array<PixelYUV8, 2>>, 0.33f);
    [[maybe_unused]] bool g_reg2 = registerConversion(convert<Array<PixelY8, 2>, Array<PixelRGB8, 2>>, 0.33f);
    [[maybe_unused]] bool g_reg3 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelYUV8, 2>>, 0.75f);
    [[maybe_unused]] bool g_reg4 = registerConversion(convert<Array<PixelYUV8, 2>, Array<PixelRGB8, 2>>, 0.75f);
    [[maybe_unused]] bool g_reg5 = registerConversion(convert<Array<PixelYUV8, 2>, Array<PixelY8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg6 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelY8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg7 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelBGR8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg8 = registerConversion(convert<Array<PixelBGR8, 2>, Array<PixelRGB8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg9 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelRGBA8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg10 = registerConversion(convert<Array<PixelBGRA8, 2>, Array<PixelRGBA8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg11 = registerConversion(convert<Array<PixelBGRA8, 2>, Array<PixelBGRA8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg12 = registerConversion(convert<Array<PixelZ32F, 2>, Array<PixelZ16, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg13 = registerConversion(convert<Array<uint8_t, 2>, Array<PixelY8, 2>>, 0.33f);

    [[maybe_unused]] bool g_reg14 = registerConversion(convert<Array<PixelRGB32F, 2>, Array<PixelRGB8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg15 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelRGB32F, 2>>, 0.25f);
    [[maybe_unused]] bool g_reg16 = registerConversion(convert<Array<PixelY8, 2>, Array<PixelY32F, 2>>, 0.25f);
    [[maybe_unused]] bool g_reg17 = registerConversion(convert<Array<PixelY32F, 2>, Array<PixelY8, 2>>, 0.25f);
    [[maybe_unused]] bool g_reg18 = registerConversion(convert<Array<PixelY32F, 2>, Array<PixelRGB32F, 2>>, 0.33f);
    [[maybe_unused]] bool g_reg19 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelY8, 2>>, 1.00f);
    [[maybe_unused]] bool g_reg20 = registerConversion(convert<Array<PixelBGR8, 2>, Array<PixelY8, 2>>, 1.00f);
    [[maybe_unused]] bool g_reg21 = registerConversion(convertFromYUYV<PixelYUV8,PixelYUYV8>, 1.00f);
    [[maybe_unused]] bool g_reg22 = registerConversion(convertPacked422ToRgb<PixelRGB8,PixelYUYV8>, 0.75f);
    [[maybe_unused]] bool g_reg23 = registerConversion(convertPacked422ToRgb<PixelBGR8,PixelYUYV8>, 0.75f);
    [[maybe_unused]] bool g_reg24 = registerConversion(convertFromYUYV<PixelY8,PixelYUYV8>, 0.5f);

    [[maybe_unused]] bool g_reg25 = registerConversion(convertFromYUYV<PixelYUV8,PixelUYVY8>, 1.00f);
    [[maybe_unused]] bool g_reg26 = registerConversion(convertPacked422ToRgb<PixelRGB8,PixelUYVY8>, 0.75f);
    [[maybe_unused]] bool g_reg27 = registerConversion(convertPacked422ToRgb<PixelBGR8,PixelUYVY8>, 0.75f);
    [[maybe_unused]] bool g_reg28 = registerConversion(convertFromYUYV<PixelY8,PixelUYVY8>, 0.5f);

    [[maybe_unused]] bool g_reg29 = registerConversion(convert<Array<PixelI8, 2>, Array<PixelY8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg30 = registerConversion(convert<Array<PixelY8, 2>, Array<PixelI8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg31 = registerConversion(convert<Array<PixelYUV8, 2>, Array<PixelYUV16, 2>>, 0.5f);
    // 16-bit colour and alpha (e.g. 16-bit PNG/TIFF through OpenCV).
    [[maybe_unused]] bool g_reg32 = registerConversion(convert<Array<PixelRGB8, 2>, Array<PixelRGB16, 2>>, 0.5f);
    [[maybe_unused]] bool g_reg33 = registerConversion(convert<Array<PixelRGB16, 2>, Array<PixelRGB8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg34 = registerConversion(convert<Array<PixelRGBA8, 2>, Array<PixelRGBA16, 2>>, 0.5f);
    [[maybe_unused]] bool g_reg35 = registerConversion(convert<Array<PixelRGBA16, 2>, Array<PixelRGBA8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg36 = registerConversion(convert<Array<PixelRGBA8, 2>, Array<PixelRGB8, 2>>, 1.0f);
    [[maybe_unused]] bool g_reg37 = registerConversion(convert<Array<PixelRGB16, 2>, Array<PixelRGBA16, 2>>, 0.9f);
    // BGRA (OpenCV's 4-channel order) to RGBA; only the other direction was registered, so 4-channel loads lost alpha.
    [[maybe_unused]] bool g_reg38 = registerConversion(convert<Array<PixelRGBA8, 2>, Array<PixelBGRA8, 2>>, 1.0f);
    // 8-bit grey video (PixelI8) as a plain array, e.g. IR read back as Array<uint8_t, 2>.
    [[maybe_unused]] bool g_reg39 = registerConversion(convert<Array<uint8_t, 2>, Array<PixelI8, 2>>, 1.0f);

  }// namespace

  const std::array<int, 256> ColorConversion::mRGBcYUV_ubLookup = UBLookup();
  const std::array<int, 256> ColorConversion::mRGBcYUV_vrLookup = VRLookup();
  const std::array<int, 256 * 256> ColorConversion::mRGBcYUV_uvgLookup = UVGLookup();

  template void convert(Array<PixelY8, 2> &dest, const Array<PixelYUV8, 2> &src);
  template void convert(Array<PixelY8, 2> &dest, const Array<PixelRGB8, 2> &src);
  template void convert(Array<PixelYUV8, 2> &dest, const Array<PixelY8, 2> &src);
  template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelYUV8, 2> &src);
  template void convert(Array<PixelYUV8, 2> &dest, const Array<PixelRGB8, 2> &src);
  template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelY8, 2> &src);
  template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelBGR8, 2> &src);
  template void convert(Array<PixelBGR8, 2> &dest, const Array<PixelRGB8, 2> &src);
  template void convert(Array<PixelRGB8, 2> &dest, const Array<PixelRGBA8, 2> &src);
  template void convert(Array<PixelBGRA8, 2> &dest, const Array<PixelRGBA8, 2> &src);
  template void convert(Array<PixelRGBA8, 2> &dest, const Array<PixelBGRA8, 2> &src);
  template void convert(Array<PixelZ32F, 2> &dest, const Array<PixelZ16, 2> &src);

}// namespace Ravl2
