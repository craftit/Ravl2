//
// Intel RealSense depth cameras (D4xx) through librealsense2.
//

#include "Ravl2/RealSense/RealSenseCamera.hh"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <fmt/format.h>

#include "Ravl2/ArrayIterZip.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/RealSense/SensorAttributes.hh"

namespace Ravl2::RealSense
{
  namespace
  {
    std::string infoOf(const rs2::device &device, rs2_camera_info field)
    {
      return device.supports(field) ? std::string(device.get_info(field)) : std::string();
    }

    DeviceInfo describe(const rs2::device &device)
    {
      DeviceInfo info;
      info.name = infoOf(device, RS2_CAMERA_INFO_NAME);
      info.serial = infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER);
      info.asicSerial = infoOf(device, RS2_CAMERA_INFO_ASIC_SERIAL_NUMBER);
      info.physicalPort = infoOf(device, RS2_CAMERA_INFO_PHYSICAL_PORT);
      info.firmware = infoOf(device, RS2_CAMERA_INFO_FIRMWARE_VERSION);
      info.productLine = infoOf(device, RS2_CAMERA_INFO_PRODUCT_LINE);
      info.productId = infoOf(device, RS2_CAMERA_INFO_PRODUCT_ID);
      info.usbType = infoOf(device, RS2_CAMERA_INFO_USB_TYPE_DESCRIPTOR);
      return info;
    }

    //! A frame's capture time: librealsense's milliseconds as MediaTime microseconds.
    Video::MediaTime captureTime(const rs2::frame &frame)
    {
      return Video::MediaTime(static_cast<int64_t>(std::llround(frame.get_timestamp() * 1000.0)));
    }

    //! Every metadata value 'frame' supports, by snake case name. Empty for no frame.
    FrameMetadata metadataOf(const rs2::frame &frame)
    {
      static const std::vector<std::string> names = [] {
        std::vector<std::string> n;
        for(int i = 0; i < RS2_FRAME_METADATA_COUNT; ++i) {
          const char *text = rs2_frame_metadata_to_string(rs2_frame_metadata_value(i));
          n.push_back(text != nullptr ? toAttributeName(text) : fmt::format("metadata_{}", i));
        }
        return n;
      }();
      FrameMetadata metadata;
      if(!frame)
        return metadata;
      for(int i = 0; i < RS2_FRAME_METADATA_COUNT; ++i) {
        const auto field = rs2_frame_metadata_value(i);
        if(frame.supports_frame_metadata(field))
          metadata.emplace(names[std::size_t(i)], int64_t(frame.get_frame_metadata(field)));
      }
      return metadata;
    }

    std::vector<DeviceInfo> devicesIn(rs2::context &context)
    {
      std::vector<DeviceInfo> devices;
      for(auto &&device : context.query_devices())
        devices.push_back(describe(device));
      return devices;
    }

    //! OpenCV's Brown Conrady, coefficients (k1, k2, p1, p2, k3): undistorted normalised point to distorted.
    std::array<double, 2> brownConrady(const std::array<double, 5> &c, double x, double y)
    {
      const double r2 = x * x + y * y;
      const double f = 1 + c[0] * r2 + c[1] * r2 * r2 + c[4] * r2 * r2 * r2;
      return {x * f + 2 * c[2] * x * y + c[3] * (r2 + 2 * x * x), y * f + 2 * c[3] * x * y + c[2] * (r2 + 2 * y * y)};
    }

    //! librealsense's "Inverse Brown Conrady", as rs2_project_point_to_pixel() applies it: undistorted normalised
    //! point to distorted. Despite the name (and the enum's comment), it distorts, like OpenCV's model; it differs
    //! only in using the radially scaled x and y in the tangential terms.
    std::array<double, 2> librealsenseInverseBrownConrady(const std::array<double, 5> &c, double x, double y)
    {
      const double r2 = x * x + y * y;
      const double f = 1 + c[0] * r2 + c[1] * r2 * r2 + c[4] * r2 * r2 * r2;
      x *= f;
      y *= f;
      return {x + 2 * c[2] * x * y + c[3] * (r2 + 2 * x * x), y + 2 * c[3] * x * y + c[2] * (r2 + 2 * y * y)};
    }

    //! Copy a video frame into an array of PixelT (same bytes per pixel), row by row (frames may be padded).
    template <typename PixelT>
    Array<PixelT, 2> copyFrame(const rs2::video_frame &frame)
    {
      const int width = frame.get_width();
      const int height = frame.get_height();
      if(frame.get_bytes_per_pixel() != int(sizeof(PixelT)))
        throw std::runtime_error(fmt::format("RealSense frame has {} bytes per pixel, expected {}", frame.get_bytes_per_pixel(), sizeof(PixelT)));
      Array<PixelT, 2> image({height, width});
      const auto *source = static_cast<const uint8_t *>(frame.get_data());
      const auto stride = static_cast<std::size_t>(frame.get_stride_in_bytes());
      for(int r = 0; r < height; ++r)
        std::memcpy(static_cast<void *>(&image[r][0]), source + std::size_t(r) * stride, std::size_t(width) * sizeof(PixelT));
      return image;
    }

    std::optional<Intrinsics> intrinsicsOf(const rs2::pipeline_profile &profile, rs2_stream stream, int index)
    {
      for(const auto &p : profile.get_streams()) {
        if(p.stream_type() != stream || (index >= 0 && p.stream_index() != index))
          continue;
        if(!p.is<rs2::video_stream_profile>())
          return std::nullopt;
        const rs2_intrinsics in = p.as<rs2::video_stream_profile>().get_intrinsics();
        Intrinsics out;
        out.width = in.width;
        out.height = in.height;
        out.fx = in.fx;
        out.fy = in.fy;
        out.cx = in.ppx;
        out.cy = in.ppy;
        out.model = rs2_distortion_to_string(in.model);
        for(std::size_t i = 0; i < out.coefficients.size(); ++i)
          out.coefficients[i] = in.coeffs[i];
        return out;
      }
      return std::nullopt;
    }
  }// namespace

  std::vector<DeviceInfo> listDevices()
  {
    rs2::context context;
    return devicesIn(context);
  }

  std::string librealsenseSerial(const std::string &serial, const std::vector<DeviceInfo> &devices)
  {
    for(const auto &device : devices)
      if(!serial.empty() && (device.serial == serial || device.asicSerial == serial))
        return device.serial;
    return serial;
  }

  std::optional<ConvertedCamera> convertCamera(const Intrinsics &intrinsics)
  {
    const bool zero = std::all_of(intrinsics.coefficients.begin(), intrinsics.coefficients.end(), [](float c) { return c == 0; });
    const bool inverse = !zero && intrinsics.model == "Inverse Brown Conrady";
    // librealsense's Brown Conrady coefficients are OpenCV's (k1, k2, p1, p2, k3).
    if(!zero && !inverse && intrinsics.model != "Brown Conrady")
      return std::nullopt;
    std::array<double, 5> given {};
    for(std::size_t i = 0; i < given.size(); ++i)
      given[i] = double(intrinsics.coefficients[i]);
    ConvertedCamera result;
    PinholeCamera4<double>::CoefficientsT coefficients {};
    if(!zero && !inverse)
      coefficients = given;
    if(inverse) {
      // librealsense's model is OpenCV's but for the tangential terms: fit OpenCV's to it. For undistorted points n
      // that land on the image at d, find coefficients c with opencv_c(n) = d. opencv_c(n) - n is linear in c, so
      // this is linear least squares.
      const double fx = double(intrinsics.fx), fy = double(intrinsics.fy);
      const double cx = double(intrinsics.cx), cy = double(intrinsics.cy);
      constexpr int steps = 40;
      std::vector<std::array<double, 2>> distorted, undistorted;
      for(int i = 0; i <= steps; ++i)
        for(int j = 0; j <= steps; ++j) {
          const double u = (intrinsics.width - 1) * double(j) / steps;
          const double v = (intrinsics.height - 1) * double(i) / steps;
          const std::array<double, 2> d {(u - cx) / fx, (v - cy) / fy};
          // The undistorted point that lands there, by fixed point iteration.
          std::array<double, 2> n = d;
          double residual = 0;
          for(int iteration = 0; iteration < 100; ++iteration) {
            const auto at = librealsenseInverseBrownConrady(given, n[0], n[1]);
            residual = std::hypot(at[0] - d[0], at[1] - d[1]);
            if(!(residual > 1e-10))
              break;
            n[0] -= at[0] - d[0];
            n[1] -= at[1] - d[1];
          }
          if(!(residual < 1e-6))
            return std::nullopt;// Distortion too strong to invert over the image
          distorted.push_back(d);
          undistorted.push_back(n);
        }
      Eigen::MatrixXd A(2 * Eigen::Index(distorted.size()), 5);
      Eigen::VectorXd b(2 * Eigen::Index(distorted.size()));
      for(std::size_t k = 0; k < distorted.size(); ++k) {
        const double x = undistorted[k][0], y = undistorted[k][1];
        const double r2 = x * x + y * y;
        const auto row = 2 * Eigen::Index(k);
        // Columns: k1, k2, p1, p2, k3. Rows weighted by focal length, so the fit minimises pixel error.
        A.row(row) << fx * x * r2, fx * x * r2 * r2, fx * 2 * x * y, fx * (r2 + 2 * x * x), fx * x * r2 * r2 * r2;
        A.row(row + 1) << fy * y * r2, fy * y * r2 * r2, fy * (r2 + 2 * y * y), fy * 2 * x * y, fy * y * r2 * r2 * r2;
        b[row] = fx * (distorted[k][0] - x);
        b[row + 1] = fy * (distorted[k][1] - y);
      }
      const Eigen::VectorXd c = A.colPivHouseholderQr().solve(b);
      for(std::size_t i = 0; i < coefficients.size(); ++i)
        coefficients[i] = c[Eigen::Index(i)];
      double sum = 0;
      for(std::size_t k = 0; k < distorted.size(); ++k) {
        const auto fitted = brownConrady(coefficients, undistorted[k][0], undistorted[k][1]);
        const double e = std::hypot(fx * (fitted[0] - distorted[k][0]), fy * (fitted[1] - distorted[k][1]));
        result.maxErrorPixels = std::max(result.maxErrorPixels, e);
        sum += e * e;
      }
      result.rmsErrorPixels = std::sqrt(sum / double(distorted.size()));
      result.exact = false;
    }
    result.camera = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      double(intrinsics.cx), double(intrinsics.cy), double(intrinsics.fx), double(intrinsics.fy), Matrix<double, 3, 3>::Identity(),
      Vector<double, 3>::Zero(), IndexRange<2>({intrinsics.height, intrinsics.width}), coefficients);
    return result;
  }

  std::optional<PinholeCamera4<double>> toCamera(const Intrinsics &intrinsics, double maxErrorPixels)
  {
    auto converted = convertCamera(intrinsics);
    if(!converted || converted->maxErrorPixels > maxErrorPixels)
      return std::nullopt;
    return converted->camera;
  }

  Array<float, 2> FrameSet::depthMetres() const
  {
    Array<float, 2> metres(depth.range());
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for(auto it = zip(metres, depth); it.valid(); ++it)
      it.template data<0>() = it.template data<1>() == 0 ? nan : float(it.template data<1>()) * depthScale;
    return metres;
  }

  Camera Camera::open(const Options &options)
  {
    return Camera(rs2::context(), options);
  }

  Camera::Camera(rs2::context context, const Options &options)
      : mContext(std::move(context)),
        mPipeline(mContext),
        mOptions(options)
  {
    rs2::config config;
    if(!options.playbackFile.empty())
      config.enable_device_from_file(options.playbackFile, false);
    else if(!options.serial.empty())
      config.enable_device(librealsenseSerial(options.serial, devicesIn(mContext)));// either serial
    auto enable = [&](const StreamRequest &request, rs2_stream stream, int index, rs2_format format) {
      if(!request.enabled)
        return;
      if(options.playbackFile.empty())
        config.enable_stream(stream, index, request.width, request.height, format, request.fps);
      else
        config.enable_stream(stream, index);// a recording plays what it holds
    };
    enable(options.color, RS2_STREAM_COLOR, -1, RS2_FORMAT_RGB8);
    enable(options.depth, RS2_STREAM_DEPTH, -1, RS2_FORMAT_Z16);
    enable(options.infrared, RS2_STREAM_INFRARED, 1, RS2_FORMAT_Y8);
    if(options.infraredRight)
      enable(options.infrared, RS2_STREAM_INFRARED, 2, RS2_FORMAT_Y8);
    try {
      mProfile = mPipeline.start(config);
    } catch(const rs2::error &e) {
      std::string attached;
      for(const auto &d : devicesIn(mContext))
        attached += fmt::format("\n  {} serial={} (USB serial {}) usb={} port={}", d.name, d.serial, d.asicSerial, d.usbType, d.physicalPort);
      throw std::runtime_error(fmt::format("RealSense: couldn't start {}: {}. Attached devices:{}",
                                           !options.playbackFile.empty() ? options.playbackFile
                                           : options.serial.empty()      ? std::string("the first device")
                                                                         : "serial " + options.serial,
                                           e.what(), attached.empty() ? std::string(" none") : attached));
    }
    if(!options.playbackFile.empty() && mProfile.get_device().is<rs2::playback>())
      mProfile.get_device().as<rs2::playback>().set_real_time(options.playbackRealTime);
    mInfo = describe(mProfile.get_device());
    mAttributes = makeDeviceAttributes(mProfile.get_device());
    if(options.colorAutoExposurePriority && options.playbackFile.empty()) {
      for(auto &sensor : mProfile.get_device().query_sensors())
        if(sensor.is<rs2::color_sensor>() && sensor.supports(RS2_OPTION_AUTO_EXPOSURE_PRIORITY))
          sensor.set_option(RS2_OPTION_AUTO_EXPOSURE_PRIORITY, *options.colorAutoExposurePriority ? 1.0f : 0.0f);
    }
    if(!options.settings.empty() && options.playbackFile.empty())
      mAttributes->apply(options.settings);
    if(options.alignDepthToColor && options.color.enabled && options.depth.enabled)
      mAlign = std::make_shared<rs2::align>(RS2_STREAM_COLOR);
  }

  FrameSet Camera::next(std::chrono::milliseconds timeout)
  {
    // librealsense sends a set whenever any stream has a new frame, filling the others with the last frame they
    // had (so with streams from two sensors, e.g. colour and depth+infrared, a set often has new colour and old
    // depth). Skip sets with nothing new, and say which streams are repeats.
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    rs2::frameset frames;
    int repeats = 0;
    auto numberOf = [](const rs2::frame &frame) { return frame ? std::optional<unsigned long long>(frame.get_frame_number()) : std::nullopt; };
    std::optional<unsigned long long> depthNumber, colorNumber, infraredNumber;
    for(;;) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
      if(left.count() <= 0 || !mPipeline.try_wait_for_frames(&frames, static_cast<unsigned int>(left.count())))
        throw std::runtime_error(fmt::format("RealSense {}: no new frames within {} ms", mInfo.serial, timeout.count()));
      depthNumber = numberOf(frames.get_depth_frame());
      colorNumber = numberOf(frames.get_color_frame());
      infraredNumber = mOptions.infrared.enabled ? numberOf(frames.get_infrared_frame(1)) : std::nullopt;
      const bool anyNew = (depthNumber && depthNumber != mLastDepth) || (colorNumber && colorNumber != mLastColor)
                          || (infraredNumber && infraredNumber != mLastInfrared);
      if(anyNew || (!depthNumber && !colorNumber && !infraredNumber))
        break;
      ++repeats;
    }
    const bool depthRepeated = depthNumber && depthNumber == mLastDepth;
    const bool colorRepeated = colorNumber && colorNumber == mLastColor;
    const bool infraredRepeated = infraredNumber && infraredNumber == mLastInfrared;
    if(depthNumber)
      mLastDepth = depthNumber;
    if(colorNumber)
      mLastColor = colorNumber;
    if(infraredNumber)
      mLastInfrared = infraredNumber;
    FrameSet set;
    // Metadata before alignment, from the frames as the sensors sent them.
    if(mOptions.readMetadata) {
      set.depthMetadata = metadataOf(frames.get_depth_frame());
      set.colorMetadata = metadataOf(frames.get_color_frame());
      if(mOptions.infrared.enabled)
        set.infraredMetadata = metadataOf(frames.get_infrared_frame(1));
    }
    if(mAlign)
      frames = mAlign->process(frames);

    set.repeatsSkipped = repeats;
    set.depthRepeated = depthRepeated;
    set.colorRepeated = colorRepeated;
    set.infraredRepeated = infraredRepeated;
    rs2::frame timeFrame;
    if(auto depth = frames.get_depth_frame()) {
      set.depth = copyFrame<uint16_t>(depth);
      set.depthScale = depth.get_units();
      set.depthAligned = bool(mAlign);
      set.depthFrameNumber = depth.get_frame_number();
      set.depthTimestamp = captureTime(depth);
      timeFrame = depth;
    }
    if(auto color = frames.get_color_frame()) {
      set.color = copyFrame<PixelRGB8>(color);
      set.colorFrameNumber = color.get_frame_number();
      set.colorTimestamp = captureTime(color);
      if(!timeFrame)
        timeFrame = color;
    }
    if(mOptions.infrared.enabled) {
      if(auto left = frames.get_infrared_frame(1)) {
        set.infraredLeft = copyFrame<uint8_t>(left);
        set.infraredFrameNumber = left.get_frame_number();
        set.infraredTimestamp = captureTime(left);
      }
      if(auto right = frames.get_infrared_frame(2))
        set.infraredRight = copyFrame<uint8_t>(right);
    }
    if(timeFrame) {
      set.timestamp = captureTime(timeFrame);
      set.timestampDomain = rs2_timestamp_domain_to_string(timeFrame.get_frame_timestamp_domain());
      set.frameNumber = timeFrame.get_frame_number();
    }
    return set;
  }

  std::optional<Intrinsics> Camera::colorIntrinsics() const
  {
    return intrinsicsOf(mProfile, RS2_STREAM_COLOR, -1);
  }

  std::optional<Intrinsics> Camera::depthIntrinsics() const
  {
    // Aligned depth has the colour camera's geometry.
    if(mAlign)
      return colorIntrinsics();
    return intrinsicsOf(mProfile, RS2_STREAM_DEPTH, -1);
  }

  std::optional<Intrinsics> Camera::infraredIntrinsics(int index) const
  {
    return intrinsicsOf(mProfile, RS2_STREAM_INFRARED, index);
  }

  std::vector<StreamProfile> Camera::activeProfiles() const
  {
    std::vector<StreamProfile> profiles;
    for(const auto &p : mProfile.get_streams()) {
      StreamProfile profile;
      profile.stream = toAttributeName(rs2_stream_to_string(p.stream_type()));
      profile.index = p.stream_index();
      profile.fps = p.fps();
      profile.format = rs2_format_to_string(p.format());
      if(p.is<rs2::video_stream_profile>()) {
        const auto video = p.as<rs2::video_stream_profile>();
        profile.width = video.width();
        profile.height = video.height();
      }
      profiles.push_back(profile);
    }
    return profiles;
  }

  Extrinsics Camera::depthToColor() const
  {
    Extrinsics result;
    std::optional<rs2::stream_profile> depth, color;
    for(const auto &p : mProfile.get_streams()) {
      if(p.stream_type() == RS2_STREAM_DEPTH)
        depth = p;
      else if(p.stream_type() == RS2_STREAM_COLOR)
        color = p;
    }
    if(!depth || !color || mAlign)
      return result;
    const rs2_extrinsics e = depth->get_extrinsics_to(*color);
    for(int r = 0; r < 3; ++r) {
      for(int c = 0; c < 3; ++c)
        result.rotation(r, c) = double(e.rotation[c * 3 + r]);// column-major
      result.translation[r] = double(e.translation[r]);
    }
    return result;
  }

}// namespace Ravl2::RealSense
