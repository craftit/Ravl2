#pragma once

#include <string>

namespace Ravl2::DebugDisplay::Ui
{
  //! What a window is, for where the tiled layout puts it.
  enum class DockedKind { Channel, Timeline };

  //! @brief The dock space over the whole display window, and its tiled layout: Controls on the left, the
  //! Timeline along the bottom, and the channels' windows tiled in the rest (each split along its longer side).
  //! Docked windows have no title bar (a small triangle in a corner brings it back, to pull a window out).
  //! When tiling is on, the layout is made again whenever a new window appears (and when asked, retile());
  //! otherwise windows stay where the user puts them. Call once a frame, before the windows. GUI thread only.
  void buildDockspace();

  //! Note a window before it's begun, each frame; a new one is tiled in on the next frame.
  void noteWindow(const std::string &name, DockedKind kind);

  //! Tile the windows (the default), or leave them where the user puts them.
  void setTiling(bool on);
  [[nodiscard]] bool tiling();

  //! Make the tiled layout again on the next frame, whatever the user has moved.
  void retile();
}// namespace Ravl2::DebugDisplay::Ui
