#pragma once

#include <cstring>
#include <memory>
#include <type_traits>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Index.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Display/Image2DNode.hh"
#include "Ravl2/Display/CompositeNode.hh"
#include "Ravl2/Display/Channel.hh"

namespace Ravl2::DebugDisplay
{

  //! Templated render command to set/update the base 2D image for a channel.
  //! Each template instantiation handles a specific pixel type (uint8_t, float, PixelRGB8, etc.)
  template <typename PixelT>
  struct SetBaseImage2D : public IRenderCommand {
    std::string channel;//!< Target channel name
    int width = 0;
    int height = 0;
    Index<2> origin = toIndex(0, 0);//!< (row, col) of the first pixel
    std::vector<PixelT> data;//!< width*height pixel data

    explicit SetBaseImage2D(std::string ch) : channel(std::move(ch)) {}

    void apply(ChannelRegistry &channels) override
    {
      auto &ch = channels.getOrCreateChannel(channel);
      // An image replaces whatever the channel showed, a 3D view included.
      ch.viewMode = ViewMode::View2D;

      // Get or create Image2DNode<PixelT>. Overlays wrap the image in a CompositeNode; replace only the base image
      // so they survive image updates.
      auto &slot = baseContentSlot(ch.sceneContent);
      Image2DNode<PixelT> *node = nullptr;
      if(auto *img = dynamic_cast<Image2DNode<PixelT> *>(slot.get())) {
        node = img;
      } else {
        auto newNode = std::make_unique<Image2DNode<PixelT>>();
        node = newNode.get();
        if constexpr(std::is_same_v<PixelT, float>) {
          // A new node starts with the channel's normalization, not the default.
          newNode->setNormalization(ch.norm);
        }
        slot = std::move(newNode);
      }

      if(!data.empty()) {
        // A plain image replaces a volume's slices.
        ch.volume.reset();
        node->slice.reset();
        // Hand the pixels over rather than copy them: a command is applied once.
        node->setData(std::move(data), width, height);
        node->originRow = origin[0];
        node->originCol = origin[1];
        SPDLOG_DEBUG("DebugDisplay: Updated image {}x{} on channel '{}'", width, height, channel);
      }
    }
  };

  //! @brief A command showing an image, with its pixels copied row by row from its own first pixel.
  //! The image keeps its coordinates: overlays and the pixel readout use them.
  template <typename PixelT>
  std::shared_ptr<SetBaseImage2D<PixelT>> makeSetBaseImage2D(const Array<PixelT, 2> &img)
  {
    static_assert(std::is_standard_layout_v<PixelT>, "pixels are copied as bytes");
    auto cmd = std::make_shared<SetBaseImage2D<PixelT>>(std::string {} /*channel set by sink from URL*/);
    const auto range = img.range();
    cmd->width = range.size(1);
    cmd->height = range.size(0);
    cmd->data.resize(static_cast<size_t>(cmd->width) * static_cast<size_t>(cmd->height));
    if(range.empty())
      return cmd;
    cmd->origin = range.min();
    if(img.stride(1) != 1) {// columns not adjacent (a strided view): copy pixel by pixel
      auto out = cmd->data.begin();
      for(int r : range[0])
        for(int c : range[1])
          *out++ = img(r, c);
      return cmd;
    }
    const auto rowBytes = static_cast<size_t>(cmd->width) * sizeof(PixelT);
    for(int y = 0; y < cmd->height; ++y) {
      const PixelT *src = &img[range.min(0) + y][range.min(1)];
      std::memcpy(static_cast<void *>(cmd->data.data() + size_t(y) * size_t(cmd->width)), static_cast<const void *>(src), rowBytes);
    }
    return cmd;
  }

  // Common type aliases for convenience
  using SetBaseImage2D_U8 = SetBaseImage2D<uint8_t>;
  using SetBaseImage2D_F32 = SetBaseImage2D<float>;
  using SetBaseImage2D_RGB8 = SetBaseImage2D<PixelRGB8>;
  //using SetBaseImage2D_RGB32F = SetBaseImage2D<PixelRGB32F>;
  using SetBaseImage2D_I16 = SetBaseImage2D<int16_t>;
  using SetBaseImage2D_I32 = SetBaseImage2D<int32_t>;

}// namespace Ravl2::DebugDisplay
