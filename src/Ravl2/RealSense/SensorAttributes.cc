//! @file
//! @brief RealSense sensor options as Attributes.

#include "Ravl2/RealSense/SensorAttributes.hh"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>

#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace Ravl2::RealSense
{
  namespace
  {
    using json = nlohmann::json;

    bool isWhole(float v)
    {
      return std::isfinite(v) && std::abs(v) < 16777216.0f && v == std::round(v);
    }

    //! The float as the shortest decimal that gives it back: 0.001, not 0.0010000000474974513.
    double tidy(float v)
    {
      return std::isfinite(v) ? std::stod(fmt::format("{}", v)) : double(v);
    }

    //! The value of an option as its schema's type.
    json toJson(const json &schema, float value)
    {
      const std::string type = schema.value("type", "number");
      if(type == "boolean")
        return value != 0.0f;
      if(type == "integer" && isWhole(value))
        return int64_t(value);
      return tidy(value);
    }

    //! The nearest value that is a whole number of steps from the minimum: librealsense refuses others.
    float toStep(float value, const rs2::option_range &r)
    {
      if(!(r.step > 0))
        return value;
      const double steps = std::round((double(value) - double(r.min)) / double(r.step));
      return std::clamp(float(double(r.min) + steps * double(r.step)), r.min, r.max);
    }

    std::string unitOf(rs2_option id, bool color)
    {
      switch(id) {
        case RS2_OPTION_EXPOSURE: return color ? "100us" : "us";
        case RS2_OPTION_AUTO_EXPOSURE_LIMIT: return "us";
        case RS2_OPTION_WHITE_BALANCE: return "K";
        case RS2_OPTION_LASER_POWER: return "mW";
        case RS2_OPTION_DEPTH_UNITS: return "m";
        case RS2_OPTION_STEREO_BASELINE: return "mm";
        case RS2_OPTION_ASIC_TEMPERATURE:
        case RS2_OPTION_PROJECTOR_TEMPERATURE:
        case RS2_OPTION_MOTION_MODULE_TEMPERATURE: return "C";
        default: return {};
      }
    }

    //! When apply() sets an option: presets change other options, so they go first, then modes, then the values the
    //! modes override. HDR is switched on once its sequence is set up.
    int orderOf(rs2_option id)
    {
      switch(id) {
        case RS2_OPTION_VISUAL_PRESET: return -2;
        case RS2_OPTION_ENABLE_AUTO_EXPOSURE:
        case RS2_OPTION_ENABLE_AUTO_WHITE_BALANCE:
        case RS2_OPTION_AUTO_EXPOSURE_PRIORITY:
        case RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE:
        case RS2_OPTION_AUTO_GAIN_LIMIT_TOGGLE:
        case RS2_OPTION_EMITTER_ENABLED:
        case RS2_OPTION_SEQUENCE_SIZE:
        case RS2_OPTION_SEQUENCE_ID: return -1;
        case RS2_OPTION_HDR_ENABLED: return 1;
        default: return 0;
      }
    }

    //! The automatic mode that overrides an option while it's on.
    std::optional<rs2_option> overriddenBy(rs2_option id)
    {
      switch(id) {
        case RS2_OPTION_EXPOSURE:
        case RS2_OPTION_GAIN: return RS2_OPTION_ENABLE_AUTO_EXPOSURE;
        case RS2_OPTION_WHITE_BALANCE: return RS2_OPTION_ENABLE_AUTO_WHITE_BALANCE;
        default: return std::nullopt;
      }
    }

    std::string textOr(const char *text)
    {
      return text != nullptr ? std::string(text) : std::string();
    }

    OptionInfo describeOption(const rs2::sensor &sensor, rs2_option id)
    {
      OptionInfo info;
      info.id = id;
      info.name = textOr(sensor.get_option_name(id));
      info.description = textOr(sensor.get_option_description(id));
      info.range = sensor.get_option_range(id);
      info.readOnly = sensor.is_option_read_only(id);
      // Labels, for options that can only have a few values.
      const auto &r = info.range;
      if(r.step > 0 && isWhole(r.min) && isWhole(r.max) && isWhole(r.step) && (r.max - r.min) / r.step < 64)
        for(float v = r.min; v <= r.max; v += r.step)
          if(const char *label = sensor.get_option_value_description(id, v))
            info.labels.emplace_back(v, label);
      return info;
    }

    std::string sensorName(const rs2::sensor &sensor)
    {
      return sensor.supports(RS2_CAMERA_INFO_NAME) ? std::string(sensor.get_info(RS2_CAMERA_INFO_NAME)) : std::string();
    }

    //! "depth", "color", "motion", or the sensor's own name. Recorded and software sensors may have only the name.
    std::string componentName(const rs2::sensor &sensor)
    {
      const std::string name = sensorName(sensor);
      if(sensor.is<rs2::color_sensor>() || name == "RGB Camera")
        return "color";
      if(sensor.is<rs2::depth_sensor>() || name == "Stereo Module")
        return "depth";
      if(sensor.is<rs2::motion_sensor>() || name == "Motion Module")
        return "motion";
      return toAttributeName(name);
    }
  }// namespace

  nlohmann::json optionSchema(const OptionInfo &option, bool color)
  {
    const auto &r = option.range;
    json f = json::object();
    f["title"] = option.name;
    if(!option.description.empty() && option.description != option.name)
      f["description"] = option.description;
    const bool whole = isWhole(r.min) && isWhole(r.max) && isWhole(r.step) && isWhole(r.def);
    if(option.readOnly) {
      // A measurement or a constant: its range says little, and the value can be outside it or have a fraction.
      f["type"] = "number";
      f["readOnly"] = true;
      f["x-volatile"] = true;
    } else {
      const std::size_t values = whole && r.step > 0 ? std::size_t((r.max - r.min) / r.step) + 1 : 0;
      if(values > 0 && option.labels.size() == values) {
        f["type"] = "integer";
        json choices = json::array();
        for(const auto &[value, label] : option.labels)
          choices.push_back({{"const", int64_t(value)}, {"title", label}});
        f["oneOf"] = std::move(choices);
      } else if(whole && r.min == 0 && r.max == 1) {
        f["type"] = "boolean";
      } else {
        f["type"] = whole ? "integer" : "number";
        f["minimum"] = toJson(f, r.min);
        f["maximum"] = toJson(f, r.max);
        if(r.step > 0)
          f["x-step"] = toJson(f, r.step);
      }
      f["default"] = toJson(f, r.def);
      if(overriddenBy(option.id))
        f["x-volatile"] = true;// The automatic mode changes it
    }
    if(const int order = orderOf(option.id); order != 0)
      f["x-order"] = order;
    if(const auto unit = unitOf(option.id, color); !unit.empty())
      f["x-unit"] = unit;
    return f;
  }

  std::shared_ptr<Attributes> makeSensorAttributes(rs2::sensor sensor)
  {
    auto attributes = std::make_shared<AttributeSet>();
    auto mutex = std::make_shared<std::mutex>();// One option at a time on this sensor
    const bool color = componentName(sensor) == "color";
    std::set<std::string> names;
    for(const rs2_option id : sensor.get_supported_options()) {
      json schema;
      std::string name;
      rs2::option_range range {};
      try {
        const OptionInfo info = describeOption(sensor, id);
        range = info.range;
        schema = optionSchema(info, color);
        name = toAttributeName(info.name);
      } catch(const rs2::error &e) {
        // One that has no plain value (a region of interest), or that this device can't describe now.
        SPDLOG_DEBUG("RealSense {}: option {} left out: {}", sensorName(sensor), rs2_option_to_string(id), e.what());
        continue;
      }
      if(name.empty() || !names.insert(name).second)
        continue;

      auto getter = [sensor, mutex, id, schema, name]() -> json {
        try {
          std::lock_guard lock(*mutex);
          return toJson(schema, sensor.get_option(id));
        } catch(const rs2::error &e) {
          throw AttributeError(AttributeError::Reason::Refused, name, fmt::format("RealSense option '{}' couldn't be read: {}", name, e.what()));
        }
      };
      AttributeSet::SetterT setter;
      if(!schema.value("readOnly", false))
        setter = [sensor, mutex, id, schema, name, range](const json &value) -> json {
          const float raw = toStep(value.is_boolean() ? (value.get<bool>() ? 1.0f : 0.0f) : value.get<float>(), range);
          try {
            std::lock_guard lock(*mutex);
            // With a fractional step, float rounding makes librealsense refuse values that are on one, even the
            // default (depth units of 0.001): don't ask for what's already so.
            if(isWhole(range.step) || toJson(schema, sensor.get_option(id)) != toJson(schema, raw))
              sensor.set_option(id, raw);
            return toJson(schema, sensor.get_option(id));
          } catch(const rs2::error &e) {
            throw AttributeError(AttributeError::Reason::Refused, name,
                                 fmt::format("RealSense option '{}' = {}: the device refused it: {}", name, value.dump(), e.what()));
          }
        };
      AttributeSet::StateT state;
      if(const auto mode = overriddenBy(id); mode && sensor.supports(*mode))
        state = [sensor, mutex, mode = *mode, name]() -> json {
          try {
            std::lock_guard lock(*mutex);
            return {{"active", sensor.get_option(mode) == 0.0f}};
          } catch(const rs2::error &e) {
            throw AttributeError(AttributeError::Reason::Refused, name,
                                 fmt::format("RealSense option '{}': couldn't read {}: {}", name, rs2_option_to_string(mode), e.what()));
          }
        };
      attributes->add(name, schema, std::move(getter), std::move(setter), std::move(state));
    }
    return attributes;
  }

  std::shared_ptr<Attributes> makeDeviceAttributes(const rs2::device &device)
  {
    auto attributes = std::make_shared<AttributeSet>();
    auto identity = [&](const std::string &name, rs2_camera_info field) {
      if(device.supports(field))
        attributes->add(name, {{"type", "string"}, {"readOnly", true}}, [value = std::string(device.get_info(field))]() -> json { return value; });
    };
    identity("name", RS2_CAMERA_INFO_NAME);
    identity("serial", RS2_CAMERA_INFO_SERIAL_NUMBER);
    identity("asic_serial", RS2_CAMERA_INFO_ASIC_SERIAL_NUMBER);
    identity("firmware", RS2_CAMERA_INFO_FIRMWARE_VERSION);
    identity("product_line", RS2_CAMERA_INFO_PRODUCT_LINE);
    identity("product_id", RS2_CAMERA_INFO_PRODUCT_ID);
    identity("usb_type", RS2_CAMERA_INFO_USB_TYPE_DESCRIPTOR);
    identity("physical_port", RS2_CAMERA_INFO_PHYSICAL_PORT);

    std::set<std::string> names;
    for(const rs2::sensor &sensor : device.query_sensors()) {
      const std::string name = componentName(sensor);
      if(name.empty() || !names.insert(name).second) {
        SPDLOG_WARN("RealSense: options of sensor '{}' left out, as another is also '{}'", sensorName(sensor), name);
        continue;
      }
      attributes->addComponent(name, makeSensorAttributes(sensor));
    }
    return attributes;
  }

  std::shared_ptr<Attributes> openDeviceAttributes(const std::string &serial)
  {
    rs2::context context;
    std::string attached;
    for(auto &&device : context.query_devices()) {
      auto info = [&device](rs2_camera_info field) { return device.supports(field) ? std::string(device.get_info(field)) : std::string(); };
      const std::string own = info(RS2_CAMERA_INFO_SERIAL_NUMBER);
      const std::string asic = info(RS2_CAMERA_INFO_ASIC_SERIAL_NUMBER);
      if(serial.empty() || serial == own || serial == asic)
        return makeDeviceAttributes(device);
      attached += fmt::format("\n  {} serial={} (USB serial {})", info(RS2_CAMERA_INFO_NAME), own, asic);
    }
    throw std::runtime_error(fmt::format("RealSense: no device{}. Attached devices:{}", serial.empty() ? std::string() : " with serial " + serial,
                                         attached.empty() ? std::string(" none") : attached));
  }

}// namespace Ravl2::RealSense
