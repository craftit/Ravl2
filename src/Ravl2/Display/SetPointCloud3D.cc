#include "Ravl2/Display/SetPointCloud3D.hh"

#include <algorithm>
#include <cmath>
#include <limits>
#include <fmt/format.h>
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
    // Points left out: not finite, or (with times) without one. The rest sorted by time, so those near a time
    // are one run.
    const bool timed = !times.empty() && times.size() == positions.size();
    if(!times.empty() && !timed)
      SPDLOG_WARN("DebugDisplay: points '{}': {} times for {} points; times left out", name, times.size(), positions.size());
    std::vector<size_t> order;
    order.reserve(positions.size());
    size_t notFinite = 0;
    size_t noTime = 0;
    for(size_t i = 0; i < positions.size(); ++i) {
      if(!positions[i].allFinite())
        ++notFinite;
      else if(timed && std::isnan(times[i]))
        ++noTime;
      else
        order.push_back(i);
    }
    if(timed)
      std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
    if(timed || order.size() != positions.size()) {
      Scene3DItem kept = item;
      kept.positions.clear();
      kept.colours.clear();
      for(size_t i : order) {
        kept.positions.push_back(item.positions[i]);
        if(timed)
          kept.times.push_back(times[i]);
        if(!item.colours.empty())
          kept.colours.push_back(item.colours[i]);
      }
      if(timed)
        kept.timeWindow = std::isnan(timeWindow) ? std::numeric_limits<double>::infinity() : std::max(0.0, timeWindow);
      item = std::move(kept);
    }
    item.leftOut = notFinite + noTime;
    if(notFinite > 0 && noTime > 0)
      item.leftOutWhy = fmt::format("{} not finite, {} without a time", notFinite, noTime);
    else
      item.leftOutWhy = notFinite > 0 ? "not finite" : "without a time";
    vp3d.setItem(name, std::move(item));
    vp3d.lastPointCount = positions.size();
    SPDLOG_DEBUG("DebugDisplay: Applied SetPointCloud3D '{}' with {} points on channel '{}'", name, positions.size(), channel);
  }

}// namespace Ravl2::DebugDisplay
