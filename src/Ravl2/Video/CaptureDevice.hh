//
// Capture device URLs and capabilities, independent of the capture backend.
//
// URL forms are documented in CaptureDevices.md (next to this file).
//

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::Video
{
  //! What a capture node delivers. Depth cameras such as Intel RealSense expose colour, depth and infrared as
  //! separate nodes of one USB device.
  enum class CaptureRole
  {
    Video,   //!< Ordinary colour or grey video
    Depth,   //!< Depth (16-bit Z16), e.g. RealSense
    Infrared,//!< Infrared (grey, or RealSense's interleaved stereo formats)
    Metadata //!< Per-frame metadata only; not an image stream
  };

  //! "video", "depth", "infrared" or "metadata".
  [[nodiscard]] std::string_view toString(CaptureRole role);

  //! The role of a capture node from the formats it offers (FFmpeg names, see captureFormatName()): z16 is depth;
  //! grey and RealSense's y8i/y12i on an Intel RealSense (USB vendor 8086) are infrared; otherwise video.
  [[nodiscard]] CaptureRole classifyCaptureRole(const std::vector<std::string> &formats, std::string_view vendorId);

  //! @brief Which physical camera a capture device node is.
  //!
  //! /dev/videoN changes with replugging and reboots; the USB ids, serial and port don't. Read on Linux from
  //! V4L2 (VIDIOC_QUERYCAP) and sysfs, without streaming from the device. Fields the platform or device doesn't
  //! provide are empty; elsewhere than Linux only devicePath is filled in.
  //!
  //! The serial identifies a unit only if the maker gives each one a different serial. Some cheap webcams use
  //! one placeholder (e.g. "SN0001") for every unit; for those the USB port is the only stable handle.
  struct CaptureDeviceIdentity
  {
    std::string devicePath;          //!< Resolved device node, e.g. "/dev/video8" (symlinks followed)
    std::string name;                //!< Driver's card name, e.g. "Logitech StreamCam" (V4L2 cuts it at 31 characters)
    std::string product;             //!< USB product string, the full name, e.g. "Intel(R) RealSense(TM) Depth Camera 455"
    std::string driver;              //!< Kernel driver, e.g. "uvcvideo"
    std::string busInfo;             //!< V4L2 bus_info, e.g. "usb-0000:05:00.0-1"
    std::string vendorId;            //!< USB vendor id, 4 lower-case hex digits, e.g. "046d"
    std::string productId;           //!< USB product id, e.g. "0893"
    std::string serial;              //!< USB serial number; may be empty or a placeholder shared by every unit
    std::string usbPort;             //!< USB bus and port chain, e.g. "3-1.2": stable for a physical port
    std::string sysfsPath;           //!< sysfs directory of the USB device
    std::vector<std::string> aliases;//!< Stable symlinks to the node: /dev/v4l/by-id/..., /dev/v4l/by-path/...
    bool capture = false;            //!< The node captures video (cameras also have metadata-only nodes)
    std::vector<std::string> formats;//!< Formats offered (FFmpeg names), from V4L2; empty if not queried
    CaptureRole role = CaptureRole::Video;//!< What the node delivers (see classifyCaptureRole())
  };

  //! Identity of the device at 'devicePath' (a /dev/videoN node or a symlink to one, e.g. under /dev/v4l/by-id).
  //! Doesn't stream, so it can be used on a camera that's in use. 'sysRoot' and 'devRoot' are for testing.
  //! @return std::nullopt if nothing is known about the path.
  [[nodiscard]] std::optional<CaptureDeviceIdentity> captureDeviceIdentity(const std::string &devicePath,
                                                                         const std::string &sysRoot = "/sys",
                                                                         const std::string &devRoot = "/dev");

  //! Every video capture device attached (metadata-only nodes left out), in /dev/videoN order.
  [[nodiscard]] std::vector<CaptureDeviceIdentity> listCaptureDevices(const std::string &sysRoot = "/sys", const std::string &devRoot = "/dev");

  //! One line per device: "/dev/video8  Logitech StreamCam  usb=046d:0893 serial=7FA2D1D5 port=3-1".
  [[nodiscard]] std::string describeCaptureDevices(const std::vector<CaptureDeviceIdentity> &devices);

  //! @brief Choose a camera by identity, for URLs like camera://serial=7FA2D1D5?size=1280x720.
  //! Criteria, comma separated, all of which must match: serial=S, usb=VVVV:PPPP (or usb=VVVV), port=P,
  //! name=TEXT (part of the card name or USB product name, any case), role=video|color|depth|infrared (which node of a multi-node
  //! camera such as a RealSense).
  struct CaptureSelector
  {
    std::string serial;
    std::string vendorId;
    std::string productId;
    std::string port;
    std::string name;
    std::optional<CaptureRole> role;
    [[nodiscard]] bool empty() const { return serial.empty() && vendorId.empty() && productId.empty() && port.empty() && name.empty() && !role; }
    [[nodiscard]] bool matches(const CaptureDeviceIdentity &device) const;
  };

  //! Parse "serial=...,usb=...,port=...,name=...". @throws std::invalid_argument naming a bad criterion.
  [[nodiscard]] CaptureSelector parseCaptureSelector(std::string_view text);

  //! The device node of the one capture device matching 'selector'.
  //! @throws std::invalid_argument if none or several match, listing the attached cameras with their identities.
  [[nodiscard]] std::string resolveCaptureDevice(const CaptureSelector &selector, const std::vector<CaptureDeviceIdentity> &devices);

  //! The identity of the camera a camera:// URL (the part after "camera://") refers to, without opening it:
  //! for recording which camera a calibration belongs to, or checking a camera before using it.
  //! @throws std::invalid_argument for a malformed URL or a selector that matches no single camera.
  [[nodiscard]] std::optional<CaptureDeviceIdentity> captureIdentityForUrl(std::string_view url);

  //! One part of a physical media device: a video node, or (on the same USB device) an audio input.
  struct MediaDevicePart
  {
    enum class Kind
    {
      Video,
      Depth,
      Infrared,
      Metadata,
      AudioInput
    };
    Kind kind = Kind::Video;
    std::string node;                //!< "/dev/video8", or for audio the ALSA device, e.g. "hw:CARD=StreamCam"
    std::string url;                 //!< URL that opens this part, e.g. "camera://serial=7FA2D1D5,role=video"; empty
                                     //!< if RAVL2 can't open it yet (metadata, audio, depth)
    std::vector<std::string> formats;//!< Capture formats (video parts)
  };

  //! "video", "depth", "infrared", "metadata" or "audio input".
  [[nodiscard]] std::string_view toString(MediaDevicePart::Kind kind);

  //! @brief A physical device (one USB device, e.g. a webcam or a RealSense) and its parts.
  struct MediaDevice
  {
    std::string name;      //!< Driver's card name
    std::string vendorId;  //!< USB vendor id
    std::string productId; //!< USB product id
    std::string serial;    //!< USB serial; may be empty or a placeholder shared by every unit
    std::string usbPort;   //!< USB bus and port chain
    std::string sysfsPath; //!< sysfs directory of the USB device
    std::string selector;  //!< Selector naming this device in a URL: serial=S if the serial is unique among the
                           //!< attached devices and doesn't look like a placeholder, else usb=VVVV:PPPP,port=P
    bool depthCamera = false;//!< Has a depth part (e.g. Intel RealSense D4xx)
    std::vector<MediaDevicePart> parts;
  };

  //! @brief The physical media devices attached: cameras with all their nodes grouped, and audio inputs on the
  //! same USB devices. For a tool to show "devices attached" and pick one. Linux only (empty elsewhere for now;
  //! see FfmpegMediaContainer::enumerateDevices()). Doesn't stream. 'sysRoot' and 'devRoot' are for testing.
  [[nodiscard]] std::vector<MediaDevice> listMediaDevices(const std::string &sysRoot = "/sys", const std::string &devRoot = "/dev");

  //! An ALSA sound card with a capture stream (input to groupMediaDevices()).
  struct AudioInputIdentity
  {
    std::string alsaDevice;//!< e.g. "hw:CARD=StreamCam"
    std::string name;      //!< USB product name, or the card id
    std::string vendorId;
    std::string productId;
    std::string serial;
    std::string usbPort;
    std::string sysfsPath; //!< sysfs directory of the USB device; empty for non-USB cards
  };

  //! Group video nodes (from captureDeviceIdentity(), metadata nodes included) and audio inputs into physical
  //! devices by USB device, choose each device's URL selector and each openable part's URL. listMediaDevices()
  //! is this applied to what sysfs reports; exposed for testing and for other sources of identities.
  [[nodiscard]] std::vector<MediaDevice> groupMediaDevices(const std::vector<CaptureDeviceIdentity> &videoNodes,
                                                           const std::vector<AudioInputIdentity> &audioInputs);

  //! True for a serial that probably isn't unique to the unit: six characters or fewer (e.g. "SN0001"), one
  //! repeated character, or a run of consecutive digits ("123456789"). Discovery names such devices by USB ids
  //! and port instead.
  [[nodiscard]] bool looksLikePlaceholderSerial(std::string_view serial);

  //! A readable list, one device per line followed by its parts.
  [[nodiscard]] std::string describeMediaDevices(const std::vector<MediaDevice> &devices);

  //! A capture request parsed from a RavlIO 'camera://' URL.
  struct CaptureRequest
  {
    //! Device and requested mode. devicePath is a platform path ("/dev/video8") with the query removed; a bare
    //! index ("8") becomes "/dev/video8" on Linux and stays an index elsewhere (AVFoundation uses indices).
    DeviceParameters device;
    //! True if the device was given as an index rather than a path.
    bool fromIndex = false;
    //! Set if the device was given by identity (camera://serial=...); devicePath is then empty until resolved
    //! with resolveCaptureDevice().
    CaptureSelector selector;
    //! Deliver only the newest frame, dropping any the reader was too slow to take ('latest=1').
    bool latestOnly = false;
    //! The other query items, in order: device attributes to set when the device is opened, e.g.
    //! ("focus_automatic_continuous", "0"), ("focus_absolute", "38"). See Attributes.hh and V4L2Controls.hh.
    std::vector<std::pair<std::string, std::string>> settings;
  };

  //! Parse what follows "camera://": "<device>[?key=value&...]". <device> is a path, an index, or a selector
  //! (anything containing '=', see CaptureSelector).
  //! Keys: size=WxH, fps=N, format=NAME (FFmpeg/V4L2 name, e.g. mjpeg, yuyv422, nv12, h264), latest=0|1,
  //! timeout=SECONDS (how long a read waits for a frame before failing; default 5, 0 waits forever). Any other
  //! key=value goes in 'settings', to be set as a device attribute when the device opens (a V4L2 control by its
  //! v4l2-ctl name, e.g. focus_absolute=38).
  //! @throws std::invalid_argument for a malformed value, naming it.
  [[nodiscard]] CaptureRequest parseCaptureUrl(std::string_view url);

  //! One capture mode a device offers: a format at a frame size, with the frame rates it supports there.
  struct CaptureMode
  {
    std::string format;           //!< FFmpeg name, e.g. "mjpeg", "yuyv422" (see captureFormatName())
    std::string description;      //!< Driver's description, e.g. "Motion-JPEG"
    int width = 0;
    int height = 0;
    std::vector<float> frameRates;//!< Supported rates in frames per second; empty if the driver doesn't say
    std::vector<std::pair<float, float>> frameRateRanges;//!< Continuous rate ranges [min, max] (macOS cameras)
  };

  //! FFmpeg name for a V4L2 fourcc: MJPG -> mjpeg, YUYV -> yuyv422, NV12 -> nv12, H264 -> h264, ...;
  //! unknown fourccs are lower-cased.
  [[nodiscard]] std::string captureFormatName(std::string_view fourcc);

  //! Canonical form of a user-supplied format name ("yuyv" -> "yuyv422", "mjpg"/"jpeg" -> "mjpeg", lower case).
  [[nodiscard]] std::string normaliseCaptureFormat(std::string_view name);

  //! List the modes a V4L2 device offers (VIDIOC_ENUM_FMT / ENUM_FRAMESIZES / ENUM_FRAMEINTERVALS).
  //! Empty if the device can't be opened or queried, and on platforms without V4L2.
  [[nodiscard]] std::vector<CaptureMode> listCaptureModes(const std::string &devicePath);

  //! Check a request against a device's modes.
  //! @return std::nullopt if some mode satisfies every requested (non-zero / non-empty) setting, otherwise a
  //! message naming the first setting no mode satisfies and listing what the device offers.
  [[nodiscard]] std::optional<std::string> checkCaptureRequest(const std::vector<CaptureMode> &modes, const DeviceParameters &request);

  //! One line per format and size, with its frame rates: "mjpeg 1280x720 @ 60, 30 fps".
  [[nodiscard]] std::string describeCaptureModes(const std::vector<CaptureMode> &modes);

}// namespace Ravl2::Video
