//! Fusing depth maps into a truncated signed distance volume (TSDF), and counting the views that see voxels in
//! silhouettes or past depth readings (for a visual hull).
//!
//! Example: fuse a set of views, then mesh where at least three views agree.
//! @code
//! auto [frame, range] = VoxelFrame::covering(lo, hi, 0.001f);
//! TsdfVolume tsdf(frame, range);
//! DepthFusionOptions options;
//! options.mTruncation = 0.006f;
//! options.mDepthOffset = 0.003f;   // the sensor reads 3 mm long
//! for(const auto &[camera, depth] : views)   // PinholeCamera0<float>, Array<uint16_t, 2> in mm
//!   tsdf.fuse(camera, depth, options);
//! VoxelVolume<float> distance = tsdf.distance(3);
//! // Voxels too few views saw are NaN: smoothing skips them, and marching cubes leaves a hole there. For a closed
//! // mesh, fill or bound them first (e.g. from a hull).
//! TriMesh<float> mesh = marchingCubes(gaussianFilter(distance, 0.0007f));
//! @endcode
//!
//! World units are metres here: the default depth scale takes 16-bit depth images as millimetres.
//!
//! Thread safety: a TsdfVolume or ViewCounts may be read from several threads at once, but not while a view is
//! being added. Adding a view shares its voxels between threads itself (DepthFusionOptions::mThreads): on 17
//! million voxels and a 640x480 view, about 36 ms a view on one thread and 6 ms on 8 (Ryzen 7950X, or Apple M1
//! Pro). The result is the same, byte for byte, on any number of threads, and on any machine: x86-64 and arm64
//! builds give the same bytes for the same inputs (the arithmetic is written out step by step, without Eigen's
//! vector kernels or fused multiply-adds).

#pragma once

#include <cstdint>
#include <optional>
#include <type_traits>
#include "Ravl2/3D/VoxelGrid.hh"

namespace Ravl2
{
  //! How to read and fuse a depth map.
  struct DepthFusionOptions {
    //! Distances are clipped to +-truncation; a voxel further behind the surface than this isn't updated.
    float mTruncation = 0.006f;
    //! Voxels nearer the camera than this (along its axis) are skipped.
    float mMinDepth = 0.05f;
    //! Depth = reading * scale - offset. The scale is world units per reading: by default 0.001 for integer
    //! images (millimetres to metres) and 1 for floating point ones (already metres). The offset is subtracted
    //! from every reading (a sensor that reads long). A reading of 0, or not finite, is no reading.
    std::optional<float> mDepthScale;
    float mDepthOffset = 0.0f;
    //! Weight each reading by the cosine of the angle between the line of sight and the surface normal (from
    //! the depth map's neighbouring pixels). A reading without four valid neighbours is then skipped.
    bool mWeightByViewAngle = false;
    //! Weight each reading by 1 / depth^2 (depth noise of structured light and stereo grows with depth^2).
    bool mWeightByDepthNoise = false;
    //! Threads each view's voxels are shared between: 0 for defaultThreads() (Ravl2/Threads.hh: one per CPU the
    //! calling thread may use, unless set process-wide with setDefaultThreads()), 1 for the calling thread only.
    //! The result is the same, byte for byte, whatever the number.
    unsigned mThreads = 0;

    //! The scale for a depth image type.
    template <typename DepthT>
    [[nodiscard]] float depthScale() const
    {
      return mDepthScale.value_or(std::is_floating_point_v<DepthT> ? 1.0f : 0.001f);
    }
  };

  //! A truncated signed distance volume: the weighted mean of each view's distance from the voxel to the surface
  //! along the camera's axis (positive in front of the surface, so outside the object; NaN where no view reached),
  //! with the total weight and the number of views that updated each voxel.
  class TsdfVolume
  {
  public:
    //! An empty volume over a grid.
    TsdfVolume(const VoxelFrame &frame, const IndexRange<3> &range);

    //! Carry on from a saved state: meanDistance(), weights() and views() as saved.
    //! @throws std::invalid_argument if they aren't on the same grid.
    TsdfVolume(const VoxelVolume<float> &meanDistance, const VoxelVolume<float> &weights, const VoxelVolume<uint16_t> &views);

    //! Fuse one view. The camera holds the view's pose (the volume's frame to the camera). The depth image is
    //! indexed (row, col) as the camera's image points (its range may start anywhere); each voxel takes the
    //! nearest pixel's reading. Supported depth types: uint16_t, float.
    template <typename DepthT>
    void fuse(const PinholeCamera0<float> &camera, const Array<DepthT, 2> &depth, const DepthFusionOptions &options);

    //! The fused distance where at least minViews views updated a voxel (and at least one), else missing.
    [[nodiscard]] VoxelVolume<float> distance(unsigned minViews = 1, float missing = std::numeric_limits<float>::quiet_NaN()) const;

    //! The weighted mean distance (NaN where never updated).
    [[nodiscard]] const VoxelVolume<float> &meanDistance() const
    {
      return mDistance;
    }

    //! The total weight of each voxel.
    [[nodiscard]] const VoxelVolume<float> &weights() const
    {
      return mWeight;
    }

    //! The number of views that updated each voxel.
    [[nodiscard]] const VoxelVolume<uint16_t> &views() const
    {
      return mViews;
    }

    [[nodiscard]] const VoxelFrame &frame() const
    {
      return mDistance.frame();
    }

    [[nodiscard]] const IndexRange<3> &range() const
    {
      return mDistance.range();
    }

  private:
    VoxelVolume<float> mDistance;
    VoxelVolume<float> mWeight;
    VoxelVolume<uint16_t> mViews;
  };

  //! Per voxel, how many views saw it and what they saw: in a silhouette (masks), and in front of or past the
  //! surface (depth maps). For a visual hull, and for carving away free space.
  class ViewCounts
  {
  public:
    //! Zero counts over a grid.
    ViewCounts(const VoxelFrame &frame, const IndexRange<3> &range);

    //! Carry on from saved counts.
    //! @throws std::invalid_argument if they aren't on the same grid.
    ViewCounts(const VoxelVolume<uint16_t> &maskViews, const VoxelVolume<uint16_t> &inMask, const VoxelVolume<uint16_t> &depthViews,
               const VoxelVolume<uint16_t> &seenPast);

    //! Add a silhouette: each voxel whose centre projects into the image (at least minDepth in front) counts a
    //! mask view, and an in-mask one if its nearest pixel is non-zero.
    //! threads as DepthFusionOptions::mThreads (0: defaultThreads()).
    void addMask(const PinholeCamera0<float> &camera, const Array<uint8_t, 2> &mask, float minDepth = 0.05f, unsigned threads = 0);

    //! Add a depth map: each voxel with a reading at its pixel counts a depth view, and a seen-past one if the
    //! reading (scaled and offset as for fusion) is more than margin beyond it, so the camera saw through it.
    //! Supported depth types: uint16_t, float.
    template <typename DepthT>
    void addDepth(const PinholeCamera0<float> &camera, const Array<DepthT, 2> &depth, float margin, const DepthFusionOptions &options);

    //! The visual hull: voxels that at least minViews mask views saw, inside all but maxMissed of those masks,
    //! and that at most maxPast depth views saw past.
    [[nodiscard]] VoxelVolume<uint8_t> hull(unsigned minViews = 1, unsigned maxMissed = 0, unsigned maxPast = 0) const;

    //! Mask views whose image each voxel projects into.
    [[nodiscard]] const VoxelVolume<uint16_t> &maskViews() const
    {
      return mMaskViews;
    }

    //! Mask views with the voxel inside the silhouette.
    [[nodiscard]] const VoxelVolume<uint16_t> &inMask() const
    {
      return mInMask;
    }

    //! Depth views with a reading at the voxel's pixel.
    [[nodiscard]] const VoxelVolume<uint16_t> &depthViews() const
    {
      return mDepthViews;
    }

    //! Depth views that saw past the voxel.
    [[nodiscard]] const VoxelVolume<uint16_t> &seenPast() const
    {
      return mSeenPast;
    }

    [[nodiscard]] const VoxelFrame &frame() const
    {
      return mMaskViews.frame();
    }

    [[nodiscard]] const IndexRange<3> &range() const
    {
      return mMaskViews.range();
    }

  private:
    VoxelVolume<uint16_t> mMaskViews;
    VoxelVolume<uint16_t> mInMask;
    VoxelVolume<uint16_t> mDepthViews;
    VoxelVolume<uint16_t> mSeenPast;
  };
}
