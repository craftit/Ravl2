#include "Ravl2/Display/Overlays.hh"

#include <any>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/ImageSequence.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    //! Set a layer's features (and style, unless only the frame changed); a timed layer's frame says which.
    struct SetOverlay final : IRenderCommand {
      std::string channel;
      std::string layer;
      Features2D features;
      std::optional<OverlayStyle> style;
      std::optional<std::int64_t> frame;
      void apply(ChannelRegistry &channels) override
      {
        auto &ch = channels.getOrCreateChannel(channel);
        auto &l = ch.overlays[layer];// visible by default; kept when sent again
        l.features = std::move(features);
        if(style)
          l.style = std::move(*style);
        l.frame = frame;
      }
    };

    struct RemoveOverlay final : IRenderCommand {
      std::string channel;
      std::string layer;
      void apply(ChannelRegistry &channels) override { channels.getOrCreateChannel(channel).overlays.erase(layer); }
    };

    //! A frame read: its number and features.
    struct Frame {
      std::int64_t number = 0;
      Features2D features;
    };

    //! A timed layer's reader, by channel and layer (apart from channels' image sequences).
    std::string sequenceKey(const std::string &channel, const std::string &layer)
    {
      return fmt::format("overlay\n{}\n{}", channel, layer);
    }

    template <typename T>
    bool finite(const T &p)
    {
      return std::isfinite(p[0]) && std::isfinite(p[1]);
    }
  }// namespace

  std::string featuresProblem(const Features2D &f)
  {
    const auto oneEach = [](size_t n, size_t of) { return n == 0 || n == of; };
    if(!oneEach(f.pointColours.size(), f.points.size()))
      return fmt::format("{} point colours for {} points", f.pointColours.size(), f.points.size());
    if(!oneEach(f.pointClasses.size(), f.points.size()))
      return fmt::format("{} point classes for {} points", f.pointClasses.size(), f.points.size());
    if(!oneEach(f.lineColours.size(), f.lines.size()))
      return fmt::format("{} line colours for {} lines", f.lineColours.size(), f.lines.size());
    if(!oneEach(f.lineClasses.size(), f.lines.size()))
      return fmt::format("{} line classes for {} lines", f.lineClasses.size(), f.lines.size());
    for(size_t i = 0; i < f.points.size(); ++i)
      if(!finite(f.points[i]))
        return fmt::format("point {} isn't finite", i);
    for(size_t i = 0; i < f.lines.size(); ++i)
      if(!finite(f.lines[i][0]) || !finite(f.lines[i][1]))
        return fmt::format("line {} isn't finite", i);
    return {};
  }

  void overlay2D(const std::string &channel, const std::string &layer, Features2D features, const OverlayStyle &style)
  {
    if(const std::string problem = featuresProblem(features); !problem.empty())
      throw std::invalid_argument(fmt::format("overlay2D '{}' in '{}': {}", layer, channel, problem));
    (void)detail::stopSequence(sequenceKey(channel, layer));
    auto cmd = std::make_shared<SetOverlay>();
    cmd->channel = channel;
    cmd->layer = layer;
    cmd->features = std::move(features);
    cmd->style = style;
    (void)enqueue(cmd);
  }

  void timedOverlay2D(const std::string &channel, const std::string &layer, std::span<const double> times, FeatureSource source,
                      const OverlayStyle &style)
  {
    if(!source)
      throw std::invalid_argument(fmt::format("timedOverlay2D '{}' in '{}': no source", layer, channel));
    // The style first, with nothing drawn until a frame is read.
    {
      auto cmd = std::make_shared<SetOverlay>();
      cmd->channel = channel;
      cmd->layer = layer;
      cmd->style = style;
      (void)enqueue(cmd);
    }
    detail::SequenceSource seq;
    seq.read = [source = std::move(source), channel, layer](std::int64_t frame) -> std::optional<std::any> {
      std::optional<Features2D> f = source(frame);
      if(!f)
        f = Features2D {};// nothing in this frame: the last frame's features aren't left showing
      if(const std::string problem = featuresProblem(*f); !problem.empty()) {
        SPDLOG_WARN("timedOverlay2D '{}' in '{}', frame {}: {}; not drawn", layer, channel, frame, problem);
        f = Features2D {};
      }
      return std::any(std::make_shared<const Frame>(Frame {frame, std::move(*f)}));
    };
    seq.show = [channel, layer](const std::any &value) {
      const auto &f = std::any_cast<const std::shared_ptr<const Frame> &>(value);
      auto cmd = std::make_shared<SetOverlay>();
      cmd->channel = channel;
      cmd->layer = layer;
      cmd->features = f->features;
      cmd->frame = f->number;
      (void)enqueue(cmd);
    };
    detail::startSequence(sequenceKey(channel, layer), fmt::format("timedOverlay2D '{}' in '{}'", layer, channel),
                          std::vector<double>(times.begin(), times.end()), std::move(seq), std::nullopt);
  }

  void removeOverlay2D(const std::string &channel, const std::string &layer)
  {
    (void)detail::stopSequence(sequenceKey(channel, layer));
    auto cmd = std::make_shared<RemoveOverlay>();
    cmd->channel = channel;
    cmd->layer = layer;
    (void)enqueue(cmd);
  }
}// namespace Ravl2::DebugDisplay
