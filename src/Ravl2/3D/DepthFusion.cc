//! Depth fusion. See DepthFusion.hh.

#include <cmath>
#include "Ravl2/3D/DepthFusion.hh"

namespace Ravl2
{
  namespace
  {
    //! A reading in world units, or NaN for none.
    template <typename DepthT>
    float depthOf(DepthT raw, float scale, float offset)
    {
      if(raw == DepthT(0) || !std::isfinite(float(raw)))
        return std::numeric_limits<float>::quiet_NaN();
      return float(raw) * scale - offset;
    }

    //! Each pixel's weight from the angle between its line of sight and the surface normal: |cos|, or 0 where a
    //! neighbour has no reading.
    template <typename DepthT>
    Array<float, 2> viewAngleWeights(const PinholeCamera0<float> &camera, const Array<DepthT, 2> &depth, const DepthFusionOptions &options)
    {
      const auto &r = depth.range();
      Array<float, 2> weights(r, 0.0f);
      const float scale = options.depthScale<DepthT>();
      auto point = [&](int row, int col, Vector<float, 3> &p) -> bool {
        const float d = depthOf(depth[row][col], scale, options.mDepthOffset);
        if(std::isnan(d))
          return false;
        // The camera's internal frame: (row, col, depth).
        p = toVector<float>((float(row) - camera.cx()) / camera.fx() * d, (float(col) - camera.cy()) / camera.fy() * d, d);
        return true;
      };
      for(int row = r.min(0) + 1; row < r.max(0); row++) {
        for(int col = r.min(1) + 1; col < r.max(1); col++) {
          Vector<float, 3> c, up, down, left, right;
          if(!point(row, col, c) || !point(row - 1, col, up) || !point(row + 1, col, down) || !point(row, col - 1, left) || !point(row, col + 1, right))
            continue;
          // Written out, not through Eigen, whose vector kernels round differently on different processors.
          const float a0 = down[0] - up[0], a1 = down[1] - up[1], a2 = down[2] - up[2];
          const float b0 = right[0] - left[0], b1 = right[1] - left[1], b2 = right[2] - left[2];
          const float n0 = a1 * b2 - a2 * b1, n1 = a2 * b0 - a0 * b2, n2 = a0 * b1 - a1 * b0;
          const float len = std::sqrt(n0 * n0 + n1 * n1 + n2 * n2) * std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
          if(len > 0)
            weights[row][col] = std::abs(n0 * c[0] + n1 * c[1] + n2 * c[2]) / len;
        }
      }
      return weights;
    }

    //! Each pixel's reading in world units (NaN for none), so the voxels' loop needn't convert it again.
    template <typename DepthT>
    Array<float, 2> depthInMetres(const Array<DepthT, 2> &depth, float scale, float offset)
    {
      Array<float, 2> ret(depth.range(), uninitialised);
      for(int r : depth.range(0))
        for(int c : depth.range(1))
          ret[r][c] = depthOf(depth[r][c], scale, offset);
      return ret;
    }

    void increment(uint16_t &count)
    {
      if(count < std::numeric_limits<uint16_t>::max())
        count++;
    }
  }// namespace

  TsdfVolume::TsdfVolume(const VoxelFrame &frame, const IndexRange<3> &range)
      : mDistance(frame, range, std::numeric_limits<float>::quiet_NaN()),
        mWeight(frame, range, 0.0f),
        mViews(frame, range, uint16_t(0))
  {}

  TsdfVolume::TsdfVolume(const VoxelVolume<float> &meanDistance, const VoxelVolume<float> &weights, const VoxelVolume<uint16_t> &views)
      : mDistance(clone(meanDistance)),
        mWeight(clone(weights)),
        mViews(clone(views))
  {
    requireSameGrid(mDistance, mWeight, "TsdfVolume");
    requireSameGrid(mDistance, mViews, "TsdfVolume");
  }

  template <typename DepthT>
  void TsdfVolume::fuse(const PinholeCamera0<float> &camera, const Array<DepthT, 2> &depth, const DepthFusionOptions &options)
  {
    Array<float, 2> angleWeights;
    if(options.mWeightByViewAngle)
      angleWeights = viewAngleWeights(camera, depth, options);
    const float trunc = options.mTruncation;
    const float scale = options.depthScale<DepthT>();
    // Raw addresses and strides, held in locals so the loop doesn't reload them through the arrays.
    struct Raw3 {
      std::ptrdiff_t s0, s1, s2;
      [[nodiscard]] std::ptrdiff_t at(const Index<3> &v) const { return v[0] * s0 + v[1] * s1 + v[2] * s2; }
    };
    auto raw3 = [](const auto &a) { return Raw3{a.stride(0), a.stride(1), a.stride(2)}; };
    float *const meanP = mDistance.voxels().origin_address();
    float *const weightP = mWeight.voxels().origin_address();
    uint16_t *const viewsP = mViews.voxels().origin_address();
    const Raw3 meanS = raw3(mDistance.voxels()), weightS = raw3(mWeight.voxels()), viewsS = raw3(mViews.voxels());
    // Each reading in world units (NaN for none), once per pixel rather than once per voxel.
    const Array<float, 2> metres = depthInMetres(depth, scale, options.mDepthOffset);
    const float *const depthP = metres.origin_address();
    const std::ptrdiff_t depthS0 = metres.stride(0), depthS1 = metres.stride(1);
    const float *const angleP = options.mWeightByViewAngle ? angleWeights.origin_address() : nullptr;
    const std::ptrdiff_t angleS0 = options.mWeightByViewAngle ? angleWeights.stride(0) : 0, angleS1 = options.mWeightByViewAngle ? angleWeights.stride(1) : 0;
    const bool byAngle = options.mWeightByViewAngle, byNoise = options.mWeightByDepthNoise;
    projectVoxels(frame(), range(), camera, depth.range(), options.mMinDepth, [=](const Index<3> &v, const Index<2> &pixel, float z) {
      const float d = depthP[pixel[0] * depthS0 + pixel[1] * depthS1];
      const float sdf = d - z;
      if(!(sdf > -trunc))
        return;// No reading, or behind the surface by more than the truncation: not seen.
      float w = 1.0f;
      if(byAngle) {
        w = angleP[pixel[0] * angleS0 + pixel[1] * angleS1];
        if(!(w > 0))
          return;
      }
      if(byNoise) {
        if(!(d > 0))
          return;
        w /= d * d;
      }
      const float value = std::min(sdf, trunc);
      float &m = meanP[meanS.at(v)];
      float &total = weightP[weightS.at(v)];
      m = total > 0 ? (m * total + w * value) / (total + w) : value;
      total += w;
      increment(viewsP[viewsS.at(v)]);
    }, options.mThreads);
  }

  template void TsdfVolume::fuse(const PinholeCamera0<float> &, const Array<uint16_t, 2> &, const DepthFusionOptions &);
  template void TsdfVolume::fuse(const PinholeCamera0<float> &, const Array<float, 2> &, const DepthFusionOptions &);

  VoxelVolume<float> TsdfVolume::distance(unsigned minViews, float missing) const
  {
    VoxelVolume<float> ret(frame(), range());
    const auto &r = range();
    for(int i : r[0])
      for(int j : r[1])
        for(int k : r[2]) {
          const unsigned n = mViews.voxels()[i][j][k];
          ret.voxels()[i][j][k] = (n >= minViews && n > 0) ? mDistance.voxels()[i][j][k] : missing;
        }
    return ret;
  }

  ViewCounts::ViewCounts(const VoxelFrame &frame, const IndexRange<3> &range)
      : mMaskViews(frame, range, uint16_t(0)),
        mInMask(frame, range, uint16_t(0)),
        mDepthViews(frame, range, uint16_t(0)),
        mSeenPast(frame, range, uint16_t(0))
  {}

  ViewCounts::ViewCounts(const VoxelVolume<uint16_t> &maskViews, const VoxelVolume<uint16_t> &inMask, const VoxelVolume<uint16_t> &depthViews,
                         const VoxelVolume<uint16_t> &seenPast)
      : mMaskViews(clone(maskViews)),
        mInMask(clone(inMask)),
        mDepthViews(clone(depthViews)),
        mSeenPast(clone(seenPast))
  {
    requireSameGrid(mMaskViews, mInMask, "ViewCounts");
    requireSameGrid(mMaskViews, mDepthViews, "ViewCounts");
    requireSameGrid(mMaskViews, mSeenPast, "ViewCounts");
  }

  void ViewCounts::addMask(const PinholeCamera0<float> &camera, const Array<uint8_t, 2> &mask, float minDepth, unsigned threads)
  {
    auto &views = mMaskViews.voxels();
    auto &in = mInMask.voxels();
    projectVoxels(frame(), range(), camera, mask.range(), minDepth, [&](const Index<3> &v, const Index<2> &pixel, float) {
      increment(views[v]);
      if(mask[pixel] != 0)
        increment(in[v]);
    }, threads);
  }

  template <typename DepthT>
  void ViewCounts::addDepth(const PinholeCamera0<float> &camera, const Array<DepthT, 2> &depth, float margin, const DepthFusionOptions &options)
  {
    const float scale = options.depthScale<DepthT>();
    auto &views = mDepthViews.voxels();
    auto &past = mSeenPast.voxels();
    // Each reading in world units (NaN for none), once per pixel rather than once per voxel.
    const Array<float, 2> metres = depthInMetres(depth, scale, options.mDepthOffset);
    projectVoxels(frame(), range(), camera, depth.range(), options.mMinDepth, [&](const Index<3> &v, const Index<2> &pixel, float z) {
      const float d = metres[pixel];
      if(std::isnan(d))
        return;
      increment(views[v]);
      if(d > z + margin)
        increment(past[v]);
    }, options.mThreads);
  }

  template void ViewCounts::addDepth(const PinholeCamera0<float> &, const Array<uint16_t, 2> &, float, const DepthFusionOptions &);
  template void ViewCounts::addDepth(const PinholeCamera0<float> &, const Array<float, 2> &, float, const DepthFusionOptions &);

  VoxelVolume<uint8_t> ViewCounts::hull(unsigned minViews, unsigned maxMissed, unsigned maxPast) const
  {
    VoxelVolume<uint8_t> ret(frame(), range());
    const auto &r = range();
    for(int i : r[0])
      for(int j : r[1])
        for(int k : r[2]) {
          const unsigned views = mMaskViews.voxels()[i][j][k];
          const unsigned in = mInMask.voxels()[i][j][k];
          const unsigned past = mSeenPast.voxels()[i][j][k];
          ret.voxels()[i][j][k] = (views >= minViews && in + maxMissed >= views && past <= maxPast) ? 1 : 0;
        }
    return ret;
  }
}// namespace Ravl2
