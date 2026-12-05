//! @file
//! @brief A V4L2 capture device's controls (focus, exposure, white balance, ...) as Attributes.
//! @details
//! Every control the driver offers appears under its V4L2 name as v4l2-ctl prints it ("focus_absolute",
//! "exposure_time_absolute", "white_balance_automatic"), with its range, step, default and menu from the driver,
//! so what's set is plainly what the hardware does. Read-only identity attributes (driver, card, serial, USB ids
//! and port) come with them. See IO/Attributes.hh and the "Device controls" section of CaptureDevices.md.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace Ravl2
{
  class Attributes;
}

namespace Ravl2::Video
{
  //! One control as VIDIOC_QUERY_EXT_CTRL reports it. 'type' and 'flags' are V4L2's (V4L2_CTRL_TYPE_*,
  //! V4L2_CTRL_FLAG_*).
  struct V4L2ControlInfo
  {
    uint32_t id = 0;
    uint32_t type = 0;
    std::string name;  //!< The driver's label, e.g. "Focus, Automatic Continuous"
    int64_t minimum = 0;
    int64_t maximum = 0;
    uint64_t step = 1;
    int64_t defaultValue = 0;
    uint32_t flags = 0;
    //! Menu entries the driver lists, by index: (index, name) for a menu, (index, the value as text) for an
    //! integer menu. Indices the driver skips (a StreamCam's auto_exposure has only 1 and 3) aren't here.
    std::vector<std::pair<int64_t, std::string>> menu;
  };

  //! @brief The V4L2 control ioctls, behind an interface so that tests can stand in for a camera.
  //! Errors throw std::system_error with the ioctl's errno.
  class V4L2ControlDevice
  {
  public:
    virtual ~V4L2ControlDevice() = default;

    //! Every control, with its current flags (which change: an absolute value is inactive while its auto mode
    //! is on).
    [[nodiscard]] virtual std::vector<V4L2ControlInfo> controls() = 0;

    //! The current value of a control.
    [[nodiscard]] virtual int64_t get(const V4L2ControlInfo &control) = 0;

    //! Set a control.
    virtual void set(const V4L2ControlInfo &control, int64_t value) = 0;
  };

  //! @brief Open a V4L2 device node for its controls. A second open of a node that's streaming is fine: V4L2
  //! controls belong to the device, so they can be read and set while another handle (FFmpeg, V4L2RawCapture)
  //! captures.
  //! @throws std::system_error if the node can't be opened, std::runtime_error on platforms without V4L2.
  [[nodiscard]] std::shared_ptr<V4L2ControlDevice> openV4L2ControlDevice(const std::string &devicePath);

  //! @brief The controls of 'device' as Attributes, plus read-only 'identity' values (an object of name ->
  //! value).
  //! Controls are named by toAttributeName() of their label, as v4l2-ctl names them. Menus are integers with
  //! labelled choices; auto modes have "x-order" -1 so apply() sets them before the values they override; an
  //! inactive control (the driver's flag) is refused with AttributeError::Reason::Inactive.
  //! The handle is thread-safe.
  [[nodiscard]] std::shared_ptr<Attributes> makeV4L2Attributes(std::shared_ptr<V4L2ControlDevice> device,
                                                               const nlohmann::json &identity = nlohmann::json::object());

  //! @brief The controls and identity of the V4L2 device at 'devicePath' (a /dev/videoN node or a link to one).
  //! @return null on platforms without V4L2.
  //! @throws std::system_error if the device can't be opened.
  [[nodiscard]] std::shared_ptr<Attributes> openV4L2Attributes(const std::string &devicePath);

}// namespace Ravl2::Video
