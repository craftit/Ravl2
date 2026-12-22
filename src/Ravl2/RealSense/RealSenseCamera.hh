//
// Intel RealSense depth cameras (D4xx) through librealsense2.
//

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <librealsense2/rs.hpp>
#include <nlohmann/json.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::RealSense
{
  //! An attached RealSense device. A D4xx has two serial numbers: librealsense's ('serial', the camera module's)
  //! and the ASIC's ('asicSerial'), which is the serial its USB nodes report (as camera:// URLs and
  //! Video::captureIdentityForUrl() see it). Either one opens the camera.
  struct DeviceInfo {
    std::string name;       //!< e.g. "Intel RealSense D455"
    std::string serial;     //!< librealsense's serial, e.g. "234322307775"
    std::string asicSerial; //!< the ASIC's (and the USB descriptor's) serial, e.g. "224223133394"
    std::string physicalPort;//!< where it's attached (platform specific: on Linux a sysfs path)
    std::string firmware;   //!< firmware version
    std::string productLine;//!< e.g. "D400"
    std::string productId;  //!< USB product id, e.g. "0B5C"
    std::string usbType;    //!< USB connection, e.g. "3.2"; a camera on USB 2 offers fewer modes
  };

  //! The RealSense devices librealsense can see.
  [[nodiscard]] std::vector<DeviceInfo> listDevices();

  //! The librealsense serial of the device among 'devices' that 'serial' names: its librealsense serial or its
  //! ASIC (USB) serial. Returns 'serial' unchanged if none matches.
  [[nodiscard]] std::string librealsenseSerial(const std::string &serial, const std::vector<DeviceInfo> &devices);

  //! A stream to enable: size and rate (0 = the device's default); 'enabled' false leaves it off.
  struct StreamRequest {
    bool enabled = true;
    int width = 0;
    int height = 0;
    int fps = 0;
  };

  //! What to open and how.
  struct Options {
    std::string serial;                     //!< Device serial (librealsense's or the USB/ASIC one); empty for the first
    std::optional<bool> colorAutoExposurePriority;//!< Colour sensor's "auto exposure priority": when on (the
                                            //!< device default) it lowers the frame rate to expose longer in dim
                                            //!< light. Unset leaves the device's setting.
    //! Sensor options to set once streaming has started, as Camera::attributes() names them, e.g.
    //! {{"depth", {{"enable_auto_exposure", false}, {"exposure", 8500}, {"laser_power", 150}}}}. Not applied to a
    //! recording.
    nlohmann::json settings = nlohmann::json::object();
    std::string playbackFile;               //!< A recording to play instead of a device: .bag, or .db3 (rosbag2)
                                            //!< for librealsense built for ROS 2, such as ROS Jazzy's
    //! Play a recording at the speed it was recorded, dropping frames when the reader falls behind. Off (the
    //! default), it plays as fast as frames are read and drops none, so processing it gives the same frames
    //! however busy the machine is.
    bool playbackRealTime = false;
    StreamRequest color {true, 1280, 720, 30};
    StreamRequest depth {true, 1280, 720, 30};
    StreamRequest infrared {false, 0, 0, 0};//!< The infrared imagers (Y8): left, and right unless infraredRight is false
    //! Stream the right infrared imager as well as the left. On a D455 at 1280x720@30, colour + depth + both
    //! imagers loses frames below librealsense (seen with librealsense's own tools); with the left only it's clean.
    bool infraredRight = true;
    bool alignDepthToColor = false;         //!< Reproject depth into the colour camera (same size and intrinsics)
    //! Read each frame's metadata into FrameSet (colorMetadata, ...). About 40 lookups a frame; off leaves the maps
    //! empty.
    bool readMetadata = true;
  };

  //! @brief A frame's metadata as librealsense gives it: every value the frame supports, by librealsense's name in
  //! snake case ("Actual Exposure" is "actual_exposure"; also "gain_level", "frame_timestamp", "sensor_timestamp",
  //! "time_of_arrival", "backend_timestamp", ...), unchanged. Units: exposure, frame_timestamp and
  //! sensor_timestamp in microseconds (the device's clock); time_of_arrival and backend_timestamp in milliseconds
  //! of the host's clock (a D455 under librealsense 2.59; rs_frame.h says microseconds for backend_timestamp).
  //! What a camera fills in varies: a D455's colour frames carry no actual_exposure or gain_level, though its
  //! depth and infrared frames do. Values a frame doesn't support are left out;
  //! on Linux without librealsense's kernel patch (or its RSUSB backend) the device sends none, and the map holds
  //! only what librealsense adds itself, if anything.
  using FrameMetadata = std::map<std::string, int64_t>;

  //! A stream as the camera is streaming it (Camera::activeProfiles()).
  struct StreamProfile {
    std::string stream;//!< "color", "depth" or "infrared" (librealsense's name in snake case)
    int index = 0;     //!< librealsense's stream index: infrared 1 is the left imager, 2 the right; 0 otherwise
    int width = 0;
    int height = 0;
    int fps = 0;
    std::string format;//!< librealsense's name, e.g. "RGB8", "Z16", "Y8"

    [[nodiscard]] bool operator==(const StreamProfile &) const = default;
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

  //! A RAVL2 camera made from librealsense intrinsics, and how closely it matches them.
  struct ConvertedCamera {
    PinholeCamera4<double> camera;
    bool exact = true;          //!< The model converted as it is; else 'camera' is a fit to it
    double maxErrorPixels = 0;  //!< For a fit: the largest and RMS difference, over the image, between where
    double rmsErrorPixels = 0;  //!< the fitted camera and librealsense's model put an image point
  };

  //! @brief The intrinsics as a RAVL2 camera at the origin, looking along +z (OpenCV frame: x right, y down).
  //! "None", "Brown Conrady" and models with zero coefficients convert exactly. "Inverse Brown Conrady" (some
  //! colour cameras, e.g. D455's) distorts as OpenCV's model does, whatever its name suggests (see
  //! rs2_project_point_to_pixel()), but for a small difference in the tangential terms; OpenCV's model is fitted to
  //! it by least squares over the image, to well under a tenth of a pixel for a D455; see maxErrorPixels. Other
  //! models, and distortion too strong to invert over the image, give std::nullopt.
  [[nodiscard]] std::optional<ConvertedCamera> convertCamera(const Intrinsics &intrinsics);

  //! convertCamera()'s camera, or std::nullopt if there is none or a fit is off by more than 'maxErrorPixels'.
  [[nodiscard]] std::optional<PinholeCamera4<double>> toCamera(const Intrinsics &intrinsics, double maxErrorPixels = 0.25);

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
    //! Each stream's own frame's capture time (0 if the set has no such frame), in the same clock. The sensors
    //! aren't synchronised, and a repeated frame keeps its original time, so record each stream at its own time.
    Video::MediaTime colorTimestamp {0};
    Video::MediaTime depthTimestamp {0};
    Video::MediaTime infraredTimestamp {0};
    std::string timestampDomain;   //!< librealsense clock: "Global Time" (host-synchronised), "Hardware Clock", ...
    unsigned long long frameNumber = 0;//!< The depth frame's number (colour's without depth)
    //! Each stream's frame number (0 if the set has no such frame), to see which stream falls behind.
    unsigned long long colorFrameNumber = 0;
    unsigned long long depthFrameNumber = 0;
    unsigned long long infraredFrameNumber = 0;
    //! True for a stream whose frame is the one the previous set had: librealsense sends a set when any stream
    //! has a new frame, filling the rest with their last frames. Skip these to record each frame once.
    bool depthRepeated = false;
    bool colorRepeated = false;
    bool infraredRepeated = false;
    int repeatsSkipped = 0;           //!< Sets with no new frame at all, which next() passed over
    //! Each stream's frame's metadata (see FrameMetadata), read before alignment, so aligned depth has the depth
    //! frame's own. Empty if the set has no such frame or Options::readMetadata is off. A repeated frame has its
    //! original metadata.
    FrameMetadata colorMetadata;
    FrameMetadata depthMetadata;
    FrameMetadata infraredMetadata;//!< The left imager's

    //! Depth in metres (NaN where there's no depth).
    [[nodiscard]] Array<float, 2> depthMetres() const;
  };

  //! @brief An open RealSense device (or recording), streaming synchronised colour, depth and infrared.
  //!
  //! @code
  //! RealSense::Options options;
  //! options.serial = "224223133394";   // librealsense's or the USB serial
  //! options.alignDepthToColor = true;
  //! auto camera = RealSense::Camera::open(options);
  //! auto frames = camera.next();
  //! float z = frames.depth(row, col) * frames.depthScale;   // metres
  //! auto colourCamera = RealSense::toCamera(camera.colorIntrinsics());
  //! @endcode
  //! Not thread-safe: use one Camera from one thread at a time. The attributes() handle is thread-safe.
  class Camera
  {
  public:
    //! Open a device or recording and start streaming. @throws std::runtime_error naming what failed.
    [[nodiscard]] static Camera open(const Options &options);

    //! As open(), within a given librealsense context (for software devices in tests, or a shared context).
    Camera(rs2::context context, const Options &options);

    //! Wait for the next frame set with at least one new frame (a set is never returned twice; see
    //! FrameSet::depthRepeated for streams whose frame is old). @throws std::runtime_error if none arrives within
    //! 'timeout'.
    [[nodiscard]] FrameSet next(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000));

    //! The device (or recording's device) information.
    [[nodiscard]] const DeviceInfo &info() const { return mInfo; }

    //! @brief The sensors' options (exposure, gain, laser power, presets, temperatures, ...) and the device's
    //! identity: see SensorAttributes.hh. They can be read and set while streaming, from any thread.
    //! @code
    //! auto attrs = camera.attributes();
    //! attrs->apply({{"depth", {{"enable_auto_exposure", false}, {"exposure", 8500}}}});
    //! sidecar["camera"] = attrs->values();
    //! @endcode
    //! A recording has the options recorded with it, read-only.
    [[nodiscard]] const std::shared_ptr<Attributes> &attributes() const { return mAttributes; }

    [[nodiscard]] std::optional<Intrinsics> colorIntrinsics() const;
    [[nodiscard]] std::optional<Intrinsics> depthIntrinsics() const;
    [[nodiscard]] std::optional<Intrinsics> infraredIntrinsics(int index = 1) const;

    //! @brief The streams as the camera is streaming them (a recording: as recorded), in librealsense's order.
    //! Depth is listed at its own size when aligned to colour; FrameSet::depth then has colour's.
    [[nodiscard]] std::vector<StreamProfile> activeProfiles() const;

    //! From the depth camera to the colour camera (identity if either isn't enabled).
    [[nodiscard]] Extrinsics depthToColor() const;

  private:
    rs2::context mContext;
    rs2::pipeline mPipeline;
    rs2::pipeline_profile mProfile;
    std::shared_ptr<rs2::align> mAlign;
    Options mOptions;
    DeviceInfo mInfo;
    std::shared_ptr<Attributes> mAttributes;
    std::optional<unsigned long long> mLastDepth, mLastColor, mLastInfrared;//!< Frame numbers of the last set
  };

}// namespace Ravl2::RealSense
