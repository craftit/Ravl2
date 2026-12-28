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
    viewport3D(ch).setItem(name, std::move(item));
    SPDLOG_DEBUG("DebugDisplay: lines '{}' ({} positions) on channel '{}'", name, n, channel);
  }
}// namespace Ravl2::DebugDisplay
