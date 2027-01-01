#pragma once

#include <optional>
#include <string_view>

namespace Ravl2::DebugDisplay::Ui
{
  //! @brief The size of the display's text and widgets against their size at 1080p, set once when the window opens
  //! (setUiScale()); 1 until then. Fixed pixel sizes in the panes (the Controls' width, timeline rows, how near a
  //! click must be) are multiplied by it. Thread-safe.
  [[nodiscard]] float uiScale();
  void setUiScale(float scale);

  //! @brief The scale for a screen whose usable area is 'usableHeight' tall, in the window system's units (points
  //! on macOS, so a Retina screen is 1): that over 1080, to a quarter, at least 1 and at most 4.
  [[nodiscard]] float scaleForScreen(int usableHeight);

  //! A scale from RAVL2_DISPLAY_SCALE's text ("1.5"): none if it's not a number from 0.5 to 4.
  [[nodiscard]] std::optional<float> parseScale(std::string_view text);

  //! A window size from RAVL2_DISPLAY_SIZE's text ("2560x1440"): none unless two whole numbers from 320 to 16384.
  [[nodiscard]] std::optional<std::pair<int, int>> parseWindowSize(std::string_view text);

  //! @brief The window's size on a screen whose usable area is 'usableW' x 'usableH': 80 % of it, at least
  //! 1280 x 720 where it fits, never more than the area. 1280 x 720 if the area isn't known (zero).
  [[nodiscard]] std::pair<int, int> windowSizeForScreen(int usableW, int usableH);
}// namespace Ravl2::DebugDisplay::Ui
