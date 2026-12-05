// List and set a camera's controls (V4L2, Linux), without streaming from it: like `v4l2-ctl --list-ctrls-menus`
// and `--set-ctrl`, for the cameras camera:// URLs name.
//
//   cameraControls --devices
//   cameraControls camera://serial=7FA2D1D5
//   cameraControls "camera://serial=7FA2D1D5?focus_automatic_continuous=0&focus_absolute=38"
//   cameraControls camera://serial=7FA2D1D5 --set auto_exposure=manual --set exposure_time_absolute=300
//   cameraControls camera://serial=7FA2D1D5 --json        (what's in effect, as json, e.g. for a sidecar)
//   cameraControls camera://serial=7FA2D1D5 --reset       (the driver's defaults)

#include <cstdlib>
#include <string>
#include <vector>

#include <CLI/CLI.hpp>
#include <fmt/format.h>

#include "Ravl2/EntryPnt.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/V4L2Controls.hh"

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
  CLI11_PARSE(app, argc, argv);

  try {
    if(devices || url.empty()) {
      fmt::print("{}", Ravl2::Video::describeMediaDevices(Ravl2::Video::listMediaDevices()));
      return EXIT_SUCCESS;
    }
    if(url.starts_with("camera://"))
      url = url.substr(9);
    auto request = Ravl2::Video::parseCaptureUrl(url);
    if(!request.selector.empty())
      request.device.devicePath = Ravl2::Video::resolveCaptureDevice(request.selector, Ravl2::Video::listCaptureDevices());
    auto controls = Ravl2::Video::openV4L2Attributes(request.device.devicePath);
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
      request.settings.emplace_back(item.substr(0, eq), item.substr(eq + 1));
    }
    if(!request.settings.empty())
      Ravl2::applyAttributeText(*controls, request.settings);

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
