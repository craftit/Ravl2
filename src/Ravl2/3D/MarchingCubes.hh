//! Marching cubes: the surface where a voxel grid crosses a level, as a triangle mesh.

#pragma once

#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/3D/VoxelGrid.hh"

namespace Ravl2
{
  //! The surface where a volume's values cross isoLevel, as a triangle mesh in world coordinates.
  //!
  //! Values below isoLevel are inside, so for a signed distance (positive outside) the faces and normals point
  //! outwards. Vertices are placed by linear interpolation along the cell edges and shared between cells. Cells
  //! are cubes of step x step x step voxels (corners at every step-th voxel from the range's start; a part cell
  //! at the far end is dropped), so a larger step gives a coarser mesh.
  //!
  //! Where a cell face is ambiguous (its corners alternate inside and outside) the inside corners are always
  //! separated, the same decision from both cells sharing it, so the mesh has no cracks: where the surface
  //! doesn't reach the edge of the grid, every edge is shared by exactly two triangles. Cells with a NaN corner
  //! are skipped (leaving a hole). Vertex and face normals are computed from the triangles.
  [[nodiscard]] TriMesh<float> marchingCubes(const VoxelVolume<float> &volume, float isoLevel = 0, int step = 1);
}
