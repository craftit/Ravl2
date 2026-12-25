#include <algorithm>
#include <cmath>
#include <limits>
#include <spdlog/spdlog.h>
#include "Ravl2/Display/SetVolume3D.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/CompositeNode.hh"
#include "Ravl2/Display/Image2DNode.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    //! The two axes across a slice, rows first.
    std::pair<unsigned, unsigned> acrossAxes(unsigned axis)
    {
      return axis == 0 ? std::pair {1u, 2u} : (axis == 1 ? std::pair {0u, 2u} : std::pair {0u, 1u});
    }
  }// namespace

  void showVolumeSlice(ChannelState &ch)
  {
    if(!ch.volume || ch.volume->voxels.range().empty())
      return;
    VolumeSlices &v = *ch.volume;
    const IndexRange<3> &range = v.voxels.range();
    v.axis = std::min(v.axis, 2u);
    v.index = std::clamp(v.index, range[v.axis].min(), range[v.axis].max());
    const auto [rowAxis, colAxis] = acrossAxes(v.axis);
    const int height = range[rowAxis].size();
    const int width = range[colAxis].size();
    std::vector<float> pixels;
    pixels.reserve(size_t(width) * size_t(height));
    Index<3> at;
    at[v.axis] = v.index;
    for(int r : range[rowAxis]) {
      at[rowAxis] = r;
      for(int c : range[colAxis]) {
        at[colAxis] = c;
        pixels.push_back(v.voxels[at]);
      }
    }

    auto &slot = baseContentSlot(ch.sceneContent);
    auto *node = dynamic_cast<Image2DNode<float> *>(slot.get());
    if(node == nullptr) {
      auto made = std::make_unique<Image2DNode<float>>();
      node = made.get();
      slot = std::move(made);
    }
    node->setData(std::move(pixels), width, height);
    node->originRow = range[rowAxis].min();
    node->originCol = range[colAxis].min();
    node->slice = SliceOfVolume {.axis = v.axis, .index = v.index};
    // The whole volume's range unless the channel has been given another.
    NormalizationSettings norm = ch.norm;
    if(norm.policy == NormalizationPolicy::Auto) {
      norm.policy = NormalizationPolicy::Fixed;
      norm.minVal = v.minValue;
      norm.maxVal = v.maxValue;
    }
    node->setNormalization(norm);
  }

  void SetVolume3D::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    ch.viewMode = ViewMode::View2D;
    const bool sameShape = ch.volume && ch.volume->voxels.range() == voxels.range();
    VolumeSlices v;
    v.voxels = std::move(voxels);
    const IndexRange<3> &range = v.voxels.range();
    if(sameShape) {
      v.axis = ch.volume->axis;
      v.index = ch.volume->index;
    } else {
      v.axis = 0;
      v.index = range.empty() ? 0 : (range[0].min() + range[0].max()) / 2;
    }
    if(axis) {
      v.axis = std::min(*axis, 2u);
      if(!index && !range.empty())
        v.index = (range[v.axis].min() + range[v.axis].max()) / 2;
    }
    if(index)
      v.index = *index;
    float lo = std::numeric_limits<float>::infinity();
    float hi = -std::numeric_limits<float>::infinity();
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const float x = v.voxels[i][j][k];
          if(std::isfinite(x)) {
            lo = std::min(lo, x);
            hi = std::max(hi, x);
          }
        }
    if(!(lo < hi)) {// none finite, or all one value
      lo = std::isfinite(lo) ? lo - 0.5f : 0.0f;
      hi = lo + 1.0f;
    }
    v.minValue = lo;
    v.maxValue = hi;
    ch.volume = std::move(v);
    showVolumeSlice(ch);
    SPDLOG_DEBUG("DebugDisplay: volume {} on channel '{}', values {} to {}", range, channel, lo, hi);
  }

  void SetVolumeSlice::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    if(!ch.volume)
      return;
    ch.volume->axis = std::min(axis, 2u);
    ch.volume->index = index;
    showVolumeSlice(ch);
  }
}// namespace Ravl2::DebugDisplay
