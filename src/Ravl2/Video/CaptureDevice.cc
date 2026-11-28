//
// Capture device URLs and capabilities, independent of the capture backend.
//

#include "Ravl2/Video/CaptureDevice.hh"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <fmt/format.h>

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
    std::string lowerCase(std::string_view text)
    {
      std::string result(text);
      std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return result;
    }

    template <typename NumberT>
    NumberT parseNumber(std::string_view text, std::string_view key)
    {
      NumberT value {};
      const auto *end = text.data() + text.size();
      auto [ptr, ec] = std::from_chars(text.data(), end, value);
      if(ec != std::errc() || ptr != end)
        throw std::invalid_argument(fmt::format("Capture URL option '{}': '{}' is not a number", key, text));
      return value;
    }

    bool parseFlag(std::string_view text, std::string_view key)
    {
      const std::string value = lowerCase(text);
      if(value == "1" || value == "true" || value == "yes" || value.empty())
        return true;
      if(value == "0" || value == "false" || value == "no")
        return false;
      throw std::invalid_argument(fmt::format("Capture URL option '{}': '{}' is not 0 or 1", key, text));
    }

    bool isIndex(std::string_view text)
    {
      return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
    }

    //! Frame rates are compared to the nearest 0.1 fps (drivers report e.g. 1/30 s as exactly 30, but some
    //! report 29.97 for "30").
    bool sameRate(float a, float b)
    {
      return std::abs(a - b) < 0.05f * std::max(1.0f, b / 30.0f);
    }
  }// namespace

  CaptureRequest parseCaptureUrl(std::string_view url)
  {
    CaptureRequest request;
    const auto queryAt = url.find('?');
    std::string_view device = url.substr(0, queryAt);
    std::string_view query = queryAt == std::string_view::npos ? std::string_view() : url.substr(queryAt + 1);

    if(device.find('=') != std::string_view::npos) {
      request.selector = parseCaptureSelector(device);
    } else if(isIndex(device)) {
      request.fromIndex = true;
#ifdef __linux__
      request.device.devicePath = fmt::format("/dev/video{}", device);
#else
      request.device.devicePath = std::string(device);
#endif
    } else {
      request.device.devicePath = std::string(device);
    }

    while(!query.empty()) {
      const auto ampAt = query.find('&');
      std::string_view item = query.substr(0, ampAt);
      query = ampAt == std::string_view::npos ? std::string_view() : query.substr(ampAt + 1);
      if(item.empty())
        continue;
      const auto eqAt = item.find('=');
      const std::string key = lowerCase(item.substr(0, eqAt));
      std::string_view value = eqAt == std::string_view::npos ? std::string_view() : item.substr(eqAt + 1);
      if(key == "size") {
        const auto xAt = value.find_first_of("xX");
        if(xAt == std::string_view::npos)
          throw std::invalid_argument(fmt::format("Capture URL option 'size': '{}' is not WIDTHxHEIGHT", value));
        request.device.width = parseNumber<int>(value.substr(0, xAt), "size");
        request.device.height = parseNumber<int>(value.substr(xAt + 1), "size");
        if(request.device.width <= 0 || request.device.height <= 0)
          throw std::invalid_argument(fmt::format("Capture URL option 'size': '{}' must be positive", value));
      } else if(key == "fps") {
        request.device.frameRate = parseNumber<float>(value, "fps");
        if(!(request.device.frameRate > 0))
          throw std::invalid_argument(fmt::format("Capture URL option 'fps': '{}' must be positive", value));
      } else if(key == "format") {
        if(value.empty())
          throw std::invalid_argument("Capture URL option 'format' needs a value, e.g. format=mjpeg");
        request.device.pixelFormat = normaliseCaptureFormat(value);
      } else if(key == "latest") {
        request.latestOnly = parseFlag(value, "latest");
      } else {
        throw std::invalid_argument(fmt::format("Unknown capture URL option '{}' (expected size, fps, format or latest)", key));
      }
    }
    return request;
  }

  std::string captureFormatName(std::string_view fourcc)
  {
    static const std::map<std::string, std::string, std::less<>> names = {
      {"MJPG", "mjpeg"}, {"JPEG", "mjpeg"}, {"YUYV", "yuyv422"}, {"UYVY", "uyvy422"}, {"NV12", "nv12"},
      {"YU12", "yuv420p"}, {"H264", "h264"}, {"HEVC", "hevc"}, {"GREY", "gray"}, {"RGB3", "rgb24"},
      {"BGR3", "bgr24"}};
    std::string key(fourcc);
    while(!key.empty() && key.back() == ' ')
      key.pop_back();
    if(auto it = names.find(key); it != names.end())
      return it->second;
    return lowerCase(key);
  }

  std::string normaliseCaptureFormat(std::string_view name)
  {
    const std::string lower = lowerCase(name);
    if(lower == "yuyv" || lower == "yuy2")
      return "yuyv422";
    if(lower == "uyvy")
      return "uyvy422";
    if(lower == "mjpg" || lower == "jpeg" || lower == "motion-jpeg")
      return "mjpeg";
    if(lower == "grey")
      return "gray";
    return lower;
  }

  std::vector<CaptureMode> listCaptureModes([[maybe_unused]] const std::string &devicePath)
  {
    std::vector<CaptureMode> modes;
#ifdef __linux__
    const int fd = ::open(devicePath.c_str(), O_RDONLY | O_NONBLOCK);
    if(fd < 0)
      return modes;
    auto xioctl = [fd](unsigned long request, void *arg) {
      int r;
      do {
        r = ::ioctl(fd, request, arg);
      } while(r < 0 && errno == EINTR);
      return r;
    };
    v4l2_fmtdesc fmtDesc {};
    fmtDesc.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    for(fmtDesc.index = 0; xioctl(VIDIOC_ENUM_FMT, &fmtDesc) == 0; ++fmtDesc.index) {
      const char fourcc[5] = {char(fmtDesc.pixelformat & 0xff), char((fmtDesc.pixelformat >> 8) & 0xff),
                              char((fmtDesc.pixelformat >> 16) & 0xff), char((fmtDesc.pixelformat >> 24) & 0xff), 0};
      const std::string format = captureFormatName(fourcc);
      const std::string description = reinterpret_cast<const char *>(fmtDesc.description);

      v4l2_frmsizeenum size {};
      size.pixel_format = fmtDesc.pixelformat;
      for(size.index = 0; xioctl(VIDIOC_ENUM_FRAMESIZES, &size) == 0; ++size.index) {
        // Stepwise/continuous sizes: report the largest and smallest (most drivers for USB cameras are discrete).
        std::vector<std::pair<int, int>> sizes;
        if(size.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
          sizes.emplace_back(int(size.discrete.width), int(size.discrete.height));
        } else {
          sizes.emplace_back(int(size.stepwise.min_width), int(size.stepwise.min_height));
          sizes.emplace_back(int(size.stepwise.max_width), int(size.stepwise.max_height));
        }
        for(auto [width, height] : sizes) {
          CaptureMode mode {format, description, width, height, {}};
          v4l2_frmivalenum interval {};
          interval.pixel_format = fmtDesc.pixelformat;
          interval.width = unsigned(width);
          interval.height = unsigned(height);
          for(interval.index = 0; xioctl(VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index) {
            if(interval.type == V4L2_FRMIVAL_TYPE_DISCRETE) {
              if(interval.discrete.numerator > 0)
                mode.frameRates.push_back(float(interval.discrete.denominator) / float(interval.discrete.numerator));
            } else {
              // Stepwise: the fastest and slowest rates.
              if(interval.stepwise.min.numerator > 0)
                mode.frameRates.push_back(float(interval.stepwise.min.denominator) / float(interval.stepwise.min.numerator));
              if(interval.stepwise.max.numerator > 0)
                mode.frameRates.push_back(float(interval.stepwise.max.denominator) / float(interval.stepwise.max.numerator));
              break;
            }
          }
          modes.push_back(std::move(mode));
        }
        if(size.type != V4L2_FRMSIZE_TYPE_DISCRETE)
          break;
      }
    }
    ::close(fd);
#endif
    return modes;
  }

  std::optional<std::string> checkCaptureRequest(const std::vector<CaptureMode> &modes, const DeviceParameters &request)
  {
    if(modes.empty())
      return std::nullopt;// Nothing to check against (not V4L2, or the driver won't say): let the backend decide.
    auto formatOk = [&](const CaptureMode &m) { return request.pixelFormat.empty() || m.format == request.pixelFormat; };
    auto sizeOk = [&](const CaptureMode &m) {
      return request.width <= 0 || (m.width == request.width && m.height == request.height);
    };
    auto rateOk = [&](const CaptureMode &m) {
      if(request.frameRate <= 0 || m.frameRates.empty())
        return true;
      return std::any_of(m.frameRates.begin(), m.frameRates.end(), [&](float r) { return sameRate(r, request.frameRate); });
    };
    if(std::any_of(modes.begin(), modes.end(), [&](const CaptureMode &m) { return formatOk(m) && sizeOk(m) && rateOk(m); }))
      return std::nullopt;

    // Name the first setting that can't be met given the ones before it.
    std::string refused;
    if(!std::any_of(modes.begin(), modes.end(), formatOk))
      refused = fmt::format("format={}", request.pixelFormat);
    else if(!std::any_of(modes.begin(), modes.end(), [&](const CaptureMode &m) { return formatOk(m) && sizeOk(m); }))
      refused = request.pixelFormat.empty() ? fmt::format("size={}x{}", request.width, request.height)
                                            : fmt::format("size={}x{} with format={}", request.width, request.height, request.pixelFormat);
    else
      refused = fmt::format("fps={}", request.frameRate)
                + (request.width > 0 ? fmt::format(" at size={}x{}", request.width, request.height) : std::string())
                + (request.pixelFormat.empty() ? std::string() : fmt::format(" with format={}", request.pixelFormat));
    return fmt::format("Capture device '{}' doesn't support {}. It offers:\n{}", request.devicePath, refused, describeCaptureModes(modes));
  }

  std::string describeCaptureModes(const std::vector<CaptureMode> &modes)
  {
    std::string text;
    for(const auto &mode : modes) {
      text += fmt::format("  {} {}x{}", mode.format, mode.width, mode.height);
      if(!mode.frameRates.empty()) {
        text += " @ ";
        for(size_t i = 0; i < mode.frameRates.size(); ++i)
          text += fmt::format("{}{:g}", i == 0 ? "" : ", ", mode.frameRates[i]);
        text += " fps";
      }
      text += "\n";
    }
    return text;
  }

  namespace
  {
    namespace fs = std::filesystem;

    //! First line of a small sysfs attribute file, trimmed; empty if it can't be read.
    std::string readAttribute(const fs::path &path)
    {
      std::ifstream in(path);
      std::string line;
      std::getline(in, line);
      while(!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
        line.pop_back();
      return line;
    }

    fs::path canonicalOrSelf(const fs::path &path)
    {
      std::error_code ec;
      auto result = fs::canonical(path, ec);
      return ec ? path : result;
    }

    //! Number in "videoN", for ordering; -1 if not of that form.
    int videoNumber(const std::string &node)
    {
      if(node.rfind("video", 0) != 0 || node.size() == 5)
        return -1;
      int n = 0;
      for(size_t i = 5; i < node.size(); ++i) {
        if(!std::isdigit(static_cast<unsigned char>(node[i])))
          return -1;
        n = n * 10 + (node[i] - '0');
      }
      return n;
    }
  }// namespace

  std::optional<CaptureDeviceIdentity> captureDeviceIdentity(const std::string &devicePath, const std::string &sysRoot, const std::string &devRoot)
  {
    CaptureDeviceIdentity id;
    const fs::path node = canonicalOrSelf(devicePath);// follows /dev/v4l/by-id/... links
    id.devicePath = node.string();
    bool known = false;
#ifdef __linux__
    const fs::path sysNode = fs::path(sysRoot) / "class" / "video4linux" / node.filename();
    std::error_code ec;
    if(fs::exists(sysNode, ec)) {
      known = true;
      id.name = readAttribute(sysNode / "name");
      // A capture node has index 0; uvcvideo's metadata node for the same camera has index 1.
      id.capture = readAttribute(sysNode / "index") == "0";
      // Walk up from the node's device to the USB device, the first directory with an idVendor.
      fs::path dir = canonicalOrSelf(sysNode / "device");
      const fs::path root = canonicalOrSelf(sysRoot);
      for(int depth = 0; depth < 8 && !dir.empty() && dir != dir.root_path() && dir.string().rfind(root.string(), 0) == 0; ++depth) {
        if(fs::exists(dir / "idVendor", ec)) {
          id.vendorId = readAttribute(dir / "idVendor");
          id.productId = readAttribute(dir / "idProduct");
          id.serial = readAttribute(dir / "serial");
          id.usbPort = dir.filename().string();
          id.sysfsPath = dir.string();
          break;
        }
        dir = dir.parent_path();
      }
    }
    // The driver's own view, if the node can be opened (it can while another process streams from it).
    const int fd = ::open(node.c_str(), O_RDONLY | O_NONBLOCK);
    if(fd >= 0) {
      v4l2_capability cap {};
      if(::ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
        known = true;
        id.name = reinterpret_cast<const char *>(cap.card);
        id.driver = reinterpret_cast<const char *>(cap.driver);
        id.busInfo = reinterpret_cast<const char *>(cap.bus_info);
        const unsigned caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
        id.capture = (caps & (V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_VIDEO_CAPTURE_MPLANE)) != 0;
      }
      ::close(fd);
    }
    // Stable aliases udev made for the node.
    for(const char *kind : {"by-id", "by-path"}) {
      const fs::path dirPath = fs::path(devRoot) / "v4l" / kind;
      if(!fs::is_directory(dirPath, ec))
        continue;
      std::vector<std::string> found;
      for(const auto &entry : fs::directory_iterator(dirPath, ec))
        if(canonicalOrSelf(entry.path()) == node)
          found.push_back(entry.path().string());
      std::sort(found.begin(), found.end());
      id.aliases.insert(id.aliases.end(), found.begin(), found.end());
    }
#else
    (void)sysRoot;
    (void)devRoot;
    known = !devicePath.empty();
    id.capture = known;
#endif
    if(!known)
      return std::nullopt;
    return id;
  }

  std::vector<CaptureDeviceIdentity> listCaptureDevices(const std::string &sysRoot, const std::string &devRoot)
  {
    std::vector<CaptureDeviceIdentity> devices;
    const fs::path classDir = fs::path(sysRoot) / "class" / "video4linux";
    std::error_code ec;
    if(!fs::is_directory(classDir, ec))
      return devices;
    std::vector<std::pair<int, std::string>> nodes;
    for(const auto &entry : fs::directory_iterator(classDir, ec)) {
      const std::string name = entry.path().filename().string();
      if(const int n = videoNumber(name); n >= 0)
        nodes.emplace_back(n, name);
    }
    std::sort(nodes.begin(), nodes.end());
    for(const auto &[n, name] : nodes) {
      auto id = captureDeviceIdentity((fs::path(devRoot) / name).string(), sysRoot, devRoot);
      if(id && id->capture)
        devices.push_back(std::move(*id));
    }
    return devices;
  }

  std::string describeCaptureDevices(const std::vector<CaptureDeviceIdentity> &devices)
  {
    if(devices.empty())
      return "  (no capture devices)\n";
    std::string text;
    for(const auto &d : devices) {
      text += fmt::format("  {}  {}", d.devicePath, d.name.empty() ? "?" : d.name);
      if(!d.vendorId.empty())
        text += fmt::format("  usb={}:{}", d.vendorId, d.productId);
      if(!d.serial.empty())
        text += fmt::format(" serial={}", d.serial);
      if(!d.usbPort.empty())
        text += fmt::format(" port={}", d.usbPort);
      text += "\n";
    }
    return text;
  }

  bool CaptureSelector::matches(const CaptureDeviceIdentity &device) const
  {
    if(!serial.empty() && device.serial != serial)
      return false;
    if(!vendorId.empty() && device.vendorId != vendorId)
      return false;
    if(!productId.empty() && device.productId != productId)
      return false;
    if(!port.empty() && device.usbPort != port)
      return false;
    if(!name.empty() && lowerCase(device.name).find(lowerCase(name)) == std::string::npos)
      return false;
    return true;
  }

  CaptureSelector parseCaptureSelector(std::string_view text)
  {
    CaptureSelector selector;
    auto isHexId = [](std::string_view id) {
      return id.size() == 4 && std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
    };
    while(!text.empty()) {
      const auto commaAt = text.find(',');
      std::string_view item = text.substr(0, commaAt);
      text = commaAt == std::string_view::npos ? std::string_view() : text.substr(commaAt + 1);
      if(item.empty())
        continue;
      const auto eqAt = item.find('=');
      if(eqAt == std::string_view::npos)
        throw std::invalid_argument(fmt::format("Camera selector '{}' should be key=value (serial, usb, port or name)", item));
      const std::string key = lowerCase(item.substr(0, eqAt));
      const std::string_view value = item.substr(eqAt + 1);
      if(value.empty())
        throw std::invalid_argument(fmt::format("Camera selector '{}' needs a value", key));
      if(key == "serial") {
        selector.serial = std::string(value);
      } else if(key == "usb") {
        const auto colonAt = value.find(':');
        const std::string_view vendor = value.substr(0, colonAt);
        const std::string_view product = colonAt == std::string_view::npos ? std::string_view() : value.substr(colonAt + 1);
        if(!isHexId(vendor) || (colonAt != std::string_view::npos && !isHexId(product)))
          throw std::invalid_argument(fmt::format("Camera selector 'usb={}' should be VVVV:PPPP in hex, e.g. usb=046d:0893", value));
        selector.vendorId = lowerCase(vendor);
        selector.productId = lowerCase(product);
      } else if(key == "port") {
        selector.port = std::string(value);
      } else if(key == "name") {
        selector.name = std::string(value);
      } else {
        throw std::invalid_argument(fmt::format("Unknown camera selector '{}' (expected serial, usb, port or name)", key));
      }
    }
    if(selector.empty())
      throw std::invalid_argument("Empty camera selector");
    return selector;
  }

  std::string resolveCaptureDevice(const CaptureSelector &selector, const std::vector<CaptureDeviceIdentity> &devices)
  {
    std::vector<const CaptureDeviceIdentity *> matches;
    for(const auto &d : devices)
      if(selector.matches(d))
        matches.push_back(&d);
    if(matches.size() == 1)
      return matches.front()->devicePath;
    if(matches.empty())
      throw std::invalid_argument(fmt::format("No camera matches the selector. Attached cameras:\n{}", describeCaptureDevices(devices)));
    std::vector<CaptureDeviceIdentity> several;
    for(const auto *m : matches)
      several.push_back(*m);
    throw std::invalid_argument(fmt::format("{} cameras match the selector; add serial= or port= to choose one:\n{}", matches.size(),
                                            describeCaptureDevices(several)));
  }

  std::optional<CaptureDeviceIdentity> captureIdentityForUrl(std::string_view url)
  {
    CaptureRequest request = parseCaptureUrl(url);
    if(!request.selector.empty())
      request.device.devicePath = resolveCaptureDevice(request.selector, listCaptureDevices());
    if(request.device.devicePath.empty())
      request.device.devicePath = "/dev/video0";
    return captureDeviceIdentity(request.device.devicePath);
  }

}// namespace Ravl2::Video
