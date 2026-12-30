//! @file
//! @brief Showing line segments (camera paths, outlines) in a channel's 3D view.

#pragma once

#include <limits>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "Ravl2/Types.hh"
#include "Ravl2/Display/IRenderCommand.hh"

namespace Ravl2::DebugDisplay
{
  //! @brief Show line segments in a channel's 3D view, under a name (URL :Name=, default "lines"): sending more
  //! under the same name replaces them. The first thing shown in a view fits the camera to it.
  //! The segments join pairs of positions given by 'indices'; with no indices, a path through the positions in
  //! order (closed back to the first when 'closed'). Pairs referring to positions there aren't are left out.
  //! From a URL, a PolyLine<float, 3> is sent as a path (:Closed=1 closes it, :Color= colours it).
  //! Example, a camera path in red:
  //! @code
  //! ioSave("display://walk:Name=path:Color=#ff0000ff", PolyLine<float, 3>(centres));
  //! @endcode
  struct SetLines3D : public IRenderCommand {
    std::string channel;
    std::string name = "lines";
    std::vector<Eigen::Vector3f> positions;
    std::vector<uint32_t> indices;                   //!< Two to a segment; empty for a path through the positions.
    bool closed = false;                             //!< For a path: join the last position to the first.
    std::optional<uint32_t> colour;                  //!< IM_COL32 packing (URL :Color=#RRGGBBAA); default white.
    std::optional<std::vector<uint32_t>> coloursAbgr;//!< Per position, IM_COL32; ignored unless one each.
    //! A time each segment (when it was seen), or none. With times, only the segments within timeWindow of the
    //! timeline's time are drawn (Timed3D.hh's timedLines()); a NaN time leaves its segment out. Ignored, with a
    //! warning, unless one each.
    std::vector<double> times;
    double timeWindow = std::numeric_limits<double>::infinity();//!< Half the width; infinite shows all.

    SetLines3D() = default;
    explicit SetLines3D(std::string ch) : channel(std::move(ch)) {}

    //! Add a segment from 'a' to 'b' (as two new positions).
    void addSegment(const Eigen::Vector3f &a, const Eigen::Vector3f &b);

    void apply(ChannelRegistry &channels) override;
  };
}// namespace Ravl2::DebugDisplay
