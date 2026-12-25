//! @file
//! @brief Show a volume (a signed distance, a fused depth) a slice at a time, and its surface in 3D.
//!
//! exVolumeView [--in volume.npy] [--axis 0|1|2] [--slice n] [--level 0]
//! Without a file it shows a sphere's signed distance with one corner unobserved (NaN). The Controls panel
//! chooses the axis and slice; hovering gives a voxel's (i, j, k) and value. The "surface" channel shows the
//! marching cubes surface at the level, in the volume's world coordinates. Close the window to finish.

#include <chrono>
#include <cmath>
#include <limits>
#include <thread>
#include <CLI/CLI.hpp>
#include <spdlog/spdlog.h>
#include "Ravl2/3D/MarchingCubes.hh"
#include "Ravl2/3D/VoxelGrid.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/IO/Save.hh"

int RAVL2_MAIN(int argc, char **argv)
{
  CLI::App app {"Show a volume a slice at a time"};
  std::string in;
  int axis = 0;
  std::optional<int> slice;
  app.add_option("--in", in, "Volume (.npy, as doVolume writes); default: a sphere");
  app.add_option("--axis", axis, "Axis across the slice")->check(CLI::Range(0, 2));
  app.add_option("--slice", slice, "Slice along that axis (default: the middle)");
  float level = 0;
  app.add_option("--level", level, "Level of the surface shown in 3D")->capture_default_str();
  CLI11_PARSE(app, argc, argv);
  Ravl2::DebugDisplay::initDisplay();

  Ravl2::VoxelVolume<float> volume;
  if(!in.empty()) {
    volume = Ravl2::loadVoxelsAsFloat(in);
  } else {
    Ravl2::Array<float, 3> voxels;
    const Ravl2::IndexRange<3> range({{0, 63}, {0, 47}, {0, 79}});
    voxels = Ravl2::Array<float, 3>(range, Ravl2::uninitialised);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const float d = std::hypot(float(i - 32), float(j - 24), float(k - 40)) - 20.0f;
          voxels[i][j][k] = (i < 16 && k < 20) ? std::numeric_limits<float>::quiet_NaN() : d;
        }
    volume = Ravl2::VoxelVolume<float>(Ravl2::VoxelFrame {}, voxels);
  }
  std::string url = fmt::format("display://volume:Axis={}", axis);
  if(slice)
    url += fmt::format(":Slice={}", *slice);
  if(!ioSave(url, volume)) {
    SPDLOG_ERROR("The display didn't take the volume");
    return 1;
  }
  const auto surface = Ravl2::marchingCubes(volume, level);
  SPDLOG_INFO("Surface at {}: {} vertices, {} faces", level, surface.vertices().size(), surface.faces().size());
  if(!ioSave("display://surface", surface))
    SPDLOG_ERROR("The display didn't take the surface");
  while(!Ravl2::DebugDisplay::windowClosed() && !Ravl2::DebugDisplay::isHeadless())
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  return 0;
}
