#include "Ravl2/Display/Ui/Scale.hh"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <string>
#include <utility>

namespace Ravl2::DebugDisplay::Ui
{
  namespace
  {
    std::atomic<float> g_scale {1.0f};
  }

  float uiScale()
  {
    return g_scale.load(std::memory_order_relaxed);
  }

  void setUiScale(float scale)
  {
    g_scale.store(std::clamp(scale, 0.5f, 4.0f), std::memory_order_relaxed);
  }

  float scaleForScreen(int usableHeight)
  {
    if(usableHeight <= 0)
      return 1.0f;
    const float quarters = std::round(4.0f * float(usableHeight) / 1080.0f);
    return std::clamp(quarters / 4.0f, 1.0f, 4.0f);
  }

  std::optional<float> parseScale(std::string_view text)
  {
    // std::from_chars for floats: no locale.
    float v = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if(ec != std::errc() || end != text.data() + text.size() || !(v >= 0.5f && v <= 4.0f))
      return std::nullopt;
    return v;
  }

  std::optional<std::pair<int, int>> parseWindowSize(std::string_view text)
  {
    const auto x = text.find_first_of("xX");
    if(x == std::string_view::npos)
      return std::nullopt;
    const auto whole = [](std::string_view s) -> std::optional<int> {
      int v = 0;
      const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
      if(ec != std::errc() || end != s.data() + s.size() || v < 320 || v > 16384)
        return std::nullopt;
      return v;
    };
    const auto w = whole(text.substr(0, x));
    const auto h = whole(text.substr(x + 1));
    if(!w || !h)
      return std::nullopt;
    return std::pair {*w, *h};
  }

  std::pair<int, int> windowSizeForScreen(int usableW, int usableH)
  {
    if(usableW <= 0 || usableH <= 0)
      return {1280, 720};
    const int w = std::min(usableW, std::max(1280, int(0.8f * float(usableW))));
    const int h = std::min(usableH, std::max(720, int(0.8f * float(usableH))));
    return {w, h};
  }
}// namespace Ravl2::DebugDisplay::Ui
