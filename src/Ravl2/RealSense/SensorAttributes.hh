//! @file
//! @brief A RealSense device's sensor options (exposure, gain, laser power, presets, ...) as Attributes.
//! @details
//! Each sensor is a component: "depth" (the stereo module, which also takes the infrared images), "color" and
//! "motion". Every option librealsense offers for it appears under librealsense's name ("Enable Auto Exposure" is
//! "depth.enable_auto_exposure"), with its range, step, default and labelled values. Temperatures and other
//! measurements are read-only attributes. The device's name, serials, firmware and USB connection come with them.
//! See IO/Attributes.hh and "RealSense options" in Video/CaptureDevices.md.

#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <librealsense2/rs.hpp>
#include <nlohmann/json.hpp>

#include "Ravl2/IO/Attributes.hh"

namespace Ravl2::RealSense
{
  //! A sensor option as librealsense describes it.
  struct OptionInfo {
    rs2_option id = RS2_OPTION_COUNT;
    std::string name;       //!< e.g. "Laser Power"
    std::string description;
    rs2::option_range range {0, 0, 0, 0};
    bool readOnly = false;
    std::vector<std::pair<float, std::string>> labels;//!< Values with a meaning, e.g. (2, "Laser Auto")
  };

  //! @brief The JSON Schema fragment of an option (see Attributes).
  //! An option whose every value has a label is a menu; 0 or 1 without labels is a boolean; whole limits, step and
  //! default make an integer; the rest are numbers.
  //! @param color True for the colour camera, whose exposure is in 100 us (the depth sensor's is in us).
  [[nodiscard]] nlohmann::json optionSchema(const OptionInfo &option, bool color = false);

  //! @brief Make a D4xx's "Visual Preset" a menu of "Custom" to "Medium Density" (0 to 5), whatever librealsense offers.
  //! It also lists 6 (Remove Ir Pattern), which a D455 refuses, and in newer versions 7 (Edge Enhancement), after which
  //! one stopped answering and its USB controller failed.
  void limitD400Presets(OptionInfo &option);

  //! @brief A sensor's option calls, behind an interface so that tests can stand in for a camera.
  //! Errors are std::runtime_error (as rs2::error is).
  class SensorOptions
  {
  public:
    virtual ~SensorOptions() = default;

    [[nodiscard]] virtual std::vector<OptionInfo> options() = 0;
    [[nodiscard]] virtual float get(rs2_option id) = 0;
    virtual void set(rs2_option id, float value) = 0;
  };

  //! @brief The options of one sensor as Attributes.
  //! - Exposure and gain are inactive while the sensor's auto exposure is on, and white balance while auto white
  //!   balance is. (librealsense itself would turn the automatic mode off when they're set.) The limits of auto exposure
  //!   and gain are inactive while their toggles are off. (Setting one would turn its toggle on.)
  //! - An idle D4xx often answers "Device or resource busy" for a second or two after a set, so reads are tried again.
  //!   If a value that was set still can't be read back, set() returns the value sent, with a warning in the log.
  //! @param color True for the colour camera (see optionSchema()).
  //! @param lock Held during each access; null for one of its own.
  [[nodiscard]] std::shared_ptr<Attributes> makeSensorAttributes(std::shared_ptr<SensorOptions> options, bool color = false,
                                                                 std::shared_ptr<std::mutex> lock = {});

  //! @brief Add a D4xx's advanced mode parameters, as the attribute "advanced_mode".
  //! A visual preset changes these as well as options, and they outlast the program. With them, settings() and apply() can
  //! put back what a preset changed. The value is librealsense's own json object. Busy reads are tried again, as for options.
  //! @param read Returns the parameters as json text (rs400::advanced_mode::serialize_json()).
  //! @param write Sets them (load_json()).
  //! @param lock Held during each access; null for one of its own.
  void addAdvancedMode(AttributeSet &attributes, std::function<std::string()> read, std::function<void(const std::string &)> write,
                       std::shared_ptr<std::mutex> lock = {});

  //! @brief The options of all of a device's sensors, as components, its identity, and a D4xx's advanced mode parameters.
  //! The handle is thread-safe, can be used while the sensors stream, and keeps the device open. Every handle to one
  //! device (by serial) in this process shares a lock; other programs using the camera aren't excluded.
  [[nodiscard]] std::shared_ptr<Attributes> makeDeviceAttributes(const rs2::device &device);

  //! @brief Open a device for its options only, without streaming from it.
  //! @param serial librealsense's or the USB (ASIC) serial; empty for the first device.
  //! @throws std::runtime_error listing the devices attached, if it isn't one of them.
  [[nodiscard]] std::shared_ptr<Attributes> openDeviceAttributes(const std::string &serial = {});

}// namespace Ravl2::RealSense
