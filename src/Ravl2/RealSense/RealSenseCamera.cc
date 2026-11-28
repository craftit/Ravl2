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
      return DeviceInfo {infoOf(device, RS2_CAMERA_INFO_NAME),        infoOf(device, RS2_CAMERA_INFO_SERIAL_NUMBER),
                         infoOf(device, RS2_CAMERA_INFO_FIRMWARE_VERSION), infoOf(device, RS2_CAMERA_INFO_PRODUCT_LINE),
                         infoOf(device, RS2_CAMERA_INFO_PRODUCT_ID),  infoOf(device, RS2_CAMERA_INFO_USB_TYPE_DESCRIPTOR)};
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
    std::vector<DeviceInfo> devices;
    rs2::context context;
    for(auto &&device : context.query_devices())
      devices.push_back(describe(device));
    return devices;
  }

  std::optional<PinholeCamera4<double>> toCamera(const Intrinsics &intrinsics)
  {
    const bool zero = std::all_of(intrinsics.coefficients.begin(), intrinsics.coefficients.end(), [](float c) { return c == 0; });
    // librealsense's Brown Conrady coefficients are OpenCV's (k1, k2, p1, p2, k3); "Inverse Brown Conrady" maps the
    // other way (distorted to undistorted), which PinholeCamera4 can't represent except with zero coefficients.
    if(!zero && intrinsics.model != "Brown Conrady")
      return std::nullopt;
    PinholeCamera4<double>::CoefficientsT coefficients {};
    if(!zero)
      for(std::size_t i = 0; i < coefficients.size(); ++i)
        coefficients[i] = double(intrinsics.coefficients[i]);
    return PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      double(intrinsics.cx), double(intrinsics.cy), double(intrinsics.fx), double(intrinsics.fy), Matrix<double, 3, 3>::Identity(),
      Vector<double, 3>::Zero(), IndexRange<2>({intrinsics.height, intrinsics.width}), coefficients);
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
      config.enable_device(options.serial);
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
    enable(options.infrared, RS2_STREAM_INFRARED, 2, RS2_FORMAT_Y8);
    try {
      mProfile = mPipeline.start(config);
    } catch(const rs2::error &e) {
      std::string attached;
      for(const auto &d : listDevices())
        attached += fmt::format("\n  {} serial={} usb={}", d.name, d.serial, d.usbType);
      throw std::runtime_error(fmt::format("RealSense: couldn't start {}: {}. Attached devices:{}",
                                           !options.playbackFile.empty() ? options.playbackFile
                                           : options.serial.empty()      ? std::string("the first device")
                                                                         : "serial " + options.serial,
                                           e.what(), attached.empty() ? std::string(" none") : attached));
    }
    mInfo = describe(mProfile.get_device());
    if(options.alignDepthToColor && options.color.enabled && options.depth.enabled)
      mAlign = std::make_shared<rs2::align>(RS2_STREAM_COLOR);
  }

  FrameSet Camera::next(std::chrono::milliseconds timeout)
  {
    rs2::frameset frames;
    if(!mPipeline.try_wait_for_frames(&frames, static_cast<unsigned int>(timeout.count())))
      throw std::runtime_error(fmt::format("RealSense {}: no frames within {} ms", mInfo.serial, timeout.count()));
    if(mAlign)
      frames = mAlign->process(frames);

    FrameSet set;
    rs2::frame timeFrame;
    if(auto depth = frames.get_depth_frame()) {
      set.depth = copyFrame<uint16_t>(depth);
      set.depthScale = depth.get_units();
      set.depthAligned = bool(mAlign);
      timeFrame = depth;
    }
    if(auto color = frames.get_color_frame()) {
      set.color = copyFrame<PixelRGB8>(color);
      if(!timeFrame)
        timeFrame = color;
    }
    if(mOptions.infrared.enabled) {
      if(auto left = frames.get_infrared_frame(1))
        set.infraredLeft = copyFrame<uint8_t>(left);
      if(auto right = frames.get_infrared_frame(2))
        set.infraredRight = copyFrame<uint8_t>(right);
    }
    if(timeFrame) {
      set.timestamp = Video::MediaTime(static_cast<int64_t>(std::llround(timeFrame.get_timestamp() * 1000.0)));// ms to us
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
