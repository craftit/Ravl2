//
// Intel RealSense depth cameras (D4xx) through librealsense2.
//

#pragma once

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <librealsense2/rs.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::RealSense
{
  //! An attached RealSense device.
  struct DeviceInfo {
    std::string name;       //!< e.g. "Intel RealSense D455"
    std::string serial;     //!< e.g. "224223133394"
    std::string firmware;   //!< firmware version
    std::string productLine;//!< e.g. "D400"
    std::string productId;  //!< USB product id, e.g. "0B5C"
    std::string usbType;    //!< USB connection, e.g. "3.2"; a camera on USB 2 offers fewer modes
  };

  //! The RealSense devices librealsense can see.
  [[nodiscard]] std::vector<DeviceInfo> listDevices();

  //! A stream to enable: size and rate (0 = the device's default); 'enabled' false leaves it off.
  struct StreamRequest {
    bool enabled = true;
    int width = 0;
    int height = 0;
    int fps = 0;
  };

  //! What to open and how.
  struct Options {
    std::string serial;                     //!< Device serial; empty for the first device
    std::string playbackFile;               //!< A recording to play instead of a device: .bag, or .db3 (rosbag2)
                                            //!< for librealsense built for ROS 2, such as ROS Jazzy's
    StreamRequest color {true, 1280, 720, 30};
    StreamRequest depth {true, 1280, 720, 30};
    StreamRequest infrared {false, 0, 0, 0};//!< Both infrared imagers (left and right, Y8)
    bool alignDepthToColor = false;         //!< Reproject depth into the colour camera (same size and intrinsics)
  };

  //! A stream's intrinsics as librealsense reports them (calibrated at the factory, stored on the device).
  struct Intrinsics {
    int width = 0;
    int height = 0;
    float fx = 0;
    float fy = 0;
    float cx = 0;//!< principal point x (column), pixels
    float cy = 0;//!< principal point y (row), pixels
    std::string model;               //!< librealsense distortion model, e.g. "Brown Conrady", "Inverse Brown Conrady"
    std::array<float, 5> coefficients;//!< as librealsense stores them (for Brown Conrady: OpenCV's k1, k2, p1, p2, k3)
  };

  //! @brief The intrinsics as a RAVL2 camera at the origin, looking along +z (OpenCV frame: x right, y down).
  //! @return std::nullopt for distortion models PinholeCamera4 can't represent exactly ("Inverse Brown Conrady"
  //! with non-zero coefficients, which librealsense uses for some colour cameras; "None", "Brown Conrady" and
  //! zero-coefficient models convert).
  [[nodiscard]] std::optional<PinholeCamera4<double>> toCamera(const Intrinsics &intrinsics);

  //! Rigid transform between two streams' cameras: p_to = rotation * p_from + translation, in metres.
  struct Extrinsics {
    Matrix<double, 3, 3> rotation = Matrix<double, 3, 3>::Identity();
    Vector<double, 3> translation = Vector<double, 3>::Zero();
  };

  //! One synchronised set of frames.
  struct FrameSet {
    Array<PixelRGB8, 2> color;     //!< Empty if colour isn't enabled
    Array<uint16_t, 2> depth;      //!< Raw depth units; 0 = no depth. In colour's geometry if aligned
    Array<uint8_t, 2> infraredLeft;
    Array<uint8_t, 2> infraredRight;
    float depthScale = 0;          //!< Metres per depth unit (0.001 by default on D4xx)
    bool depthAligned = false;     //!< Depth was reprojected into the colour camera
    Video::MediaTime timestamp {0};//!< Capture time of the set (from the depth frame, else colour), microseconds
    std::string timestampDomain;   //!< librealsense clock: "Global Time" (host-synchronised), "Hardware Clock", ...
    unsigned long long frameNumber = 0;

    //! Depth in metres (NaN where there's no depth).
    [[nodiscard]] Array<float, 2> depthMetres() const;
  };

  //! @brief An open RealSense device (or recording), streaming synchronised colour, depth and infrared.
  //!
  //! @code
  //! RealSense::Options options;
  //! options.serial = "224223133394";
  //! options.alignDepthToColor = true;
  //! auto camera = RealSense::Camera::open(options);
  //! auto frames = camera.next();
  //! float z = frames.depth(row, col) * frames.depthScale;   // metres
  //! auto colourCamera = RealSense::toCamera(camera.colorIntrinsics());
  //! @endcode
  //! Not thread-safe: use one Camera from one thread at a time.
  class Camera
  {
  public:
    //! Open a device or recording and start streaming. @throws std::runtime_error naming what failed.
    [[nodiscard]] static Camera open(const Options &options);

    //! As open(), within a given librealsense context (for software devices in tests, or a shared context).
    Camera(rs2::context context, const Options &options);

    //! Wait for the next frame set. @throws std::runtime_error if none arrives within 'timeout'.
    [[nodiscard]] FrameSet next(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

    //! The device (or recording's device) information.
    [[nodiscard]] const DeviceInfo &info() const { return mInfo; }

    [[nodiscard]] std::optional<Intrinsics> colorIntrinsics() const;
    [[nodiscard]] std::optional<Intrinsics> depthIntrinsics() const;
    [[nodiscard]] std::optional<Intrinsics> infraredIntrinsics(int index = 1) const;

    //! From the depth camera to the colour camera (identity if either isn't enabled).
    [[nodiscard]] Extrinsics depthToColor() const;

  private:
    rs2::context mContext;
    rs2::pipeline mPipeline;
    rs2::pipeline_profile mProfile;
    std::shared_ptr<rs2::align> mAlign;
    Options mOptions;
    DeviceInfo mInfo;
  };

}// namespace Ravl2::RealSense
