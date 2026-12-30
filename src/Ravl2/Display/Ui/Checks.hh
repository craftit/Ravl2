#pragma once

#include <atomic>

namespace Ravl2::DebugDisplay
{
  class TimelineState;
}

namespace Ravl2::DebugDisplay::Ui::Checks
{
  //! @brief The Checks window: the timeline's lists of things to look at (timelineChecks()), below the Controls
  //! when tiled; none when there are no lists. A click on an item goes to its first time, again to its next;
  //! each time has a button; Previous and Next go through the lists. GUI thread only.
  void build(TimelineState &timeline, std::atomic_bool &invalidated);
}// namespace Ravl2::DebugDisplay::Ui::Checks
