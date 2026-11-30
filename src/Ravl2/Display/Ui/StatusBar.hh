#pragma once

#include <unordered_map>
#include <string>
#include <SDL2/SDL.h>

#include "Ravl2/Display/Channel.hh"

namespace Ravl2::DebugDisplay::Ui::StatusBar
{

  //! Build a small status bar window that shows pixel inspector data.
  //! Safe to call each frame; displays channel name, (x,y), raw/disp values
  //! for the pixel under the mouse when hovering an image.
  void build(const std::unordered_map<std::string, SDL_FRect> &lastRects,
             const std::unordered_map<std::string, SDL_FPoint> &imageOrigins,
             ChannelRegistry &channels);

  //! The pixel under the mouse, as the channel windows found it this frame (GUI thread only); empty when the
  //! mouse isn't over an image.
  void setHoverInfo(std::string text);

}// namespace Ravl2::DebugDisplay::Ui::StatusBar
