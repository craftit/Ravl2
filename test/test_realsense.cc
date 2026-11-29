//
// RealSense support, tested with librealsense's software device (synthetic frames; no camera needed).
//

#include <atomic>
#include <filesystem>
#include <cmath>
#include <thread>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <librealsense2/hpp/rs_internal.hpp>

#include "Ravl2/RealSense/RealSenseCamera.hh"

namespace Ravl2::RealSense
{
  namespace
  {
    constexpr int kWidth = 64;
    constexpr int kHeight = 48;

    //! A software D455 look-alike: depth (Z16, 1 mm units) and colour (RGB8), with intrinsics and extrinsics,
    //! added to 'context'. Feed it frames with feed().
    struct SoftwareCamera {
      rs2::software_device device;
      rs2::software_sensor depthSensor = device.add_sensor("Stereo Module");
      rs2::software_sensor colorSensor = device.add_sensor("RGB Camera");
      rs2::stream_profile depthProfile;
      rs2::stream_profile colorProfile;
      std::vector<uint16_t> depthPixels = std::vector<uint16_t>(std::size_t(kWidth * kHeight));
      std::vector<uint8_t> colorPixels = std::vector<uint8_t>(std::size_t(kWidth * kHeight * 3));

      explicit SoftwareCamera(rs2::context &context)
      {
        device.register_info(RS2_CAMERA_INFO_NAME, "Software D455");
        device.register_info(RS2_CAMERA_INFO_SERIAL_NUMBER, "000111222333");
        const rs2_intrinsics depthIn {kWidth, kHeight, 32.0f, 24.0f, 40.0f, 40.0f, RS2_DISTORTION_BROWN_CONRADY, {0, 0, 0, 0, 0}};
        const rs2_intrinsics colorIn {kWidth, kHeight, 31.5f, 23.5f, 42.0f, 42.5f, RS2_DISTORTION_BROWN_CONRADY, {0.1f, -0.05f, 0.001f, 0.002f, 0.01f}};
        depthProfile = depthSensor.add_video_stream({RS2_STREAM_DEPTH, 0, 0, kWidth, kHeight, 30, 2, RS2_FORMAT_Z16, depthIn}, true);
        colorProfile = colorSensor.add_video_stream({RS2_STREAM_COLOR, 0, 1, kWidth, kHeight, 30, 3, RS2_FORMAT_RGB8, colorIn}, true);
        depthSensor.add_read_only_option(RS2_OPTION_DEPTH_UNITS, 0.001f);
        // Colour 59 mm to the right of depth, as on a D455.
        depthProfile.register_extrinsics_to(colorProfile, {{1, 0, 0, 0, 1, 0, 0, 0, 1}, {0.059f, 0, 0}});
        device.create_matcher(RS2_MATCHER_DEFAULT);
        // A ramp of depths (1.000 m + column mm) and a colour that encodes the row.
        for(int r = 0; r < kHeight; ++r)
          for(int c = 0; c < kWidth; ++c) {
            depthPixels[std::size_t(r * kWidth + c)] = uint16_t(1000 + c);
            uint8_t *p = &colorPixels[std::size_t((r * kWidth + c) * 3)];
            p[0] = uint8_t(r);
            p[1] = uint8_t(c);
            p[2] = 200;
          }
        device.add_to(context);
      }

      void feed(int frameNumber)
      {
        const double time = 1000.0 + frameNumber * (1000.0 / 30.0);
        depthSensor.on_video_frame({depthPixels.data(), [](void *) {}, kWidth * 2, 2, time, RS2_TIMESTAMP_DOMAIN_HARDWARE_CLOCK, frameNumber,
                                    depthProfile.get(), 0.001f});
        colorSensor.on_video_frame({colorPixels.data(), [](void *) {}, kWidth * 3, 3, time, RS2_TIMESTAMP_DOMAIN_HARDWARE_CLOCK, frameNumber,
                                    colorProfile.get(), 0.0f});
      }
    };

    //! Record 'frames' synthetic frame pairs to a .bag file. Software devices aren't visible to librealsense's
    //! pipeline, so tests play a recording of one, which also tests .bag playback.
    std::string recordSoftwareCamera(int frames)
    {
      const auto stem = (std::filesystem::temp_directory_path()
                         / ("ravl2-realsense-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
                          .string();
      rs2::context context;
      SoftwareCamera software(context);
      // ROS 1 .bag, or for librealsense built for ROS 2 (e.g. ROS Jazzy's 2.59) a rosbag2 .db3.
      std::string path = stem + ".bag";
      auto makeRecorder = [&]() {
        try {
          return rs2::recorder(path, software.device);
        } catch(const rs2::error &e) {
          if(std::string(e.what()).find(".db3") == std::string::npos)
            throw;
          path = stem + ".db3";
          return rs2::recorder(path, software.device);
        }
      };
      {
        rs2::recorder recorder = makeRecorder();
        std::vector<rs2::sensor> sensors = recorder.query_sensors();
        for(auto &sensor : sensors) {
          sensor.open(sensor.get_stream_profiles().front());
          sensor.start([](rs2::frame) {});
        }
        for(int i = 1; i <= frames; ++i)
          software.feed(i);
        for(auto &sensor : sensors) {
          sensor.stop();
          sensor.close();
        }
      }
      return path;
    }

    Options playbackOptions(const std::string &path)
    {
      Options options;
      options.playbackFile = path;
      return options;
    }
  }// namespace

  TEST_CASE("RealSense frames, depth scale and calibration from a recording", "[RealSense]")
  {
    const std::string bag = recordSoftwareCamera(10);
    {
      Camera camera = Camera::open(playbackOptions(bag));
      CHECK(camera.info().serial == "000111222333");
      CHECK(camera.info().name == "Software D455");

      const FrameSet frames = camera.next(std::chrono::milliseconds(3000));
      REQUIRE(frames.depth.range() == IndexRange<2>({kHeight, kWidth}));
      CHECK(frames.depth[10][5] == 1005);
      CHECK(std::abs(frames.depthScale - 0.001f) < 1e-7f);
      CHECK(std::abs(frames.depthMetres()[10][5] - 1.005f) < 1e-6f);
      REQUIRE(frames.color.range() == IndexRange<2>({kHeight, kWidth}));
      CHECK(frames.color[7][9] == PixelRGB8(7, 9, 200));
      CHECK(frames.frameNumber > 0);
      CHECK(frames.timestamp > Video::MediaTime(0));
      CHECK_FALSE(frames.depthAligned);

      // Factory calibration as RAVL2 cameras.
      auto colorIn = camera.colorIntrinsics();
      REQUIRE(colorIn);
      CHECK(colorIn->fx == 42.0f);
      CHECK(colorIn->model == "Brown Conrady");
      auto colorCam = toCamera(*colorIn);
      REQUIRE(colorCam);
      CHECK(std::abs(colorCam->k1() - 0.1) < 1e-6);
      Vector<double, 2> pix;
      colorCam->project(pix, Vector<double, 3>(0, 0, 2));// on the axis: the principal point, (row, col)
      CHECK(std::abs(pix[0] - 23.5) < 1e-6);
      CHECK(std::abs(pix[1] - 31.5) < 1e-6);
      const Extrinsics toColor = camera.depthToColor();
      CHECK(std::abs(toColor.translation[0] - 0.059) < 1e-6);

      // An inverse model with non-zero coefficients has no exact PinholeCamera4.
      Intrinsics inverse = *colorIn;
      inverse.model = "Inverse Brown Conrady";
      CHECK_FALSE(toCamera(inverse));
      inverse.coefficients = {};
      CHECK(toCamera(inverse));
    }
    std::filesystem::remove(bag);
  }

  TEST_CASE("RealSense depth aligned to colour", "[RealSense]")
  {
    const std::string bag = recordSoftwareCamera(10);
    {
      Options options = playbackOptions(bag);
      options.alignDepthToColor = true;
      Camera camera = Camera::open(options);
      const FrameSet frames = camera.next(std::chrono::milliseconds(3000));
      CHECK(frames.depthAligned);
      CHECK(frames.depth.range() == frames.color.range());
      // Reprojected depth keeps its values where it lands.
      int valid = 0;
      for(auto v : frames.depth)
        if(v != 0) {
          ++valid;
          CHECK(v >= 1000);
          CHECK(v < 1100);
        }
      CHECK(valid > kWidth * kHeight / 2);
      CHECK(camera.depthIntrinsics()->fx == camera.colorIntrinsics()->fx);
    }
    std::filesystem::remove(bag);
  }

  TEST_CASE("RealSense reports missing devices clearly", "[RealSense]")
  {
    Options options;
    options.serial = "no-such-serial";
    try {
      (void)Camera::open(options);
      FAIL("opened a device that isn't there");
    } catch(const std::runtime_error &e) {
      CHECK(std::string(e.what()).find("serial no-such-serial") != std::string::npos);
    }
  }
}// namespace Ravl2::RealSense
