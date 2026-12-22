//
// RealSense support, tested with librealsense's software device (synthetic frames; no camera needed).
//

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <cmath>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <librealsense2/hpp/rs_internal.hpp>
#include <librealsense2/rsutil.h>

#include "Ravl2/RealSense/RealSenseCamera.hh"
#include "Ravl2/RealSense/SensorAttributes.hh"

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
        // Metadata that says which frame it came with: depth exposure 8500 + n us, colour gain 64 + n.
        depthSensor.set_metadata(RS2_FRAME_METADATA_ACTUAL_EXPOSURE, 8500 + frameNumber);
        depthSensor.set_metadata(RS2_FRAME_METADATA_FRAME_LASER_POWER, 150);
        colorSensor.set_metadata(RS2_FRAME_METADATA_GAIN_LEVEL, 64 + frameNumber);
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
      CHECK(frames.depthFrameNumber == frames.frameNumber);
      CHECK(frames.colorFrameNumber > 0);
      CHECK(frames.depthTimestamp == frames.timestamp);
      // The software camera stamps frame i at 1000 + i/30 s, in both streams.
      CHECK(frames.colorTimestamp == Video::MediaTime(std::llround((1000.0 + double(frames.colorFrameNumber) * (1000.0 / 30.0)) * 1000.0)));
      CHECK(frames.infraredTimestamp == Video::MediaTime(0));// not enabled
      // Each set once: the next one has a new frame, and says which streams' frames are old. (Playback waits for
      // the reader, but the first frames can pass before it is switched from real time; if the first set holds
      // the last frames, there's no next set.)
      std::optional<FrameSet> second;
      try {
        second = camera.next(std::chrono::milliseconds(1000));
      } catch(const std::runtime_error &) {
        CHECK(frames.depthFrameNumber == frames.colorFrameNumber);// both at the end of the recording
      }
      if(second) {
        CHECK((second->depthFrameNumber != frames.depthFrameNumber || second->colorFrameNumber != frames.colorFrameNumber));
        CHECK(second->depthRepeated == (second->depthFrameNumber == frames.depthFrameNumber));
        CHECK(second->colorRepeated == (second->colorFrameNumber == frames.colorFrameNumber));
      }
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

      // An inverse model with zero coefficients converts exactly; a model RAVL2 doesn't know doesn't convert.
      Intrinsics inverse = *colorIn;
      inverse.model = "Inverse Brown Conrady";
      inverse.coefficients = {};
      REQUIRE(convertCamera(inverse));
      CHECK(convertCamera(inverse)->exact);
      Intrinsics unknown = *colorIn;
      unknown.model = "Kannala Brandt4";
      CHECK_FALSE(toCamera(unknown));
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

  TEST_CASE("RealSense inverse Brown Conrady intrinsics project as librealsense does", "[RealSense]")
  {
    // A D455 colour camera at 1280x720 (frood's unit's coefficients).
    Intrinsics in;
    in.width = 1280;
    in.height = 720;
    in.fx = 643.0f;
    in.fy = 642.0f;
    in.cx = 646.0f;
    in.cy = 367.0f;
    in.model = "Inverse Brown Conrady";
    in.coefficients = {-0.057f, 0.067f, -0.0008f, 0.0003f, -0.022f};
    const auto converted = convertCamera(in);
    REQUIRE(converted);
    CHECK_FALSE(converted->exact);
    CHECK(converted->maxErrorPixels < 0.1);
    CHECK(converted->rmsErrorPixels <= converted->maxErrorPixels);
    REQUIRE(toCamera(in));
    CHECK_FALSE(toCamera(in, converted->maxErrorPixels / 2));
    // Against librealsense's own projection, so the test doesn't depend on how the model's name is read.
    rs2_intrinsics rs {in.width, in.height, in.cx, in.cy, in.fx, in.fy, RS2_DISTORTION_INVERSE_BROWN_CONRADY, {}};
    std::copy(in.coefficients.begin(), in.coefficients.end(), std::begin(rs.coeffs));
    double worst = 0;
    for(float u : {0.0f, 100.0f, 560.0f, 900.0f, 1279.0f})
      for(float v : {0.0f, 200.0f, 367.0f, 560.0f, 719.0f}) {
        const float pixel[2] = {u, v};
        float point[3] = {};
        float expected[2] = {};
        rs2_deproject_pixel_to_point(point, &rs, pixel, 1.0f);
        rs2_project_point_to_pixel(expected, &rs, point);
        CHECK(std::hypot(expected[0] - u, expected[1] - v) < 0.01f);
        Vector<double, 2> pix;
        converted->camera.project(pix, Vector<double, 3>(double(point[0]), double(point[1]), double(point[2])));
        worst = std::max(worst, std::hypot(pix[0] - double(expected[1]), pix[1] - double(expected[0])));
      }
    CHECK(worst <= converted->maxErrorPixels + 1e-3);
  }

  TEST_CASE("RealSense devices are found by either serial", "[RealSense]")
  {
    DeviceInfo d455;
    d455.serial = "234322307775";
    d455.asicSerial = "224223133394";
    DeviceInfo other;
    other.serial = "111";
    other.asicSerial = "222";
    const std::vector<DeviceInfo> devices {other, d455};
    CHECK(librealsenseSerial("234322307775", devices) == "234322307775");
    CHECK(librealsenseSerial("224223133394", devices) == "234322307775");
    CHECK(librealsenseSerial("222", devices) == "111");
    CHECK(librealsenseSerial("999", devices) == "999");
    CHECK(librealsenseSerial("", devices).empty());
  }

  TEST_CASE("RealSense sensor options are attributes", "[RealSense]")
  {
    rs2::software_device device;
    device.register_info(RS2_CAMERA_INFO_NAME, "Software D455");
    device.register_info(RS2_CAMERA_INFO_SERIAL_NUMBER, "000111222333");
    auto depth = device.add_sensor("Stereo Module");
    depth.add_option(RS2_OPTION_EXPOSURE, {1, 165000, 8500, 1});
    depth.add_option(RS2_OPTION_GAIN, {16, 248, 16, 1});
    depth.add_option(RS2_OPTION_ENABLE_AUTO_EXPOSURE, {0, 1, 1, 1});
    depth.add_option(RS2_OPTION_LASER_POWER, {0, 360, 150, 30});
    depth.add_option(RS2_OPTION_DEPTH_UNITS, {0.0001f, 0.01f, 0.001f, 0.000001f});
    depth.add_read_only_option(RS2_OPTION_ASIC_TEMPERATURE, 41.5f);
    auto color = device.add_sensor("RGB Camera");
    color.add_option(RS2_OPTION_EXPOSURE, {1, 10000, 156, 1});

    auto attrs = makeDeviceAttributes(device);
    CHECK(attrs->get("serial") == "000111222333");
    CHECK(attrs->schemaOf("serial")["readOnly"] == true);
    CHECK(attrs->get("depth.laser_power") == 150);
    CHECK(attrs->get("depth.enable_auto_exposure") == true);
    CHECK(attrs->get("depth.depth_units") == 0.001);// not 0.0010000000474974513
    CHECK(attrs->get("depth.asic_temperature") == 41.5);
    CHECK(attrs->schemaOf("depth.exposure")["x-unit"] == "us");
    CHECK(attrs->schemaOf("color.exposure")["x-unit"] == "100us");
    CHECK(attrs->schemaOf("depth.laser_power")["maximum"] == 360);
    CHECK(attrs->schemaOf("depth.enable_auto_exposure")["type"] == "boolean");

    auto reasonOf = [&attrs](const std::string &name, const nlohmann::json &value) -> std::optional<AttributeError::Reason> {
      try {
        attrs->set(name, value);
      } catch(const AttributeError &e) {
        return e.reason();
      }
      return std::nullopt;
    };
    CHECK(reasonOf("depth.asic_temperature", 20) == AttributeError::Reason::ReadOnly);
    CHECK(reasonOf("depth.laser_power", 1000) == AttributeError::Reason::Invalid);
    CHECK(reasonOf("depth.no_such_option", 1) == AttributeError::Reason::Unknown);
    // Auto exposure is on: exposure can't be set by itself, and isn't among the settings to restore.
    CHECK(reasonOf("depth.exposure", 5000) == AttributeError::Reason::Inactive);
    CHECK(attrs->state("depth.exposure")["active"] == false);
    CHECK_FALSE(attrs->settings()["depth"].contains("exposure"));
    CHECK(attrs->state("color.exposure")["active"] == true);// no automatic mode on this one

    // Together, whatever the order they're given in. The sensor itself is changed.
    attrs->apply({{"depth", {{"exposure", 5000}, {"enable_auto_exposure", false}, {"laser_power", 90}}}});
    CHECK(depth.get_option(RS2_OPTION_EXPOSURE) == 5000.0f);
    CHECK(depth.get_option(RS2_OPTION_ENABLE_AUTO_EXPOSURE) == 0.0f);
    CHECK(depth.get_option(RS2_OPTION_LASER_POWER) == 90.0f);
    CHECK(attrs->set("depth.laser_power", 100) == 90);// rounded to the step of 30, not refused
    const nlohmann::json stored = attrs->settings();
    CHECK(stored["depth"]["exposure"] == 5000);

    attrs->reset();
    CHECK(depth.get_option(RS2_OPTION_EXPOSURE) == 8500.0f);
    CHECK(depth.get_option(RS2_OPTION_ENABLE_AUTO_EXPOSURE) == 1.0f);
    attrs->apply(stored);
    CHECK(depth.get_option(RS2_OPTION_EXPOSURE) == 5000.0f);
  }

  TEST_CASE("RealSense option schemas", "[RealSense]")
  {
    // Labelled values make a menu (as a D455's presets and emitter; software devices can't have labels).
    OptionInfo emitter;
    emitter.id = RS2_OPTION_EMITTER_ENABLED;
    emitter.name = "Emitter Enabled";
    emitter.range = {0, 2, 1, 1};
    emitter.labels = {{0.0f, "Off"}, {1.0f, "Laser"}, {2.0f, "Laser Auto"}};
    const auto schema = optionSchema(emitter);
    CHECK(schema["type"] == "integer");
    REQUIRE(schema["oneOf"].size() == 3);
    CHECK(schema["oneOf"][2]["title"] == "Laser Auto");
    CHECK(schema["default"] == 1);
    CHECK(parseAttributeValue("emitter_enabled", schema, "off") == 0);
    // Labels for only some values leave a range.
    emitter.labels.pop_back();
    CHECK(optionSchema(emitter)["maximum"] == 2);
    CHECK_FALSE(optionSchema(emitter).contains("oneOf"));

    // reset() leaves alone an option whose stated default isn't how the camera starts.
    OptionInfo thermal;
    thermal.id = RS2_OPTION_THERMAL_COMPENSATION;
    thermal.name = "Thermal Compensation";
    thermal.range = {0, 1, 0, 1};
    CHECK_FALSE(optionSchema(thermal).contains("default"));
  }

  TEST_CASE("RealSense D400 presets are limited to ones that are safe to set", "[RealSense]")
  {
    // librealsense offers a D455 0..7; 6 is refused by the camera, and 7 may have brought its USB controller down.
    rs2::software_device device;
    device.register_info(RS2_CAMERA_INFO_NAME, "Intel RealSense D455");
    auto depth = device.add_sensor("Stereo Module");
    depth.add_option(RS2_OPTION_VISUAL_PRESET, {0, 7, 0, 1});
    auto attrs = makeDeviceAttributes(device);
    const auto schema = attrs->schemaOf("depth.visual_preset");
    CHECK(schema["oneOf"].size() == 6);
    const auto accuracy = parseAttributeValue("depth.visual_preset", schema, "high accuracy");
    CHECK(attrs->set("depth.visual_preset", accuracy) == int(RS2_RS400_VISUAL_PRESET_HIGH_ACCURACY));
    for(int preset : {6, 7}) {
      CHECK_THROWS_AS(attrs->set("depth.visual_preset", preset), AttributeError);
      CHECK_THROWS_AS(attrs->apply({{"depth", {{"visual_preset", preset}}}}), AttributeError);
    }
    CHECK(depth.get_option(RS2_OPTION_VISUAL_PRESET) == float(RS2_RS400_VISUAL_PRESET_HIGH_ACCURACY));
  }

  namespace
  {
    //! An idle D455's depth sensor as frood's behaves: reads after a set fail as busy for a while, setting a limit turns
    //! its toggle on, and turning the toggle off puts the limit back to the maximum.
    struct FakeDepthSensor : SensorOptions {
      std::map<rs2_option, float> values {{RS2_OPTION_LASER_POWER, 150.0f}, {RS2_OPTION_AUTO_EXPOSURE_LIMIT, 200000.0f},
                                          {RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE, 0.0f}};
      int busyReads = 0;//!< How many reads fail after each set
      int failuresLeft = 0;
      std::string setError;

      std::vector<OptionInfo> options() override
      {
        return {{RS2_OPTION_LASER_POWER, "Laser Power", "", {0, 360, 150, 30}, false, {}},
                {RS2_OPTION_AUTO_EXPOSURE_LIMIT, "Auto Exposure Limit", "", {1, 200000, 8500, 1}, false, {}},
                {RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE, "Auto Exposure Limit Toggle", "", {0, 1, 0, 1}, false, {}}};
      }
      float get(rs2_option id) override
      {
        if(failuresLeft > 0) {
          --failuresLeft;
          throw std::runtime_error("get_xu(id=) failed! Last Error: Device or resource busy");
        }
        return values.at(id);
      }
      void set(rs2_option id, float value) override
      {
        if(!setError.empty())
          throw std::runtime_error(setError);
        values[id] = value;
        if(id == RS2_OPTION_AUTO_EXPOSURE_LIMIT)
          values[RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE] = 1.0f;
        if(id == RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE && value == 0.0f)
          values[RS2_OPTION_AUTO_EXPOSURE_LIMIT] = 200000.0f;
        failuresLeft = busyReads;
      }
    };
  }// namespace

  TEST_CASE("RealSense options on a busy device", "[RealSense]")
  {
    auto sensor = std::make_shared<FakeDepthSensor>();
    auto attrs = makeSensorAttributes(sensor);
    sensor->busyReads = 3;
    CHECK(attrs->set("laser_power", 90) == 90);
    attrs->reset();
    CHECK(sensor->values[RS2_OPTION_LASER_POWER] == 150.0f);

    // Temperatures read as null when the device can't measure them (not streaming); other failures are errors.
    {
      struct IdleSensor : SensorOptions {
        std::vector<OptionInfo> options() override
        {
          return {{RS2_OPTION_ASIC_TEMPERATURE, "Asic Temperature", "", {-40, 125, 0, 0}, true, {}},
                  {RS2_OPTION_MOTION_MODULE_TEMPERATURE, "Motion Module Temperature", "", {-40, 125, 0, 0}, true, {}}};
        }
        float get(rs2_option) override { throw std::runtime_error("object doesn't support option #26"); }
        void set(rs2_option, float) override {}
      };
      auto idle = makeSensorAttributes(std::make_shared<IdleSensor>());
      CHECK(idle->get("asic_temperature").is_null());
      CHECK_THROWS_AS(idle->get("motion_module_temperature"), AttributeError);
      CHECK(idle->values()["asic_temperature"].is_null());
    }

    // Set, but never read back: the value sent, not an error.
    sensor->busyReads = 1000;
    CHECK(attrs->set("laser_power", 60) == 60);
    sensor->failuresLeft = 0;
    CHECK(attrs->get("laser_power") == 60);

    // Really refused.
    sensor->setError = "set_xu(...) failed! Permission denied";
    try {
      attrs->set("laser_power", 120);
      FAIL("a refused value was accepted");
    } catch(const AttributeError &e) {
      CHECK(e.reason() == AttributeError::Reason::Refused);
      CHECK(std::string(e.what()).find("Permission denied") != std::string::npos);
    }
  }

  TEST_CASE("RealSense options that already have the value aren't sent", "[RealSense]")
  {
    // A streaming D455 refuses to set auto_exposure_mode, even to the value it has.
    struct StreamingSensor : SensorOptions {
      std::map<rs2_option, float> values {{RS2_OPTION_AUTO_EXPOSURE_MODE, 0.0f}, {RS2_OPTION_LASER_POWER, 150.0f}, {RS2_OPTION_VISUAL_PRESET, 3.0f}};
      std::vector<rs2_option> sent;

      std::vector<OptionInfo> options() override
      {
        return {{RS2_OPTION_AUTO_EXPOSURE_MODE, "Auto Exposure Mode", "", {0, 1, 0, 1}, false, {}},
                {RS2_OPTION_LASER_POWER, "Laser Power", "", {0, 360, 150, 30}, false, {}},
                {RS2_OPTION_VISUAL_PRESET, "Visual Preset", "", {0, 5, 0, 1}, false, {}}};
      }
      float get(rs2_option id) override { return values.at(id); }
      void set(rs2_option id, float value) override
      {
        if(id == RS2_OPTION_AUTO_EXPOSURE_MODE)
          throw std::runtime_error("setting this option during streaming is not allowed!");
        sent.push_back(id);
        values[id] = value;
      }
    };
    auto sensor = std::make_shared<StreamingSensor>();
    auto attrs = makeSensorAttributes(sensor);
    auto settings = attrs->settings();
    settings["laser_power"] = 90;
    attrs->apply(settings);
    // The preset is sent though it's the same, as what it set may have been changed since.
    CHECK(sensor->sent == std::vector<rs2_option> {RS2_OPTION_VISUAL_PRESET, RS2_OPTION_LASER_POWER});
    CHECK(attrs->settings() == settings);
    CHECK_THROWS_AS(attrs->set("auto_exposure_mode", true), AttributeError);// A real change is still refused
  }

  TEST_CASE("RealSense automatic limits are restored with their toggles", "[RealSense]")
  {
    auto sensor = std::make_shared<FakeDepthSensor>();
    auto attrs = makeSensorAttributes(sensor);
    const auto off = attrs->settings();
    CHECK_FALSE(off.contains("auto_exposure_limit"));
    try {
      attrs->set("auto_exposure_limit", 5000);
      FAIL("a limit was set with its toggle off");
    } catch(const AttributeError &e) {
      CHECK(e.reason() == AttributeError::Reason::Inactive);
      CHECK(std::string(e.what()).find("auto_exposure_limit_toggle is off") != std::string::npos);
    }

    attrs->apply({{"auto_exposure_limit", 5000}, {"auto_exposure_limit_toggle", true}});
    CHECK(sensor->values[RS2_OPTION_AUTO_EXPOSURE_LIMIT] == 5000.0f);
    const auto on = attrs->settings();

    attrs->apply(off);
    CHECK(attrs->settings() == off);
    CHECK(sensor->values[RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE] == 0.0f);
    attrs->apply(on);
    CHECK(attrs->settings() == on);
    CHECK(sensor->values[RS2_OPTION_AUTO_EXPOSURE_LIMIT] == 5000.0f);
    attrs->reset();
    CHECK(sensor->values[RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE] == 0.0f);
    attrs->reset();// and stays off
    CHECK(attrs->settings() == off);
  }

  TEST_CASE("RealSense advanced mode parameters restore what a preset changed", "[RealSense]")
  {
    // As a D455: a preset changes parameters and the laser power; loading parameters sets the laser power in them too.
    nlohmann::json parameters = {{"param-lambdaad", "751"}, {"param-medianthreshold", "796"}, {"controls-laserpower", "150"}};
    int preset = 0;
    int writes = 0;
    int busy = 0;
    std::vector<std::string> order;
    AttributeSet attrs;
    attrs.add("visual_preset", optionSchema({RS2_OPTION_VISUAL_PRESET, "Visual Preset", "", {0, 5, 0, 1}, false, {}}), [&]() -> nlohmann::json { return preset; },
              [&](const nlohmann::json &v) -> nlohmann::json {
                order.emplace_back("preset");
                preset = v.get<int>();
                if(preset != 0)
                  parameters = {{"param-lambdaad", "618"}, {"param-medianthreshold", "0"}, {"controls-laserpower", "360"}};
                return v;
              });
    attrs.add("laser_power", optionSchema({RS2_OPTION_LASER_POWER, "Laser Power", "", {0, 360, 150, 30}, false, {}}),
              [&]() -> nlohmann::json { return std::stoi(parameters["controls-laserpower"].get<std::string>()); },
              [&](const nlohmann::json &v) -> nlohmann::json {
                order.emplace_back("laser");
                parameters["controls-laserpower"] = std::to_string(v.get<int>());
                return v;
              });
    addAdvancedMode(
      attrs,
      [&]() {
        if(busy > 0) {
          --busy;
          throw std::runtime_error("get_xu(id=) failed! Last Error: Device or resource busy");
        }
        return parameters.dump();
      },
      [&](const std::string &text) {
        order.emplace_back("advanced");
        ++writes;
        parameters = nlohmann::json::parse(text);
        busy = 2;
      });

    const nlohmann::json start = attrs.settings();
    const nlohmann::json startParameters = parameters;
    CHECK(start["advanced_mode"] == parameters);
    attrs.set("visual_preset", 3);
    CHECK(attrs.settings() != start);
    preset = 0;// As another process sees it
    order.clear();
    attrs.apply(start);
    CHECK(order == std::vector<std::string> {"preset", "advanced", "laser"});
    CHECK(parameters == startParameters);
    CHECK(attrs.settings() == start);

    // Nothing is sent if they're already so, and only an object is accepted.
    CHECK(writes == 1);
    attrs.apply(start);
    CHECK(writes == 1);
    CHECK_THROWS_AS(attrs.set("advanced_mode", "text"), AttributeError);
    CHECK(writes == 1);
  }

  TEST_CASE("Two handles to a RealSense can be used from two threads", "[RealSense]")
  {
    // Two handles made from one software device, used from several threads.
    rs2::software_device device;
    device.register_info(RS2_CAMERA_INFO_SERIAL_NUMBER, "444");
    auto depth = device.add_sensor("Stereo Module");
    depth.add_option(RS2_OPTION_EXPOSURE, {1, 165000, 8500, 1});
    depth.add_option(RS2_OPTION_LASER_POWER, {0, 360, 150, 30});
    std::atomic<int> wrong = 0;
    {
      std::vector<std::jthread> threads;
      for(const char *name : {"depth.exposure", "depth.laser_power"})
        threads.emplace_back([&wrong, name, attrs = makeDeviceAttributes(device)] {
          for(int i = 1; i <= 200; ++i)
            if(attrs->set(name, 30 * (i % 10 + 1)) != 30 * (i % 10 + 1))
              ++wrong;
        });
    }
    CHECK(wrong == 0);
  }

  TEST_CASE("A RealSense recording's options can be read", "[RealSense]")
  {
    const std::string bag = recordSoftwareCamera(3);
    {
      Options options = playbackOptions(bag);
      options.settings = {{"depth", {{"laser_power", 90}}}};// For a device: not applied to a recording
      Camera camera = Camera::open(options);
      REQUIRE(camera.attributes());
      CHECK(camera.attributes()->get("serial") == "000111222333");
      CHECK(camera.attributes()->get("depth.depth_units") == 0.001);
      CHECK_THROWS_AS(camera.attributes()->set("depth.depth_units", 0.002), AttributeError);
    }
    std::filesystem::remove(bag);
  }
}// namespace Ravl2::RealSense

namespace Ravl2::RealSense
{
  TEST_CASE("RealSense frame metadata and active profiles", "[RealSense]")
  {
    const std::string bag = recordSoftwareCamera(10);
    for(const bool align : {false, true}) {
      Options options = playbackOptions(bag);
      options.alignDepthToColor = align;
      Camera camera = Camera::open(options);
      const FrameSet frames = camera.next(std::chrono::milliseconds(3000));
      CHECK(frames.depthAligned == align);
      // Each frame's own values, by librealsense's names in snake case; aligned depth keeps the depth frame's.
      REQUIRE(frames.depthMetadata.contains("actual_exposure"));
      CHECK(frames.depthMetadata.at("actual_exposure") == 8500 + int64_t(frames.depthFrameNumber));
      CHECK(frames.depthMetadata.at("frame_laser_power") == 150);
      CHECK_FALSE(frames.depthMetadata.contains("gain_level"));
      REQUIRE(frames.colorMetadata.contains("gain_level"));
      CHECK(frames.colorMetadata.at("gain_level") == 64 + int64_t(frames.colorFrameNumber));
      CHECK_FALSE(frames.colorMetadata.contains("actual_exposure"));
      CHECK(frames.infraredMetadata.empty());// not enabled

      const auto profiles = camera.activeProfiles();
      REQUIRE(profiles.size() == 2);
      const auto find = [&](const std::string &stream) {
        return *std::find_if(profiles.begin(), profiles.end(), [&](const StreamProfile &p) { return p.stream == stream; });
      };
      CHECK(find("depth") == StreamProfile {"depth", 0, kWidth, kHeight, 30, "Z16"});
      CHECK(find("color") == StreamProfile {"color", 0, kWidth, kHeight, 30, "RGB8"});
    }
    {
      Options options = playbackOptions(bag);
      options.readMetadata = false;
      Camera camera = Camera::open(options);
      const FrameSet frames = camera.next(std::chrono::milliseconds(3000));
      CHECK(frames.depthMetadata.empty());
      CHECK(frames.colorMetadata.empty());
    }
    std::filesystem::remove(bag);
  }
}// namespace Ravl2::RealSense
