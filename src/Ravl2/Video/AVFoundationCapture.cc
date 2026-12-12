//
// The portable parts of AVFoundationCapture (the capture itself is AVFoundationCapture.mm, macOS only).
//

#include "Ravl2/Video/AVFoundationCapture.hh"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <fmt/format.h>

namespace Ravl2::Video
{
  bool useNativeMacCapture()
  {
#ifdef __APPLE__
    const char *choice = std::getenv("RAVL2_MACOS_CAPTURE");
    return choice == nullptr || std::string_view(choice) != "ffmpeg";
#else
    return false;
#endif
  }

  namespace detail
  {
    std::pair<std::string, std::string> usbIdsFromModelId(std::string_view modelId)
    {
      auto number = [modelId](std::string_view key) -> std::string {
        const auto at = modelId.find(key);
        if(at == std::string_view::npos)
          return {};
        std::size_t pos = at + key.size();
        unsigned value = 0;
        std::size_t digits = 0;
        while(pos < modelId.size() && modelId[pos] >= '0' && modelId[pos] <= '9' && digits < 6) {
          value = value * 10 + unsigned(modelId[pos] - '0');
          ++pos;
          ++digits;
        }
        if(digits == 0 || value > 0xffff)
          return {};
        return fmt::format("{:04x}", value);
      };
      return {number("VendorID_"), number("ProductID_")};
    }

    std::optional<std::array<float, 2>> chromaFractionFromCoreVideo(std::string_view location)
    {
      if(location == "Left")
        return std::array<float, 2> {0.5f, 0.0f};
      if(location == "Center")
        return std::array<float, 2> {0.5f, 0.5f};
      if(location == "TopLeft")
        return std::array<float, 2> {0.0f, 0.0f};
      if(location == "Top")
        return std::array<float, 2> {0.0f, 0.5f};
      if(location == "BottomLeft")
        return std::array<float, 2> {1.0f, 0.0f};
      if(location == "Bottom")
        return std::array<float, 2> {1.0f, 0.5f};
      return std::nullopt;
    }

    std::optional<std::size_t> rateRangeFor(const std::vector<std::pair<float, float>> &ranges, float fps)
    {
      // Cameras report rates such as 29.97 and 15.000015; allow a little either side.
      const float slack = 0.05f * std::max(1.0f, fps / 30.0f);
      for(std::size_t i = 0; i < ranges.size(); ++i)
        if(fps >= ranges[i].first - slack && fps <= ranges[i].second + slack)
          return i;
      return std::nullopt;
    }

    void splitInterleavedChroma(Array<uint8_t, 2> &cb, Array<uint8_t, 2> &cr, const uint8_t *uv, std::size_t stride)
    {
      if(cb.range() != cr.range())
        throw std::invalid_argument("splitInterleavedChroma: Cb and Cr ranges differ");
      const int c0 = cb.range(1).min();
      const auto cols = std::size_t(cb.range(1).size());
      std::size_t row = 0;
      for(int r : cb.range(0)) {
        const uint8_t *src = uv + row * stride;
        uint8_t *dstCb = &cb[r][c0];
        uint8_t *dstCr = &cr[r][c0];
        for(std::size_t c = 0; c < cols; ++c) {
          dstCb[c] = src[2 * c];
          dstCr[c] = src[2 * c + 1];
        }
        ++row;
      }
    }

    void copyRows(Array<uint8_t, 2> &dst, const uint8_t *src, std::size_t stride)
    {
      const int c0 = dst.range(1).min();
      const auto cols = std::size_t(dst.range(1).size());
      std::size_t row = 0;
      for(int r : dst.range(0)) {
        std::memcpy(&dst[r][c0], src + row * stride, cols);
        ++row;
      }
    }
  }// namespace detail

#ifndef __APPLE__
  // The capture itself is macOS only (AVFoundationCapture.mm).
  struct AVFoundationCapture::Impl {
  };

  AVFoundationCapture::AVFoundationCapture(const DeviceParameters &)
  {
    throw std::runtime_error("AVFoundation capture is only available on macOS");
  }

  AVFoundationCapture::~AVFoundationCapture() = default;

  std::shared_ptr<Frame> AVFoundationCapture::next()
  {
    return nullptr;
  }

  const std::type_info &AVFoundationCapture::dataType() const
  {
    return typeid(void);
  }

  int AVFoundationCapture::width() const
  {
    return 0;
  }

  int AVFoundationCapture::height() const
  {
    return 0;
  }

  float AVFoundationCapture::frameRate() const
  {
    return 0;
  }

  std::vector<CaptureDeviceIdentity> listMacCaptureDevices()
  {
    return {};
  }

  std::vector<CaptureMode> listMacCaptureModes(const std::string &)
  {
    return {};
  }
#endif

}// namespace Ravl2::Video
