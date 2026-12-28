#pragma once

#include <memory>
#include <string>
#include <vector>
#include <optional>
#include <limits>

#include "Ravl2/Types.hh"
#include "Ravl2/Display/IRenderCommand.hh"

namespace Ravl2::DebugDisplay
{

  //! @brief Show points in a channel's 3D view, each a square pointSize pixels across (URL :PointSize=3; one
  //! pixel by default; a slider in the Controls panel changes it), under a name (URL :Name=, default "points"):
  //! sending more under the same name replaces them, so several clouds can be shown side by side. White unless
  //! coloured, per point or all alike (URL :Color=#RRGGBBAA). With a time each, only those near the timeline's
  //! time are shown (see Timed3D.hh's timedPoints()). Fitting the view (FitView3D) and its settings (SetView3D) are
  //! in SetMesh3D.hh.
  struct SetPointCloud3D : public IRenderCommand {
    std::string channel;                            //!< Target channel name (filled by sink)
    std::string name = "points";                    //!< The view's item to set.
    std::optional<uint32_t> colour;                 //!< All points' colour, IM_COL32 packing; default white.
    float pointSize = 1.0f;                         //!< Pixels across, 1 to 64.
    std::vector<Eigen::Vector3f> positions;         //!< Points in world space
    std::optional<std::vector<uint32_t>> colorsAbgr;//!< Optional per-vertex color (ABGR packed)
    //! A time each (when each point was seen), or none. With times, only the points within timeWindow of the
    //! timeline's current time are drawn (a slider in the Controls panel changes it); in any order.
    std::vector<double> times;
    double timeWindow = std::numeric_limits<double>::infinity();//!< Half the width; infinite shows all.

    SetPointCloud3D() = default;
    explicit SetPointCloud3D(std::string ch) : channel(std::move(ch)) {}

    //! Apply to channel registry: ensure 3D viewport exists and set its points.
    void apply(ChannelRegistry &channels) override;
  };

}// namespace Ravl2::DebugDisplay
