//! @file DistanceTransform.hh
//! @brief The exact one-dimensional squared distance transform, shared by images (Image/DistanceTransform.hh)
//! and voxel grids (3D/VoxelGrid.hh), and how they measure signed distances.

#pragma once

#include <span>
#include <vector>

namespace Ravl2
{
  //! How a signed distance measures (images and voxel grids alike; cells are pixels or voxels).
  enum class SignedDistanceT
  {
    //! To the surface of the inside cells' squares (or cubes), half a cell beyond the outermost centres: a cell just
    //! outside is +0.5, one just inside -0.5. Consistent with a fused distance.
    ToSurface,
    //! Between cell centres, as edt(~inside) - edt(inside) with scipy: +1 just outside, -1 just inside, so half a
    //! cell too far either side. The zero crossing is in the same place.
    ToVoxelCentres
  };

  //! Scratch for squaredDistance1d(), reused between lines.
  struct DistanceLineScratch {
    std::vector<int> v;
    std::vector<double> z;
  };

  //! @brief One-dimensional squared distance transform of sampled function f (Felzenszwalb and Huttenlocher).
  //! out[q] = min over p of (q - p)^2 + f[p], and nearest[q] that p (if nearest isn't empty; a tie picks the
  //! same p each run). Infinite samples are skipped; if all are, out is infinite and nearest -1.
  //! @param out As long as f.
  //! @param nearest Empty, or as long as f.
  void squaredDistance1d(std::span<double> out, std::span<int> nearest, std::span<const double> f, DistanceLineScratch &scratch);

}// namespace Ravl2
