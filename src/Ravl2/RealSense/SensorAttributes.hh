//! @file
//! @brief A RealSense device's sensor options (exposure, gain, laser power, presets, ...) as Attributes.
//! @details
//! Each sensor is a component: "depth" (the stereo module, which also takes the infrared images), "color" and
//! "motion". Every option librealsense offers for it appears under librealsense's name ("Enable Auto Exposure" is
//! "depth.enable_auto_exposure"), with its range, step, default and labelled values. Temperatures and other
//! measurements are read-only attributes. The device's name, serials, firmware and USB connection come with them.
//! See IO/Attributes.hh and "RealSense options" in Video/CaptureDevices.md.

#pragma once

#include <memory>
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

  //! @brief The options of one sensor as Attributes.
  //! Exposure and gain are inactive while the sensor's auto exposure is on, and white balance while auto white
  //! balance is. (librealsense itself would turn the automatic mode off when they're set.)
  //! The handle is thread-safe, can be used while the sensor streams, and keeps the device open.
  [[nodiscard]] std::shared_ptr<Attributes> makeSensorAttributes(rs2::sensor sensor);

  //! @brief The options of all of a device's sensors, as components, and its identity.
  [[nodiscard]] std::shared_ptr<Attributes> makeDeviceAttributes(const rs2::device &device);

  //! @brief Open a device for its options only, without streaming from it.
  //! @param serial librealsense's or the USB (ASIC) serial; empty for the first device.
  //! @throws std::runtime_error listing the devices attached, if it isn't one of them.
  [[nodiscard]] std::shared_ptr<Attributes> openDeviceAttributes(const std::string &serial = {});

}// namespace Ravl2::RealSense
