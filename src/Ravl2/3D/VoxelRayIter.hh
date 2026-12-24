//! Stepping a ray through a voxel grid: each voxel it passes through, in order, with where it enters and leaves.
//!
//! The traversal is exact (Amanatides and Woo, "A Fast Voxel Traversal Algorithm for Ray Tracing", 1987): every
//! voxel the ray crosses for a positive length is visited once, and no other. Where the ray passes exactly
//! through an edge or corner of voxels it steps diagonally, and the voxels it only touches are not visited.
//! (RAVL's VoxelRayIterC took equal steps along the longest axis, and so missed voxels the ray clipped.)
//!
//! Voxel (i, j, k) covers the cube of side voxelSize centred at VoxelFrame::centre(i, j, k).
//!
//! @code
//! // Carve the voxels between a camera and the surface it sees.
//! for(VoxelRayIter it(volume.frame(), volume.range(), cameraCentre, (surfacePoint - cameraCentre), 0, depth); it; ++it)
//!   if(it.exit() < depth - margin)
//!     volume[*it] = 0;
//! @endcode
//!
//! Thread safety: an iterator is used by one thread at a time; it keeps no reference to the grid.

#pragma once

#include <limits>
#include "Ravl2/Index.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/3D/VoxelGrid.hh"

namespace Ravl2
{
  //! @brief The voxels a ray passes through, in order along it.
  class VoxelRayIter
  {
  public:
    //! An iterator that is not valid.
    VoxelRayIter() = default;

    //! @brief The voxels of 'range' that the ray origin + t * direction passes through, for t in [tMin, tMax].
    //! @param frame Where the voxels are.
    //! @param range Which voxels there are (a volume's range(), or part of it).
    //! @param origin Where the ray starts, in world coordinates.
    //! @param direction Its direction, in world coordinates. It need not be of unit length: distances (t, entry()
    //!        and exit()) are in world units along it, as if it were. It must not be zero.
    //! @param tMin Where along the ray to start (0: at the origin; -infinity: the whole line).
    //! @param tMax Where to stop.
    VoxelRayIter(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &origin, const Vector<float, 3> &direction,
                 float tMin = 0, float tMax = std::numeric_limits<float>::infinity());

    //! @brief The voxels the segment from 'from' to 'to' passes through.
    [[nodiscard]] static VoxelRayIter segment(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &from, const Point<float, 3> &to);

    //! At a voxel?
    [[nodiscard]] bool valid() const
    {
      return mValid;
    }

    //! At a voxel?
    explicit operator bool() const
    {
      return mValid;
    }

    //! The voxel.
    [[nodiscard]] const Index<3> &index() const
    {
      return mAt;
    }

    //! The voxel.
    [[nodiscard]] const Index<3> &operator*() const
    {
      return mAt;
    }

    //! Where the ray enters this voxel (or starts, if inside it): the distance from the origin in world units.
    [[nodiscard]] float entry() const
    {
      return float(mEntry);
    }

    //! Where the ray leaves this voxel (or stops, if inside it).
    [[nodiscard]] float exit() const
    {
      return float(mExit);
    }

    //! The length of the ray inside this voxel, in world units.
    [[nodiscard]] float length() const
    {
      return float(mExit - mEntry);
    }

    //! Go to the next voxel. Returns false when there is none.
    bool next();

    //! Go to the next voxel.
    VoxelRayIter &operator++()
    {
      next();
      return *this;
    }

  private:
    //! Where the ray crosses the current voxel's far boundary on each axis, and so where it leaves the voxel.
    void updateExit();

    Index<3> mAt {};
    IndexRange<3> mRange;
    Vector<int, 3> mStep = Vector<int, 3>::Zero();
    Vector<double, 3> mOrigin = Vector<double, 3>::Zero();//!< In grid coordinates.
    Vector<double, 3> mDirection = Vector<double, 3>::Zero();//!< In grid coordinates a world unit.
    Vector<double, 3> mNext = Vector<double, 3>::Zero();//!< Where the ray crosses the next boundary on each axis.
    double mEntry = 0;
    double mExit = 0;
    double mEnd = 0;
    bool mValid = false;
  };

}// namespace Ravl2
