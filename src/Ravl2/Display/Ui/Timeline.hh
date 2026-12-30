#pragma once

#include <atomic>

namespace Ravl2::DebugDisplay
{
  class TimelineState;
}

namespace Ravl2::DebugDisplay::Ui::Timeline
{
  //! What the Timeline window shows of the time: the stretch on screen (shared by its rows).
  struct View {
    double start = 0.0;
    double end = 0.0;
    bool fit = true;//!< Show the whole range on the next frame.
  };

  //! @brief The Timeline window: a row a plot, all on one time axis, with the cursor at the current time; buttons
  //! to step, play and fit; and a readout of each row at the cursor (values outside their limits in orange).
  //! Dragging the cursor or clicking a row sets the time; the arrow keys step (one sample a press), Home and End
  //! go to the ends, and space plays or pauses, whichever pane has the focus (takesTimelineKeys()). Plays as it's built (by the frame's
  //! time). Nothing is shown while the timeline has no rows. GUI thread only.
  void build(TimelineState &timeline, View &view, float fbw, float fbh, std::atomic_bool &invalidated);

  //! Whether the timeline takes its keys this frame: unless text is typed, a widget is held, a popup is open, or
  //! the Controls (whose sliders and combos use the keys) have the focus.
  [[nodiscard]] bool takesTimelineKeys();
}// namespace Ravl2::DebugDisplay::Ui::Timeline
