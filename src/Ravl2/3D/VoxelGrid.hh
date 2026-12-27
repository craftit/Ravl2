//! Dense voxel grids: where the voxels are, projecting them into a camera, distance transforms, morphology,
//! smoothing, and saving them for numpy.
//!
//! A grid is an `Array<T, 3>` indexed [i][j][k] along the world's x, y and z. A `VoxelFrame` places it: voxel
//! (i, j, k) has its centre at origin + voxelSize * (i, j, k). A `VoxelVolume` holds the two together. An array's
//! range says which voxels it holds, so it may start anywhere; every function here works in those absolute
//! indices.
//!
//! Units: functions on a bare `Array` work in voxels (radius, sigma, distance); the same functions on a
//! `VoxelVolume` work in world units (metres for EnkiVision). Signed distances are positive outside the object,
//! negative inside, and zero on the surface.
//!
//! Thread safety: the functions keep no state, so they may run at once on different grids. A `VoxelVolume`, like
//! an `Array`, is a handle: copies share the voxels (use clone() for a separate copy).

#pragma once

#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <cereal/cereal.hpp>
#include "Ravl2/Array.hh"
#include "Ravl2/Threads.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/DistanceTransform.hh"
#include "Ravl2/3D/PinholeCamera0.hh"

namespace Ravl2
{
  //! Where a grid's voxels are: voxel (i, j, k) has its centre at origin + voxelSize * (i, j, k). The grid's axes
  //! are the world's.
  struct VoxelFrame {
    Point<float, 3> mOrigin = Point<float, 3>::Zero();
    float mVoxelSize = 1;

    //! The centre of a voxel.
    [[nodiscard]] Point<float, 3> centre(const Index<3> &index) const
    {
      return mOrigin + mVoxelSize * toPoint<float>(float(index[0]), float(index[1]), float(index[2]));
    }

    //! A point in (continuous) voxel coordinates: voxel centres are at whole numbers.
    [[nodiscard]] Point<float, 3> toGrid(const Point<float, 3> &point) const
    {
      return (point - mOrigin) / mVoxelSize;
    }

    //! The voxel whose centre is nearest a point. Halves round to even, as numpy's round().
    [[nodiscard]] Index<3> nearest(const Point<float, 3> &point) const
    {
      const Point<float, 3> g = toGrid(point);
      return Index<3>(int(std::nearbyint(g[0])), int(std::nearbyint(g[1])), int(std::nearbyint(g[2])));
    }

    //! A frame and range whose voxels cover the box [lo, hi]: the first voxel is centred on lo, and the last on
    //! or beyond hi; ceil((hi - lo) / voxelSize) + 1 voxels along each axis, worked in double as numpy would, so
    //! the same double bounds give numpy's grid.
    [[nodiscard]] static std::pair<VoxelFrame, IndexRange<3>> covering(const Point<double, 3> &lo, const Point<double, 3> &hi, double voxelSize)
    {
      VoxelFrame frame {lo.cast<float>(), float(voxelSize)};
      IndexRange<3> range;
      for(unsigned i = 0; i < 3; i++)
        range[i] = IndexRange<1>(0, int(std::ceil((hi[i] - lo[i]) / voxelSize)));
      return {frame, range};
    }

    //! covering() with float bounds (worked in double from them).
    [[nodiscard]] static std::pair<VoxelFrame, IndexRange<3>> covering(const Point<float, 3> &lo, const Point<float, 3> &hi, float voxelSize)
    {
      return covering(Point<double, 3>(lo.cast<double>()), Point<double, 3>(hi.cast<double>()), double(voxelSize));
    }

    [[nodiscard]] bool operator==(const VoxelFrame &other) const
    {
      return mOrigin == other.mOrigin && mVoxelSize == other.mVoxelSize;
    }

    template <class Archive>
    void serialize(Archive &archive)
    {
      archive(cereal::make_nvp("origin", mOrigin), cereal::make_nvp("voxelSize", mVoxelSize));
    }
  };

  //! A grid with its frame.
  template <typename DataT>
  class VoxelVolume
  {
  public:
    VoxelVolume() = default;

    //! A grid over range, values zero.
    VoxelVolume(const VoxelFrame &frame, const IndexRange<3> &range)
        : mFrame(frame),
          mVoxels(range)
    {}

    //! A grid over range, filled with value.
    VoxelVolume(const VoxelFrame &frame, const IndexRange<3> &range, const DataT &value)
        : mFrame(frame),
          mVoxels(range, value)
    {}

    //! Place existing voxels (shared, not copied).
    VoxelVolume(const VoxelFrame &frame, Array<DataT, 3> voxels)
        : mFrame(frame),
          mVoxels(std::move(voxels))
    {}

    [[nodiscard]] const VoxelFrame &frame() const
    {
      return mFrame;
    }

    [[nodiscard]] Array<DataT, 3> &voxels()
    {
      return mVoxels;
    }

    [[nodiscard]] const Array<DataT, 3> &voxels() const
    {
      return mVoxels;
    }

    [[nodiscard]] const IndexRange<3> &range() const
    {
      return mVoxels.range();
    }

    //! The range along one axis.
    [[nodiscard]] const IndexRange<1> &range(unsigned axis) const
    {
      return mVoxels.range()[axis];
    }

    [[nodiscard]] DataT &operator[](const Index<3> &index)
    {
      return mVoxels[index];
    }

    [[nodiscard]] const DataT &operator[](const Index<3> &index) const
    {
      return mVoxels[index];
    }

    //! The centre of a voxel.
    [[nodiscard]] Point<float, 3> centre(const Index<3> &index) const
    {
      return mFrame.centre(index);
    }

    //! Same frame and range (the voxels line up one to one).
    template <typename OtherT>
    [[nodiscard]] bool sameGrid(const VoxelVolume<OtherT> &other) const
    {
      return mFrame == other.frame() && range() == other.range();
    }

  private:
    VoxelFrame mFrame;
    Array<DataT, 3> mVoxels;
  };

  //! A separate copy of a volume.
  template <typename DataT>
  [[nodiscard]] VoxelVolume<DataT> clone(const VoxelVolume<DataT> &volume)
  {
    return VoxelVolume<DataT>(volume.frame(), clone(volume.voxels()));
  }

  //! @throws std::invalid_argument unless the volumes line up voxel for voxel.
  template <typename AT, typename BT>
  void requireSameGrid(const VoxelVolume<AT> &a, const VoxelVolume<BT> &b, const char *what)
  {
    if(!a.sameGrid(b))
      throw std::invalid_argument(std::string(what) + ": the volumes are on different grids");
  }

  //! Call fn(voxel, pixel, depth) for each voxel in range whose centre is at least minDepth in front of the
  //! camera and projects into image (a range of (row, col) pixels). pixel is the nearest pixel, halves rounding to
  //! even as numpy's round(); depth is along the camera's optical axis. This is the one projection used by depth
  //! fusion and the view counts, so they agree on which pixel a voxel sees.
  //! @param threads Threads to share the voxels between, in slabs along the first axis: 0 for defaultThreads()
  //!        (Threads.hh: one per CPU this thread may use, unless set process-wide), 1 for the calling thread only.
  //!        fn is then called from several threads at once, each voxel once, so it may change what belongs to its
  //!        own voxel but nothing shared, and it must not throw (on another thread that ends the program). Each
  //!        thread gets at least 2^20 voxels, so volumes under about two million stay on the calling thread. A
  //!        thread that can't be started leaves its slab to the calling thread.
  template <typename FuncT>
  void projectVoxels(const VoxelFrame &frame, const IndexRange<3> &range, const PinholeCamera0<float> &camera, const IndexRange<2> &image, float minDepth,
                     FuncT &&fn, unsigned threads = 1)
  {
    if(range.empty() || image.empty())
      return;
    threads = threadsFor(threads);
    threads = unsigned(std::min<size_t>(threads, std::max<size_t>(1, range.elements() / (1u << 20))));
    threads = std::min(threads, unsigned(range.size(0)));
    if(threads > 1) {
      // Slabs of whole planes, as even as they can be; the calling thread does the last.
      std::vector<std::jthread> workers;
      const int planes = range.size(0);
      int first = range.min(0);
      for(unsigned t = 0; t < threads; t++) {
        const int count = planes / int(threads) + (int(t) < planes % int(threads) ? 1 : 0);
        IndexRange<3> slab = range;
        slab[0] = IndexRange<1>(first, first + count - 1);
        first += count;
        bool started = false;
        if(t + 1 < threads) {
          try {
            workers.emplace_back([&, slab]() { projectVoxels(frame, slab, camera, image, minDepth, fn, 1); });
            started = true;
          } catch(const std::system_error &) {
            // Out of threads: this slab is done here, so the view is still whole.
          }
        }
        if(!started)
          projectVoxels(frame, slab, camera, image, minDepth, fn, 1);
      }
      return;// the workers join as they go
    }
    // The camera's internal frame is (row, col, depth); see PinholeCamera0. Each line of voxels along the third
    // axis is projected in one pass (so the compiler can vectorise it), then fn is called for those in view.
    // Every step is written out, one rounding each, so it gives the same bits on any machine where the calling file
    // is built without fused multiply-adds (-ffp-contract=off, as DepthFusion.cc is).
    const Matrix<float, 3, 3> &R = camera.R();
    const Vector<float, 3> &t = camera.t();
    const float vs = frame.mVoxelSize;
    const float sx = R(0, 2) * vs, sy = R(1, 2) * vs, sz = R(2, 2) * vs;
    const float cx = camera.cx();
    const float cy = camera.cy();
    const float fx = camera.fx();
    const float fy = camera.fy();
    const auto rowMin = float(image.min(0));
    const auto rowMax = float(image.max(0));
    const auto colMin = float(image.min(1));
    const auto colMax = float(image.max(1));
    const int k0 = range[2].min();
    const auto n = size_t(range[2].size());
#if defined(__x86_64__) && !defined(__SSE4_1__)
    const float roundMagic = 12582912.0f;// 1.5 * 2^23
#endif
    std::vector<float> zs(n);
    std::vector<int> rows(n), cols(n);
    std::vector<uint8_t> inView(n);
    for(int i : range[0]) {
      for(int j : range[1]) {
        const Point<float, 3> c = frame.centre(Index<3>(i, j, k0));
        const float px = R(0, 0) * c[0] + R(0, 1) * c[1] + R(0, 2) * c[2] + t[0];
        const float py = R(1, 0) * c[0] + R(1, 1) * c[1] + R(1, 2) * c[2] + t[1];
        const float pz = R(2, 0) * c[0] + R(2, 1) * c[1] + R(2, 2) * c[2] + t[2];
        float *const zp = zs.data();
        int *const rp = rows.data();
        int *const cp = cols.data();
        uint8_t *const vp = inView.data();
        const int nq = int(n);
        for(int q = 0; q < nq; q++) {
          const float fq = float(q);
          const float x = px + fq * sx;
          const float y = py + fq * sy;
          const float z = pz + fq * sz;
          const float inv = 1.0f / z;
          // Nearest, halves to even, as std::nearbyint in the default rounding mode, but without a library call
          // where the processor has no rounding instruction (x86-64 before SSE4.1), so it vectorises there too.
          // Exact for |v| < 2^22; larger values stay far outside any image.
#if defined(__x86_64__) && !defined(__SSE4_1__)
          const float row = (cx + fx * x * inv + roundMagic) - roundMagic;
          const float col = (cy + fy * y * inv + roundMagic) - roundMagic;
#else
          const float row = std::nearbyint(cx + fx * x * inv);
          const float col = std::nearbyint(cy + fy * y * inv);
#endif
          const bool in = (z >= minDepth) & (row >= rowMin) & (row <= rowMax) & (col >= colMin) & (col <= colMax);
          zp[q] = z;
          // Only in-view values are converted (others could be out of int's range).
          rp[q] = int(in ? row : 0.0f);
          cp[q] = int(in ? col : 0.0f);
          vp[q] = in ? 1 : 0;
        }
        for(int q = 0; q < nq; q++)
          if(vp[q] != 0)
            fn(Index<3>(i, j, k0 + q), Index<2>(rp[q], cp[q]), zp[q]);
      }
    }
  }

  // SignedDistanceT, how signedDistance() measures, is in Ravl2/DistanceTransform.hh (shared with images).

  //! Squared distance, in voxels, from each voxel's centre to the nearest voxel that is set (non-zero); zero for
  //! set voxels, and infinite everywhere if none is set. Exact (Felzenszwalb and Huttenlocher), linear in size.
  [[nodiscard]] Array<float, 3> squaredDistanceToSet(const Array<uint8_t, 3> &set);

  //! The signed distance of an occupancy grid, in voxels (see SignedDistanceT). Infinite outside if nothing is
  //! occupied, and minus infinity inside if everything is.
  [[nodiscard]] Array<float, 3> signedDistance(const Array<uint8_t, 3> &occupancy, SignedDistanceT measure = SignedDistanceT::ToSurface);

  //! Occupied voxels and every voxel within radius (in voxels, Euclidean) of one. (scipy's binary_dilation with
  //! iterations=n grows a diamond instead; the two agree for a radius of 1.)
  [[nodiscard]] Array<uint8_t, 3> dilate(const Array<uint8_t, 3> &occupancy, float radius);

  //! Occupied voxels further than radius (in voxels, Euclidean) from every empty voxel; outside the grid counts as
  //! empty.
  [[nodiscard]] Array<uint8_t, 3> erode(const Array<uint8_t, 3> &occupancy, float radius);

  //! Dilate then erode: closes gaps and dents narrower than about twice radius (in voxels).
  [[nodiscard]] Array<uint8_t, 3> close(const Array<uint8_t, 3> &occupancy, float radius);

  //! Occupy every empty voxel that can't reach the edge of the grid through empty voxels (6-connected): fill
  //! the cavities.
  [[nodiscard]] Array<uint8_t, 3> fillHoles(const Array<uint8_t, 3> &occupancy);

  //! Gaussian smoothing with sigma in voxels, separable, truncated at 4 sigma and reflected at the edges (as
  //! scipy.ndimage.gaussian_filter). NaN voxels (unobserved, as DepthFusion leaves them) are skipped: each other
  //! voxel becomes the weighted mean of the known voxels around it, and NaN voxels stay NaN. Without NaN the
  //! result is the plain Gaussian's (the same bytes as before NaN was skipped).
  [[nodiscard]] Array<float, 3> gaussianFilter(const Array<float, 3> &volume, float sigma);

  //! The signed distance of an occupancy volume, in world units.
  [[nodiscard]] VoxelVolume<float> signedDistance(const VoxelVolume<uint8_t> &occupancy, SignedDistanceT measure = SignedDistanceT::ToSurface);

  //! dilate(), erode() and close() with the radius in world units.
  [[nodiscard]] VoxelVolume<uint8_t> dilate(const VoxelVolume<uint8_t> &occupancy, float radius);
  [[nodiscard]] VoxelVolume<uint8_t> erode(const VoxelVolume<uint8_t> &occupancy, float radius);
  [[nodiscard]] VoxelVolume<uint8_t> close(const VoxelVolume<uint8_t> &occupancy, float radius);

  //! fillHoles() on a volume.
  [[nodiscard]] VoxelVolume<uint8_t> fillHoles(const VoxelVolume<uint8_t> &occupancy);

  //! gaussianFilter() with sigma in world units.
  [[nodiscard]] VoxelVolume<float> gaussianFilter(const VoxelVolume<float> &volume, float sigma);

  //! Mark the voxels points cover. With pointSize 0, each point marks its nearest voxel (halves rounding to even).
  //! Otherwise each point stands for an axis-aligned cube of that size centred on it, and marks every voxel whose
  //! centre is inside the cube, taking each axis as [p - size/2, p + size/2): cubes on a lattice of that spacing
  //! (such as a coarser grid's voxel centres) then mark every voxel they cover exactly once, without gaps or ties.
  //! A face within 1e-3 voxel of a centre counts as on it, so the rounding of the points can't open gaps between
  //! neighbouring cubes. A cube holding no voxel centre marks its nearest voxel. Returns the number of points that
  //! marked nothing, being outside the grid.
  size_t markPoints(VoxelVolume<uint8_t> &occupancy, const std::vector<Point<float, 3>> &points, float pointSize = 0);

  //! Fill the cavities of a signed distance: values at or above level (outside) that can't reach the edge of the
  //! grid through outside voxels (6-connected; NaN counts as outside) become inside, their sign flipped about
  //! level. Removes the bubbles inside an object, which would otherwise be meshed as small closed surfaces.
  //! Returns the number of voxels changed.
  size_t fillCavities(VoxelVolume<float> &distance, float level = 0);

  //! Make everything on the far side of a plane outside: value = max(value, offset - normal.x) for each voxel
  //! centre x. With a unit normal, the surface then stays where normal.x >= offset (e.g. above a table).
  void boundByPlane(VoxelVolume<float> &distance, const Vector<float, 3> &normal, float offset);

  //! A numpy .npy file's contents: its type (numpy's descr, such as "<f4"), shape, and data in C order.
  struct NpyData {
    std::string mDescr;
    std::vector<size_t> mShape;
    std::vector<char> mBytes;
  };

  //! Read a .npy file (versions 1 to 3, C order).
  //! @throws std::runtime_error if the file can't be read or isn't a C-order .npy.
  [[nodiscard]] NpyData readNpy(const std::filesystem::path &filename);

  //! Save a volume as a numpy .npy file (C order, shape = the range's size, [i][j][k] = x, y, z), with a JSON file
  //! beside it (the same name, .json) holding the frame:
  //! {"origin": [x, y, z], "voxelSize": v, "min": [i, j, k], "first": [x, y, z], "dtype": "<f4"}.
  //! "first" is the centre of the array's element [0, 0, 0] (origin + voxelSize * min), which is all numpy needs.
  //! Types: float, double, uint8_t, uint16_t, int32_t.
  //! @throws std::runtime_error if a file can't be written.
  template <typename DataT>
  void saveVoxels(const std::filesystem::path &filename, const VoxelVolume<DataT> &volume);

  //! Load a volume saved by saveVoxels(), or any C-order .npy of the type (numpy's bool loads as uint8_t). Without
  //! the JSON the frame is the default and the range starts at 0.
  //! @throws std::runtime_error if the file can't be read, or holds another type.
  template <typename DataT>
  [[nodiscard]] VoxelVolume<DataT> loadVoxels(const std::filesystem::path &filename);

  //! Load a volume of any of the saved types, or bool, as float.
  //! @throws std::runtime_error if the file can't be read or holds another type.
  [[nodiscard]] VoxelVolume<float> loadVoxelsAsFloat(const std::filesystem::path &filename);

  extern template void saveVoxels(const std::filesystem::path &, const VoxelVolume<float> &);
  extern template void saveVoxels(const std::filesystem::path &, const VoxelVolume<double> &);
  extern template void saveVoxels(const std::filesystem::path &, const VoxelVolume<uint8_t> &);
  extern template void saveVoxels(const std::filesystem::path &, const VoxelVolume<uint16_t> &);
  extern template void saveVoxels(const std::filesystem::path &, const VoxelVolume<int32_t> &);
  extern template VoxelVolume<float> loadVoxels(const std::filesystem::path &);
  extern template VoxelVolume<double> loadVoxels(const std::filesystem::path &);
  extern template VoxelVolume<uint8_t> loadVoxels(const std::filesystem::path &);
  extern template VoxelVolume<uint16_t> loadVoxels(const std::filesystem::path &);
  extern template VoxelVolume<int32_t> loadVoxels(const std::filesystem::path &);
}
