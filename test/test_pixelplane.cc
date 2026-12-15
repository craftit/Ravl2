//
// Created on 08/09/2025.
//

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <spdlog/spdlog.h>
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/Colour.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include <random>
#include <vector>

namespace Ravl2
{

  TEST_CASE("PixelPlane")
  {
    SECTION("PlaneScale Basic Functionality")
    {
      // Test the basic scaling functionality

      // Test planeToMaster and masterToPlane conversions
      {
        // Single coordinate test
        Index<2> planeCoord(2, 3);

        // No scaling (1:1)
        {
          auto masterCoord = PlaneScale<2, 1, 1>::planeToMaster(planeCoord);
          CHECK(masterCoord[0] == 2);
          CHECK(masterCoord[1] == 3);

          auto backToPlane = PlaneScale<2, 1, 1>::masterToPlane(masterCoord);
          CHECK(backToPlane[0] == 2);
          CHECK(backToPlane[1] == 3);
        }

        // 2:1 horizontal scaling
        {
          auto masterCoord = PlaneScale<2, 2, 1>::planeToMaster(planeCoord);
          CHECK(masterCoord[0] == 4);  // 2*2
          CHECK(masterCoord[1] == 3);  // 3*1

          // Reverse conversion
          CHECK(PlaneScale<2, 2, 1>::masterToPlane(masterCoord)[0] == 2);
          CHECK(PlaneScale<2, 2, 1>::masterToPlane(masterCoord)[1] == 3);

          // Check other master coordinates that map to the same plane coordinate
          CHECK(PlaneScale<2, 2, 1>::masterToPlane(Index<2>(4, 3))[0] == 2);
          CHECK(PlaneScale<2, 2, 1>::masterToPlane(Index<2>(5, 3))[0] == 2);  // Integer division: 5/2 = 2
        }
      }

      // Test range calculation
      {
        // Master range: 0,0 to 10,10
        // Note: IndexRange constructor takes min corner and max corner
        IndexRange<2> masterRange({{0,10}, {0,10}});

        // No scaling (1:1)
        {
          auto planeRange = PlaneScale<2, 1, 1>::calculateRange(masterRange);
          SPDLOG_INFO("No scaling - Plane range: [{}, {}] to [{}, {}]", 
                     planeRange.min(0), planeRange.min(1), 
                     planeRange.max(0), planeRange.max(1));

          // With no scaling, the plane range should match the master range
          CHECK(planeRange.min(0) == masterRange.min(0));
          CHECK(planeRange.min(1) == masterRange.min(1));
          CHECK(planeRange.max(0) == masterRange.max(0));
          CHECK(planeRange.max(1) == masterRange.max(1));
        }

        // 2:1 scaling in both dimensions
        {
          auto planeRange = PlaneScale<2, 2, 2>::calculateRange(masterRange);
          SPDLOG_INFO("2:1 scaling - Plane range: [{}, {}] to [{}, {}]", 
                     planeRange.min(0), planeRange.min(1), 
                     planeRange.max(0), planeRange.max(1));

          // With 2:1 scaling, the plane range should be half the master range
          // The formula in PlaneScale is: (master + scale - 1) / scale
          // For min: (0 + 2 - 1) / 2 = 0
          // For max: (10 + 2 - 1) / 2 = 5
          CHECK(planeRange.min(0) == 0);
          CHECK(planeRange.min(1) == 0);
          CHECK(planeRange.max(0) == 5);
          CHECK(planeRange.max(1) == 5);
        }
      }

      // Test what happens when converting back from plane to master
      {
        // Start with master range 0,0 to 10,10
        IndexRange<2> masterRange({{0, 10}, {0, 10}});

        // Convert to plane range with 2:1 scaling
        auto planeRange = PlaneScale<2, 2, 2>::calculateRange(masterRange);

        // Manually construct min and max indices
        Index<2> planeMin(planeRange.min(0), planeRange.min(1));
        Index<2> planeMax(planeRange.max(0), planeRange.max(1));

        // Convert back to master space
        auto masterMin = PlaneScale<2, 2, 2>::planeToMaster(planeMin);
        auto masterMax = PlaneScale<2, 2, 2>::planeToMaster(planeMax);

        // Check results
        CHECK(masterMin[0] == 0);
        CHECK(masterMin[1] == 0);
        CHECK(masterMax[0] == 10);  // 5*2 = 10
        CHECK(masterMax[1] == 10);

        // Important: masterMax[0] is 10, not 11, which means each plane pixel
        // covers coordinates from its mapped master coordinate up to
        // but not including the next plane pixel's mapped master coordinate

        // Now check what happens if we add the scale-1 to get the last
        // coordinate in the block
        CHECK(masterMax[0] + (2-1) == 11);  // Now we get 11
        CHECK(masterMax[1] + (2-1) == 11);  // Now we get 11
      }
    }

    SECTION("PlanarImage - Plane sizes")
    {
      // Test plane sizes for different image types

      // Regular RGB image (all planes same size)
      {
        IndexRange<2> range({{0, 10}, {0, 10}});
        RGBPlanarImage<uint8_t> rgbImage(range);

        // All planes should have the same size
        CHECK(rgbImage.range() == range);
        CHECK(rgbImage.plane<0>().range() == range);
        CHECK(rgbImage.plane<1>().range() == range);
        CHECK(rgbImage.plane<2>().range() == range);

        // Check master ranges too (should match for non-subsampled)
        CHECK(rgbImage.plane<0>().masterRange() == range);
        CHECK(rgbImage.plane<1>().masterRange() == range);
        CHECK(rgbImage.plane<2>().masterRange() == range);
      }

      // YUV 4:2:0 image (chroma planes at half resolution)
      {
        // Create a master range for testing
        Index<2> minCorner(0, 0);
        Index<2> maxCorner(10, 10);
        IndexRange<2> masterRange(minCorner, maxCorner);

        // Create a YUV image with the master range
        YUV420Image<uint8_t> yuvImage(masterRange);

        // Print the actual plane ranges for debugging
        SPDLOG_INFO("Y plane range: [{}, {}] to [{}, {}]", 
                   yuvImage.plane<0>().range().min(0), yuvImage.plane<0>().range().min(1),
                   yuvImage.plane<0>().range().max(0), yuvImage.plane<0>().range().max(1));

        SPDLOG_INFO("U plane range: [{}, {}] to [{}, {}]", 
                   yuvImage.plane<1>().range().min(0), yuvImage.plane<1>().range().min(1),
                   yuvImage.plane<1>().range().max(0), yuvImage.plane<1>().range().max(1));

        // Y plane should be full size (calculateRange with scale=1 is identity)
        CHECK(yuvImage.plane<0>().range().min(0) == masterRange.min(0));
        CHECK(yuvImage.plane<0>().range().min(1) == masterRange.min(1));
        CHECK(yuvImage.plane<0>().range().max(0) == masterRange.max(0));
        CHECK(yuvImage.plane<0>().range().max(1) == masterRange.max(1));

        // U and V planes should be half-size in both dimensions
        // The formula in PlaneScale is: (master + scale - 1) / scale
        // For min: (0 + 2 - 1) / 2 = 0
        // For max: (10 + 2 - 1) / 2 = 5
        CHECK(yuvImage.plane<1>().range().min(0) == 0);
        CHECK(yuvImage.plane<1>().range().min(1) == 0);
        CHECK(yuvImage.plane<1>().range().max(0) == 5);
        CHECK(yuvImage.plane<1>().range().max(1) == 5);

        CHECK(yuvImage.plane<2>().range().min(0) == 0);
        CHECK(yuvImage.plane<2>().range().min(1) == 0);
        CHECK(yuvImage.plane<2>().range().max(0) == 5);
        CHECK(yuvImage.plane<2>().range().max(1) == 5);

        // Check master ranges
        CHECK(yuvImage.plane<0>().masterRange() == masterRange);

        // Due to the implementation of masterRange, the subsampled planes 
        // will cover a slightly larger range (by 1 pixel) in the subsampled
        // dimensions. This is because each plane pixel at coordinates (x,y)
        // covers master coordinates from (x*s, y*s) to ((x+1)*s-1, (y+1)*s-1),
        // where s is the scaling factor.
        IndexRange<2> expectedSubsampledRange({{0, 11}, {0, 11}});
        CHECK(yuvImage.plane<1>().masterRange() == expectedSubsampledRange);
        CHECK(yuvImage.plane<2>().masterRange() == expectedSubsampledRange);

        // Test coordinate access with subsampling
        Index<2> masterCoord(5, 5);

        // Master coordinates should map to expected plane coordinates
        CHECK(yuvImage.plane<0>().containsMaster(masterCoord));
        CHECK(yuvImage.plane<1>().containsMaster(masterCoord));
        CHECK(yuvImage.plane<2>().containsMaster(masterCoord));
      }
    }

    SECTION("PlanarImage::createPackedPixel - RGB")
    {
      // Create an RGB planar image with known values
      IndexRange<2> range({{0, 10}, {0, 10}}); // 10x10 image
      RGBPlanarImage<uint8_t> planarImage(range);

      // Fill each plane with different values
      planarImage.plane<0>().fill(100); // Red = 100
      planarImage.plane<1>().fill(150); // Green = 150
      planarImage.plane<2>().fill(200); // Blue = 200

      // Test createPackedPixel for PixelRGB8
      Index<2> testCoord(5, 5);

      // Verify the plane sizes are as expected
      CHECK(planarImage.plane<0>().range().min(0) == 0);
      CHECK(planarImage.plane<0>().range().min(1) == 0);
      CHECK(planarImage.plane<0>().range().max(0) == 10);
      CHECK(planarImage.plane<0>().range().max(1) == 10);

      CHECK(planarImage.plane<1>().range() == planarImage.plane<0>().range());
      CHECK(planarImage.plane<2>().range() == planarImage.plane<0>().range());

      // Check that the test coordinate is within the range
      CHECK(planarImage.plane<0>().range().contains(testCoord));
      CHECK(planarImage.plane<1>().range().contains(testCoord));
      CHECK(planarImage.plane<2>().range().contains(testCoord));

      // Verify plane values directly first
      CHECK(planarImage.plane<0>()[testCoord] == 100);
      CHECK(planarImage.plane<1>()[testCoord] == 150);
      CHECK(planarImage.plane<2>()[testCoord] == 200);

      auto rgbPixel = planarImage.createPackedPixel<Pixel, uint8_t, 
                          ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>(testCoord);

      CHECK(rgbPixel.get<ImageChannel::Red>() == 100);
      CHECK(rgbPixel.get<ImageChannel::Green>() == 150);
      CHECK(rgbPixel.get<ImageChannel::Blue>() == 200);
    }

    SECTION("PlanarImage::createPackedPixel - Component type conversion")
    {
      // Create an RGB planar image with uint8_t components
      IndexRange<2> range({{0, 10}, {0, 10}});
      RGBPlanarImage<uint8_t> planarImage(range);

      // Fill each plane with different values
      planarImage.plane<0>().fill(100); // Red = 100
      planarImage.plane<1>().fill(150); // Green = 150
      planarImage.plane<2>().fill(200); // Blue = 200

      // Create a float pixel from the uint8_t planar image
      Index<2> testCoord(5, 5);
      auto floatPixel = planarImage.createPackedPixel<Pixel, float, 
                            ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>(testCoord);

      // Check that values were correctly converted to float (0-1 range)
      CHECK(floatPixel.get<ImageChannel::Red>() == Catch::Approx(100.0f/255.0f).epsilon(0.01f));
      CHECK(floatPixel.get<ImageChannel::Green>() == Catch::Approx(150.0f/255.0f).epsilon(0.01f));
      CHECK(floatPixel.get<ImageChannel::Blue>() == Catch::Approx(200.0f/255.0f).epsilon(0.01f));
    }


    SECTION("PlanarImage::createPackedPixel - Missing channels")
    {
      // Create an RGB planar image (no alpha)
      IndexRange<2> range({{0, 10}, {0, 10}});
      RGBPlanarImage<uint8_t> planarImage(range);

      // Fill each plane with different values
      planarImage.plane<0>().fill(100); // Red = 100
      planarImage.plane<1>().fill(150); // Green = 150
      planarImage.plane<2>().fill(200); // Blue = 200

      // Try to create an RGBA pixel (with alpha)
      Index<2> testCoord(5, 5);
      auto rgbaPixel = planarImage.createPackedPixel<Pixel, uint8_t, 
                           ImageChannel::Red, ImageChannel::Green, 
                           ImageChannel::Blue, ImageChannel::Alpha>(testCoord);

      // RGB channels should match the planes
      CHECK(rgbaPixel.get<ImageChannel::Red>() == 100);
      CHECK(rgbaPixel.get<ImageChannel::Green>() == 150);
      CHECK(rgbaPixel.get<ImageChannel::Blue>() == 200);

      // Alpha should be default value (255 for uint8_t)
      CHECK(rgbaPixel.get<ImageChannel::Alpha>() == 255);
    }

    SECTION("convertToPlanar and convertToPacked - Roundtrip conversion")
    {
      // Create a packed pixel array with known values
      IndexRange<2> range({{0, 5}, {0, 5}}); // 5x5 image
      Array<PixelRGB8, 2> packedArray(range);

      // Fill the array with a pattern
      for (auto it = packedArray.begin(); it != packedArray.end(); ++it) {
        const auto& idx = it.index();
        (*it).set<ImageChannel::Red>(static_cast<uint8_t>(50 + idx[0] * 10));
        (*it).set<ImageChannel::Green>(static_cast<uint8_t>(100 + idx[1] * 10));
        (*it).set<ImageChannel::Blue>(static_cast<uint8_t>(150));
      }

      // Convert to planar
      auto planarImage = convertToPlanar(packedArray);

      // Verify planar structure
      REQUIRE(planarImage.planeCount() == 3);
      CHECK(planarImage.planeChannelType<0>() == ImageChannel::Red);
      CHECK(planarImage.planeChannelType<1>() == ImageChannel::Green);
      CHECK(planarImage.planeChannelType<2>() == ImageChannel::Blue);

      // Verify some values in the planar image
      CHECK(planarImage.plane<0>()[{2, 3}] == 70);  // Red at (2,3) = 50 + 2*10
      CHECK(planarImage.plane<1>()[{2, 3}] == 130); // Green at (2,3) = 100 + 3*10
      CHECK(planarImage.plane<2>()[{2, 3}] == 150); // Blue at (2,3) = 150

      // Convert back to packed
      auto roundtripArray = convertToPacked<uint8_t, Pixel,
                                           ImageChannel::Red,
                                           ImageChannel::Green,
                                           ImageChannel::Blue>(planarImage);

      // Verify the array has the same range
      CHECK(roundtripArray.range() == packedArray.range());

      // Verify some values in the roundtrip array
      CHECK(roundtripArray[{2, 3}].get<ImageChannel::Red>() == 70);
      CHECK(roundtripArray[{2, 3}].get<ImageChannel::Green>() == 130);
      CHECK(roundtripArray[{2, 3}].get<ImageChannel::Blue>() == 150);

      // Check all values match the original
      for (auto it = packedArray.begin(); it != packedArray.end(); ++it) {
        const auto& idx = it.index();
        const auto& original = *it;
        const auto& roundtrip = roundtripArray[idx];

        CHECK(roundtrip.get<ImageChannel::Red>() == original.get<ImageChannel::Red>());
        CHECK(roundtrip.get<ImageChannel::Green>() == original.get<ImageChannel::Green>());
        CHECK(roundtrip.get<ImageChannel::Blue>() == original.get<ImageChannel::Blue>());
      }
    }

    SECTION("convertToPacked - Component type conversion")
    {
      // Create a planar image with uint8_t planes
      IndexRange<2> range({{0, 3}, {0, 3}}); // Small 3x3 image
      RGBPlanarImage<uint8_t> planarImage(range);

      // Fill with some values
      planarImage.plane<0>().fill(100); // Red = 100
      planarImage.plane<1>().fill(150); // Green = 150
      planarImage.plane<2>().fill(200); // Blue = 200

      // Convert to packed array with float components
      auto floatArray = convertToPacked<float, Pixel,
                                       ImageChannel::Red,
                                       ImageChannel::Green,
                                       ImageChannel::Blue>(planarImage);

      // Check dimensions
      CHECK(floatArray.range() == planarImage.range());

      // Check values were converted to float range (0-1)
      CHECK(floatArray[{1, 1}].get<ImageChannel::Red>() == Catch::Approx(100.0f/255.0f).epsilon(0.01f));
      CHECK(floatArray[{1, 1}].get<ImageChannel::Green>() == Catch::Approx(150.0f/255.0f).epsilon(0.01f));
      CHECK(floatArray[{1, 1}].get<ImageChannel::Blue>() == Catch::Approx(200.0f/255.0f).epsilon(0.01f));
    }

    SECTION("convertToPacked - Custom channel selection and ordering")
    {
      // Create a planar image with R,G,B planes
      IndexRange<2> range({{0, 3}, {0, 3}});
      RGBPlanarImage<uint8_t> planarImage(range);

      // Fill with different values
      planarImage.plane<0>().fill(100); // Red = 100
      planarImage.plane<1>().fill(150); // Green = 150
      planarImage.plane<2>().fill(200); // Blue = 200

      // Convert to BGR order (reorder channels)
      auto bgrArray = convertToPacked<uint8_t, Pixel,
                                     ImageChannel::Blue,
                                     ImageChannel::Green,
                                     ImageChannel::Red>(planarImage);

      // Check that the channels were reordered correctly
      auto bgrPixel = bgrArray[{1, 1}];
      CHECK(bgrPixel[0] == 200); // First channel (Blue) should be 200
      CHECK(bgrPixel[1] == 150); // Second channel (Green) should be 150
      CHECK(bgrPixel[2] == 100); // Third channel (Red) should be 100

      // Convert to just Green channel
      auto greenArray = convertToPacked<uint8_t, Pixel, ImageChannel::Green>(planarImage);

      // Check that only the green channel was selected
      auto greenPixel = greenArray[{1, 1}];
      CHECK(greenPixel[0] == 150); // First and only channel (Green) should be 150
      CHECK(greenPixel.channel_count == 1);
    }

    SECTION("convert PlanarImage component type")
    {
      IndexRange<2> range({{0, 3}, {0, 3}});
      RGBPlanarImage<uint8_t> src(range);
      src.plane<0>().fill(10);
      src.plane<1>().fill(20);
      src.plane<2>().fill(30);

      RGBPlanarImage<float> dest(range);
      convert(dest, src);

      for(auto it = dest.plane<0>().data().begin(); it != dest.plane<0>().data().end(); ++it) {
        CHECK(*it == Catch::Approx(10.0f / 255.0f).epsilon(0.01f));
      }
      for(auto it = dest.plane<1>().data().begin(); it != dest.plane<1>().data().end(); ++it) {
        CHECK(*it == Catch::Approx(20.0f / 255.0f).epsilon(0.01f));
      }
      for(auto it = dest.plane<2>().data().begin(); it != dest.plane<2>().data().end(); ++it) {
        CHECK(*it == Catch::Approx(30.0f / 255.0f).epsilon(0.01f));
      }
    }

    SECTION("convert PlanarImage adds missing channel")
    {
      IndexRange<2> range({{0, 1}, {0, 1}});
      RGBPlanarImage<uint8_t> src(range);
      src.plane<0>().fill(5);
      src.plane<1>().fill(6);
      src.plane<2>().fill(7);

      RGBAPlanarImage<uint8_t> dest(range);
      convert(dest, src);

      CHECK(dest.plane<0>()[{0,0}] == 5);
      CHECK(dest.plane<1>()[{0,0}] == 6);
      CHECK(dest.plane<2>()[{0,0}] == 7);
      CHECK(dest.plane<3>()[{0,0}] == PixelTypeTraits<uint8_t, ImageChannel::Alpha>::defaultValue);
    }

     SECTION("convertToPacked - YUV422 subsampling")
     {
       // Master range (inclusive), (row, col): height = 5 (0..4), width = 9 (0..8)
       IndexRange<2> masterRange({{0,4},{0,8}});
       YUV422Image<uint8_t> yuv422(masterRange);

       // Y plane: full resolution
       CHECK(yuv422.plane<0>().range() == masterRange);
       // U & V planes: full vertical, half horizontal (4:2:2). Columns 0..8 -> 0..4.
       IndexRange<2> expectedChroma({{0,4},{0,4}});
       CHECK(yuv422.plane<1>().range() == expectedChroma);
       CHECK(yuv422.plane<2>().range() == expectedChroma);

       // Fill Y (full resolution) with Y = 10*row + col
       for(auto it = yuv422.plane<0>().data().begin(); it != yuv422.plane<0>().data().end(); ++it) {
         const auto &idx = it.index();
         *it = static_cast<uint8_t>(10 * idx[0] + idx[1]);
       }
       // U = 50 + subsampled column
       for(auto it = yuv422.plane<1>().data().begin(); it != yuv422.plane<1>().data().end(); ++it) {
         *it = static_cast<uint8_t>(50 + it.index()[1]);
       }
       // V = 100 + row
       for(auto it = yuv422.plane<2>().data().begin(); it != yuv422.plane<2>().data().end(); ++it) {
         *it = static_cast<uint8_t>(100 + it.index()[0]);
       }

       // Chroma planes cover one extra luma column due to block coverage (0..9)
       IndexRange<2> expectedChromaMaster({{0,4},{0,9}});
       CHECK(yuv422.plane<1>().masterRange() == expectedChromaMaster);
       CHECK(yuv422.plane<2>().masterRange() == expectedChromaMaster);

       auto packed = convertToPacked<PixelYUV8>(yuv422);
       CHECK(packed.range() == yuv422.range());

       for(int row = 0; row <= 4; ++row) {
         for(int col = 0; col <= 8; ++col) {
           auto px = packed[{row, col}];
           CHECK(px.get<ImageChannel::Luminance>() == static_cast<uint8_t>(10 * row + col));
           CHECK(px.get<ImageChannel::ChrominanceU>() == static_cast<uint8_t>(50 + (col / 2)));
           CHECK(px.get<ImageChannel::ChrominanceV>() == static_cast<uint8_t>(100 + row));
         }
       }

       // Each horizontal pair of luma samples shares chroma
       for(int row = 0; row <= 4; ++row) {
         for(int col = 0; col < 8; col += 2) {
           CHECK(packed[{row, col}].get<ImageChannel::ChrominanceU>() == packed[{row, col + 1}].get<ImageChannel::ChrominanceU>());
           CHECK(packed[{row, col}].get<ImageChannel::ChrominanceV>() == packed[{row, col + 1}].get<ImageChannel::ChrominanceV>());
         }
       }
    }

    SECTION("convertToPacked - YUV420 subsampling")
    {
      // Master range (inclusive). Width = 9 (0..8), height = 7 (0..6)
      IndexRange<2> masterRange({{0,8},{0,6}});
      YUV420Image<uint8_t> yuv420(masterRange);

      // Verify raw plane ranges reflect 4:2:0 (half horizontal & vertical)
      // Y plane full resolution
      CHECK(yuv420.plane<0>().range().min(0) == masterRange.min(0));
      CHECK(yuv420.plane<0>().range().min(1) == masterRange.min(1));
      CHECK(yuv420.plane<0>().range().max(0) == masterRange.max(0));
      CHECK(yuv420.plane<0>().range().max(1) == masterRange.max(1));
      // U/V planes subsampled by 2 in both axes
      // Expected max indices: (8+2-1)/2 = 4, (6+2-1)/2 = 3
      CHECK(yuv420.plane<1>().range().min(0) == 0);
      CHECK(yuv420.plane<1>().range().min(1) == 0);
      CHECK(yuv420.plane<1>().range().max(0) == 4);
      CHECK(yuv420.plane<1>().range().max(1) == 3);
      CHECK(yuv420.plane<2>().range().min(0) == 0);
      CHECK(yuv420.plane<2>().range().min(1) == 0);
      CHECK(yuv420.plane<2>().range().max(0) == 4);
      CHECK(yuv420.plane<2>().range().max(1) == 3);

      // Fill Y with pattern Y = 10*y + x
      for(auto it = yuv420.plane<0>().data().begin(); it != yuv420.plane<0>().data().end(); ++it) {
        const auto &idx = it.index();
        *it = static_cast<uint8_t>(10 * idx[1] + idx[0]);
      }
      // Fill U (xu,yv) pattern: U = 50 + xu + 10*yv
      for(auto it = yuv420.plane<1>().data().begin(); it != yuv420.plane<1>().data().end(); ++it) {
        const auto &idx = it.index();
        *it = static_cast<uint8_t>(50 + idx[0] + 10*idx[1]);
      }
      // Fill V (xu,yv) pattern: V = 100 + 2*yv + xu
      for(auto it = yuv420.plane<2>().data().begin(); it != yuv420.plane<2>().data().end(); ++it) {
        const auto &idx = it.index();
        *it = static_cast<uint8_t>(100 + 2*idx[1] + idx[0]);
      }

      // Chroma masterRange expected to extend one extra in both directions: planeMax*2 + (scale-1)
      // planeMaxX=4 -> 4*2+1=9 ; planeMaxY=3 -> 3*2+1=7
      IndexRange<2> expectedChromaMaster({{0,9},{0,7}});
      CHECK(yuv420.plane<1>().masterRange() == expectedChromaMaster);
      CHECK(yuv420.plane<2>().masterRange() == expectedChromaMaster);

      // Convert to packed
      auto packed = convertToPacked<PixelYUV8>(yuv420);
      CHECK(packed.range() == yuv420.range());

      // Validate every pixel. Chroma (BT.601, as JPEG) is centred on its 2x2 block, at plane position
      // (master - 0.5) / 2, and interpolated linearly between samples (the end sample beyond the ends).
      auto chromaPos = [](int master, int last) { return std::clamp((master - 0.5) / 2.0, 0.0, double(last)); };
      for(int y = 0; y <= masterRange.max(1); ++y) {
        for(int x = 0; x <= masterRange.max(0); ++x) {
          auto px = packed[{x,y}];
          uint8_t expY = static_cast<uint8_t>(10 * y + x);
          uint8_t expU = static_cast<uint8_t>(std::floor(50 + chromaPos(x, 4) + 10 * chromaPos(y, 3) + 0.5));
          uint8_t expV = static_cast<uint8_t>(std::floor(100 + 2 * chromaPos(y, 3) + chromaPos(x, 4) + 0.5));
          CHECK(px.get<ImageChannel::Luminance>() == expY);
          CHECK(px.get<ImageChannel::ChrominanceU>() == expU);
          CHECK(px.get<ImageChannel::ChrominanceV>() == expV);
        }
      }

    }
  }
}

TEST_CASE("Chroma subsampling sites samples as JPEG and video do")
{
  using namespace Ravl2;
  SECTION("To 4:2:0 averages each block (centred, BT.601 as JPEG)")
  {
    // Red on the left column of each 2x2 block, blue on the right: chroma is the average of the two.
    RGBPlanarImage<uint8_t> rgb(IndexRange<2>({{0, 3}, {0, 3}}));
    for(int r = 0; r <= 3; ++r)
      for(int c = 0; c <= 3; ++c) {
        rgb.plane<0>()[{r, c}] = (c % 2 == 0) ? 255 : 0;
        rgb.plane<1>()[{r, c}] = 0;
        rgb.plane<2>()[{r, c}] = (c % 2 == 0) ? 0 : 255;
      }
    YUV420Image<uint8_t> yuv;
    convert(yuv, rgb);
    const float u = (get<ImageChannel::ChrominanceU, float>(PixelRGB8(255, 0, 0)) + get<ImageChannel::ChrominanceU, float>(PixelRGB8(0, 0, 255))) / 2;
    const float v = (get<ImageChannel::ChrominanceV, float>(PixelRGB8(255, 0, 0)) + get<ImageChannel::ChrominanceV, float>(PixelRGB8(0, 0, 255))) / 2;
    for(int r = 0; r <= 1; ++r)
      for(int c = 0; c <= 1; ++c) {
        CHECK(int(yuv.plane<1>()[{r, c}]) == int(get<ImageChannel::ChrominanceU, uint8_t>(u)));
        CHECK(int(yuv.plane<2>()[{r, c}]) == int(get<ImageChannel::ChrominanceV, uint8_t>(v)));
      }
  }

  SECTION("Video chroma is in line with the left pixel of each pair")
  {
    using Image = YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>;
    using Pixel = PixelYCbCr709L_8;
    Image img(IndexRange<2>({{0, 3}, {0, 5}}));
    img.plane<0>().fill(100);
    for(int r : img.plane<1>().range()[0])
      for(int c : img.plane<1>().range()[1]) {
        img.plane<1>()[{r, c}] = uint8_t(100 + 20 * c);
        img.plane<2>()[{r, c}] = uint8_t(150);
      }
    // To pixels: the samples at even columns, half way between them at odd ones, the last beyond the end.
    const auto packed = convertToPacked<Pixel>(img);
    const int expected[6] = {100, 110, 120, 130, 140, 140};
    for(int r = 0; r <= 3; ++r)
      for(int c = 0; c <= 5; ++c)
        CHECK(int(packed[r][c].get<YCbCrTraits<YCbCrFamily::BT709Limited>::cb>()) == expected[c]);

    // From pixels: a sample weights its own column 2 and its neighbours 1 each. A line down column 3, between
    // the samples at columns 2 and 4, is split between them (averaging blocks would put it all in sample 1).
    YCbCr444Image<uint8_t, YCbCrFamily::BT709Limited> full(IndexRange<2>({{0, 1}, {0, 7}}));
    full.plane<0>().fill(100);
    full.plane<2>().fill(128);
    for(int c = 0; c <= 7; ++c)
      for(int r = 0; r <= 1; ++r)
        full.plane<1>()[{r, c}] = uint8_t(c == 3 ? 208 : 128);
    Image sub;
    convert(sub, full);
    CHECK(int(sub.plane<1>()[{0, 0}]) == 128);
    CHECK(int(sub.plane<1>()[{0, 1}]) == 148);// 128 + 80 / 4
    CHECK(int(sub.plane<1>()[{0, 2}]) == 148);
    CHECK(int(sub.plane<1>()[{0, 3}]) == 128);
  }

  SECTION("Changing family moves the chroma samples")
  {
    // Constant colour stays constant; a centred (JPEG) image becomes a left co-sited (video) one.
    YUV420Image<uint8_t> jpeg(IndexRange<2>({{0, 3}, {0, 7}}));
    jpeg.plane<0>().fill(120);
    jpeg.plane<1>().fill(90);
    jpeg.plane<2>().fill(160);
    YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited> video;
    convertYCbCrFamily<uint8_t, YCbCrFamily::BT601Limited, YCbCrFamily::BT601>(video, jpeg);
    const auto u = video.plane<1>()[{0, 0}];
    for(int r : video.plane<1>().range()[0])
      for(int c : video.plane<1>().range()[1])
        CHECK(video.plane<1>()[{r, c}] == u);
    CHECK(std::abs(int(u) - (128 + (90 - 128) * 224 / 255)) <= 1);
  }
}

TEST_CASE("RGB8 to grey and YUV8 are bit-identical to the float formulas with lrint")
{
  using namespace Ravl2;
  // Every colour, against the conversion as it was written out: channels to float by / 255, weighted, then back
  // to a byte with lrint. (Clients' results depend on these exact grey values.)
  Array<PixelRGB8, 2> colours({256, 256});
  Array<uint8_t, 2> grey;
  Array<PixelYUV8, 2> yuv;
  int mismatches = 0;
  int yuvMismatches = 0;
  for(int blue = 0; blue < 256; ++blue) {
    for(int r = 0; r < 256; ++r)
      for(int g = 0; g < 256; ++g)
        colours[r][g] = PixelRGB8(uint8_t(r), uint8_t(g), uint8_t(blue));
    convert(grey, colours);
    convert(yuv, colours);
    for(int r = 0; r < 256; ++r)
      for(int g = 0; g < 256; ++g) {
        const float y = 0.299f * ((float(r) - 0.0f) * 1.0f / 255.0f + 0.0f) + 0.587f * ((float(g) - 0.0f) * 1.0f / 255.0f + 0.0f)
                        + 0.114f * ((float(blue) - 0.0f) * 1.0f / 255.0f + 0.0f);
        const auto expected = uint8_t(std::lrint(std::clamp((y - 0.0f) * 255.0f / 1.0f + 0.0f, 0.0f, 255.0f)));
        if(grey[r][g] != expected)
          ++mismatches;
        // And YUV8's chroma, as written before the byte tables.
        const float rf = (float(r) - 0.0f) * 1.0f / 255.0f + 0.0f;
        const float gf = (float(g) - 0.0f) * 1.0f / 255.0f + 0.0f;
        const float bf = (float(blue) - 0.0f) * 1.0f / 255.0f + 0.0f;
        const auto u = get<ImageChannel::ChrominanceU, uint8_t>(-0.168736f * rf - 0.331264f * gf + 0.5f * bf);
        const auto v = get<ImageChannel::ChrominanceV, uint8_t>(0.5f * rf - 0.418688f * gf - 0.081312f * bf);
        if(yuv[r][g].get<ImageChannel::Luminance>() != expected || yuv[r][g].get<ImageChannel::ChrominanceU>() != u
           || yuv[r][g].get<ImageChannel::ChrominanceV>() != v)
          ++yuvMismatches;
      }
  }
  CHECK(mismatches == 0);
  CHECK(yuvMismatches == 0);
}

TEST_CASE("The vectorised RGB8 and BGR8 grey rows give every colour as the pixel conversion does")
{
  using namespace Ravl2;
  // convert() uses rgbRowToGrey only with AVX2 or NEON; checked here whatever the build's flags.
  std::vector<PixelRGB8> rgb(256 * 256);
  std::vector<PixelBGR8> bgr(256 * 256);
  std::vector<uint8_t> fromRgb(rgb.size()), fromBgr(bgr.size());
  int mismatches = 0;
  for(int blue = 0; blue < 256; ++blue) {
    for(int i = 0; i < 256 * 256; ++i) {
      rgb[std::size_t(i)] = PixelRGB8(uint8_t(i >> 8), uint8_t(i), uint8_t(blue));
      bgr[std::size_t(i)] = PixelBGR8(uint8_t(blue), uint8_t(i), uint8_t(i >> 8));
    }
    ColorConversion::rgbRowToGrey(fromRgb.data(), rgb.data(), int(rgb.size()));
    ColorConversion::rgbRowToGrey(fromBgr.data(), bgr.data(), int(bgr.size()));
    for(std::size_t i = 0; i < rgb.size(); ++i) {
      const auto expected = ColorConversion::convert<uint8_t>(rgb[i], std::integral_constant<ImageChannel, ImageChannel::Luminance> {});
      mismatches += (fromRgb[i] != expected) + (fromBgr[i] != expected);
    }
  }
  CHECK(mismatches == 0);
  // Its byte scaling, against the divide, for every byte.
  int scaleMismatches = 0;
  for(int v = 0; v < 256; ++v)
    scaleMismatches += ColorConversion::byteOver255(uint8_t(v)) != float(v) / 255.0f;
  CHECK(scaleMismatches == 0);
}

namespace
{
  template <Ravl2::YCbCrFamily family>
  Ravl2::YCbCr420Image<uint8_t, family> randomYCbCr420(const Ravl2::IndexRange<2> &range, unsigned seed)
  {
    std::mt19937 rng(seed);
    Ravl2::YCbCr420Image<uint8_t, family> img(range);
    for(auto &p : img.template plane<0>().data())
      p = uint8_t(16 + rng() % 220);
    for(auto &p : img.template plane<1>().data())
      p = uint8_t(16 + rng() % 225);
    for(auto &p : img.template plane<2>().data())
      p = uint8_t(16 + rng() % 225);
    return img;
  }

  //! The largest difference, by channel, between two RGB8 images.
  int maxDifference(const Ravl2::Array<Ravl2::PixelRGB8, 2> &a, const Ravl2::Array<Ravl2::PixelRGB8, 2> &b)
  {
    int worst = 0;
    for(int r : a.range(0))
      for(int c : a.range(1))
        for(unsigned k = 0; k < 3; ++k)
          worst = std::max(worst, std::abs(int(a[r][c][k]) - int(b[r][c][k])));
    return worst;
  }
}// namespace

TEST_CASE("4:2:0 to RGB8 by rows matches the per-pixel conversion")
{
  using namespace Ravl2;
  // Odd origin and size: partial chroma samples at every edge.
  const IndexRange<2> range({{-3, 26}, {5, 44}});
  auto check = [&range]<YCbCrFamily family>() {
    const auto img = randomYCbCr420<family>(range, 3);
    const auto fast = convertToPacked<PixelRGB8>(img);
    REQUIRE(fast.range() == range);
    Array<PixelRGB8, 2> slow(range);
    for(int r : range[0])
      for(int c : range[1])
        assign(slow[r][c], img.template interpolated<float>(toIndex(r, c)));
    CHECK(maxDifference(fast, slow) <= 1);
  };
  check.template operator()<YCbCrFamily::BT601>();
  check.template operator()<YCbCrFamily::BT709Limited>();
  check.template operator()<YCbCrFamily::BT601Limited>();
}

TEST_CASE("convertYCbCrFamily moves chroma samples between video and JPEG positions")
{
  using namespace Ravl2;
  // BT.601 limited (video: left co-sited) to BT.601 full (JPEG: centred): the same matrix, so each new chroma
  // sample is the old ones interpolated at its position, range-scaled. Rows don't move.
  const IndexRange<2> range({{0, 21}, {0, 37}});
  const auto video = randomYCbCr420<YCbCrFamily::BT601Limited>(range, 5);
  YUV420Image<uint8_t> jpeg;
  convertYCbCrFamily<uint8_t, YCbCrFamily::BT601, YCbCrFamily::BT601Limited>(jpeg, video);
  const auto &src = video.plane<1>().data();
  const auto &dst = jpeg.plane<1>().data();
  REQUIRE(dst.range() == src.range());
  int worst = 0;
  for(int r : dst.range(0))
    for(int c : dst.range(1)) {
      // Centred sample c is at 2c + 0.5: a quarter of the way from video sample c (at 2c) to c + 1 (at 2c + 2).
      // Past the last sample, the last one.
      const int next = std::min(c + 1, dst.range(1).max());
      const float code = 0.75f * float(src[r][c]) + 0.25f * float(src[r][next]);
      const float expected = 128.0f + (code - 128.0f) * 255.0f / 224.0f;
      worst = std::max(worst, int(std::abs(float(dst[r][c]) - expected) + 0.5f));
    }
  CHECK(worst <= 1);

  // And luma through a matrix change agrees with the general conversion (both interpolate chroma at each pixel).
  const auto hd = randomYCbCr420<YCbCrFamily::BT709Limited>(IndexRange<2>({{1, 22}, {-7, 30}}), 6);
  YUV420Image<uint8_t> fast;
  convertYCbCrFamily<uint8_t, YCbCrFamily::BT601, YCbCrFamily::BT709Limited>(fast, hd);
  YUV420Image<uint8_t> general;
  convert(general, hd);
  int lumaWorst = 0;
  const auto fastRange = fast.range();// (range() returns a value: don't loop over a part of a temporary)
  for(int r : fastRange[0])
    for(int c : fastRange[1])
      lumaWorst = std::max(lumaWorst, std::abs(int(fast.plane<0>().data()[r][c]) - int(general.plane<0>().data()[r][c])));
  CHECK(lumaWorst <= 1);
}

TEST_CASE("RGB to 4:2:0 averages chroma over the pixels each sample stands for")
{
  using namespace Ravl2;
  // Odd origin and size: blocks cut by every edge.
  const IndexRange<2> range({{-3, 26}, {5, 44}});
  std::mt19937 rng(7);
  Array<PixelRGB8, 2> packed(range);
  RGBPlanarImage<uint8_t> planar(range);
  for(int r : range[0])
    for(int c : range[1]) {
      packed[r][c] = PixelRGB8(uint8_t(rng()), uint8_t(rng()), uint8_t(rng()));
      planar.plane<0>().data()[r][c] = packed[r][c][0];
      planar.plane<1>().data()[r][c] = packed[r][c][1];
      planar.plane<2>().data()[r][c] = packed[r][c][2];
    }
  YUV420Image<uint8_t> fromPlanar;
  convert(fromPlanar, planar);
  YUV420Image<uint8_t> fromPacked;
  convert(fromPacked, packed);
  REQUIRE(fromPlanar.range() == range);

  int lumaWorst = 0;
  for(int r : range[0])
    for(int c : range[1]) {
      const int expected = get<ImageChannel::Luminance, uint8_t>(packed[r][c]);
      lumaWorst = std::max(lumaWorst, std::abs(int(fromPlanar.plane<0>().data()[r][c]) - expected));
      CHECK(fromPacked.plane<0>().data()[r][c] == fromPlanar.plane<0>().data()[r][c]);
    }
  CHECK(lumaWorst <= 1);

  // JPEG style chroma is centred: the mean of the block's pixels that are in the image.
  const auto &cb = fromPlanar.plane<1>().data();
  int chromaWorst = 0;
  for(int i : cb.range(0))
    for(int j : cb.range(1)) {
      float sum = 0.0f;
      int count = 0;
      for(int r = 2 * i; r <= 2 * i + 1; ++r)
        for(int c = 2 * j; c <= 2 * j + 1; ++c)
          if(range.contains(toIndex(r, c))) {
            sum += get<ImageChannel::ChrominanceU, float>(packed[r][c]);
            ++count;
          }
      const int expected = get<ImageChannel::ChrominanceU, uint8_t>(sum / float(count));
      chromaWorst = std::max(chromaWorst, std::abs(int(cb[i][j]) - expected));
      CHECK(fromPacked.plane<1>().data()[i][j] == cb[i][j]);
    }
  CHECK(chromaWorst <= 1);

  // Video's chroma is left co-sited: weighted 1, 2, 1 along rows. A flat colour comes out flat either way.
  Array<PixelRGB8, 2> flat(range, PixelRGB8(200, 40, 90));
  YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> video;
  convert(video, flat);
  const auto back = convertToPacked<PixelRGB8>(video);
  for(int r : range[0])
    for(int c : range[1])
      for(unsigned k = 0; k < 3; ++k)
        CHECK(std::abs(int(back[r][c][k]) - int(flat[r][c][k])) <= 2);
}

TEST_CASE("Converting between YCbCr families with convert matches convertYCbCrFamily")
{
  using namespace Ravl2;
  const auto video = randomYCbCr420<YCbCrFamily::BT709Limited>(IndexRange<2>({{1, 22}, {-7, 30}}), 8);
  YUV420Image<uint8_t> viaConvert;
  convert(viaConvert, video);
  YUV420Image<uint8_t> direct;
  convertYCbCrFamily<uint8_t, YCbCrFamily::BT601, YCbCrFamily::BT709Limited>(direct, video);
  for(int r : direct.plane<1>().data().range(0))
    for(int c : direct.plane<1>().data().range(1))
      CHECK(viaConvert.plane<1>().data()[r][c] == direct.plane<1>().data()[r][c]);
}

namespace
{
  //! Packed 4:2:2 bytes for a 4:2:2 planar image (its luma and chroma, two pixels in four bytes), rows 'stride' apart.
  template <typename PlanarT>
  std::vector<uint8_t> packed422Bytes(const PlanarT &img, Ravl2::Packed422Order order, std::size_t stride)
  {
    const auto &y = img.template plane<0>().data();
    const auto &cb = img.template plane<1>().data();
    const auto &cr = img.template plane<2>().data();
    std::vector<uint8_t> bytes(stride * std::size_t(y.range(0).size()), 0);
    const bool yuyv = order == Ravl2::Packed422Order::YUYV;
    std::size_t row = 0;
    for(int r : y.range(0)) {
      uint8_t *out = &bytes[row++ * stride];
      std::size_t k = 0;
      for(int j : cb.range(1)) {
        const int c = y.range(1).min() + 2 * int(k);
        const uint8_t y0 = y[r][c], y1 = c + 1 <= y.range(1).max() ? y[r][c + 1] : uint8_t(0);
        out[4 * k + (yuyv ? 0 : 1)] = y0;
        out[4 * k + (yuyv ? 2 : 3)] = y1;
        out[4 * k + (yuyv ? 1 : 0)] = cb[r][j];
        out[4 * k + (yuyv ? 3 : 2)] = cr[r][j];
        ++k;
      }
    }
    return bytes;
  }

  template <Ravl2::YCbCrFamily family>
  void checkPacked422(Ravl2::Packed422Order order, unsigned seed)
  {
    using namespace Ravl2;
    // 37 columns (an odd count) from column 4, rows from -3: the chroma grid lines up with the image's.
    YCbCr422Image<uint8_t, family> img(IndexRange<2>({{-3, 5}, {4, 40}}));
    std::mt19937 rng(seed);
    for(auto &p : img.template plane<0>().data())
      p = uint8_t(16 + rng() % 220);
    for(auto &p : img.template plane<1>().data())
      p = uint8_t(16 + rng() % 225);
    for(auto &p : img.template plane<2>().data())
      p = uint8_t(16 + rng() % 225);
    const std::size_t stride = 4 * std::size_t(img.template plane<1>().data().range(1).size()) + 12;
    const auto bytes = packed422Bytes(img, order, stride);
    Array<PixelRGB8, 2> rgb(img.range());
    packed422ToRgb<family>(rgb, bytes, std::ptrdiff_t(stride), order);
    const auto expected = convertToPacked<PixelRGB8>(img);
    CHECK(maxDifference(rgb, expected) <= 1);
    // BGRA: the same colours.
    Array<PixelBGRA8, 2> bgra(img.range());
    packed422ToRgb<family>(bgra, bytes, std::ptrdiff_t(stride), order);
    CHECK(bgra[0][9].get<ImageChannel::Red>() == rgb[0][9].get<ImageChannel::Red>());
    CHECK(bgra[0][9].get<ImageChannel::Blue>() == rgb[0][9].get<ImageChannel::Blue>());
    CHECK(bgra[0][9].get<ImageChannel::Alpha>() == 255);
  }
}// namespace

TEST_CASE("Packed 4:2:2 converts to RGB as the planar conversion does")
{
  using namespace Ravl2;
  // Each family's chroma siting (centred for full range, left for video), both byte orders.
  checkPacked422<YCbCrFamily::BT601>(Packed422Order::YUYV, 1);
  checkPacked422<YCbCrFamily::BT601Limited>(Packed422Order::YUYV, 2);
  checkPacked422<YCbCrFamily::BT709Limited>(Packed422Order::UYVY, 3);
  checkPacked422<YCbCrFamily::BT709>(Packed422Order::UYVY, 4);
  Array<PixelRGB8, 2> rgb(IndexRange<2>({{0, 3}, {0, 7}}));
  const std::vector<uint8_t> tooSmall(20);
  CHECK_THROWS(packed422ToRgb<YCbCrFamily::BT601>(rgb, tooSmall, 16, Packed422Order::YUYV));
}
