//! @file
//! @brief RealSense sensor options as Attributes.

#include "Ravl2/RealSense/SensorAttributes.hh"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>

#include <fmt/format.h>
#include <librealsense2/rs_advanced_mode.hpp>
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
      const auto found = schema.find("type");
      const std::string type = found != schema.end() && found->is_string() ? found->get<std::string>() : "number";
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

    //! When apply() sets the advanced mode parameters: after the preset, which changes them, and before the options, as
    //! they include some of those (exposure, laser power).
    constexpr int advancedModeOrder = -2;

    //! When apply() sets an option: presets change other options, so they go first, then modes, then the values the
    //! modes override. HDR is switched on once its sequence is set up.
    int orderOf(rs2_option id)
    {
      switch(id) {
        case RS2_OPTION_VISUAL_PRESET: return -3;// advancedModeOrder comes next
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

    //! Options whose stated default isn't how a D455 starts: reset() would turn thermal compensation and error polling
    //! off. Without a default, it leaves them alone.
    bool hasMisleadingDefault(rs2_option id)
    {
      return id == RS2_OPTION_THERMAL_COMPENSATION || id == RS2_OPTION_ERROR_POLLING_ENABLED || id == RS2_OPTION_SEQUENCE_NAME;
    }

    //! Measurements a D455 can only read while streaming. Otherwise they read as null.
    bool onlyWhileStreaming(rs2_option id)
    {
      return id == RS2_OPTION_ASIC_TEMPERATURE || id == RS2_OPTION_PROJECTOR_TEMPERATURE;
    }

    //! An option that decides whether another has any effect: it does while 'mode' is on, or off.
    struct Condition {
      rs2_option mode;
      bool activeWhenOn;
    };

    std::optional<Condition> conditionOf(rs2_option id)
    {
      switch(id) {
        case RS2_OPTION_EXPOSURE:
        case RS2_OPTION_GAIN: return Condition {RS2_OPTION_ENABLE_AUTO_EXPOSURE, false};
        case RS2_OPTION_WHITE_BALANCE: return Condition {RS2_OPTION_ENABLE_AUTO_WHITE_BALANCE, false};
        case RS2_OPTION_AUTO_EXPOSURE_LIMIT: return Condition {RS2_OPTION_AUTO_EXPOSURE_LIMIT_TOGGLE, true};
        case RS2_OPTION_AUTO_GAIN_LIMIT: return Condition {RS2_OPTION_AUTO_GAIN_LIMIT_TOGGLE, true};
        default: return std::nullopt;
      }
    }

    //! Call 'access', again while the device says it's busy. An idle D4xx does for about a third of the reads just
    //! after a set, each taking about a second to fail; waiting first doesn't help much.
    template <typename AccessT>
    auto retryBusy(AccessT &&access)
    {
      constexpr int attempts = 8;
      for(int i = 1;; ++i) {
        try {
          return access();
        } catch(const std::runtime_error &e) {
          if(i == attempts || std::string_view(e.what()).find("busy") == std::string_view::npos)
            throw;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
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
          if(const std::string label = textOr(sensor.get_option_value_description(id, v)); !label.empty())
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

    class LibrealsenseOptions : public SensorOptions
    {
    public:
      LibrealsenseOptions(rs2::sensor sensor, bool d400)
          : mSensor(std::move(sensor)),
            mD400(d400)
      {}

      std::vector<OptionInfo> options() override
      {
        std::vector<OptionInfo> list;
        for(const rs2_option id : mSensor.get_supported_options()) {
          try {
            OptionInfo info = retryBusy([&] { return describeOption(mSensor, id); });
            if(id == RS2_OPTION_VISUAL_PRESET && mD400)
              limitD400Presets(info);
            list.push_back(std::move(info));
          } catch(const rs2::error &e) {
            // One that has no plain value (a region of interest), or that this device can't describe now.
            SPDLOG_DEBUG("RealSense {}: option {} left out: {}", sensorName(mSensor), rs2_option_to_string(id), e.what());
          }
        }
        return list;
      }

      float get(rs2_option id) override { return mSensor.get_option(id); }
      void set(rs2_option id, float value) override { mSensor.set_option(id, value); }

    private:
      rs2::sensor mSensor;
      bool mD400;
    };

    //! The lock for a device, shared by every handle to it in this process.
    std::shared_ptr<std::mutex> lockFor(const std::string &serial)
    {
      static std::mutex mutex;
      static std::map<std::string, std::weak_ptr<std::mutex>> locks;
      if(serial.empty())
        return std::make_shared<std::mutex>();
      std::lock_guard guard(mutex);
      auto lock = locks[serial].lock();
      if(!lock) {
        lock = std::make_shared<std::mutex>();
        locks[serial] = lock;
      }
      return lock;
    }
  }// namespace

  void limitD400Presets(OptionInfo &option)
  {
    option.labels.clear();
    for(int v = int(RS2_RS400_VISUAL_PRESET_CUSTOM); v <= int(RS2_RS400_VISUAL_PRESET_MEDIUM_DENSITY); ++v)
      option.labels.emplace_back(float(v), textOr(rs2_rs400_visual_preset_to_string(rs2_rs400_visual_preset(v))));
    option.range.min = option.labels.front().first;
    option.range.max = option.labels.back().first;
    option.range.step = 1;
    option.range.def = std::clamp(option.range.def, option.range.min, option.range.max);
  }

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
      f["type"] = onlyWhileStreaming(option.id) ? json::array({"number", "null"}) : json("number");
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
      if(!hasMisleadingDefault(option.id))
        f["default"] = toJson(f, r.def);
      if(conditionOf(option.id))
        f["x-volatile"] = true;// The mode changes it
    }
    if(const int order = orderOf(option.id); order != 0)
      f["x-order"] = order;
    if(const auto unit = unitOf(option.id, color); !unit.empty())
      f["x-unit"] = unit;
    return f;
  }

  std::shared_ptr<Attributes> makeSensorAttributes(std::shared_ptr<SensorOptions> options, bool color, std::shared_ptr<std::mutex> lock)
  {
    if(!lock)
      lock = std::make_shared<std::mutex>();
    auto attributes = std::make_shared<AttributeSet>();
    std::vector<OptionInfo> list;
    {
      std::lock_guard guard(*lock);
      list = options->options();
    }
    std::map<rs2_option, std::string> modes;// Names, for messages
    for(const OptionInfo &info : list)
      modes.emplace(info.id, toAttributeName(info.name));

    std::set<std::string> names;
    for(const OptionInfo &info : list) {
      const rs2_option id = info.id;
      const json schema = optionSchema(info, color);
      const std::string name = toAttributeName(info.name);
      if(name.empty() || !names.insert(name).second)
        continue;

      auto getter = [options, lock, id, schema, name]() -> json {
        try {
          std::lock_guard guard(*lock);
          return toJson(schema, retryBusy([&] { return options->get(id); }));
        } catch(const std::runtime_error &e) {
          // A D455 measures these only while streaming: not having one then isn't an error.
          if(onlyWhileStreaming(id) && std::string_view(e.what()).find("doesn't support") != std::string_view::npos)
            return nullptr;
          throw AttributeError(AttributeError::Reason::Refused, name, fmt::format("RealSense option '{}' couldn't be read: {}", name, e.what()));
        }
      };

      // Why the option has no effect now, or nothing if it has. Call with the lock held.
      std::function<std::optional<std::string>()> inactive;
      if(const auto condition = conditionOf(id); condition && modes.contains(condition->mode))
        inactive = [options, condition = *condition, mode = modes.at(condition->mode), name]() -> std::optional<std::string> {
          try {
            const bool on = retryBusy([&] { return options->get(condition.mode); }) != 0.0f;
            if(on == condition.activeWhenOn)
              return std::nullopt;
            return fmt::format("{} is {}", mode, on ? "on" : "off");
          } catch(const std::runtime_error &e) {
            throw AttributeError(AttributeError::Reason::Refused, name, fmt::format("RealSense option '{}': couldn't read {}: {}", name, mode, e.what()));
          }
        };

      AttributeSet::SetterT setter;
      if(!info.readOnly)
        setter = [options, lock, id, schema, name, range = info.range, inactive](const json &value) -> json {
          const float raw = toStep(value.is_boolean() ? (value.get<bool>() ? 1.0f : 0.0f) : value.get<float>(), range);
          std::lock_guard guard(*lock);
          // Checked again with the lock held: another thread may have changed the mode since set() did.
          if(inactive)
            if(const auto why = inactive())
              throw AttributeError(AttributeError::Reason::Inactive, name, fmt::format("RealSense option '{}' is inactive: {}", name, *why));
          auto read = [&] { return toJson(schema, retryBusy([&] { return options->get(id); })); };
          // Don't ask for what's already so. Some options can't be set while streaming (auto_exposure_mode), which would
          // stop apply() of settings that change nothing, and with a fractional step float rounding makes librealsense
          // refuse values that are on one, even the default (depth units of 0.001). A preset is always sent, as what it
          // set may have been changed since.
          if(id != RS2_OPTION_VISUAL_PRESET) {
            try {
              if(json now = read(); now == toJson(schema, raw))
                return now;
            } catch(const std::runtime_error &e) {
              SPDLOG_DEBUG("RealSense option '{}' couldn't be read before setting it: {}", name, e.what());
            }
          }
          try {
            retryBusy([&] { options->set(id, raw); });
          } catch(const std::runtime_error &e) {
            throw AttributeError(AttributeError::Reason::Refused, name,
                                 fmt::format("RealSense option '{}' = {}: the device refused it: {}", name, value.dump(), e.what()));
          }
          try {
            return read();
          } catch(const std::runtime_error &e) {
            SPDLOG_WARN("RealSense option '{}' was set to {}, but couldn't be read back: {}", name, toJson(schema, raw).dump(), e.what());
            return toJson(schema, raw);
          }
        };
      AttributeSet::StateT state;
      if(inactive)
        state = [lock, inactive]() -> json {
          std::lock_guard guard(*lock);
          if(const auto why = inactive())
            return {{"active", false}, {"reason", *why}};
          return {{"active", true}};
        };
      attributes->add(name, schema, std::move(getter), std::move(setter), std::move(state));
    }
    return attributes;
  }

  void addAdvancedMode(AttributeSet &attributes, std::function<std::string()> read, std::function<void(const std::string &)> write, std::shared_ptr<std::mutex> lock)
  {
    const std::string name = "advanced_mode";
    if(!lock)
      lock = std::make_shared<std::mutex>();
    const json schema = {{"type", "object"},
                         {"title", "Advanced Mode Parameters"},
                         {"description", "The stereo matching and other parameters that a visual preset changes, as librealsense's json"},
                         {"x-order", advancedModeOrder},
                         {"x-volatile", true}};// Presets and automatic modes change them
    // Call with the lock held.
    auto readNow = [read = std::move(read)]() { return json::parse(retryBusy(read)); };
    auto getter = [readNow, lock, name]() -> json {
      try {
        std::lock_guard guard(*lock);
        return readNow();
      } catch(const std::exception &e) {
        throw AttributeError(AttributeError::Reason::Refused, name, fmt::format("RealSense advanced mode parameters couldn't be read: {}", e.what()));
      }
    };
    auto setter = [readNow, write = std::move(write), lock, name](const json &value) -> json {
      std::lock_guard guard(*lock);
      try {
        if(json now = readNow(); now == value)
          return now;// Nothing to change: there are many parameters to send
      } catch(const std::exception &e) {
        SPDLOG_DEBUG("RealSense advanced mode parameters couldn't be read before setting them: {}", e.what());
      }
      try {
        retryBusy([&] { write(value.dump()); });
      } catch(const std::exception &e) {
        throw AttributeError(AttributeError::Reason::Refused, name, fmt::format("RealSense advanced mode parameters: the device refused them, and some may have been set: {}", e.what()));
      }
      try {
        return readNow();
      } catch(const std::exception &e) {
        SPDLOG_WARN("RealSense advanced mode parameters were set, but couldn't be read back: {}", e.what());
        return value;
      }
    };
    attributes.add(name, schema, std::move(getter), std::move(setter));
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

    auto info = [&device](rs2_camera_info field) { return device.supports(field) ? std::string(device.get_info(field)) : std::string(); };
    const auto lock = lockFor(info(RS2_CAMERA_INFO_SERIAL_NUMBER));
    const bool d400 = info(RS2_CAMERA_INFO_PRODUCT_LINE) == "D400" || info(RS2_CAMERA_INFO_NAME).find(" D4") != std::string::npos;
    std::set<std::string> names;
    for(const rs2::sensor &sensor : device.query_sensors()) {
      const std::string name = componentName(sensor);
      if(name.empty() || !names.insert(name).second) {
        SPDLOG_WARN("RealSense: options of sensor '{}' left out, as another is also '{}'", sensorName(sensor), name);
        continue;
      }
      attributes->addComponent(name, makeSensorAttributes(std::make_shared<LibrealsenseOptions>(sensor, d400), name == "color", lock));
    }

    // Advanced mode is never switched on or off here, as that restarts the camera.
    try {
      if(!device.is<rs2::playback>() && device.is<rs400::advanced_mode>()) {
        const rs400::advanced_mode advanced(device);
        std::unique_lock guard(*lock);
        const bool enabled = retryBusy([&] { return advanced.is_enabled(); });
        guard.unlock();
        if(enabled)
          addAdvancedMode(*attributes, [advanced] { return advanced.serialize_json(); }, [advanced](const std::string &text) { advanced.load_json(text); }, lock);
      }
    } catch(const rs2::error &e) {
      SPDLOG_WARN("RealSense: advanced mode parameters left out: {}", e.what());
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
