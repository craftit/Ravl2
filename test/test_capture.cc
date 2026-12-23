//
// Capture URLs, device capability checks, newest-frame reading, and (when a camera is present) live capture.
//

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>
#include <stdexcept>
#include <thread>

#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/Video/AVFoundationCapture.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/JpegFrameDecoder.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Video/LatestFrameReader.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/V4L2Controls.hh"
#include "Ravl2/Video/V4L2RawCapture.hh"
#include "Ravl2/Video/VideoIO.hh"

namespace Ravl2::Video
{
  namespace
  {
    //! Open a capture URL as RGB (a function, so the template's comma stays out of Catch2's macros).
    auto openRgb(const std::string &url)
    {
      return openInputStream<Array<PixelRGB8, 2>>(url);
    }

    //! Modes like a Logitech StreamCam's.
    std::vector<CaptureMode> streamCamModes()
    {
      return {
        {"mjpeg", "Motion-JPEG", 640, 480, {60, 30}, {}},
        {"mjpeg", "Motion-JPEG", 1280, 720, {60, 30}, {}},
        {"mjpeg", "Motion-JPEG", 1920, 1080, {60, 30}, {}},
        {"yuyv422", "YUYV 4:2:2", 640, 480, {30}, {}},
        {"yuyv422", "YUYV 4:2:2", 1280, 720, {10}, {}},
      };
    }

    //! First capture device on this machine, if any.
    std::optional<std::string> firstCaptureDevice()
    {
      for(int i = 0; i < 64; ++i) {
        const std::string path = "/dev/video" + std::to_string(i);
        if(std::filesystem::exists(path) && !listCaptureModes(path).empty())
          return path;
      }
      return std::nullopt;
    }
  }// namespace

  TEST_CASE("Capture URLs are parsed", "[Video][Capture]")
  {
    auto plain = parseCaptureUrl("/dev/video8");
    CHECK(plain.device.devicePath == "/dev/video8");
    CHECK_FALSE(plain.fromIndex);
    CHECK(plain.device.width == 0);
    CHECK_FALSE(plain.latestOnly);

    auto full = parseCaptureUrl("/dev/video8?size=1280x720&fps=60&format=MJPG&latest=1");
    CHECK(full.device.devicePath == "/dev/video8");// the query is not part of the path
    CHECK(full.device.width == 1280);
    CHECK(full.device.height == 720);
    CHECK(full.device.frameRate == 60.0f);
    CHECK(full.device.pixelFormat == "mjpeg");
    CHECK(full.latestOnly);

    auto index = parseCaptureUrl("8?format=yuyv");
    CHECK(index.fromIndex);
    CHECK(index.device.pixelFormat == "yuyv422");
#ifdef __linux__
    CHECK(index.device.devicePath == "/dev/video8");
#else
    CHECK(index.device.devicePath == "8");
#endif

    // Other keys are device attributes (controls), set when the device opens; a misspelling is refused then.
    auto controls = parseCaptureUrl("/dev/video0?size=640x480&focus_automatic_continuous=0&focus_absolute=38");
    CHECK(controls.device.width == 640);
    CHECK(controls.settings == std::vector<std::pair<std::string, std::string>> {{"focus_automatic_continuous", "0"}, {"focus_absolute", "38"}});
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?focus_absolute"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?size=640"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?size=640x0"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?fps=fast"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?latest=maybe"), std::invalid_argument);
    CHECK(parseCaptureUrl("/dev/video0").device.readTimeout == 5.0f);
    CHECK(parseCaptureUrl("/dev/video0?timeout=0.5").device.readTimeout == 0.5f);
    CHECK_THROWS_AS(parseCaptureUrl("/dev/video0?timeout=-1"), std::invalid_argument);
  }

  TEST_CASE("Capture requests are checked against device modes", "[Video][Capture]")
  {
    const auto modes = streamCamModes();
    auto request = [](int w, int h, float fps, std::string format) {
      DeviceParameters p;
      p.devicePath = "/dev/video8";
      p.width = w;
      p.height = h;
      p.frameRate = fps;
      p.pixelFormat = std::move(format);
      return p;
    };
    CHECK_FALSE(checkCaptureRequest(modes, request(1280, 720, 60, "mjpeg")));
    CHECK_FALSE(checkCaptureRequest(modes, request(1920, 1080, 0, "")));
    CHECK_FALSE(checkCaptureRequest(modes, request(0, 0, 0, "yuyv422")));
    CHECK_FALSE(checkCaptureRequest(modes, request(0, 0, 0, "")));
    CHECK_FALSE(checkCaptureRequest({}, request(9999, 9999, 0, "")));// nothing to check against

    // Each refusal names the setting and lists the modes.
    auto noFormat = checkCaptureRequest(modes, request(0, 0, 0, "h264"));
    REQUIRE(noFormat);
    CHECK(noFormat->find("format=h264") != std::string::npos);
    CHECK(noFormat->find("mjpeg 1280x720 @ 60, 30 fps") != std::string::npos);
    auto noSize = checkCaptureRequest(modes, request(800, 600, 0, ""));
    REQUIRE(noSize);
    CHECK(noSize->find("size=800x600") != std::string::npos);
    auto noRate = checkCaptureRequest(modes, request(1280, 720, 60, "yuyv422"));
    REQUIRE(noRate);
    CHECK(noRate->find("fps=60") != std::string::npos);
    CHECK(noRate->find("format=yuyv422") != std::string::npos);
  }

  TEST_CASE("Capture format names", "[Video][Capture]")
  {
    CHECK(captureFormatName("MJPG") == "mjpeg");
    CHECK(captureFormatName("YUYV") == "yuyv422");
    CHECK(captureFormatName("ABCD") == "abcd");
    CHECK(normaliseCaptureFormat("YUY2") == "yuyv422");
    CHECK(normaliseCaptureFormat("nv12") == "nv12");
  }

  TEST_CASE("Bad capture URLs fail with a message instead of being ignored", "[Video][Capture]")
  {
    initIO();
    // An option that's neither a capture option nor a control of the device: refused, not ignored.
    CHECK_THROWS_AS(openRgb("camera:///dev/ravl2-no-such-camera?colour=blue"), std::invalid_argument);
    // Options for a device that isn't there: an error, not a silent fallback to another handler or mode.
    CHECK_THROWS_AS(openRgb("camera:///dev/ravl2-no-such-camera?size=640x480"), std::invalid_argument);
  }

  //! A camera like the Logitech StreamCam (046d:0893), as its driver describes its controls: absolute focus,
  //! exposure and white balance are inactive while their auto modes are on, and setting one then fails with
  //! EACCES, as uvcvideo does.
  class FakeStreamCam : public V4L2ControlDevice
  {
  public:
    static constexpr uint32_t cid = 0x00980900;      // V4L2_CID_BASE
    static constexpr uint32_t camera = 0x009a0900;   // V4L2_CID_CAMERA_CLASS_BASE
    std::map<uint32_t, int64_t> values;
    std::vector<std::string> writes;

    FakeStreamCam()
    {
      for(const auto &c : base())
        values[c.id] = c.defaultValue;
    }

    static std::vector<V4L2ControlInfo> base()
    {
      return {
        {cid + 19, 1, "Gain", 0, 255, 1, 0, 0x80, {}},
        {cid + 12, 2, "White Balance, Automatic", 0, 1, 1, 1, 0, {}},
        {cid + 26, 1, "White Balance Temperature", 2000, 7500, 1, 4000, 0, {}},
        {cid + 24, 3, "Power Line Frequency", 0, 2, 1, 2, 0, {{0, "Disabled"}, {1, "50 Hz"}, {2, "60 Hz"}}},
        {camera + 1, 3, "Auto Exposure", 0, 3, 1, 3, 0, {{1, "Manual Mode"}, {3, "Aperture Priority Mode"}}},
        {camera + 2, 1, "Exposure Time, Absolute", 3, 2047, 1, 250, 0, {}},
        {camera + 3, 2, "Exposure, Dynamic Framerate", 0, 1, 1, 0, 0, {}},
        {camera + 8, 1, "Pan, Absolute", -36000, 36000, 3600, 0, 0, {}},
        {camera + 10, 1, "Focus, Absolute", 0, 255, 1, 0, 0, {}},
        {camera + 12, 2, "Focus, Automatic Continuous", 0, 1, 1, 1, 0, {}},
        {0x00980001, 6, "User Controls", 0, 0, 0, 0, 0, {}},// A control class: not a control
      };
    }

    std::vector<V4L2ControlInfo> controls() override
    {
      auto list = base();
      for(auto &c : list) {
        const bool inactive = (c.id == camera + 10 && values[camera + 12] != 0) || (c.id == camera + 2 && values[camera + 1] != 1)
                              || (c.id == cid + 26 && values[cid + 12] != 0);
        if(inactive)
          c.flags |= 0x10;
      }
      return list;
    }

    int64_t get(const V4L2ControlInfo &c) override { return values.at(c.id); }

    void set(const V4L2ControlInfo &c, int64_t value) override
    {
      for(const auto &now : controls())
        if(now.id == c.id && (now.flags & 0x10))
          throw std::system_error(EACCES, std::generic_category(), "inactive");
      writes.push_back(c.name);
      values[c.id] = c.step > 1 ? (value - c.minimum) / int64_t(c.step) * int64_t(c.step) + c.minimum : value;
    }
  };

  TEST_CASE("V4L2 controls as attributes", "[Video][Capture]")
  {
    using json = nlohmann::json;
    auto cam = std::make_shared<FakeStreamCam>();
    auto attrs = makeV4L2Attributes(cam, {{"serial", "7FA2D1D5"}, {"driver", "uvcvideo"}});

    // Named as v4l2-ctl names them, with the driver's ranges, menus and defaults.
    const auto schema = attrs->schema()["properties"];
    CHECK(schema.contains("focus_automatic_continuous"));
    CHECK(schema.contains("exposure_time_absolute"));
    CHECK_FALSE(schema.contains("user_controls"));
    CHECK(schema["exposure_time_absolute"]["minimum"] == 3);
    CHECK(schema["exposure_time_absolute"]["x-unit"] == "100us");
    CHECK(schema["auto_exposure"]["oneOf"].size() == 2);
    CHECK(schema["auto_exposure"]["x-order"] == -1);
    CHECK(schema["focus_automatic_continuous"]["type"] == "boolean");
    CHECK(schema["gain"]["x-volatile"] == true);
    CHECK(schema["serial"]["readOnly"] == true);
    CHECK(attrs->get("serial") == "7FA2D1D5");
    CHECK(attrs->get("focus_automatic_continuous") == true);
    CHECK(attrs->get("auto_exposure") == 3);

    // Refused clearly: inactive while auto is on, out of range, read-only, unknown.
    CHECK(attrs->state("focus_absolute")["active"] == false);
    auto reasonOf = [&](auto &&call) {
      try {
        call();
      } catch(const AttributeError &e) {
        return e.reason();
      }
      return AttributeError::Reason::Refused;
    };
    CHECK(reasonOf([&] { attrs->set("focus_absolute", 38); }) == AttributeError::Reason::Inactive);
    CHECK(reasonOf([&] { attrs->set("exposure_time_absolute", 3000); }) == AttributeError::Reason::Invalid);
    CHECK(reasonOf([&] { attrs->set("auto_exposure", 0); }) == AttributeError::Reason::Invalid);
    CHECK(reasonOf([&] { attrs->set("serial", "x"); }) == AttributeError::Reason::ReadOnly);
    CHECK(reasonOf([&] { (void)attrs->get("focus"); }) == AttributeError::Reason::Unknown);
    CHECK(cam->writes.empty());

    // frood's turntable settings, as a URL gives them, in any order: modes are set first.
    applyAttributeText(*attrs, {{"focus_absolute", "38"}, {"exposure_time_absolute", "300"}, {"gain", "136"},
                                {"white_balance_temperature", "4800"}, {"focus_automatic_continuous", "0"},
                                {"auto_exposure", "manual"}, {"white_balance_automatic", "off"}, {"exposure_dynamic_framerate", "0"}});
    CHECK(attrs->get("focus_absolute") == 38);
    CHECK(attrs->get("auto_exposure") == 1);
    CHECK(attrs->get("exposure_time_absolute") == 300);
    CHECK(attrs->get("white_balance_temperature") == 4800);
    CHECK(attrs->state("focus_absolute")["active"] == true);

    // The value in effect comes back after the driver rounds it.
    CHECK(attrs->set("pan_absolute", 4000) == 3600);

    // Recorded, then put back to the driver's defaults: values before the modes that override them.
    const auto saved = attrs->values();
    CHECK(saved["focus_absolute"] == 38);
    CHECK(saved["serial"] == "7FA2D1D5");
    attrs->reset();
    CHECK(attrs->get("focus_automatic_continuous") == true);
    CHECK(attrs->get("focus_absolute") == 0);
    CHECK(attrs->get("auto_exposure") == 3);
    CHECK(attrs->get("power_line_frequency") == 2);

    // Settings stored, then restored (settings() leaves out read-only identity, which apply() would refuse).
    CHECK_THROWS_AS(attrs->apply(saved), AttributeError);
    attrs->apply(json {{"focus_absolute", 38}, {"focus_automatic_continuous", false}, {"auto_exposure", 1}, {"exposure_time_absolute", 300}});
    const auto stored = attrs->settings();
    CHECK_FALSE(stored.contains("serial"));
    CHECK_FALSE(stored.contains("white_balance_temperature"));// Inactive under auto white balance
    CHECK(stored.contains("focus_absolute"));
    attrs->reset();
    attrs->apply(stored);
    CHECK(attrs->get("focus_absolute") == 38);
    CHECK(attrs->get("exposure_time_absolute") == 300);

    const std::string listing = describeAttributes(*attrs);
    CHECK(listing.find("auto_exposure") != std::string::npos);
    CHECK(listing.find("1 (Manual Mode), 3 (Aperture Priority Mode)") != std::string::npos);
  }

  TEST_CASE("LatestFrameReader keeps only the newest frame", "[Video][Capture]")
  {
    initIO();
    // A 40-frame video stands in for a camera; reading it slowly forces drops.
    const auto path = std::filesystem::temp_directory_path()
                      / ("ravl2-latest-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      Array<PixelRGB8, 2> image({16, 16}, PixelRGB8(10, 20, 30));
      for(int i = 0; i < 40; ++i)
        REQUIRE(writer.value()->writeVideo(image));
      REQUIRE(writer.value()->close());
    }
    auto container = FfmpegMediaContainer::openFile(path.string()).value();
    {
      // One iterator at a time per container.
      auto iterator = container->createIterator(std::size_t(0));
      REQUIRE(iterator.isSuccess());
      LatestFrameReader reader(iterator.value());
      std::vector<MediaTime> times;
      while(auto frame = reader.next()) {
        times.push_back(frame->timestamp());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      CHECK(reader.atEnd());
      REQUIRE_FALSE(times.empty());
      for(size_t i = 1; i < times.size(); ++i)
        CHECK(times[i] > times[i - 1]);
      // Decoding outpaces a 5 ms reader, so frames were dropped, and every frame is accounted for.
      CHECK(reader.droppedFrames() > 0);
      CHECK(times.size() + reader.droppedFrames() == 40);
    }
    {
      // Destroying a reader mid-stream stops its thread.
      auto again = container->createIterator(std::size_t(0));
      REQUIRE(again.isSuccess());
      LatestFrameReader reader(again.value());
      CHECK(reader.next());
    }
    std::filesystem::remove(path);
  }

  TEST_CASE("A camera running faster than asked is thinned to the rate asked for", "[Video][Capture]")
  {
    // macOS cameras can only be run at the top of each rate range (30 for [15 30]), so 15 fps is kept from 30.
    auto kept = [](double sourceFps, double targetFps, int frames, double jitter = 0) {
      FrameRateLimiter limiter(std::llround(1e6 / targetFps));
      int count = 0;
      for(int i = 0; i < frames; ++i) {
        const double wobble = (i % 2 == 0 ? jitter : -jitter);
        if(limiter.keep(std::llround((i / sourceFps + wobble) * 1e6)))
          ++count;
      }
      return count;
    };
    CHECK(kept(30, 15, 300) == 150);
    CHECK(kept(30, 10, 300) == 100);
    CHECK(kept(30, 20, 300) == 200);
    CHECK(kept(30, 30, 300) == 300);
    CHECK(kept(30, 15, 300, 0.004) == 150);// 4 ms of jitter either way
    CHECK(kept(60, 15, 600) == 150);
    CHECK(FrameRateLimiter().keep(0));// no period: every frame

    // After a gap the rate starts again from the next frame rather than delivering a burst to catch up.
    FrameRateLimiter limiter(100000);
    CHECK(limiter.keep(0));
    CHECK(limiter.keep(2000000));
    CHECK_FALSE(limiter.keep(2033333));
    CHECK_FALSE(limiter.keep(2066667));
    CHECK(limiter.keep(2100000));
  }

  TEST_CASE("MJPEG camera frames decode straight to RGB", "[Video][Capture]")
  {
    if(!haveJpegToRgb())
      SKIP("Built without libjpeg");
    // data/mjpeg_frame.jpg: 64x32 4:2:2 JPEG as webcams send, made with
    //   ffmpeg -f lavfi -i "testsrc2=s=64x32:d=0.04,format=yuvj422p" -frames:v 1 -c:v mjpeg -huffman default -q:v 2 mjpeg_frame.jpg
    // (standard Huffman tables, as webcams use, so leaving them out below changes nothing)
    const std::string path = std::string(RAVL_SOURCE_DIR) + "/../data/mjpeg_frame.jpg";
    // (Not istreambuf_iterator: GCC 13 gives a false -Wnull-dereference inside it, failing -Werror builds.)
    std::ifstream file(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string bytes = buffer.str();
    const std::vector<uint8_t> jpeg(bytes.begin(), bytes.end());
    REQUIRE(jpeg.size() > 100);
    auto rgb = decodeJpegToRgb(jpeg);
    REQUIRE(rgb);
    CHECK(rgb->range(0).size() == 32);
    CHECK(rgb->range(1).size() == 64);

    // The same as FFmpeg's decode and RAVL2's conversion (chroma interpolated at the same positions), within the
    // decoders' rounding.
    auto container = FfmpegMediaContainer::openFile(path);
    REQUIRE(container.isSuccess());
    auto iterator = container.value()->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    auto frame = std::dynamic_pointer_cast<FrameData<YCbCr422Image<uint8_t, YCbCrFamily::BT601>>>(iterator.value()->currentFrame());
    REQUIRE(frame);
    const auto expected = convertToPacked<PixelRGB8>(frame->data());
    int worst = 0;
    for(int r : expected.range(0))
      for(int c : expected.range(1))
        for(int k = 0; k < 3; ++k) {
          const auto a = (*rgb)[r][c];
          const auto b = expected[r][c];
          const int d = k == 0 ? int(a.get<ImageChannel::Red>()) - int(b.get<ImageChannel::Red>())
                      : k == 1 ? int(a.get<ImageChannel::Green>()) - int(b.get<ImageChannel::Green>())
                               : int(a.get<ImageChannel::Blue>()) - int(b.get<ImageChannel::Blue>());
          worst = std::max(worst, std::abs(d));
        }
    CHECK(worst <= 6);

    // Webcams often leave out the Huffman tables (MJPEG's AVI1 form); the standard ones are used.
    std::vector<uint8_t> noTables;
    for(std::size_t i = 0; i < jpeg.size();) {
      if(i + 3 < jpeg.size() && jpeg[i] == 0xff && jpeg[i + 1] == 0xc4) {
        i += 2 + ((std::size_t(jpeg[i + 2]) << 8) | jpeg[i + 3]);
        continue;
      }
      noTables.push_back(jpeg[i++]);
    }
    REQUIRE(noTables.size() < jpeg.size());
    auto withoutTables = decodeJpegToRgb(noTables);
    REQUIRE(withoutTables);
    CHECK((*withoutTables)[5][7] == (*rgb)[5][7]);

    // Not a JPEG.
    const std::vector<uint8_t> garbage(200, 0x55);
    CHECK_FALSE(decodeJpegToRgb(garbage));
    CHECK_FALSE(decodeJpegToRgb({}));
  }

  TEST_CASE("Raw YUYV video read as RGB matches RAVL2's conversion", "[Video][Capture]")
  {
    // Raw 4:2:2 as a camera sends it (untagged: video range, BT.601, chroma left co-sited), with a sharp colour
    // edge. Read as RGB it's converted a row at a time (packed422ToRgb()); it should match RAVL2's planar conversion.
    YCbCr422Image<uint8_t, YCbCrFamily::BT601Limited> image(IndexRange<2>({{0, 15}, {0, 31}}));
    auto &y = image.plane<0>().data();
    for(int r : y.range(0))
      for(int c : y.range(1))
        y(r, c) = uint8_t(40 + 5 * c + r);
    auto &u = image.plane<1>().data();
    for(int r : u.range(0))
      for(int c : u.range(1))
        u(r, c) = c < 7 ? 40 : 216;
    fill(image.plane<2>().data(), uint8_t(150));
    // data/yuyv_frame.nut holds these samples, made with
    //   ffmpeg -f rawvideo -pix_fmt yuyv422 -s 32x16 -r 25 -i frame.yuyv -c:v rawvideo -f nut yuyv_frame.nut
    // (FfmpegMediaWriter writes 4:2:0 only.)
    const std::string path = std::string(RAVL_SOURCE_DIR) + "/../data/yuyv_frame.nut";
    FfmpegMediaContainer::FileOptions rgbOptions;
    rgbOptions.deliverRgb = true;
    auto container = FfmpegMediaContainer::openFile(path, rgbOptions);
    REQUIRE(container.isSuccess());
    auto iterator = container.value()->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    auto frame = std::dynamic_pointer_cast<FrameData<Array<PixelRGB8, 2>>>(iterator.value()->currentFrame());
    REQUIRE(frame);
    const auto expected = convertToPacked<PixelRGB8>(image);
    REQUIRE(frame->data().range() == expected.range());
    int worst = 0;
    for(int r : expected.range(0))
      for(int c : expected.range(1))
        for(unsigned k = 0; k < 3; ++k)
          worst = std::max(worst, std::abs(int(frame->data()[r][c][k]) - int(expected[r][c][k])));
    CAPTURE(int(frame->data()[8][13][2]), int(expected[8][13][2]));
    CHECK(worst <= 1);
  }

  TEST_CASE("macOS capture helpers", "[Video][Capture]")
  {
    // USB ids from AVFoundation's model id (decimal there, hex here).
    CHECK(detail::usbIdsFromModelId("UVC Camera VendorID_1133 ProductID_2195") == std::pair<std::string, std::string>("046d", "0893"));
    CHECK(detail::usbIdsFromModelId("FaceTime HD Camera") == std::pair<std::string, std::string>("", ""));

    // CoreVideo chroma locations, {rows, columns}.
    CHECK(detail::chromaFractionFromCoreVideo("Left") == std::array<float, 2> {0.5f, 0.0f});
    CHECK(detail::chromaFractionFromCoreVideo("Center") == std::array<float, 2> {0.5f, 0.5f});
    CHECK(detail::chromaFractionFromCoreVideo("TopLeft") == std::array<float, 2> {0.0f, 0.0f});
    CHECK_FALSE(detail::chromaFractionFromCoreVideo("DV 4:2:0"));

    // Any rate inside a range, with a little slack for 15.000015 and 29.97.
    const std::vector<std::pair<float, float>> ranges {{15.0f, 30.0f}, {60.0f, 60.0f}};
    CHECK(detail::rateRangeFor(ranges, 15) == 0u);
    CHECK(detail::rateRangeFor(ranges, 20) == 0u);
    CHECK(detail::rateRangeFor(ranges, 29.97f) == 0u);
    CHECK(detail::rateRangeFor(ranges, 60) == 1u);
    CHECK_FALSE(detail::rateRangeFor(ranges, 5));
    CHECK_FALSE(detail::rateRangeFor(ranges, 45));

    // A request inside a range passes the mode check, and ranges are listed as such.
    DeviceParameters request;
    request.devicePath = "0";
    request.width = 640;
    request.height = 480;
    request.frameRate = 15;
    const std::vector<CaptureMode> macModes {{"nv12", "420v 420f", 640, 480, {}, {{15.0f, 30.0f}}}};
    CHECK_FALSE(checkCaptureRequest(macModes, request));
    request.frameRate = 5;
    auto refusal = checkCaptureRequest(macModes, request);
    REQUIRE(refusal);
    CHECK(refusal->find("nv12 640x480 @ 15-30 fps (420v 420f)") != std::string::npos);

    // NV12's chroma plane split into Cb and Cr, and rows copied from a padded buffer, into images that don't start at 0.
    const std::vector<uint8_t> uv {1, 2, 3, 4, 0, 0, 5, 6, 7, 8, 0, 0};// 2x2 Cb,Cr pairs, 6-byte stride
    Array<uint8_t, 2> cb(IndexRange<2>({{3, 4}, {-2, -1}}));
    Array<uint8_t, 2> cr(cb.range());
    detail::splitInterleavedChroma(cb, cr, uv.data(), 6);
    CHECK(cb[3][-2] == 1);
    CHECK(cr[3][-2] == 2);
    CHECK(cb[3][-1] == 3);
    CHECK(cr[4][-1] == 8);
    Array<uint8_t, 2> luma(IndexRange<2>({{1, 2}, {5, 6}}));
    detail::copyRows(luma, uv.data(), 6);
    CHECK(luma[1][5] == 1);
    CHECK(luma[1][6] == 2);
    CHECK(luma[2][5] == 5);
  }

#ifdef __APPLE__
  // Turns the Mac's camera on, so it only runs when asked: RAVL2_TEST_CAMERA=1.
  TEST_CASE("macOS native capture", "[Video][Capture][Device]")
  {
    if(std::getenv("RAVL2_TEST_CAMERA") == nullptr)
      SKIP("Set RAVL2_TEST_CAMERA=1 to use the camera");
    initIO();
    const auto cameras = listCaptureDevices();
    REQUIRE_FALSE(cameras.empty());
    INFO("Cameras:\n" << describeCaptureDevices(cameras));
    const auto modes = listCaptureModes("0");
    REQUIRE_FALSE(modes.empty());
    INFO("Modes:\n" << describeCaptureModes(modes));

    // The lowest rate the camera's 640x480 (or first) mode offers, which FFmpeg couldn't set.
    const auto vga = std::find_if(modes.begin(), modes.end(), [](const CaptureMode &m) { return m.width == 640; });
    const auto &mode = vga != modes.end() ? *vga : modes.front();
    REQUIRE_FALSE(mode.frameRateRanges.empty());
    const float lowest = mode.frameRateRanges.front().first;
    DeviceParameters params;
    params.devicePath = "0";
    params.width = mode.width;
    params.height = mode.height;
    params.frameRate = lowest;
    AVFoundationCapture camera(params);
    CHECK(camera.width() == mode.width);
    CHECK(std::abs(camera.frameRate() - lowest) < 0.1f);
    std::vector<MediaTime> times;
    for(int i = 0; i < 20; ++i) {
      auto frame = camera.next();
      REQUIRE(frame);
      times.push_back(frame->timestamp());
    }
    // Frames come at the rate set (the camera may slow further in the dark, never go faster).
    const double interval = double((times.back() - times[5]).count()) / 14.0 / 1e6;
    INFO("Mean interval " << interval << " s at " << lowest << " fps");
    CHECK(interval > 0.9 / double(lowest));

    // Through RavlIO as RGB.
    auto stream = openRgb(fmt::format("camera://0?size={}x{}&fps={:g}", mode.width, mode.height, lowest));
    REQUIRE(stream.valid());
    const auto image = stream.get();
    CHECK(image.range(1).size() == mode.width);
  }
#endif

  TEST_CASE("Live capture with URL options", "[Video][Capture][Device]")
  {
    initIO();
    const auto device = firstCaptureDevice();
    if(!device)
      SKIP("No V4L2 capture device on this machine");
    const auto modes = listCaptureModes(*device);
    REQUIRE_FALSE(modes.empty());
    const auto &mode = modes.front();
    INFO("Device " << *device << " modes:\n" << describeCaptureModes(modes));
    const std::string url = "camera://" + *device + "?size=" + std::to_string(mode.width) + "x" + std::to_string(mode.height)
                            + "&format=" + mode.format + "&latest=1";
    auto stream = openRgb(url);
    REQUIRE(stream.valid());
    auto image = stream.get();
    CHECK(image.range() == IndexRange<2>({mode.height, mode.width}));

    // A size no mode has is refused with the modes listed.
    CHECK_THROWS_AS(openRgb("camera://" + *device + "?size=7x7"), std::invalid_argument);
  }

  namespace
  {
    //! A fake sysfs and /dev tree: a StreamCam (capture node video8, metadata node video9, a by-id alias) and two
    //! generic webcams sharing the placeholder serial "SN0001" on ports 1-2 and 1-3.
    struct FakeDevices {
      std::filesystem::path root;
      std::string sys() const { return (root / "sys").string(); }
      std::string dev() const { return (root / "dev").string(); }

      FakeDevices()
          : root(std::filesystem::temp_directory_path() / ("ravl2-fakedev-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
      {
        namespace fs = std::filesystem;
        auto write = [](const fs::path &path, const std::string &text) {
          fs::create_directories(path.parent_path());
          std::ofstream(path) << text << "\n";
        };
        auto usbDevice = [&](const std::string &port, const std::string &vendor, const std::string &product, const std::string &serial) {
          const fs::path dir = root / "sys/devices/pci0000:00/0000:05:00.0" / ("usb" + port.substr(0, 1)) / port;
          write(dir / "idVendor", vendor);
          write(dir / "idProduct", product);
          write(dir / "serial", serial);
          fs::create_directories(dir / (port + ":1.0"));
          return dir / (port + ":1.0");
        };
        auto node = [&](const std::string &video, const std::string &name, const std::string &index, const fs::path &interface) {
          const fs::path dir = root / "sys/class/video4linux" / video;
          write(dir / "name", name);
          write(dir / "index", index);
          fs::create_directory_symlink(interface, dir / "device");
          write(root / "dev" / video, "");
        };
        const auto streamCam = usbDevice("3-1", "046d", "0893", "7FA2D1D5");
        write(streamCam.parent_path() / "product", "Logitech StreamCam");
        node("video8", "Logitech StreamCam", "0", streamCam);
        // Its microphone: an ALSA card on another interface of the same USB device.
        const fs::path audioInterface = streamCam.parent_path() / "3-1:1.2";
        fs::create_directories(audioInterface);
        write(root / "sys/class/sound/card1/id", "StreamCam");
        write(root / "sys/class/sound/card1/pcmC1D0c/dev", "116:4");
        fs::create_directory_symlink(audioInterface, root / "sys/class/sound/card1/device");
        // A playback-only card (HDMI), which isn't an input.
        write(root / "sys/class/sound/card0/id", "HDMI");
        write(root / "sys/class/sound/card0/pcmC0D3p/dev", "116:3");
        node("video9", "Logitech StreamCam", "1", streamCam);// metadata node
        node("video0", "USB Webcam", "0", usbDevice("1-2", "048e", "0880", "SN0001"));
        node("video2", "USB Webcam", "0", usbDevice("1-3", "048e", "0880", "SN0001"));
        fs::create_directories(root / "dev/v4l/by-id");
        fs::create_symlink("../../video8", root / "dev/v4l/by-id/usb-046d_Logitech_StreamCam_7FA2D1D5-video-index0");
      }
      ~FakeDevices() { std::filesystem::remove_all(root); }
    };
  }// namespace

#ifdef __linux__// reads a fake sysfs tree; device discovery from sysfs is Linux only
  TEST_CASE("Capture device identities come from sysfs", "[Video][Capture]")
  {
    FakeDevices fake;
    const auto devices = listCaptureDevices(fake.sys(), fake.dev());
    // Capture nodes only, in /dev/videoN order: the StreamCam's metadata node (video9) is left out.
    REQUIRE(devices.size() == 3);
    CHECK(std::filesystem::path(devices[0].devicePath).filename() == "video0");
    CHECK(std::filesystem::path(devices[1].devicePath).filename() == "video2");
    const auto &cam = devices[2];
    CHECK(std::filesystem::path(cam.devicePath).filename() == "video8");
    CHECK(cam.name == "Logitech StreamCam");
    CHECK(cam.vendorId == "046d");
    CHECK(cam.productId == "0893");
    CHECK(cam.serial == "7FA2D1D5");
    CHECK(cam.usbPort == "3-1");
    REQUIRE(cam.aliases.size() == 1);
    CHECK(cam.aliases[0].find("by-id/usb-046d_Logitech_StreamCam_7FA2D1D5") != std::string::npos);

    // Through the stable alias: the same camera, resolved to its node.
    auto viaAlias = captureDeviceIdentity(cam.aliases[0], fake.sys(), fake.dev());
    REQUIRE(viaAlias);
    CHECK(viaAlias->devicePath == cam.devicePath);
    CHECK(viaAlias->serial == "7FA2D1D5");
    CHECK_FALSE(captureDeviceIdentity((fake.root / "dev/video77").string(), fake.sys(), fake.dev()));

    const std::string listing = describeCaptureDevices(devices);
    CHECK(listing.find("Logitech StreamCam  usb=046d:0893 serial=7FA2D1D5 port=3-1") != std::string::npos);
  }

  TEST_CASE("Cameras are selected by identity", "[Video][Capture]")
  {
    FakeDevices fake;
    const auto devices = listCaptureDevices(fake.sys(), fake.dev());
    auto pick = [&](const std::string &text) { return std::filesystem::path(resolveCaptureDevice(parseCaptureSelector(text), devices)).filename().string(); };
    CHECK(pick("serial=7FA2D1D5") == "video8");
    CHECK(pick("usb=046d:0893") == "video8");
    CHECK(pick("usb=046D") == "video8");// hex in any case
    CHECK(pick("name=streamcam") == "video8");
    // The generic webcams share a serial: only the port tells them apart.
    CHECK(pick("usb=048e:0880,port=1-3") == "video2");
    try {
      (void)pick("serial=SN0001");
      FAIL("two cameras matched without an error");
    } catch(const std::invalid_argument &e) {
      const std::string message = e.what();
      CHECK(message.find("2 cameras match") != std::string::npos);
      CHECK(message.find("port=1-2") != std::string::npos);
      CHECK(message.find("port=1-3") != std::string::npos);
    }
    try {
      (void)pick("serial=NOPE");
      FAIL("no camera matched without an error");
    } catch(const std::invalid_argument &e) {
      // Lists every attached camera with its identity.
      CHECK(std::string(e.what()).find("serial=7FA2D1D5") != std::string::npos);
    }
    CHECK_THROWS_AS(parseCaptureSelector("colour=red"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureSelector("usb=46d:893"), std::invalid_argument);
    CHECK_THROWS_AS(parseCaptureSelector("serial="), std::invalid_argument);

    // In a URL: the selector replaces the path; options still apply.
    auto request = parseCaptureUrl("serial=7FA2D1D5?size=1280x720&fps=30");
    CHECK(request.selector.serial == "7FA2D1D5");
    CHECK(request.device.devicePath.empty());
    CHECK(request.device.width == 1280);
  }
#endif

  TEST_CASE("Live camera identity", "[Video][Capture][Device]")
  {
    initIO();
    const auto devices = listCaptureDevices();
    if(devices.empty())
      SKIP("No V4L2 capture device on this machine");
    INFO("Attached:\n" << describeCaptureDevices(devices));
    const auto &first = devices.front();
    CHECK_FALSE(first.name.empty());
    CHECK(first.capture);
    if(first.usbPort.empty())
      SKIP("First camera isn't USB");
    // Open it by its port, and the opened device is the same node.
    auto identity = captureIdentityForUrl("port=" + first.usbPort);
    REQUIRE(identity);
    CHECK(identity->devicePath == first.devicePath);
    auto stream = openRgb("camera://port=" + first.usbPort + "?latest=1");
    CHECK(stream.valid());
  }

  TEST_CASE("Capture node roles come from their formats", "[Video][Capture]")
  {
    CHECK(classifyCaptureRole({"z16"}, "8086") == CaptureRole::Depth);
    CHECK(classifyCaptureRole({"gray", "y8i"}, "8086") == CaptureRole::Infrared);
    CHECK(classifyCaptureRole({"gray"}, "8086") == CaptureRole::Infrared);
    CHECK(classifyCaptureRole({"yuyv422", "rgb24"}, "8086") == CaptureRole::Video);// RealSense colour
    CHECK(classifyCaptureRole({"gray"}, "046d") == CaptureRole::Video);            // a grey webcam
    CHECK(classifyCaptureRole({"mjpeg", "yuyv422"}, "046d") == CaptureRole::Video);
    CHECK(captureFormatName("Z16 ") == "z16");
    CHECK(captureFormatName("Y8I ") == "y8i");
  }

  namespace
  {
    CaptureDeviceIdentity nodeIdentity(std::string node, std::string name, std::string vendor, std::string product, std::string serial,
                                       std::string port, bool capture, std::vector<std::string> formats)
    {
      CaptureDeviceIdentity id;
      id.devicePath = std::move(node);
      id.name = std::move(name);
      id.vendorId = std::move(vendor);
      id.productId = std::move(product);
      id.serial = std::move(serial);
      id.usbPort = port;
      id.sysfsPath = "/sys/devices/usb/" + port;
      id.capture = capture;
      id.formats = std::move(formats);
      id.role = capture ? classifyCaptureRole(id.formats, id.vendorId) : CaptureRole::Metadata;
      return id;
    }

    //! A D455 (depth, infrared, colour, each with a metadata node), a StreamCam with its microphone, and two
    //! generic webcams sharing a placeholder serial.
    std::vector<CaptureDeviceIdentity> attachedNodes()
    {
      const std::string d455 = "Intel(R) RealSense(TM) Depth Camera 455";
      return {nodeIdentity("/dev/video0", d455, "8086", "0b5c", "224223133394", "2-3", true, {"z16"}),
              nodeIdentity("/dev/video1", d455, "8086", "0b5c", "224223133394", "2-3", false, {}),
              nodeIdentity("/dev/video2", d455, "8086", "0b5c", "224223133394", "2-3", true, {"gray", "y8i"}),
              nodeIdentity("/dev/video3", d455, "8086", "0b5c", "224223133394", "2-3", false, {}),
              nodeIdentity("/dev/video4", d455, "8086", "0b5c", "224223133394", "2-3", true, {"yuyv422", "rgb24"}),
              nodeIdentity("/dev/video5", d455, "8086", "0b5c", "224223133394", "2-3", false, {}),
              nodeIdentity("/dev/video8", "Logitech StreamCam", "046d", "0893", "7FA2D1D5", "3-1", true, {"mjpeg", "yuyv422"}),
              nodeIdentity("/dev/video9", "Logitech StreamCam", "046d", "0893", "7FA2D1D5", "3-1", false, {}),
              nodeIdentity("/dev/video10", "USB Webcam", "048e", "0880", "SN0001", "1-2", true, {"mjpeg"}),
              nodeIdentity("/dev/video12", "USB Webcam", "048e", "0880", "SN0001", "1-3", true, {"mjpeg"})};
    }
  }// namespace

  TEST_CASE("Media devices group a depth camera's nodes and a webcam's microphone", "[Video][Capture]")
  {
    const std::vector<AudioInputIdentity> audio {{"hw:CARD=StreamCam", "Logitech StreamCam", "046d", "0893", "7FA2D1D5", "3-1", "/sys/devices/usb/3-1"}};
    const auto devices = groupMediaDevices(attachedNodes(), audio);
    INFO(describeMediaDevices(devices));
    REQUIRE(devices.size() == 4);

    const auto &d455 = devices[0];
    CHECK(d455.depthCamera);
    CHECK(d455.selector == "serial=224223133394");
    REQUIRE(d455.parts.size() == 6);
    CHECK(d455.parts[0].kind == MediaDevicePart::Kind::Depth);
    CHECK(d455.parts[0].url == "camera://serial=224223133394,role=depth?format=z16");// read natively
    CHECK(d455.parts[2].kind == MediaDevicePart::Kind::Infrared);
    CHECK(d455.parts[2].url == "camera://serial=224223133394,role=infrared?format=gray");
    CHECK(d455.parts[4].kind == MediaDevicePart::Kind::Video);
    CHECK(d455.parts[4].url == "camera://serial=224223133394,role=video");
    CHECK(d455.parts[1].kind == MediaDevicePart::Kind::Metadata);

    const auto &cam = devices[1];
    CHECK_FALSE(cam.depthCamera);
    REQUIRE(cam.parts.size() == 3);
    CHECK(cam.parts[0].url == "camera://serial=7FA2D1D5");// one image part: no role needed
    CHECK(cam.parts[2].kind == MediaDevicePart::Kind::AudioInput);
    CHECK(cam.parts[2].node == "hw:CARD=StreamCam");

    // Webcams with a placeholder serial are named by USB ids and port.
    CHECK(devices[2].selector == "usb=048e:0880,port=1-2");
    CHECK(devices[3].selector == "usb=048e:0880,port=1-3");
    CHECK(devices[3].parts[0].url == "camera://usb=048e:0880,port=1-3");
    // ... even when only one is attached: another of the model would make serial=SN0001 ambiguous.
    std::vector<CaptureDeviceIdentity> oneWebcam {attachedNodes()[8]};
    CHECK(groupMediaDevices(oneWebcam, {})[0].selector == "usb=048e:0880,port=1-2");
    CHECK(looksLikePlaceholderSerial("SN0001"));
    CHECK(looksLikePlaceholderSerial("123456789"));
    CHECK(looksLikePlaceholderSerial("00000000"));
    CHECK_FALSE(looksLikePlaceholderSerial("7FA2D1D5"));
    CHECK_FALSE(looksLikePlaceholderSerial("224223133394"));

    // The D455's nodes share a serial; role picks one.
    std::vector<CaptureDeviceIdentity> captureNodes;
    for(const auto &n : attachedNodes())
      if(n.capture)
        captureNodes.push_back(n);
    CHECK(resolveCaptureDevice(parseCaptureSelector("serial=224223133394,role=depth"), captureNodes) == "/dev/video0");
    CHECK(resolveCaptureDevice(parseCaptureSelector("serial=224223133394,role=color"), captureNodes) == "/dev/video4");
    // V4L2 cuts the D455's name at 31 characters; the USB product string has all of it.
    for(auto &n : captureNodes)
      if(n.vendorId == "8086") {
        n.name = "Intel(R) RealSense(TM) Depth Ca";
        n.product = "Intel(R) RealSense(TM) Depth Camera 455";
      }
    CHECK(resolveCaptureDevice(parseCaptureSelector("name=camera 455,role=depth"), captureNodes) == "/dev/video0");
    try {
      (void)resolveCaptureDevice(parseCaptureSelector("serial=224223133394"), captureNodes);
      FAIL("three nodes matched without an error");
    } catch(const std::invalid_argument &e) {
      CHECK(std::string(e.what()).find("role=video, role=depth or role=infrared") != std::string::npos);
    }
  }

#ifdef __linux__// reads a fake sysfs tree; device discovery from sysfs is Linux only
  TEST_CASE("Media devices are discovered from sysfs", "[Video][Capture]")
  {
    FakeDevices fake;
    const auto devices = listMediaDevices(fake.sys(), fake.dev());
    INFO(describeMediaDevices(devices));
    // video0, video2, and the StreamCam with its metadata node and microphone; the HDMI card isn't an input.
    REQUIRE(devices.size() == 3);
    const auto cam = std::find_if(devices.begin(), devices.end(), [](const MediaDevice &d) { return d.serial == "7FA2D1D5"; });
    REQUIRE(cam != devices.end());
    CHECK(cam->name == "Logitech StreamCam");
    REQUIRE(cam->parts.size() == 3);
    CHECK(cam->parts[1].kind == MediaDevicePart::Kind::Metadata);
    CHECK(cam->parts[2].kind == MediaDevicePart::Kind::AudioInput);
    CHECK(cam->parts[2].node == "hw:CARD=StreamCam");
  }
#endif

  TEST_CASE("Raw depth and stereo infrared frames unpack", "[Video][Capture]")
  {
    // 3x2 Z16 with rows padded to 8 bytes: little-endian depth units.
    const std::vector<uint8_t> z16 {0x01, 0x00, 0xE8, 0x03, 0xFF, 0xFF, 0, 0, 0x10, 0x27, 0x00, 0x00, 0x34, 0x12, 0, 0};
    const auto depth = unpackZ16(z16, 3, 2, 8);
    CHECK(depth[0][0] == 1);
    CHECK(depth[0][1] == 1000);
    CHECK(depth[0][2] == 65535);
    CHECK(depth[1][0] == 10000);
    CHECK(depth[1][1] == 0);
    CHECK(depth[1][2] == 0x1234);
    CHECK_THROWS_AS(unpackZ16(z16, 3, 3, 8), std::invalid_argument);// too short

    // 2x1 Y8I: left then right per pixel.
    const std::vector<uint8_t> y8i {10, 20, 30, 40};
    const auto [left, right] = unpackY8I(y8i, 2, 1, 4);
    CHECK(left[0][0] == 10);
    CHECK(left[0][1] == 30);
    CHECK(right[0][0] == 20);
    CHECK(right[0][1] == 40);

    CHECK(isRawCaptureFormat("z16"));
    CHECK(isRawCaptureFormat("y8i"));
    CHECK_FALSE(isRawCaptureFormat("mjpeg"));
    // A raw format on a device that isn't there fails rather than falling through to another handler.
    initIO();
    auto openDepth = []() { return openInputStream<Array<uint16_t, 2>>("camera:///dev/ravl2-no-such-camera?format=z16"); };
    CHECK_THROWS(openDepth());
  }

}// namespace Ravl2::Video
