//! @file
//! @brief Showing a volume (a 3D array of floats: a signed distance, a fused depth) as slices through it.

#pragma once

#include <string>
#include "Ravl2/Array.hh"
#include "Ravl2/Display/IRenderCommand.hh"

namespace Ravl2::DebugDisplay
{
  struct ChannelState;

  //! @brief A volume shown in a channel a slice at a time: the slice is an image across the other two axes (rows
  //! the lower-numbered one), in the volume's own index coordinates.
  struct VolumeSlices {
    Array<float, 3> voxels;
    unsigned axis = 0;//!< The axis the slice is across: 0, 1 or 2.
    int index = 0;    //!< Which slice, in the volume's coordinates along that axis.
    float minValue = 0;//!< The volume's finite range, which every slice is shown with unless the channel's
    float maxValue = 1;//!< normalization is set otherwise (so slices don't change brightness as they change).
  };

  //! Show the channel's current slice as its base image (keeping overlays). GUI or command thread.
  void showVolumeSlice(ChannelState &channel);

  //! @brief Show a volume in a channel. A volume of the same size as the one shown keeps the axis and slice (a
  //! volume being built, shown as it grows); otherwise the middle slice across axis 0. NaN voxels (unobserved)
  //! are drawn in their own colour.
  struct SetVolume3D : public IRenderCommand {
    std::string channel;
    Array<float, 3> voxels;//!< Kept, not copied: don't change it after sending.
    std::optional<unsigned> axis;//!< Start across this axis (URL :Axis=).
    std::optional<int> index;     //!< And at this slice (URL :Slice=).

    SetVolume3D(std::string ch, Array<float, 3> volume) : channel(std::move(ch)), voxels(std::move(volume)) {}
    void apply(ChannelRegistry &channels) override;
  };

  //! Change which slice of a channel's volume is shown. Values out of range are clamped.
  struct SetVolumeSlice : public IRenderCommand {
    std::string channel;
    unsigned axis = 0;
    int index = 0;

    SetVolumeSlice(std::string ch, unsigned a, int i) : channel(std::move(ch)), axis(a), index(i) {}
    void apply(ChannelRegistry &channels) override;
  };
}// namespace Ravl2::DebugDisplay
