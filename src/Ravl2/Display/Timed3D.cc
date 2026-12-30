#include "Ravl2/Display/Timed3D.hh"

#include <memory>
#include <stdexcept>
#include <fmt/format.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/SetLines3D.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/SetPointCloud3D.hh"
#include "Ravl2/Display/Viewport3DNode.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    struct SetPoseTrack3D final : IRenderCommand {
      std::string channel;
      std::string name;
      PoseTrack3D track;
      void apply(ChannelRegistry &channels) override
      {
        Viewport3DNode &view = viewport3D(channels.getOrCreateChannel(channel));
        view.setTime(channels.timeline.time());
        view.setPoseTrack(name, std::move(track));
      }
    };
  }// namespace

  void poseTrack(const std::string &channel, const std::string &name, std::span<const double> times,
                 std::span<const Isometry3<float>> cameraToWorld, const PoseTrackStyle &style)
  {
    if(times.size() != cameraToWorld.size())
      throw std::invalid_argument(fmt::format("poseTrack '{}': {} times for {} poses", name, times.size(), cameraToWorld.size()));
    for(size_t i = 1; i < times.size(); ++i)
      if(!(times[i - 1] <= times[i]))
        throw std::invalid_argument(fmt::format("poseTrack '{}': times must increase (at {})", name, i));
    auto cmd = std::make_shared<SetPoseTrack3D>();
    cmd->channel = channel;
    cmd->name = name;
    PoseTrack3D &t = cmd->track;
    t.times.assign(times.begin(), times.end());
    for(const auto &pose : cameraToWorld) {
      t.rotations.push_back(pose.rotation().toMatrix());
      t.centres.push_back(pose.translation());
    }
    t.size = style.size;
    t.aspect = style.aspect;
    if(style.colour)
      t.colour = *style.colour;
    (void)enqueue(cmd);
  }

  void timedPoints(const std::string &channel, const std::string &name, std::span<const Point<float, 3>> positions,
                   std::span<const double> times, const TimedPointsStyle &style)
  {
    if(times.size() != positions.size())
      throw std::invalid_argument(fmt::format("timedPoints '{}': {} times for {} points", name, times.size(), positions.size()));
    auto cmd = std::make_shared<SetPointCloud3D>(channel);
    cmd->name = name;
    cmd->positions.assign(positions.begin(), positions.end());
    cmd->times.assign(times.begin(), times.end());
    cmd->timeWindow = style.window;
    cmd->pointSize = style.pointSize;
    cmd->colour = style.colour;
    (void)enqueue(cmd);
  }

  void timedLines(const std::string &channel, const std::string &name, std::span<const std::array<Point<float, 3>, 2>> segments,
                  std::span<const double> times, const TimedLinesStyle &style, std::span<const uint32_t> colours)
  {
    if(times.size() != segments.size())
      throw std::invalid_argument(fmt::format("timedLines '{}': {} times for {} segments", name, times.size(), segments.size()));
    if(!colours.empty() && colours.size() != segments.size())
      throw std::invalid_argument(fmt::format("timedLines '{}': {} colours for {} segments", name, colours.size(), segments.size()));
    auto cmd = std::make_shared<SetLines3D>(channel);
    cmd->name = name;
    cmd->positions.reserve(2 * segments.size());
    for(const auto &s : segments)
      cmd->addSegment(s[0], s[1]);
    if(!colours.empty()) {
      std::vector<uint32_t> perEnd;
      perEnd.reserve(2 * colours.size());
      for(uint32_t c : colours)
        perEnd.insert(perEnd.end(), {c, c});
      cmd->coloursAbgr = std::move(perEnd);
    }
    cmd->times.assign(times.begin(), times.end());
    cmd->timeWindow = style.window;
    cmd->colour = style.colour;
    (void)enqueue(cmd);
  }

  void timedMesh(const std::string &channel, const std::string &name, const TexTriMesh<float> &mesh,
                 std::span<const double> faceTimes, const TimedMeshStyle &style)
  {
    if(faceTimes.size() != mesh.faces().size())
      throw std::invalid_argument(fmt::format("timedMesh '{}': {} times for {} faces", name, faceTimes.size(), mesh.faces().size()));
    auto cmd = std::make_shared<SetMesh3D>(channel, mesh, faceTimes, style.window);
    cmd->name = name;
    cmd->colour = style.colour;
    (void)enqueue(cmd);
  }

  void timedMesh(const std::string &channel, const std::string &name, const TriMesh<float> &mesh,
                 std::span<const double> faceTimes, const TimedMeshStyle &style)
  {
    if(faceTimes.size() != mesh.faces().size())
      throw std::invalid_argument(fmt::format("timedMesh '{}': {} times for {} faces", name, faceTimes.size(), mesh.faces().size()));
    auto cmd = std::make_shared<SetMesh3D>(channel, mesh);
    cmd->name = name;
    cmd->faceTimes.assign(faceTimes.begin(), faceTimes.end());
    cmd->timeWindow = style.window;
    cmd->colour = style.colour;
    (void)enqueue(cmd);
  }
}// namespace Ravl2::DebugDisplay
