#include <vector>
#include <cmath>
#include <algorithm>
#include <spdlog/spdlog.h>
#include "Ravl2/Display/SetLines3D.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/Viewport3DNode.hh"

namespace Ravl2::DebugDisplay
{
  void SetLines3D::addSegment(const Eigen::Vector3f &a, const Eigen::Vector3f &b)
  {
    const auto at = uint32_t(positions.size());
    positions.push_back(a);
    positions.push_back(b);
    indices.push_back(at);
    indices.push_back(at + 1);
  }

  void SetLines3D::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    Scene3DItem item;
    item.kind = Scene3DItem::Kind::Lines;
    item.positions = positions;
    item.colour = colour.value_or(0xffffffffu);
    if(coloursAbgr && coloursAbgr->size() == positions.size())
      item.colours = *coloursAbgr;
    const auto n = positions.size();
    if(indices.empty()) {
      // A path through the positions in order.
      for(size_t i = 1; i < n; ++i)
        item.indices.insert(item.indices.end(), {uint32_t(i - 1), uint32_t(i)});
      if(closed && n > 2)
        item.indices.insert(item.indices.end(), {uint32_t(n - 1), 0u});
    } else {
      size_t dropped = 0;
      for(size_t i = 0; i + 1 < indices.size(); i += 2) {
        if(indices[i] < n && indices[i + 1] < n)
          item.indices.insert(item.indices.end(), {indices[i], indices[i + 1]});
        else
          ++dropped;
      }
      item.leftOut = dropped;
      item.leftOutWhy = "segments between positions that aren't there";
      if(dropped > 0 || indices.size() % 2 != 0)
        SPDLOG_WARN("DebugDisplay: lines '{}': {} segments refer to positions there aren't{}; left out", name, dropped, indices.size() % 2 != 0 ? ", and an odd index at the end" : "");
    }
    // Times: the segments sorted by them, so those near a time are one run; those without one left out.
    const size_t given = indices.empty() ? item.indices.size() / 2 : indices.size() / 2;
    if(!times.empty() && (times.size() != given || item.leftOut > 0)) {
      SPDLOG_WARN("DebugDisplay: lines '{}': {} times for {} segments{}; all drawn", name, times.size(), given, item.leftOut > 0 ? " (some left out)" : "");
    } else if(!times.empty()) {
      std::vector<size_t> order;
      for(size_t s = 0; s < times.size(); ++s)
        if(!std::isnan(times[s]))
          order.push_back(s);
      std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
      std::vector<uint32_t> sorted;
      sorted.reserve(2 * order.size());
      for(size_t s : order) {
        sorted.push_back(item.indices[2 * s]);
        sorted.push_back(item.indices[2 * s + 1]);
        item.times.push_back(times[s]);
      }
      item.leftOut = times.size() - order.size();
      item.leftOutWhy = "segments without a time";
      item.indices = std::move(sorted);
      item.timeWindow = timeWindow;
    }
    viewport3D(ch).setItem(name, std::move(item));
    SPDLOG_DEBUG("DebugDisplay: lines '{}' ({} positions) on channel '{}'", name, n, channel);
  }
}// namespace Ravl2::DebugDisplay
