#include "Ravl2/Display/SetPointCloud3D.hh"

#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/SetMesh3D.hh"

namespace Ravl2::DebugDisplay
{

  void SetPointCloud3D::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    Viewport3DNode &vp3d = viewport3D(ch);
    Scene3DItem item;
    item.kind = Scene3DItem::Kind::Points;
    item.positions = positions;
    if(colorsAbgr && colorsAbgr->size() == positions.size())
      item.colours = *colorsAbgr;
    item.colour = colour.value_or(0xffffffffu);
    item.pointSize = std::isfinite(pointSize) ? std::clamp(pointSize, 1.0f, 64.0f) : 1.0f;
    if(!times.empty()) {
      if(times.size() != positions.size()) {
        SPDLOG_WARN("DebugDisplay: points '{}': {} times for {} points; times left out", name, times.size(), positions.size());
      } else {
        // Sorted by time, so those near a time are one run; points without a time (NaN) are left out.
        std::vector<size_t> order;
        order.reserve(times.size());
        for(size_t i = 0; i < times.size(); ++i)
          if(!std::isnan(times[i]))
            order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
        Scene3DItem sorted = item;
        sorted.positions.clear();
        sorted.colours.clear();
        for(size_t i : order) {
          sorted.positions.push_back(item.positions[i]);
          sorted.times.push_back(times[i]);
          if(!item.colours.empty())
            sorted.colours.push_back(item.colours[i]);
        }
        sorted.timeWindow = std::isnan(timeWindow) ? std::numeric_limits<double>::infinity() : std::max(0.0, timeWindow);
        item = std::move(sorted);
      }
    }
    vp3d.setItem(name, std::move(item));
    vp3d.lastPointCount = positions.size();
    SPDLOG_DEBUG("DebugDisplay: Applied SetPointCloud3D '{}' with {} points on channel '{}'", name, positions.size(), channel);
  }

}// namespace Ravl2::DebugDisplay
