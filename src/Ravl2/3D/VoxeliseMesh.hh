//! Turning a closed triangle mesh into voxels: which voxels are inside it.
//!
//! Lines are cast through the voxel centres along each of the grid's three axes, and each counts how often it
//! has crossed the mesh before reaching a voxel: an odd count is inside. The three axes vote, and two of three
//! decide, so a small hole or a stray face upsets only the lines that pass through it (Nooruddin and Turk,
//! "Simplification and Repair of Polygonal Models Using Volumetric Techniques", IEEE TVCG 9(2), 2003; RAVL's
//! VoxeliseMeshC).
//!
//! A line that passes exactly through an edge or vertex shared by several faces crosses exactly one of them:
//! each edge's side test is worked the same way for both faces that share it, and a point exactly on an edge
//! is moved off it by a symbolic perturbation. So the count stays right for meshes whose vertices sit on voxel
//! centres (a box from a grid, a mesh from marching cubes on the same grid). A voxel whose centre is exactly
//! on the surface may go either way.
//!
//! Thread safety: the functions keep no state.

#pragma once

#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/3D/VoxelGrid.hh"

namespace Ravl2
{
  //! @brief Which voxels of a grid are inside a closed mesh: 1 inside, 0 outside.
  //! @param mesh A closed mesh. Its faces may wind either way.
  //! @param frame Where the voxels are.
  //! @param range Which voxels to fill.
  //! @param minVotes How many of the three axes must find a voxel inside (2: a majority; 3: all; 1: any).
  [[nodiscard]] VoxelVolume<uint8_t> voxeliseMesh(const TriMesh<float> &mesh, const VoxelFrame &frame, const IndexRange<3> &range, int minVotes = 2);

  //! @brief voxeliseMesh() into a grid of voxelSize that covers the mesh with 'margin' voxels to spare on each
  //! side, its first voxel centred on the mesh's lowest corner less the margin.
  //! An empty mesh gives an empty volume.
  [[nodiscard]] VoxelVolume<uint8_t> voxeliseMesh(const TriMesh<float> &mesh, float voxelSize, int margin = 1, int minVotes = 2);

}// namespace Ravl2
