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
    vp3d.setItem(name, std::move(item));
    vp3d.lastPointCount = positions.size();
    SPDLOG_DEBUG("DebugDisplay: Applied SetPointCloud3D '{}' with {} points on channel '{}'", name, positions.size(), channel);
  }

}// namespace Ravl2::DebugDisplay
