//! @file
//! @brief A view of a 3D scene from a pose track's camera at the timeline's time, drawn as that camera saw it,
//! so a reconstruction can be compared with the picture taken there.
//! @code
//! namespace dd = Ravl2::DebugDisplay;
//! dd::poseTrack("map", "walk", times, cameraToWorld);             // the walk's camera poses (Timed3D.hh)
//! dd::timedMesh("map", "room", mesh, faceTimes);                   // the reconstruction
//! dd::imageSequence("picture", times, pictures);                   // what the camera saw (ImageSequence.hh)
//! dd::cameraView("seen", "map", "walk", {.fx = 1400, .fy = 1400, .cx = 959.5, .cy = 539.5, .width = 1920, .height = 1080});
//! @endcode
//! The view is a channel of its own, so it can sit beside the picture. It draws the scene channel's items (not the
//! track's own path and outline, nor the grid) without copying them.
#pragma once

#include <string>

namespace Ravl2::DebugDisplay
{
  //! @brief A pinhole camera's intrinsics in OpenCV's pixel terms: x across (columns), y down (rows), the centre of
  //! the top-left pixel at (0, 0). Without distortion: undistort the pictures to compare with them.
  struct CameraIntrinsics {
    float fx = 0;   //!< Focal length across, in pixels.
    float fy = 0;   //!< Focal length down, in pixels.
    float cx = 0;   //!< Principal point x (column), in pixels.
    float cy = 0;   //!< Principal point y (row), in pixels.
    int width = 0;  //!< The picture's width in pixels.
    int height = 0; //!< The picture's height in pixels.

    //! True if usable: focal lengths over 0 and a size.
    [[nodiscard]] bool valid() const { return fx > 0 && fy > 0 && width > 0 && height > 0; }
  };

  //! @brief Show, in 'channel', 'sceneChannel''s 3D view as seen by pose track 'track''s camera (poseTrack(),
  //! Timed3D.hh) at the pose nearest the timeline's time, with intrinsics 'k'. The camera looks along its z, x
  //! right and y down (OpenCV's), as poseTrack() takes it. Thread-safe; returns at once.
  //! @throws std::invalid_argument if 'k' isn't valid().
  void cameraView(const std::string &channel, const std::string &sceneChannel, const std::string &track,
                  const CameraIntrinsics &k);
}// namespace Ravl2::DebugDisplay
