#pragma once

#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <typeindex>
#include "Ravl2/EntryPnt.hh"

namespace Ravl2::DebugDisplay
{

  // Environment variables:
  //   RAVL2_HEADLESS=1           no window or GUI thread (as setHeadless(true))
  //   RAVL2_DISPLAY_VSYNC=1      wait for the monitor's vertical blank when presenting (default off: the display
  //                              paces itself at ~30 fps, and with vsync it stops updating when no monitor shows it)
  //   RAVL2_DISPLAY_SCREENSHOT=f save the window to 'f' (PPM) about 2 seconds after the display starts
  //   RAVL2_DISPLAY_NO_FOCUS=1   open the window without raising it or taking the focus (by default it comes to
  //                              the front, which on macOS also makes the program the active application)

  //! Initialise the display subsystem. Must be called on the main thread, before the display is used.
  //! On macOS, this initialises SDL which must happen on the main thread. It also links the display:// format
  //! into static builds (like initIO()): without a call, ioSave("display://...") may find no format for
  //! the URL and save nothing, RAVL2_MAIN or not.
  void initDisplay();

  //! Optional: disable window/thread creation for tests or headless runs.
  //! When enabled, ensureStarted() will not create an SDL window nor a GUI thread.
  //! Routing and command enqueue remain available, but no frames are rendered.
  //! Prefer `setHeadless` for general use; this alias remains for test code.
  void setHeadlessForTests(bool on) noexcept;

  //! Enable/disable headless mode for the process.
  //! When true, no window or GUI thread will be started. Safe to call anytime
  //! before or after `ensureStarted()`; if called before, startup will be headless.
  void setHeadless(bool on) noexcept;

  //! Query whether headless mode is enabled.
  bool isHeadless() noexcept;

  //! @brief True once the user has closed the display window and the display has shut down. Thread-safe.
  //! Closing the window doesn't end the program: a program that shows frames as it goes (a live camera, say) can
  //! check this, e.g. once a frame, and finish normally (closing its files) when it's true. After the close,
  //! enqueue() and so ioSave("display://...") drop what they're given. Always false when headless.
  [[nodiscard]] bool windowClosed() noexcept;

  //! For tests: mark the window as closed (or not) without one.
  void setWindowClosedForTests(bool closed) noexcept;

  struct ChannelRegistry;
  //! For tests, headless: apply the commands waiting in the queue (as ioSave("display://...") made them) to
  //! 'channels' instead of the display's own. Returns how many were applied.
  size_t applyQueuedForTests(ChannelRegistry &channels);

  struct IRenderCommand;// fwd decl

  //! Initialisation options for the debug display subsystem.
  struct InitOptions {
    int maxFps = 60;         //!< Target max FPS for rendering.
    bool startHidden = false;//!< Start minimized/hidden (if supported).
  };

  //! Ensure the debug display subsystem is started (lazy init).
  //! Thread-safe. Safe to call multiple times.
  void ensureStarted(const InitOptions &opts = {});

  //! @brief Save the next rendered frame of the display window to 'path', as a binary PPM (P6) image.
  //! Thread-safe. Does nothing without a renderer (headless, or the SDL fallback).
  //! Setting the environment variable RAVL2_DISPLAY_SCREENSHOT to a path saves one frame about 2 seconds after
  //! the display starts, for automated checks.
  void requestScreenshot(const std::string &path);

  //! Enqueue a typed render command (command carries its own context, e.g., channel).
  //! Thread-safe.
  //! @param command Shared pointer to a command; may be referenced elsewhere until applied.
  //! @return std::expected<void, std::string> with error message on failure: a null command, or the window has
  //!   been closed (see windowClosed()), when the command is dropped.
  std::expected<void, std::string> enqueue(std::shared_ptr<IRenderCommand> command);

}// namespace Ravl2::DebugDisplay
