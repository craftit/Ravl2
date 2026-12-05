//! @file
//! @brief V4L2 controls as Attributes.

#include "Ravl2/Video/V4L2Controls.hh"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <system_error>

#include <fmt/format.h>

#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/CaptureDevice.hh"

#ifdef __linux__
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace Ravl2::Video
{
  namespace
  {
    using json = nlohmann::json;

    // V4L2's values, kept here so the attribute mapping builds (and is tested) on any platform.
    constexpr uint32_t ctrlTypeInteger = 1;
    constexpr uint32_t ctrlTypeBoolean = 2;
    constexpr uint32_t ctrlTypeMenu = 3;
    constexpr uint32_t ctrlTypeButton = 4;
    constexpr uint32_t ctrlTypeInteger64 = 5;
    constexpr uint32_t ctrlTypeIntegerMenu = 9;

    constexpr uint32_t flagDisabled = 0x0001;
    constexpr uint32_t flagGrabbed = 0x0002;
    constexpr uint32_t flagReadOnly = 0x0004;
    constexpr uint32_t flagInactive = 0x0010;
    constexpr uint32_t flagWriteOnly = 0x0040;
    constexpr uint32_t flagVolatile = 0x0080;

    constexpr uint32_t cidBase = 0x00980900;
    constexpr uint32_t cidCameraBase = 0x009a0900;
    constexpr uint32_t cidAutoWhiteBalance = cidBase + 12;
    constexpr uint32_t cidAutoGain = cidBase + 18;
    constexpr uint32_t cidHueAuto = cidBase + 25;
    constexpr uint32_t cidWhiteBalanceTemperature = cidBase + 26;
    constexpr uint32_t cidAutoBrightness = cidBase + 32;
    constexpr uint32_t cidExposureAuto = cidCameraBase + 1;
    constexpr uint32_t cidExposureAbsolute = cidCameraBase + 2;
    constexpr uint32_t cidExposureAutoPriority = cidCameraBase + 3;
    constexpr uint32_t cidPanAbsolute = cidCameraBase + 8;
    constexpr uint32_t cidTiltAbsolute = cidCameraBase + 9;
    constexpr uint32_t cidFocusAuto = cidCameraBase + 12;

#ifdef __linux__
    static_assert(ctrlTypeInteger == V4L2_CTRL_TYPE_INTEGER && ctrlTypeBoolean == V4L2_CTRL_TYPE_BOOLEAN
                  && ctrlTypeMenu == V4L2_CTRL_TYPE_MENU && ctrlTypeButton == V4L2_CTRL_TYPE_BUTTON
                  && ctrlTypeInteger64 == V4L2_CTRL_TYPE_INTEGER64 && ctrlTypeIntegerMenu == V4L2_CTRL_TYPE_INTEGER_MENU);
    static_assert(flagDisabled == V4L2_CTRL_FLAG_DISABLED && flagGrabbed == V4L2_CTRL_FLAG_GRABBED
                  && flagReadOnly == V4L2_CTRL_FLAG_READ_ONLY && flagInactive == V4L2_CTRL_FLAG_INACTIVE
                  && flagWriteOnly == V4L2_CTRL_FLAG_WRITE_ONLY && flagVolatile == V4L2_CTRL_FLAG_VOLATILE);
    static_assert(cidAutoWhiteBalance == V4L2_CID_AUTO_WHITE_BALANCE && cidAutoGain == V4L2_CID_AUTOGAIN
                  && cidHueAuto == V4L2_CID_HUE_AUTO && cidWhiteBalanceTemperature == V4L2_CID_WHITE_BALANCE_TEMPERATURE
                  && cidAutoBrightness == V4L2_CID_AUTOBRIGHTNESS && cidExposureAuto == V4L2_CID_EXPOSURE_AUTO
                  && cidExposureAbsolute == V4L2_CID_EXPOSURE_ABSOLUTE && cidExposureAutoPriority == V4L2_CID_EXPOSURE_AUTO_PRIORITY
                  && cidPanAbsolute == V4L2_CID_PAN_ABSOLUTE && cidTiltAbsolute == V4L2_CID_TILT_ABSOLUTE
                  && cidFocusAuto == V4L2_CID_FOCUS_AUTO);
#endif

    bool supportedType(uint32_t type)
    {
      return type == ctrlTypeInteger || type == ctrlTypeBoolean || type == ctrlTypeMenu || type == ctrlTypeButton
             || type == ctrlTypeInteger64 || type == ctrlTypeIntegerMenu;
    }

    //! Modes that make other controls inactive (or change what they do): set first.
    bool isAutoMode(const V4L2ControlInfo &c)
    {
      switch(c.id) {
        case cidAutoWhiteBalance:
        case cidAutoGain:
        case cidHueAuto:
        case cidAutoBrightness:
        case cidExposureAuto:
        case cidExposureAutoPriority:
        case cidFocusAuto:
          return true;
        default:
          break;
      }
      // Driver-specific controls: go by the name.
      const std::string name = toAttributeName(c.name);
      return name.starts_with("auto_") || name.find("_auto") != std::string::npos || name.find("automatic") != std::string::npos;
    }

    std::string unitOf(uint32_t id)
    {
      switch(id) {
        case cidExposureAbsolute: return "100us";
        case cidWhiteBalanceTemperature: return "K";
        case cidPanAbsolute:
        case cidTiltAbsolute: return "arcsec";
        default: return {};
      }
    }

    json fragmentFor(const V4L2ControlInfo &c)
    {
      json f = json::object();
      f["title"] = c.name;
      f["x-v4l2-id"] = fmt::format("0x{:08x}", c.id);
      switch(c.type) {
        case ctrlTypeBoolean:
          f["type"] = "boolean";
          f["default"] = c.defaultValue != 0;
          break;
        case ctrlTypeButton:
          // An action (e.g. "Focus, Auto" one-shot): set true to trigger.
          f["type"] = "boolean";
          f["writeOnly"] = true;
          f["description"] = "An action: set true to trigger it";
          break;
        case ctrlTypeMenu:
        case ctrlTypeIntegerMenu: {
          f["type"] = "integer";
          f["default"] = c.defaultValue;
          json choices = json::array();
          for(const auto &[index, label] : c.menu)
            choices.push_back({{"const", index}, {"title", label}});
          f["oneOf"] = std::move(choices);
          break;
        }
        default:
          f["type"] = "integer";
          f["minimum"] = c.minimum;
          f["maximum"] = c.maximum;
          f["x-step"] = c.step;
          f["default"] = c.defaultValue;
          break;
      }
      if(c.flags & flagReadOnly)
        f["readOnly"] = true;
      if(c.flags & flagWriteOnly)
        f["writeOnly"] = true;
      if(c.flags & flagVolatile)
        f["x-volatile"] = true;
      if(isAutoMode(c))
        f["x-order"] = -1;
      if(auto unit = unitOf(c.id); !unit.empty())
        f["x-unit"] = unit;
      return f;
    }

    std::string errnoText(const std::system_error &e)
    {
      return e.code().message();
    }

    class V4L2Attributes : public Attributes
    {
    public:
      V4L2Attributes(std::shared_ptr<V4L2ControlDevice> device, json identity)
          : mDevice(std::move(device)),
            mIdentity(std::move(identity))
      {}

      [[nodiscard]] json schema() const override
      {
        json props = json::object();
        for(auto it = mIdentity.begin(); it != mIdentity.end(); ++it)
          props[it.key()] = {{"type", "string"}, {"readOnly", true}};
        for(const auto &[name, c] : controls())
          props[name] = fragmentFor(c);
        return {{"type", "object"}, {"properties", std::move(props)}};
      }

      [[nodiscard]] json get(std::string_view name) const override
      {
        if(auto it = mIdentity.find(name); it != mIdentity.end())
          return *it;
        const V4L2ControlInfo c = find(name);
        if(c.flags & flagWriteOnly || c.type == ctrlTypeButton)
          throw AttributeError(AttributeError::Reason::Refused, std::string(name), fmt::format("Control '{}' can't be read (write-only)", name));
        int64_t value = 0;
        try {
          std::lock_guard lock(mMutex);
          value = mDevice->get(c);
        } catch(const std::system_error &e) {
          throw AttributeError(AttributeError::Reason::Refused, std::string(name), fmt::format("Control '{}' couldn't be read: {}", name, errnoText(e)));
        }
        return toJson(c, value);
      }

      json set(std::string_view name, const json &value) override
      {
        if(mIdentity.contains(name))
          throw AttributeError(AttributeError::Reason::ReadOnly, std::string(name), fmt::format("Attribute '{}' is read-only", name));
        const V4L2ControlInfo c = find(name);
        const json fragment = fragmentFor(c);
        if(c.flags & flagReadOnly)
          throw AttributeError(AttributeError::Reason::ReadOnly, std::string(name), fmt::format("Control '{}' is read-only", name));
        if(auto why = validateAttributeValue(fragment, value))
          throw AttributeError(AttributeError::Reason::Invalid, std::string(name), fmt::format("Control '{}': {}", name, *why));
        if(c.flags & flagInactive)
          throw AttributeError(AttributeError::Reason::Inactive, std::string(name),
                               fmt::format("Control '{}' is inactive: an automatic mode is overriding it; turn that off first", name));
        if(c.type == ctrlTypeButton && !value.get<bool>())
          return value;// Nothing to trigger.
        const int64_t raw = value.is_boolean() ? (value.get<bool>() ? 1 : 0) : value.get<int64_t>();
        json effective;
        try {
          std::lock_guard lock(mMutex);
          mDevice->set(c, raw);
          effective = (c.flags & flagWriteOnly || c.type == ctrlTypeButton) ? value : toJson(c, mDevice->get(c));
        } catch(const std::system_error &e) {
          const int err = e.code().value();
          const auto reason = err == EACCES ? AttributeError::Reason::Inactive
                              : (err == ERANGE || err == EINVAL) ? AttributeError::Reason::Invalid
                                                                 : AttributeError::Reason::Refused;
          throw AttributeError(reason, std::string(name), fmt::format("Control '{}' = {}: the device refused it: {}", name, value.dump(), errnoText(e)));
        }
        notifyChange(name, effective);
        return effective;
      }

      [[nodiscard]] json state(std::string_view name) const override
      {
        if(mIdentity.contains(name))
          return {{"active", true}};
        const V4L2ControlInfo c = find(name);
        json s = {{"active", (c.flags & flagInactive) == 0}};
        if(c.flags & flagGrabbed)
          s["busy"] = true;
        return s;
      }

    private:
      static json toJson(const V4L2ControlInfo &c, int64_t value)
      {
        if(c.type == ctrlTypeBoolean)
          return value != 0;
        return value;
      }

      //! The controls by name, with their current flags.
      [[nodiscard]] std::map<std::string, V4L2ControlInfo, std::less<>> controls() const
      {
        std::vector<V4L2ControlInfo> list;
        {
          std::lock_guard lock(mMutex);
          list = mDevice->controls();
        }
        std::map<std::string, V4L2ControlInfo, std::less<>> byName;
        for(auto &c : list) {
          if((c.flags & flagDisabled) || !supportedType(c.type))
            continue;
          std::string name = toAttributeName(c.name);
          if(name.empty() || byName.contains(name) || mIdentity.contains(name))
            name = fmt::format("{}_{:08x}", name.empty() ? "control" : name, c.id);
          byName.emplace(std::move(name), std::move(c));
        }
        return byName;
      }

      [[nodiscard]] V4L2ControlInfo find(std::string_view name) const
      {
        auto all = controls();
        if(auto it = all.find(name); it != all.end())
          return it->second;
        std::string names;
        for(auto it = mIdentity.begin(); it != mIdentity.end(); ++it)
          names += (names.empty() ? "" : ", ") + it.key();
        for(const auto &[n, c] : all)
          names += (names.empty() ? "" : ", ") + n;
        throw AttributeError(AttributeError::Reason::Unknown, std::string(name), fmt::format("No control or attribute '{}'. The device has: {}", name, names));
      }

      std::shared_ptr<V4L2ControlDevice> mDevice;
      json mIdentity;
      mutable std::mutex mMutex;
    };

#ifdef __linux__
    int xioctl(int fd, unsigned long request, void *arg)
    {
      int r = 0;
      do {
        r = ::ioctl(fd, request, arg);
      } while(r == -1 && errno == EINTR);
      return r;
    }

    class LinuxV4L2ControlDevice : public V4L2ControlDevice
    {
    public:
      explicit LinuxV4L2ControlDevice(const std::string &path)
          : mPath(path)
      {
        mFd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if(mFd < 0)
          throw std::system_error(errno, std::generic_category(), fmt::format("Can't open '{}' for its controls", path));
      }

      ~LinuxV4L2ControlDevice() override
      {
        if(mFd >= 0)
          ::close(mFd);
      }

      LinuxV4L2ControlDevice(const LinuxV4L2ControlDevice &) = delete;
      LinuxV4L2ControlDevice &operator=(const LinuxV4L2ControlDevice &) = delete;

      std::vector<V4L2ControlInfo> controls() override
      {
        std::vector<V4L2ControlInfo> out;
        v4l2_query_ext_ctrl q {};
        q.id = V4L2_CTRL_FLAG_NEXT_CTRL;
        while(xioctl(mFd, VIDIOC_QUERY_EXT_CTRL, &q) == 0) {
          V4L2ControlInfo c;
          c.id = q.id;
          c.type = q.type;
          c.name = std::string(q.name, strnlen(q.name, sizeof(q.name)));
          c.minimum = q.minimum;
          c.maximum = q.maximum;
          c.step = q.step;
          c.defaultValue = q.default_value;
          c.flags = q.flags;
          if(q.type == V4L2_CTRL_TYPE_MENU || q.type == V4L2_CTRL_TYPE_INTEGER_MENU) {
            for(int64_t i = q.minimum; i <= q.maximum; ++i) {
              v4l2_querymenu m {};
              m.id = q.id;
              m.index = uint32_t(i);
              if(xioctl(mFd, VIDIOC_QUERYMENU, &m) != 0)
                continue;// Indices the driver doesn't offer
              if(q.type == V4L2_CTRL_TYPE_MENU)
                c.menu.emplace_back(i, std::string(reinterpret_cast<const char *>(m.name), strnlen(reinterpret_cast<const char *>(m.name), sizeof(m.name))));
              else
                c.menu.emplace_back(i, std::to_string(m.value));
            }
          }
          out.push_back(std::move(c));
          q.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
        }
        return out;
      }

      int64_t get(const V4L2ControlInfo &control) override
      {
        v4l2_ext_control ctrl {};
        ctrl.id = control.id;
        v4l2_ext_controls ctrls {};
        ctrls.which = V4L2_CTRL_WHICH_CUR_VAL;
        ctrls.count = 1;
        ctrls.controls = &ctrl;
        if(xioctl(mFd, VIDIOC_G_EXT_CTRLS, &ctrls) != 0)
          throw std::system_error(errno, std::generic_category(), fmt::format("{}: VIDIOC_G_EXT_CTRLS '{}'", mPath, control.name));
        return control.type == V4L2_CTRL_TYPE_INTEGER64 ? ctrl.value64 : ctrl.value;
      }

      void set(const V4L2ControlInfo &control, int64_t value) override
      {
        v4l2_ext_control ctrl {};
        ctrl.id = control.id;
        if(control.type == V4L2_CTRL_TYPE_INTEGER64)
          ctrl.value64 = value;
        else
          ctrl.value = int32_t(value);
        v4l2_ext_controls ctrls {};
        ctrls.which = V4L2_CTRL_WHICH_CUR_VAL;
        ctrls.count = 1;
        ctrls.controls = &ctrl;
        if(xioctl(mFd, VIDIOC_S_EXT_CTRLS, &ctrls) != 0)
          throw std::system_error(errno, std::generic_category(), fmt::format("{}: VIDIOC_S_EXT_CTRLS '{}'", mPath, control.name));
      }

    private:
      std::string mPath;
      int mFd = -1;
    };
#endif
  }// namespace

  std::shared_ptr<V4L2ControlDevice> openV4L2ControlDevice([[maybe_unused]] const std::string &devicePath)
  {
#ifdef __linux__
    return std::make_shared<LinuxV4L2ControlDevice>(devicePath);
#else
    throw std::runtime_error("V4L2 device controls are only available on Linux");
#endif
  }

  std::shared_ptr<Attributes> makeV4L2Attributes(std::shared_ptr<V4L2ControlDevice> device, const nlohmann::json &identity)
  {
    return std::make_shared<V4L2Attributes>(std::move(device), identity.is_object() ? identity : json::object());
  }

  std::shared_ptr<Attributes> openV4L2Attributes([[maybe_unused]] const std::string &devicePath)
  {
#ifdef __linux__
    auto device = openV4L2ControlDevice(devicePath);
    json identity = json::object();
    if(auto id = captureDeviceIdentity(devicePath)) {
      auto put = [&](const char *key, const std::string &value) {
        if(!value.empty())
          identity[key] = value;
      };
      put("device_path", id->devicePath);
      put("driver", id->driver);
      put("card", id->name);
      put("product", id->product);
      put("bus_info", id->busInfo);
      put("serial", id->serial);
      if(!id->vendorId.empty())
        put("usb_id", id->vendorId + ":" + id->productId);
      put("usb_port", id->usbPort);
    }
    return makeV4L2Attributes(std::move(device), identity);
#else
    return nullptr;
#endif
  }

}// namespace Ravl2::Video
