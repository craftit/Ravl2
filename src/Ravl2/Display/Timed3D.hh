//! @file
//! @brief Things in a 3D view that follow the timeline's current time (Timeline.hh): a camera moving along its
//! path, and points shown only near the time they were seen.
//! @code
//! namespace dd = Ravl2::DebugDisplay;
//! dd::poseTrack("map", "camera", times, cameraToWorld);      // the path, and the camera at the cursor
//! dd::timedPoints("map", "seen", points, pointTimes, {.window = 2.0});  // points seen within 2 s of the cursor
//! dd::timedLines("map", "edges", segments, segmentTimes, {.window = 2.0});  // segments, the same way
//! dd::timedMesh("map", "room", texturedMesh, faceTimes, {.window = 2.0});  // faces seen within 2 s
//! @endcode
//! Every call here is thread-safe and returns at once. The view is fitted to its first item; to fit it again, or
//! leave out strays, enqueue FitView3D (in SetMesh3D.hh, with the 3D view's other settings: SetView3D for up and
//! hiding).
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include "Ravl2/Types.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/3D/TexTriMesh.hh"

namespace Ravl2::DebugDisplay
{
  //! How a pose track is drawn.
  struct PoseTrackStyle {
    float size = 0;                          //!< The camera outline's depth in world units; 0 for 1/20 of the path's size.
    float aspect = 4.0f / 3.0f;              //!< The outline's width over its height.
    std::optional<uint32_t> colour = std::nullopt;//!< The outline's colour (IM_COL32 packing); yellow by default.
  };

  //! @brief Show camera poses against time in a channel's 3D view: a path through the cameras' centres (the item
  //! 'name'), and the outline of the camera at the pose nearest the timeline's time ("<name> camera"). The camera
  //! looks along its z, with x right and y down (OpenCV's); a triangle on the outline's top edge marks up.
  //! 'cameraToWorld' takes a point from the camera's frame into the world's. Sizes must agree and times increase
  //! (else std::invalid_argument). Sending a track again under its name replaces it.
  void poseTrack(const std::string &channel, const std::string &name, std::span<const double> times,
                 std::span<const Isometry3<float>> cameraToWorld, const PoseTrackStyle &style = {});

  //! How points with times are drawn.
  struct TimedPointsStyle {
    double window = std::numeric_limits<double>::infinity();//!< Shown within this of the time, either side; all by default.
    float pointSize = 1.0f;                                  //!< Pixels across, 1 to 64.
    std::optional<uint32_t> colour = std::nullopt;           //!< IM_COL32 packing; white by default.
  };

  //! @brief Show points in a channel's 3D view with the time each was seen: only those within the style's window
  //! of the timeline's time are drawn (a slider in the Controls panel changes it). In any order; a NaN time leaves
  //! its point out. Sizes must agree (else std::invalid_argument). Sending points again under their name replaces them.
  void timedPoints(const std::string &channel, const std::string &name, std::span<const Point<float, 3>> positions,
                   std::span<const double> times, const TimedPointsStyle &style = {});

  //! How line segments with times are drawn.
  struct TimedLinesStyle {
    double window = std::numeric_limits<double>::infinity();//!< Shown within this of the time, either side; all by default.
    std::optional<uint32_t> colour = std::nullopt;           //!< IM_COL32 packing; white by default.
  };

  //! @brief Show line segments in a channel's 3D view with the time each was seen: only those within the style's
  //! window of the timeline's time are drawn (a slider in the Controls panel changes it), here and in camera views
  //! of the channel (CameraView3D.hh). 'colours', if given, is one per segment (IM_COL32). In any order; a NaN time
  //! leaves its segment out. Sizes must agree (else std::invalid_argument). Sending them again replaces them.
  void timedLines(const std::string &channel, const std::string &name, std::span<const std::array<Point<float, 3>, 2>> segments,
                  std::span<const double> times, const TimedLinesStyle &style = {}, std::span<const uint32_t> colours = {});

  //! How a mesh with times is drawn.
  struct TimedMeshStyle {
    double window = std::numeric_limits<double>::infinity();//!< Faces shown within this of the time, either side; all by default.
    std::optional<uint32_t> colour = std::nullopt;           //!< A plain mesh's colour (IM_COL32 packing); light grey by default.
  };

  //! @brief Show a mesh in a channel's 3D view with a time for each face (when it was seen, say): only the faces
  //! within style.window of the timeline's time are drawn. 'faceTimes' has one time for each of mesh.faces() (else
  //! std::invalid_argument); a face with a NaN time is never drawn, and is counted under the view. A textured
  //! mesh is drawn unlit with its images; its item, with the textures' mip levels, is made on the calling thread
  //! (a few hundred milliseconds for an 8192 x 6624 image). Sending a mesh again under its name replaces it.
  void timedMesh(const std::string &channel, const std::string &name, const TexTriMesh<float> &mesh,
                 std::span<const double> faceTimes, const TimedMeshStyle &style = {});
  //! @brief As above, for a plain (lit) mesh.
  void timedMesh(const std::string &channel, const std::string &name, const TriMesh<float> &mesh,
                 std::span<const double> faceTimes, const TimedMeshStyle &style = {});
}// namespace Ravl2::DebugDisplay
