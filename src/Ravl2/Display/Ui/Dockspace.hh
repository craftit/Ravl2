#pragma once

#include <string>

namespace Ravl2::DebugDisplay::Ui
{
  //! What a window is, for where the tiled layout puts it.
  enum class DockedKind {
    Channel,   //!< Anything else: a 3D view, plots.
    Picture,   //!< An image: a known shape (width over height).
    CameraView,//!< A view from a camera (CameraView3D.hh): a known shape; placed after the pictures.
    Timeline   //!< The timeline, along the bottom.
  };

  //! @brief The dock space over the whole display window, and its tiled layout: Controls on the left, the
  //! Timeline along the bottom (as tall as its rows need, up to 42 % of the height), and the channels' windows in
  //! the rest. Pictures and camera views (pictures first, each in the order it appeared) are stacked in a column
  //! as wide as lets them fill its height (a quarter to 60 % of the width), the same width each, so one can be
  //! compared with another by eye; the other windows are tiled beside them, each split along its longer side.
  //! With only pictures, they're stacked in a column or set in a row, whichever shows them larger.
  //! Docked windows have no title bar (a small triangle in a corner brings it back, to pull a window out).
  //! When tiling is on, the layout is made again whenever a new window appears (and when asked, retile());
  //! otherwise windows stay where the user puts them. Call once a frame, before the windows. GUI thread only.
  void buildDockspace();

  //! @brief Note a window before it's begun, each frame; a new one is tiled in on the next frame, as is one whose
  //! kind or shape changes. 'aspect' is a picture's or camera view's width over height (0 if not known yet);
  //! 'height' the Timeline's wanted height in pixels (0 for the default share).
  void noteWindow(const std::string &name, DockedKind kind, float aspect = 0.0f, float height = 0.0f);

  //! Tile the windows (the default), or leave them where the user puts them.
  void setTiling(bool on);
  [[nodiscard]] bool tiling();

  //! Make the tiled layout again on the next frame, whatever the user has moved.
  void retile();

  //! Note whether the Checks window is shown, each frame: it's tiled below the Controls while it is.
  void showChecks(bool shown);

  //! Forget the windows noted, as at the start (for tests); the layout is made again from those noted next.
  void forgetWindows();
}// namespace Ravl2::DebugDisplay::Ui
