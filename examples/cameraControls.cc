// List and set a camera's controls (V4L2, Linux), without streaming from it: like `v4l2-ctl --list-ctrls-menus`
// and `--set-ctrl`, for the cameras camera:// URLs name. With --realsense, a RealSense's sensor options instead
// (through librealsense, on any platform).
//
//   cameraControls --devices
//   cameraControls camera://serial=7FA2D1D5
//   cameraControls "camera://serial=7FA2D1D5?focus_automatic_continuous=0&focus_absolute=38"
//   cameraControls camera://serial=7FA2D1D5 --set auto_exposure=manual --set exposure_time_absolute=300
//   cameraControls camera://serial=7FA2D1D5 --json        (what's in effect, as json, e.g. for a sidecar)
//   cameraControls camera://serial=7FA2D1D5 --reset       (the driver's defaults)
//   cameraControls --realsense                            (the first RealSense)
//   cameraControls --realsense 224223133394 --set depth.enable_auto_exposure=off --set depth.exposure=8500

#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include "Ravl2/EntryPnt.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/V4L2Controls.hh"
#if RAVL2_HAVE_REALSENSE
#include "Ravl2/RealSense/SensorAttributes.hh"
#endif

int RAVL2_MAIN(int argc, char **argv)
{
  CLI::App app {"List and set a camera's controls"};
  std::string url;
  std::vector<std::string> sets;
  bool asJson = false;
  bool reset = false;
  bool devices = false;
  app.add_option("url", url, "Camera: camera://serial=..., camera:///dev/video2, or a device path; query items are set as controls");
  app.add_option("-s,--set", sets, "Set a control, NAME=VALUE (menus take a value or a label, e.g. auto_exposure=manual)");
  app.add_flag("-j,--json", asJson, "Print the values in effect as json, rather than the list");
  app.add_flag("--reset", reset, "Put every control back to the driver's default first");
  app.add_flag("-d,--devices", devices, "List the cameras attached");
#if RAVL2_HAVE_REALSENSE
  std::string realSense;
  auto *realSenseOption = app.add_option("--realsense", realSense, "A RealSense by serial (librealsense's or the USB one), or the first if none is given")->expected(0, 1);
#endif
  spdlog::set_default_logger(spdlog::stderr_color_mt("cameraControls"));// So --json prints only json on stdout
  CLI11_PARSE(app, argc, argv);

  try {
    std::shared_ptr<Ravl2::Attributes> controls;
    std::vector<std::pair<std::string, std::string>> settings;
#if RAVL2_HAVE_REALSENSE
    if(realSenseOption->count() > 0)
      controls = Ravl2::RealSense::openDeviceAttributes(realSense);
#endif
    if(!controls) {
      if(devices || url.empty()) {
        fmt::print("{}", Ravl2::Video::describeMediaDevices(Ravl2::Video::listMediaDevices()));
        return EXIT_SUCCESS;
      }
      if(url.starts_with("camera://"))
        url = url.substr(9);
      auto request = Ravl2::Video::parseCaptureUrl(url);
      if(!request.selector.empty())
        request.device.devicePath = Ravl2::Video::resolveCaptureDevice(request.selector, Ravl2::Video::listCaptureDevices());
      controls = Ravl2::Video::openV4L2Attributes(request.device.devicePath);
      settings = request.settings;
    }
    if(!controls) {
      fmt::print(stderr, "Camera controls are only available on Linux (V4L2).\n");
      return EXIT_FAILURE;
    }

    if(reset)
      controls->reset();
    for(const auto &item : sets) {
      const auto eq = item.find('=');
      if(eq == std::string::npos) {
        fmt::print(stderr, "--set '{}': expected NAME=VALUE\n", item);
        return EXIT_FAILURE;
      }
      settings.emplace_back(item.substr(0, eq), item.substr(eq + 1));
    }
    if(!settings.empty())
      Ravl2::applyAttributeText(*controls, settings);

    if(asJson)
      fmt::print("{}\n", controls->values().dump(2));
    else
      fmt::print("{}", Ravl2::describeAttributes(*controls));
  } catch(const std::exception &e) {
    fmt::print(stderr, "{}\n", e.what());
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
