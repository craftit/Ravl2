//
// Capture device URLs and capabilities, independent of the capture backend.
//

#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/AVFoundationCapture.hh"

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
      } else if(key == "timeout") {
        request.device.readTimeout = parseNumber<float>(value, "timeout");
        if(request.device.readTimeout < 0)
          throw std::invalid_argument(fmt::format("Capture URL option 'timeout': '{}' must be 0 (wait forever) or more", value));
      } else {
        // Anything else is a device attribute (a control such as focus_absolute), set when the device opens;
        // an unknown name is refused then, listing what the device has.
        if(key.empty() || eqAt == std::string_view::npos)
          throw std::invalid_argument(fmt::format("Capture URL option '{}' needs a value (key=value)", item));
        request.settings.emplace_back(std::string(item.substr(0, eqAt)), std::string(value));
      }
    }
    return request;
  }

  std::string captureFormatName(std::string_view fourcc)
  {
    static const std::map<std::string, std::string, std::less<>> names = {
      {"MJPG", "mjpeg"}, {"JPEG", "mjpeg"}, {"YUYV", "yuyv422"}, {"UYVY", "uyvy422"}, {"NV12", "nv12"},
      {"YU12", "yuv420p"}, {"H264", "h264"}, {"HEVC", "hevc"}, {"GREY", "gray"}, {"RGB3", "rgb24"},
      {"BGR3", "bgr24"}, {"Z16", "z16"}, {"Y8I", "y8i"}, {"Y12I", "y12i"}, {"Y16", "gray16le"}};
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
    if(useNativeMacCapture())
      return listMacCaptureModes(devicePath);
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
          CaptureMode mode {format, description, width, height, {}, {}};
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
      if(request.frameRate <= 0 || (m.frameRates.empty() && m.frameRateRanges.empty()))
        return true;
      return std::any_of(m.frameRates.begin(), m.frameRates.end(), [&](float r) { return sameRate(r, request.frameRate); })
             || detail::rateRangeFor(m.frameRateRanges, request.frameRate).has_value();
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
      if(!mode.frameRates.empty() || !mode.frameRateRanges.empty()) {
        text += " @ ";
        bool first = true;
        for(float rate : mode.frameRates) {
          text += fmt::format("{}{:g}", first ? "" : ", ", rate);
          first = false;
        }
        for(auto [low, high] : mode.frameRateRanges) {
          text += low == high ? fmt::format("{}{:g}", first ? "" : ", ", low) : fmt::format("{}{:g}-{:g}", first ? "" : ", ", low, high);
          first = false;
        }
        text += " fps";
      }
      if(!mode.description.empty() && mode.description != mode.format)
        text += fmt::format(" ({})", mode.description);
      text += "\n";
    }
    return text;
  }

  namespace
  {
    namespace fs = std::filesystem;

    fs::path canonicalOrSelf(const fs::path &path)
    {
      std::error_code ec;
      auto result = fs::canonical(path, ec);
      return ec ? path : result;
    }

#ifdef __linux__// sysfs readers, used only by the Linux discovery code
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

    //! The USB device directory above a sysfs device path (the first with an idVendor), or empty.
    fs::path usbDeviceDir(const fs::path &start, const std::string &sysRoot)
    {
      std::error_code ec;
      fs::path dir = canonicalOrSelf(start);
      const fs::path root = canonicalOrSelf(sysRoot);
      for(int depth = 0; depth < 8 && !dir.empty() && dir != dir.root_path() && dir.string().rfind(root.string(), 0) == 0; ++depth) {
        if(fs::exists(dir / "idVendor", ec))
          return dir;
        dir = dir.parent_path();
      }
      return {};
    }
#endif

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
      // The USB device above the node's device.
      if(const fs::path dir = usbDeviceDir(sysNode / "device", sysRoot); !dir.empty()) {
        id.vendorId = readAttribute(dir / "idVendor");
        id.productId = readAttribute(dir / "idProduct");
        id.serial = readAttribute(dir / "serial");
        id.product = readAttribute(dir / "product");
        id.usbPort = dir.filename().string();
        id.sysfsPath = dir.string();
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
    // Formats, and from them the role (depth, infrared, ...).
    if(id.capture) {
      for(const auto &mode : listCaptureModes(id.devicePath))
        if(std::find(id.formats.begin(), id.formats.end(), mode.format) == id.formats.end())
          id.formats.push_back(mode.format);
    }
#else
    (void)sysRoot;
    (void)devRoot;
    known = !devicePath.empty();
    id.capture = known;
#endif
    if(!known)
      return std::nullopt;
    id.role = id.capture ? classifyCaptureRole(id.formats, id.vendorId) : CaptureRole::Metadata;
    return id;
  }

  std::vector<CaptureDeviceIdentity> listCaptureDevices(const std::string &sysRoot, const std::string &devRoot)
  {
#ifdef __APPLE__
    return listMacCaptureDevices();// AVFoundation's cameras; there is no sysfs
#endif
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
      if(d.role != CaptureRole::Video)
        text += fmt::format(" role={}", toString(d.role));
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
    // The card name is cut at 31 characters by V4L2; the USB product string has the whole name.
    if(!name.empty() && lowerCase(device.name).find(lowerCase(name)) == std::string::npos
       && lowerCase(device.product).find(lowerCase(name)) == std::string::npos)
      return false;
    if(role && device.role != *role)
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
      } else if(key == "role") {
        const std::string role = lowerCase(value);
        if(role == "video" || role == "color" || role == "colour")
          selector.role = CaptureRole::Video;
        else if(role == "depth")
          selector.role = CaptureRole::Depth;
        else if(role == "infrared" || role == "ir")
          selector.role = CaptureRole::Infrared;
        else
          throw std::invalid_argument(fmt::format("Camera selector 'role={}' should be video, color, depth or infrared", value));
      } else {
        throw std::invalid_argument(fmt::format("Unknown camera selector '{}' (expected serial, usb, port, name or role)", key));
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
    // Several nodes of one physical device (e.g. a RealSense's colour, depth and infrared): ask for a role.
    const bool sameDevice = std::all_of(matches.begin(), matches.end(), [&](const CaptureDeviceIdentity *m) {
      return !m->sysfsPath.empty() && m->sysfsPath == matches.front()->sysfsPath;
    });
    throw std::invalid_argument(fmt::format("{} cameras match the selector; add {} to choose one:\n{}", matches.size(),
                                            sameDevice ? "role=video, role=depth or role=infrared" : "serial= or port=",
                                            describeCaptureDevices(several)));
  }

  std::optional<CaptureDeviceIdentity> captureIdentityForUrl(std::string_view url)
  {
    CaptureRequest request = parseCaptureUrl(url);
    if(!request.selector.empty())
      request.device.devicePath = resolveCaptureDevice(request.selector, listCaptureDevices());
#ifdef __APPLE__
    // macOS: the camera's entry in AVFoundation's list (by index, unique id or name).
    const auto cameras = listMacCaptureDevices();
    const std::string &wanted = request.device.devicePath.empty() ? std::string("0") : request.device.devicePath;
    for(const auto &camera : cameras)
      if(camera.devicePath == wanted || camera.serial == wanted || camera.name == wanted)
        return camera;
    return std::nullopt;
#else
    if(request.device.devicePath.empty())
      request.device.devicePath = "/dev/video0";
    return captureDeviceIdentity(request.device.devicePath);
#endif
  }

  std::string_view toString(CaptureRole role)
  {
    switch(role) {
      case CaptureRole::Video: return "video";
      case CaptureRole::Depth: return "depth";
      case CaptureRole::Infrared: return "infrared";
      case CaptureRole::Metadata: return "metadata";
    }
    return "?";
  }

  CaptureRole classifyCaptureRole(const std::vector<std::string> &formats, std::string_view vendorId)
  {
    auto has = [&](std::string_view f) { return std::find(formats.begin(), formats.end(), f) != formats.end(); };
    if(has("z16"))
      return CaptureRole::Depth;
    // RealSense infrared: interleaved stereo (y8i, y12i), or plain grey on an Intel camera with no colour format.
    if(has("y8i") || has("y12i"))
      return CaptureRole::Infrared;
    if(vendorId == "8086" && has("gray") && !has("yuyv422") && !has("mjpeg"))
      return CaptureRole::Infrared;
    return CaptureRole::Video;
  }

  std::string_view toString(MediaDevicePart::Kind kind)
  {
    switch(kind) {
      case MediaDevicePart::Kind::Video: return "video";
      case MediaDevicePart::Kind::Depth: return "depth";
      case MediaDevicePart::Kind::Infrared: return "infrared";
      case MediaDevicePart::Kind::Metadata: return "metadata";
      case MediaDevicePart::Kind::AudioInput: return "audio input";
    }
    return "?";
  }

  bool looksLikePlaceholderSerial(std::string_view serial)
  {
    if(serial.size() <= 6)// "SN0001", "0001", "123456"
      return true;
    if(std::all_of(serial.begin(), serial.end(), [&](char c) { return c == serial.front(); }))
      return true;// "00000000", "FFFFFFFF"
    bool ascending = true;
    bool descending = true;
    for(size_t i = 1; i < serial.size(); ++i) {
      ascending &= serial[i] == char(serial[i - 1] + 1) || (serial[i - 1] == '9' && serial[i] == '0');
      descending &= serial[i] == char(serial[i - 1] - 1);
    }
    return ascending || descending;// "123456789", "0123456789", "987654321"
  }

  std::vector<MediaDevice> groupMediaDevices(const std::vector<CaptureDeviceIdentity> &videoNodes, const std::vector<AudioInputIdentity> &audioInputs)
  {
    std::vector<MediaDevice> devices;
    // Devices are keyed by their USB sysfs path; anything not on USB is a device of its own.
    auto deviceFor = [&](const std::string &sysfsPath) -> MediaDevice & {
      if(!sysfsPath.empty())
        for(auto &d : devices)
          if(d.sysfsPath == sysfsPath)
            return d;
      MediaDevice d;
      d.sysfsPath = sysfsPath;
      devices.push_back(std::move(d));
      return devices.back();
    };

    for(const auto &id : videoNodes) {
      MediaDevice &device = deviceFor(id.sysfsPath);
      if(device.name.empty())
        device.name = !id.product.empty() ? id.product : !id.name.empty() ? id.name : id.devicePath;
      device.vendorId = id.vendorId;
      device.productId = id.productId;
      device.serial = id.serial;
      device.usbPort = id.usbPort;
      MediaDevicePart part;
      part.node = id.devicePath;
      part.formats = id.formats;
      switch(id.capture ? id.role : CaptureRole::Metadata) {
        case CaptureRole::Video: part.kind = MediaDevicePart::Kind::Video; break;
        case CaptureRole::Depth: part.kind = MediaDevicePart::Kind::Depth; device.depthCamera = true; break;
        case CaptureRole::Infrared: part.kind = MediaDevicePart::Kind::Infrared; break;
        case CaptureRole::Metadata: part.kind = MediaDevicePart::Kind::Metadata; break;
      }
      device.parts.push_back(std::move(part));
    }

    for(const auto &audio : audioInputs) {
      MediaDevice &device = deviceFor(audio.sysfsPath);
      if(device.name.empty()) {
        device.name = audio.name;
        device.vendorId = audio.vendorId;
        device.productId = audio.productId;
        device.serial = audio.serial;
        device.usbPort = audio.usbPort;
      }
      device.parts.push_back(MediaDevicePart {MediaDevicePart::Kind::AudioInput, audio.alsaDevice, {}, {}});
    }

    // How each device is named in a URL, and the URL of each part RAVL2 can open.
    for(auto &device : devices) {
      const bool serialUnique = !device.serial.empty() && std::count_if(devices.begin(), devices.end(), [&](const MediaDevice &other) {
        return other.serial == device.serial;
      }) == 1;
      // A unique, real-looking serial names the unit wherever it's plugged in. Otherwise the USB ids and port
      // (the ids keep a different device later plugged into that port from matching).
      if(serialUnique && !looksLikePlaceholderSerial(device.serial))
        device.selector = "serial=" + device.serial;
      else if(!device.usbPort.empty())
        device.selector = (device.vendorId.empty() ? std::string() : "usb=" + device.vendorId + ":" + device.productId + ",") + "port=" + device.usbPort;
      const auto imageParts = std::count_if(device.parts.begin(), device.parts.end(), [](const MediaDevicePart &p) {
        return p.kind == MediaDevicePart::Kind::Video || p.kind == MediaDevicePart::Kind::Depth || p.kind == MediaDevicePart::Kind::Infrared;
      });
      for(auto &part : device.parts) {
        // Depth (z16) and y8i-only infrared are read natively (V4L2RawCapture); metadata and audio aren't streams yet.
        auto offers = [&](std::string_view f) { return std::find(part.formats.begin(), part.formats.end(), f) != part.formats.end(); };
        const bool openable = part.kind == MediaDevicePart::Kind::Video
                              || (part.kind == MediaDevicePart::Kind::Infrared && (offers("gray") || offers("y8i")))
                              || (part.kind == MediaDevicePart::Kind::Depth && offers("z16"));
        if(!openable)
          continue;
        if(device.selector.empty())
          part.url = "camera://" + part.node;
        else if(imageParts > 1)
          part.url = "camera://" + device.selector + ",role=" + std::string(toString(part.kind));
        else
          part.url = "camera://" + device.selector;
        // An infrared node may also offer other formats (the D455's lists uyvy422); ask for the grey image, or the
        // left image of y8i. Depth is raw Z16 (Array<uint16_t, 2> depth units).
        if(part.kind == MediaDevicePart::Kind::Infrared && part.formats.size() > 1)
          part.url += offers("gray") ? "?format=gray" : "?format=y8i";
        else if(part.kind == MediaDevicePart::Kind::Depth)
          part.url += "?format=z16";
      }
    }
    return devices;
  }

  std::vector<MediaDevice> listMediaDevices([[maybe_unused]] const std::string &sysRoot, [[maybe_unused]] const std::string &devRoot)
  {
    std::vector<CaptureDeviceIdentity> videoNodes;
    std::vector<AudioInputIdentity> audioInputs;
#ifdef __linux__
    std::error_code ec;
    // Every video node (metadata included), in /dev/videoN order.
    const fs::path classDir = fs::path(sysRoot) / "class" / "video4linux";
    std::vector<std::pair<int, std::string>> nodes;
    if(fs::is_directory(classDir, ec))
      for(const auto &entry : fs::directory_iterator(classDir, ec))
        if(const int n = videoNumber(entry.path().filename().string()); n >= 0)
          nodes.emplace_back(n, entry.path().filename().string());
    std::sort(nodes.begin(), nodes.end());
    for(const auto &[n, nodeName] : nodes)
      if(auto id = captureDeviceIdentity((fs::path(devRoot) / nodeName).string(), sysRoot, devRoot))
        videoNodes.push_back(std::move(*id));

    // ALSA cards with a capture PCM.
    const fs::path soundDir = fs::path(sysRoot) / "class" / "sound";
    std::vector<fs::path> cards;
    if(fs::is_directory(soundDir, ec))
      for(const auto &entry : fs::directory_iterator(soundDir, ec))
        if(entry.path().filename().string().rfind("card", 0) == 0)
          cards.push_back(entry.path());
    std::sort(cards.begin(), cards.end());
    for(const auto &card : cards) {
      bool captures = false;
      for(const auto &entry : fs::directory_iterator(card, ec)) {
        const std::string name = entry.path().filename().string();
        if(name.rfind("pcmC", 0) == 0 && name.back() == 'c')
          captures = true;
      }
      if(!captures)
        continue;
      AudioInputIdentity audio;
      const std::string cardId = readAttribute(card / "id");
      audio.alsaDevice = "hw:CARD=" + cardId;
      audio.name = cardId;
      if(const fs::path usb = usbDeviceDir(card / "device", sysRoot); !usb.empty()) {
        audio.vendorId = readAttribute(usb / "idVendor");
        audio.productId = readAttribute(usb / "idProduct");
        audio.serial = readAttribute(usb / "serial");
        audio.usbPort = usb.filename().string();
        audio.sysfsPath = usb.string();
        if(auto product = readAttribute(usb / "product"); !product.empty())
          audio.name = product;
      }
      audioInputs.push_back(std::move(audio));
    }
#endif
    return groupMediaDevices(videoNodes, audioInputs);
  }

  std::string describeMediaDevices(const std::vector<MediaDevice> &devices)
  {
    if(devices.empty())
      return "  (no media devices)\n";
    std::string text;
    for(const auto &d : devices) {
      text += fmt::format("  {}{}", d.name.empty() ? "?" : d.name, d.depthCamera ? " (depth camera)" : "");
      if(!d.vendorId.empty())
        text += fmt::format("  usb={}:{}", d.vendorId, d.productId);
      if(!d.serial.empty())
        text += fmt::format(" serial={}", d.serial);
      if(!d.usbPort.empty())
        text += fmt::format(" port={}", d.usbPort);
      text += "\n";
      for(const auto &p : d.parts) {
        text += fmt::format("    {:<11} {}", toString(p.kind), p.node);
        if(!p.formats.empty()) {
          text += " [";
          for(size_t i = 0; i < p.formats.size(); ++i)
            text += (i ? " " : "") + p.formats[i];
          text += "]";
        }
        if(!p.url.empty())
          text += "  " + p.url;
        text += "\n";
      }
    }
    return text;
  }

}// namespace Ravl2::Video
