//! @file
//! @brief Features drawn over a channel's picture or camera view (CameraView3D.hh), in named layers that can be
//! switched on and off in the Controls panel: points and line segments, fixed, or one set a frame that follows
//! the timeline (Timeline.hh) as an image sequence does (ImageSequence.hh).
//! @code
//! namespace dd = Ravl2::DebugDisplay;
//! dd::imageSequence("picture", times, video);
//! // Each frame's features, read when the time comes near them (on a thread of the layer's own).
//! dd::timedOverlay2D("picture", "corners", times, [&](std::int64_t frame) { return cornersOf(frame); });
//! dd::timedOverlay2D("seen", "corners", times, ...);   // the same pixels on the view from the camera
//! dd::overlay2D("picture", "grid", gridLines, {.colour = 0xff00ff00u});   // fixed: green
//! @endcode
//! Positions are the pixels of the picture shown, as (row, col), Ravl2's order (not OpenCV's (x, y)), with pixel
//! centres at whole numbers, in the image's own coordinates (an image whose range starts at (100, 200) has its
//! first pixel there); on a camera view, the pixels of its CameraIntrinsics (width x height) from (0, 0). Features
//! measured on a picture of another size must be scaled to the one shown first (from 1600 wide to a 960 wide
//! picture: times 0.6); nothing here scales them. They stay on their pixels as the view is zoomed and panned.
//! Colours are IM_COL32 packing (0xAABBGGRR). Calls are thread-safe and return at once.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include "Ravl2/Types.hh"

namespace Ravl2::DebugDisplay
{
  //! A class of features: its name (for the Controls panel's key) and colour.
  struct OverlayClass {
    std::string name;
    uint32_t colour = 0xffffffffu;
  };

  //! @brief One frame's features: points and line segments, (row, col). A colour each, or a class each (an index
  //! into the style's classes), or neither (the style's colour); a colour each wins over a class each.
  struct Features2D {
    std::vector<Point<float, 2>> points;
    std::vector<std::array<Point<float, 2>, 2>> lines;//!< Each segment's two ends.
    std::vector<uint32_t> pointColours = {};           //!< One each, or none.
    std::vector<uint32_t> lineColours = {};
    std::vector<uint16_t> pointClasses = {};           //!< One each, or none.
    std::vector<uint16_t> lineClasses = {};
  };

  //! How a layer is drawn.
  struct OverlayStyle {
    uint32_t colour = 0xff00ffffu;         //!< Yellow.
    float pointSize = 6.0f;                //!< A point's ring, pixels across on screen (at 1080p: scaled with the display's text).
    float lineWidth = 1.5f;                //!< Pixels on screen (at 1080p, as pointSize).
    std::vector<OverlayClass> classes = {};//!< The colours of Features2D's classes; a class past the end gets the colour.
  };

  //! @brief Draw 'features' over a channel's picture or camera view, as the layer 'layer' (replacing a layer of
  //! that name, timed or not). Throws std::invalid_argument if colours or classes aren't one each (or none), or a
  //! position isn't finite.
  void overlay2D(const std::string &channel, const std::string &layer, Features2D features, const OverlayStyle &style = {});

  //! A frame's features, read on demand: none if the frame has none to show.
  using FeatureSource = std::function<std::optional<Features2D>(std::int64_t frame)>;

  //! @brief Draw the features of the frame nearest the timeline's time as the layer 'layer': frame n at times[n],
  //! read by 'source' on a thread of the layer's own, with the last few kept and the next few read ahead, so long
  //! sequences are never all in memory. Times must increase (else std::invalid_argument); a frame's features that
  //! break overlay2D's rules aren't drawn (a warning says why). Replaces a layer of that name. 'source' must be
  //! safe to call on another thread while the program goes on.
  void timedOverlay2D(const std::string &channel, const std::string &layer, std::span<const double> times, FeatureSource source,
                      const OverlayStyle &style = {});

  //! Remove a layer (stopping its reading, if timed).
  void removeOverlay2D(const std::string &channel, const std::string &layer);

  //! @brief Why 'features' can't be drawn ("" if it can): colours or classes not one each, or a position not
  //! finite.
  [[nodiscard]] std::string featuresProblem(const Features2D &features);
}// namespace Ravl2::DebugDisplay
