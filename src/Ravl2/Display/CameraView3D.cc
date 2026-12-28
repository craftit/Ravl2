#include "Ravl2/Display/CameraView3D.hh"

#include <memory>
#include <stdexcept>
#include <fmt/format.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/Viewport3DNode.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    struct SetCameraView final : IRenderCommand {
      std::string channel;
      std::string sceneChannel;
      std::string track;
      CameraIntrinsics intrinsics;
      void apply(ChannelRegistry &channels) override
      {
        ChannelState &ch = channels.getOrCreateChannel(channel);
        ch.viewMode = ViewMode::View2D;
        ch.volume.reset();
        // Sent again: the same node (and its target) with new settings.
        auto *node = dynamic_cast<CameraViewNode *>(ch.sceneContent.get());
        if(node == nullptr) {
          auto made = std::make_unique<CameraViewNode>();
          node = made.get();
          ch.sceneContent = std::move(made);
        }
        node->sceneChannel = sceneChannel;
        node->track = track;
        node->intrinsics = intrinsics;
      }
    };
  }// namespace

  void cameraView(const std::string &channel, const std::string &sceneChannel, const std::string &track,
                  const CameraIntrinsics &k)
  {
    if(!k.valid())
      throw std::invalid_argument(fmt::format("cameraView '{}': intrinsics need focal lengths over 0 and a size", channel));
    if(channel == sceneChannel)
      throw std::invalid_argument(fmt::format("cameraView '{}': the view needs a channel of its own, not the scene's", channel));
    auto cmd = std::make_shared<SetCameraView>();
    cmd->channel = channel;
    cmd->sceneChannel = sceneChannel;
    cmd->track = track;
    cmd->intrinsics = k;
    (void)enqueue(cmd);
  }
}// namespace Ravl2::DebugDisplay
