#include <algorithm>
#include <cmath>
#include "Ravl2/3D/VoxelRayIter.hh"

namespace Ravl2
{
  VoxelRayIter::VoxelRayIter(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &origin, const Vector<float, 3> &direction,
                             float tMin, float tMax)
      : mRange(range)
  {
    const double length = direction.cast<double>().norm();
    if(range.empty() || !(length > 0) || !(tMin <= tMax))
      return;
    // In grid coordinates (voxel centres at whole numbers), with t still in world units along the unit direction.
    const double size = double(frame.mVoxelSize);
    const Vector<double, 3> o = (origin.cast<double>() - frame.mOrigin.cast<double>()) / size;
    const Vector<double, 3> d = direction.cast<double>() / (length * size);
    // Clip [tMin, tMax] to the box the range covers.
    double t0 = double(tMin);
    double t1 = double(tMax);
    for(unsigned a = 0; a < 3; a++) {
      const double lo = double(range[a].min()) - 0.5;
      const double hi = double(range[a].max()) + 0.5;
      if(d[a] == 0) {
        if(!(o[a] >= lo && o[a] < hi))
          return;
        continue;
      }
      double ta = (lo - o[a]) / d[a];
      double tb = (hi - o[a]) / d[a];
      if(ta > tb)
        std::swap(ta, tb);
      t0 = std::max(t0, ta);
      t1 = std::min(t1, tb);
    }
    if(!(t0 < t1))
      return;
    // The voxel the ray is in just after t0: on a boundary, the one it is moving into.
    for(unsigned a = 0; a < 3; a++) {
      const double p = o[a] + t0 * d[a] + 0.5;
      int index = 0;
      if(d[a] > 0) {
        index = int(std::floor(p));
        mStep[a] = 1;
      } else if(d[a] < 0) {
        index = int(std::ceil(p)) - 1;
        mStep[a] = -1;
      } else {
        index = int(std::floor(p));
      }
      index = std::clamp(index, range[a].min(), range[a].max());
      mAt[a] = index;
    }
    mOrigin = o;
    mDirection = d;
    mEntry = t0;
    mEnd = t1;
    mValid = true;
    updateExit();
  }

  VoxelRayIter VoxelRayIter::segment(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &from, const Point<float, 3> &to)
  {
    const Vector<float, 3> direction = to - from;
    const float length = direction.norm();
    if(!(length > 0)) {
      // A point: the voxel it is in, if any, with no length in it.
      VoxelRayIter it;
      it.mRange = range;
      it.mAt = frame.nearest(from);
      it.mValid = range.contains(it.mAt);
      return it;
    }
    return VoxelRayIter(frame, range, from, direction, 0, length);
  }

  void VoxelRayIter::updateExit()
  {
    // Worked from the voxel's index each time, not summed along the ray, so it does not drift, and a ray through
    // an edge or corner reaches the boundaries there at the same t.
    for(unsigned a = 0; a < 3; a++) {
      if(mStep[a] == 0)
        mNext[a] = std::numeric_limits<double>::infinity();
      else
        mNext[a] = (double(mAt[a]) + 0.5 * double(mStep[a]) - mOrigin[a]) / mDirection[a];
    }
    mExit = std::min(mEnd, mNext.minCoeff());
  }

  bool VoxelRayIter::next()
  {
    if(!mValid)
      return false;
    if(mExit >= mEnd) {
      mValid = false;
      return false;
    }
    // Step every axis whose boundary is crossed here: through an edge or a corner, diagonally.
    const double at = mNext.minCoeff();
    for(unsigned a = 0; a < 3; a++) {
      if(mNext[a] == at)
        mAt[a] += mStep[a];
    }
    if(!mRange.contains(mAt)) {
      mValid = false;
      return false;
    }
    mEntry = at;
    updateExit();
    return true;
  }

}// namespace Ravl2
