//
// Created by charles galambos on 06/08/2024.
//

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <spdlog/spdlog.h>
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/Colour.hh"

namespace Ravl2
{

  TEST_CASE("Pixels")
  {
    SECTION("PixelRGB")
    {
      Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue> pixel(1, 2, 3);

      STATIC_REQUIRE(pixel.hasChannel<ImageChannel::Red>());
      STATIC_REQUIRE(pixel.hasChannel<ImageChannel::Green>());
      STATIC_REQUIRE(pixel.hasChannel<ImageChannel::Blue>());
      STATIC_REQUIRE(!pixel.hasChannel<ImageChannel::Alpha>());
      STATIC_REQUIRE(!pixel.hasChannel<ImageChannel::Luminance>());
      STATIC_REQUIRE(pixel.hasChannels<ImageChannel::Red,ImageChannel::Green,ImageChannel::Blue>());
      STATIC_REQUIRE(!pixel.hasChannels<ImageChannel::Intensity,ImageChannel::ChrominanceU,ImageChannel::ChrominanceV>());

      CHECK(pixel.template get<ImageChannel::Red>() == 1);
      CHECK(pixel.template get<ImageChannel::Green>() == 2);
      CHECK(pixel.template get<ImageChannel::Blue>() == 3);
      CHECK(get<ImageChannel::Red,uint8_t>(pixel) == 1);
      //SPDLOG_INFO("Red: {} -> float {} ", get<ImageChannel::Red,uint8_t>(pixel), get<ImageChannel::Red,float>(pixel));
      CHECK(isNearZero(get<ImageChannel::Red,float>(pixel) - 1.0f/255.0f));
      CHECK(isNearZero(get<ImageChannel::Green,float>(pixel) - 2.0f/255.0f));
      CHECK(isNearZero(get<ImageChannel::Blue,float>(pixel) - 3.0f/255.0f));
      //    SPDLOG_INFO("Intensity {}", get<ImageChannel::Intensity,float>(pixel));
      //    SPDLOG_INFO("V {}", get<ImageChannel::ChrominanceV,float>(pixel));
      //    SPDLOG_INFO("U {}", get<ImageChannel::ChrominanceU,float>(pixel));
    }

    SECTION("PixelRGB, add alpha")
    {
      // What happens if we request an alpha channel with no source
      const Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue> pixel(1, 2, 3);

      Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha> pixel2(0,0,0,0);

      assign(pixel2, pixel);

    }

    SECTION("PixelRGB32F")
    {
      PixelRGB32F pixel(1.0, 1.0, 0.0);
      CHECK(isNearZero(pixel.template get<ImageChannel::Red>() - 1.0f));
      CHECK(isNearZero(pixel.template get<ImageChannel::Green>() - 1.0f));
      CHECK(isNearZero(pixel.template get<ImageChannel::Blue>() - 0.0f));

      //    PixelYUV32F yuv;
      //    assign(yuv, pixel);
      //    SPDLOG_INFO(" RGB {} -> YUV {}  ", pixel, yuv);
      //
      //    pixel = PixelRGB32F(0.0, 1.0, 1.0);
      //    assign(yuv, pixel);
      //    SPDLOG_INFO(" RGB {} -> YUV {}  ", pixel, yuv);
      //
      //    pixel = PixelRGB32F(0.0, 1.0, 0.0);
      //    assign(yuv, pixel);
      //    SPDLOG_INFO(" RGB {} -> YUV {}  ", pixel, yuv);
      //
      //    pixel = PixelRGB32F(0.0, 0.0, 1.0);
      //    assign(yuv, pixel);
      //    SPDLOG_INFO(" RGB {} -> YUV {}  ", pixel, yuv);

    }

    SECTION("PixelYUV32F")
    {
      const PixelYUV32F pixel(1.0, 0.0, 0.0);
      CHECK(isNearZero(pixel.template get<ImageChannel::Luminance>() - 1.0f));
      CHECK(isNearZero(pixel.template get<ImageChannel::ChrominanceU>() - 0.0f));
      CHECK(isNearZero(pixel.template get<ImageChannel::ChrominanceV>() - 0.0f));

      // Test converting to RGB
      PixelRGB32F rgb;
      assign(rgb, pixel);

      //SPDLOG_INFO(" {} -> {}  ", pixel, rgb);

      CHECK(isNearZero(rgb.template get<ImageChannel::Red>() - 1.0f));
      CHECK(isNearZero(rgb.template get<ImageChannel::Green>() - 1.0f));
      CHECK(isNearZero(rgb.template get<ImageChannel::Blue>() - 1.0f));

      const PixelYUV32F pixel2(0.1, 0.2, 0.3);

      assign(rgb, pixel2);

      // SPDLOG_INFO(" {} -> {}  ", pixel2, rgb);

      PixelYUV32F pixel3;

      assign(pixel3, rgb);

      // SPDLOG_INFO(" {} -> {}  ", rgb, pixel3);

      CHECK(isNearZero(pixel3.template get<ImageChannel::Luminance>() - pixel2.template get<ImageChannel::Luminance>(),1e-5f));
      CHECK(isNearZero(pixel3.template get<ImageChannel::ChrominanceU>() - pixel2.template get<ImageChannel::ChrominanceU>(),1e-5f));
      CHECK(isNearZero(pixel3.template get<ImageChannel::ChrominanceV>() - pixel2.template get<ImageChannel::ChrominanceV>(),1e-5f));
    }

    SECTION("PixelYUV8")
    {
      const PixelYUV8 pixel(255, 128, 128);
      CHECK(pixel.template get<ImageChannel::Luminance>() == 255);

      PixelRGB8 rgb;
      assign(rgb, pixel);

      //SPDLOG_INFO(" {} -> {}  ", pixel, rgb);
      CHECK(rgb.template get<ImageChannel::Red>() == 255);
      CHECK(rgb.template get<ImageChannel::Green>() == 255);
      CHECK(rgb.template get<ImageChannel::Blue>() == 255);

      const PixelYUV8 pixel2(152, 90, 101);

      assign(rgb, pixel2);
      //SPDLOG_INFO(" {} -> {}  ", pixel2, rgb);

      PixelYUV8 pixel3;
      assign(pixel3, rgb);
      //SPDLOG_INFO(" {} -> {}  ", rgb, pixel3);

      // Check their close
      CHECK(std::abs(pixel3.template get<ImageChannel::Luminance>() - pixel2.template get<ImageChannel::Luminance>()) < 2);
      CHECK(std::abs(pixel3.template get<ImageChannel::ChrominanceU>() - pixel2.template get<ImageChannel::ChrominanceU>()) < 2);
      CHECK(std::abs(pixel3.template get<ImageChannel::ChrominanceV>() - pixel2.template get<ImageChannel::ChrominanceV>()) < 2);
    }

    SECTION("PixelYUV8 colour conversion")
    {

      const PixelYUV8 pixel1(128, 64, 192); // Y 128, U 64, V 192

      PixelRGB8 pixel2(0,0,0);
      assign(pixel2,pixel1);
      SPDLOG_INFO("Pixel YUV {} ->  RGB {} ",pixel1,pixel2);

      // Both pixels should have the same color since they map to the same chroma samples
      REQUIRE(pixel2.get<ImageChannel::Red>() == pixel2.get<ImageChannel::Red>());
      REQUIRE(pixel2.get<ImageChannel::Green>() == pixel2.get<ImageChannel::Green>());
      REQUIRE(pixel2.get<ImageChannel::Blue>() == pixel2.get<ImageChannel::Blue>());


      // JFIF (full range BT.601): R = Y + 1.402 Cr', G = Y - 0.344 Cb' - 0.714 Cr', B = Y + 1.772 Cb'.
      // (The old analogue-YUV coefficients gave 201, 116, 0.)
      REQUIRE_THAT(pixel2.get<ImageChannel::Red>(), Catch::Matchers::WithinAbs(218,1));
      REQUIRE_THAT(pixel2.get<ImageChannel::Green>(), Catch::Matchers::WithinAbs(104,1) );
      REQUIRE_THAT(pixel2.get<ImageChannel::Blue>(), Catch::Matchers::WithinAbs(15,1)  );
    }

    SECTION("Neutral grey survives YUV conversion")
    {
      // Zero chroma is 128 for 8-bit; it was 127, which tinted every grey.
      CHECK(PixelTypeTraits<uint8_t, ImageChannel::ChrominanceU>::offset == 128);
      CHECK(PixelTypeTraits<uint16_t, ImageChannel::ChrominanceV>::offset == 32768);

      PixelYUV8 yuv;
      assign(yuv, PixelRGB8(128, 128, 128));
      CHECK(yuv == PixelYUV8(128, 128, 128));

      PixelRGB8 rgb;
      assign(rgb, PixelYUV8(100, 128, 128));
      CHECK(rgb == PixelRGB8(100, 100, 100));
    }

    SECTION("PixelRGBA")
    {
      PixelRGBA8 pixel(1, 2, 3, 4);
    }
  }

  namespace
  {
    template <typename PixelT>
    PixelT fromRgb(const PixelRGB8 &rgb)
    {
      PixelT p;
      assign(p, rgb);
      return p;
    }
    template <typename PixelT>
    PixelRGB8 toRgb(const PixelT &p)
    {
      PixelRGB8 rgb;
      assign(rgb, p);
      return rgb;
    }
  }// namespace

  TEST_CASE("YCbCr families convert with their own matrix and range")
  {
    const PixelRGB8 red(255, 0, 0);
    // Reference values: JFIF full range BT.601, BT.709 full range, and limited (16-235/240) BT.601 and BT.709.
    CHECK(fromRgb<PixelYUV8>(red) == PixelYUV8(76, 85, 255));
    CHECK(fromRgb<PixelYCbCr709_8>(red) == PixelYCbCr709_8(54, 99, 255));
    CHECK(fromRgb<PixelYCbCr601L_8>(red) == PixelYCbCr601L_8(81, 90, 240));
    CHECK(fromRgb<PixelYCbCr709L_8>(red) == PixelYCbCr709L_8(63, 102, 240));
    // Limited range black and white.
    CHECK(fromRgb<PixelYCbCr709L_8>(PixelRGB8(0, 0, 0)) == PixelYCbCr709L_8(16, 128, 128));
    CHECK(fromRgb<PixelYCbCr709L_8>(PixelRGB8(255, 255, 255)) == PixelYCbCr709L_8(235, 128, 128));

    // Round trips through every family, and between families.
    for(const PixelRGB8 &c : {PixelRGB8(255, 0, 0), PixelRGB8(0, 255, 0), PixelRGB8(0, 0, 255), PixelRGB8(200, 120, 30), PixelRGB8(17, 90, 210), PixelRGB8(128, 128, 128)}) {
      auto close = [&c](const PixelRGB8 &back) {
        for(int i = 0; i < 3; ++i)
          CHECK(std::abs(int(back[i]) - int(c[i])) <= 2);
      };
      close(toRgb(fromRgb<PixelYUV8>(c)));
      close(toRgb(fromRgb<PixelYCbCr709_8>(c)));
      close(toRgb(fromRgb<PixelYCbCr601L_8>(c)));
      close(toRgb(fromRgb<PixelYCbCr709L_8>(c)));
      close(toRgb(fromRgb<PixelYCbCr709L_16>(c)));
      PixelYUV8 viaHd;
      assign(viaHd, fromRgb<PixelYCbCr709L_8>(c));
      close(toRgb(viaHd));
    }
  }

}
