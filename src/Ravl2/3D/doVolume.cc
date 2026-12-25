//! doVolume: build, combine, inspect and mesh signed distance volumes, a step at a time, so variants can be run
//! and compared without writing code. Volumes are .npy files with a .json beside them holding the grid's frame
//! (see VoxelGrid.hh: saveVoxels()); numpy reads them directly. Lengths (radius, sigma, offsets, truncation) are
//! in world units, metres; depth images are 16 bit millimetres unless --depth-scale says otherwise.
//!
//! Subcommands (doVolume <subcommand> --help for each):
//!   fuse       fuse depth maps into a truncated signed distance (mean, weights and view counts)
//!   count      count, per voxel, the views that saw it, had it in their mask, and saw past it
//!   hull       the visual hull from those counts
//!   occupancy  rasterise a list of points (N x 3 .npy, such as hull voxel centres) into a grid
//!   threshold  occupancy where a volume reaches a minimum
//!   distance   signed distance of an occupancy grid, after optional dilation, closing and hole filling
//!   select     keep a fused distance where enough views saw it, NaN elsewhere
//!   combine    fill, max or min of two volumes (the second plus an offset)
//!   plane      make everything beyond a plane outside (e.g. below a table)
//!   smooth     Gaussian smoothing
//!   mesh       marching cubes to a .ply or .obj mesh
//!   slice      a slice as a colour image: blue inside, red outside, grey for NaN
//!   stats      the grid, value range and missing count
//!
//! A pipeline like EnkiVision's turntable_surface_mesh.py:
//! @code
//! doVolume occupancy --points hull_points.npy --box x0 y0 z0 x1 y1 z1 --voxel 0.001 --out occ.npy
//!   (or --point-size 0.0015 to mark every voxel under each 1.5 mm hull voxel: no gaps, so no --dilate below)
//! doVolume fuse --views views.json --like occ.npy --trunc 0.006 --depth-offset 0.003 --out tsdf.npy
//! doVolume distance --in occ.npy --dilate 0.001 --close 0.001 --fill --out hull.npy
//! doVolume select --in tsdf.npy --views tsdf_views.npy --min-views 3 --out fused.npy
//! doVolume combine --a fused.npy --b hull.npy --op fill --out s.npy
//! doVolume combine --a s.npy --b hull.npy --op max --offset -0.002 --out s.npy
//! doVolume plane --in s.npy --normal 0 0 1 --offset -0.047 --out s.npy
//! doVolume smooth --in s.npy --sigma 0.0007 --out s.npy
//! doVolume mesh --in s.npy --step 4 --fill-cavities --largest 1 --out mesh.ply
//! @endcode
//!
//! A views file (paths relative to it; poses map the volume's frame to the camera, OpenCV camera axes, as
//! BOP's cam_R_m2c and cam_t_m2c; "tScale" converts t to the volume's units, 0.001 for BOP's millimetres):
//! @code
//! {"K": [[fx, 0, cx], [0, fy, cy], [0, 0, 1]], "tScale": 1.0,
//!  "views": [{"depth": "depth_0.png", "mask": "mask_0.png", "R": [[...], [...], [...]], "t": [x, y, z]}, ...]}
//! @endcode
//! A view may have its own "K". K and R may also be flat, 9 numbers in row order (as BOP's cam_K and cam_R_m2c),
//! and t a column ([[x], [y], [z]]). K must be a pinhole matrix in row order (zeros below the diagonal, 1 in the
//! corner, no skew), which catches a K flattened by columns. R must be a rotation (orthonormal, determinant +1, to
//! 1e-3); a transposed one (camera to model, or flattened by columns) can't be told apart. A view that fails either
//! check is named in the error. Masks are 8 bit, non-zero inside.

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <CLI/CLI.hpp>
#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "Ravl2/3D/DepthFusion.hh"
#include "Ravl2/3D/MarchingCubes.hh"
#include "Ravl2/3D/MeshIO.hh"
#include "Ravl2/ImageIO/ImageIOInit.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace
{
  using namespace Ravl2;
  namespace fs = std::filesystem;

  //! out.npy with a suffix on its stem: tsdf.npy, "_views" -> tsdf_views.npy.
  fs::path withSuffix(const fs::path &file, const std::string &suffix)
  {
    return file.parent_path() / (file.stem().string() + suffix + ".npy");
  }

  template <typename FuncT>
  void forEachVoxel(const IndexRange<3> &range, FuncT &&fn)
  {
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2])
          fn(i, j, k);
  }

  //! The cameras and images of a views file.
  struct View {
    PinholeCamera0<float> mCamera;
    fs::path mDepth;
    fs::path mMask;
  };

  //! The numbers of a JSON value in order, nested arrays flattened: [[a, b], [c]] and [a, b, c] are the same.
  void flatten(const nlohmann::json &j, std::vector<float> &out)
  {
    if(j.is_array()) {
      for(const auto &e : j)
        flatten(e, out);
    } else {
      out.push_back(j.get<float>());
    }
  }

  std::vector<float> numbers(const nlohmann::json &j, size_t count, const char *name)
  {
    std::vector<float> out;
    flatten(j, out);
    if(out.size() != count)
      throw std::runtime_error(fmt::format("views file: {} has {} numbers, not {}", name, out.size(), count));
    return out;
  }

  //! A 3x3 matrix as rows ([[...], [...], [...]]) or flat in row order (9 numbers, as BOP's cam_K and cam_R_m2c).
  Matrix<float, 3, 3> toMatrix3(const nlohmann::json &j, const char *name)
  {
    const auto n = numbers(j, 9, name);
    Matrix<float, 3, 3> m;
    for(int r = 0; r < 3; r++)
      for(int c = 0; c < 3; c++)
        m(r, c) = n[size_t(r * 3 + c)];
    return m;
  }

  std::vector<View> readViews(const fs::path &file)
  {
    std::ifstream in(file);
    if(!in)
      throw std::runtime_error(fmt::format("Can't open '{}'", file.string()));
    const auto j = nlohmann::json::parse(in);
    const fs::path dir = file.parent_path();
    const float tScale = j.value("tScale", 1.0f);
    std::vector<View> views;
    for(const auto &v : j.at("views")) {
      const auto viewName = fmt::format("view {}{}", views.size(), v.contains("depth") ? " (" + v["depth"].get<std::string>() + ")" : std::string());
      const Matrix<float, 3, 3> K = toMatrix3(v.contains("K") ? v["K"] : j.at("K"), "K");
      // A pinhole matrix: zeros under the diagonal, 1 in the corner, no skew (the camera has none). This catches
      // a K flattened by columns, which would otherwise put the principal point at 0.
      if(K(1, 0) != 0 || K(2, 0) != 0 || K(2, 1) != 0 || std::abs(K(2, 2) - 1.0f) > 1e-6f || std::abs(K(0, 1)) > 1e-6f * std::abs(K(0, 0)))
        throw std::runtime_error(fmt::format("views file: {}: K isn't [[fx, 0, cx], [0, fy, cy], [0, 0, 1]] in row order", viewName));
      const Matrix<float, 3, 3> R = toMatrix3(v.at("R"), "R");
      // A rotation: orthonormal rows, determinant +1. (A transposed rotation passes: it is one too.)
      const float orthoError = (R * R.transpose() - Matrix<float, 3, 3>::Identity()).cwiseAbs().maxCoeff();
      const float det = R.determinant();
      if(!(orthoError < 1e-3f) || !(std::abs(det - 1.0f) < 1e-3f))
        throw std::runtime_error(fmt::format("views file: {}: R isn't a rotation (R R^T differs from I by {}, determinant {})", viewName, orthoError, det));
      const auto tn = numbers(v.at("t"), 3, "t");
      const Vector<float, 3> t = toVector<float>(tn[0], tn[1], tn[2]) * tScale;
      View view;
      if(v.contains("depth"))
        view.mDepth = dir / v["depth"].get<std::string>();
      if(v.contains("mask"))
        view.mMask = dir / v["mask"].get<std::string>();
      // Fusion and counting take the image's own range, not the camera's.
      view.mCamera = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(K(0, 2), K(1, 2), K(0, 0), K(1, 1), R, t, IndexRange<2>({1, 1}));
      views.push_back(view);
    }
    return views;
  }

  template <typename PixelT>
  Array<PixelT, 2> loadImage(const fs::path &file)
  {
    Array<PixelT, 2> image;
    if(!ioLoad(image, file.string()))
      throw std::runtime_error(fmt::format("Can't load '{}'", file.string()));
    return image;
  }

  //! The grid to build: like an existing volume's, or a box at a voxel size.
  struct GridArgs {
    std::string mLike;
    std::vector<double> mBox;
    double mVoxel = 0.001;

    void add(CLI::App *app)
    {
      app->add_option("--like", mLike, "Use the grid of this volume (.npy with its .json)");
      app->add_option("--box", mBox, "Or a box: x0 y0 z0 x1 y1 z1")->expected(6);
      app->add_option("--voxel", mVoxel, "Voxel size with --box")->capture_default_str();
    }

    [[nodiscard]] std::pair<VoxelFrame, IndexRange<3>> grid() const
    {
      if(!mLike.empty()) {
        const auto like = loadVoxelsAsFloat(mLike);
        return {like.frame(), like.range()};
      }
      if(mBox.size() != 6)
        throw std::runtime_error("give --like or --box");
      return VoxelFrame::covering(toPoint<double>(mBox[0], mBox[1], mBox[2]), toPoint<double>(mBox[3], mBox[4], mBox[5]), mVoxel);
    }
  };

  //! How depth images are read.
  struct DepthArgs {
    float mScale = 0.001f;
    float mOffset = 0;
    float mMinDepth = 0.05f;
    unsigned mThreads = 0;

    void add(CLI::App *app)
    {
      app->add_option("--threads", mThreads, "Threads to share each view's voxels between (0: one per CPU this process may use)")->capture_default_str();
      app->add_option("--depth-scale", mScale, "Metres per depth reading")->capture_default_str();
      app->add_option("--depth-offset", mOffset, "Subtracted from every reading, metres (the sensor reads long)")->capture_default_str();
      app->add_option("--min-depth", mMinDepth, "Skip voxels nearer the camera, metres")->capture_default_str();
    }

    void apply(DepthFusionOptions &options) const
    {
      options.mDepthScale = mScale;
      options.mDepthOffset = mOffset;
      options.mMinDepth = mMinDepth;
      options.mThreads = mThreads;
    }
  };
}// namespace

int main(int argc, char **argv)
{
  CLI::App app {"Build, combine, inspect and mesh signed distance volumes (.npy with a .json frame). Lengths are in metres."};
  app.require_subcommand(1);
  std::string viewsFile;
  std::string out;
  std::string in;
  std::string resume;

  // fuse
  auto *fuse = app.add_subcommand("fuse", "Fuse depth maps into a truncated signed distance volume");
  GridArgs fuseGrid;
  DepthArgs fuseDepth;
  DepthFusionOptions options;
  fuse->add_option("--views", viewsFile, "Views file (JSON)")->required();
  fuseGrid.add(fuse);
  fuseDepth.add(fuse);
  fuse->add_option("--resume", resume, "Carry on from an earlier fuse's output (its mean .npy; _weights and _views beside it)");
  fuse->add_option("--trunc", options.mTruncation, "Truncation distance")->capture_default_str();
  fuse->add_flag("--weight-angle", options.mWeightByViewAngle, "Weight by the cosine of the viewing angle");
  fuse->add_flag("--weight-depth", options.mWeightByDepthNoise, "Weight by 1 / depth^2");
  fuse->add_option("--out", out, "Mean distance .npy (NaN where unseen); _weights and _views beside it")->required();

  // count
  auto *count = app.add_subcommand("count", "Count per voxel the views that saw it, had it in their mask, and saw past it");
  GridArgs countGrid;
  DepthArgs countDepth;
  float pastMargin = 0.012f;
  count->add_option("--views", viewsFile, "Views file (JSON) with masks and/or depths")->required();
  countGrid.add(count);
  countDepth.add(count);
  count->add_option("--resume", resume, "Carry on from an earlier count (its prefix .npy)");
  count->add_option("--past-margin", pastMargin, "A voxel is seen past when the depth is this much beyond it")->capture_default_str();
  count->add_option("--out", out, "Prefix .npy: writes _maskviews, _inmask, _depthviews and _past beside it")->required();

  // hull
  auto *hull = app.add_subcommand("hull", "The visual hull from count's output");
  unsigned minViews = 1;
  unsigned maxMissed = 0;
  unsigned maxPast = 0;
  hull->add_option("--counts", in, "count's --out")->required();
  hull->add_option("--min-views", minViews, "Seen by at least this many mask views")->capture_default_str();
  hull->add_option("--max-missed", maxMissed, "Outside at most this many of those masks")->capture_default_str();
  hull->add_option("--max-past", maxPast, "Seen past by at most this many depth views")->capture_default_str();
  hull->add_option("--out", out, "Occupancy .npy")->required();

  // occupancy
  auto *occupancy = app.add_subcommand("occupancy", "Rasterise points (N x 3 .npy) into a grid: their nearest voxels");
  std::string points;
  GridArgs occGrid;
  float pointSize = 0;
  occupancy->add_option("--points", points, "N x 3 points (float32 or float64)")->required();
  occupancy->add_option("--point-size", pointSize,
                        "Each point is a cube of this size: mark every voxel whose centre it holds (e.g. the hull's voxel size). 0: the nearest voxel")
    ->capture_default_str();
  occGrid.add(occupancy);
  occupancy->add_option("--out", out, "Occupancy .npy (uint8)")->required();

  // threshold
  auto *threshold = app.add_subcommand("threshold", "Occupancy (uint8) where a volume reaches a minimum");
  float minimum = 1;
  threshold->add_option("--in", in, "Volume")->required();
  threshold->add_option("--min", minimum, "Minimum value")->capture_default_str();
  threshold->add_option("--out", out, "Occupancy .npy")->required();

  // distance
  auto *distance = app.add_subcommand("distance", "Signed distance of an occupancy grid (positive outside)");
  float dilateRadius = 0;
  float closeRadius = 0;
  bool fill = false;
  bool toCentres = false;
  distance->add_option("--in", in, "Occupancy .npy (uint8 or bool)")->required();
  distance->add_option("--dilate", dilateRadius, "Dilate by this radius first");
  distance->add_option("--close", closeRadius, "Then close with this radius");
  distance->add_flag("--fill", fill, "Then fill cavities");
  distance->add_flag("--to-centres", toCentres, "Measure between voxel centres, as scipy's edt (half a voxel further than the surface)");
  distance->add_option("--out", out, "Signed distance .npy")->required();

  // select
  auto *select = app.add_subcommand("select", "Keep a fused distance where enough views saw it, NaN elsewhere");
  std::string viewsVolume;
  unsigned selectViews = 3;
  select->add_option("--in", in, "Fused distance .npy")->required();
  select->add_option("--views", viewsVolume, "Its view counts .npy")->required();
  select->add_option("--min-views", selectViews, "Minimum views")->capture_default_str();
  select->add_option("--out", out, "Output .npy")->required();

  // combine
  auto *combine = app.add_subcommand("combine", "Combine two volumes: fill (a, or b where a is NaN), max or min (with b + offset)");
  std::string a;
  std::string b;
  std::string op = "fill";
  float offset = 0;
  combine->add_option("--a", a, "First volume")->required();
  combine->add_option("--b", b, "Second volume")->required();
  combine->add_option("--op", op, "fill, max or min")->capture_default_str()->check(CLI::IsMember({"fill", "max", "min"}));
  combine->add_option("--offset", offset, "Added to b first")->capture_default_str();
  combine->add_option("--out", out, "Output .npy")->required();

  // plane
  auto *plane = app.add_subcommand("plane", "Make everything where normal.x < offset outside");
  std::vector<float> normal;
  plane->add_option("--in", in, "Volume")->required();
  plane->add_option("--normal", normal, "Normal (made unit length)")->expected(3)->required();
  plane->add_option("--offset", offset, "Offset along the normal")->required();
  plane->add_option("--out", out, "Output .npy")->required();

  // smooth
  auto *smooth = app.add_subcommand("smooth", "Gaussian smoothing");
  float sigma = 0.0007f;
  smooth->add_option("--in", in, "Volume")->required();
  smooth->add_option("--sigma", sigma, "Sigma")->capture_default_str();
  smooth->add_option("--out", out, "Output .npy")->required();

  // mesh
  auto *mesh = app.add_subcommand("mesh", "Marching cubes to a mesh (.ply or .obj)");
  float level = 0;
  int step = 1;
  bool ascii = false;
  bool fillCavitiesFirst = false;
  size_t largest = 0;
  mesh->add_option("--in", in, "Volume")->required();
  mesh->add_flag("--fill-cavities", fillCavitiesFirst, "Fill the bubbles inside the object first (outside voxels that can't reach the grid's edge)");
  mesh->add_option("--largest", largest, "Keep only this many of the largest connected pieces (0: all)")->capture_default_str();
  mesh->add_option("--level", level, "Iso level")->capture_default_str();
  mesh->add_option("--step", step, "Cell size in voxels")->capture_default_str();
  mesh->add_flag("--ascii", ascii, "ASCII PLY");
  mesh->add_option("--out", out, "Mesh file")->required();

  // slice
  auto *slice = app.add_subcommand("slice", "A slice as a colour image: blue inside, red outside, grey for NaN");
  std::string axis = "z";
  float at = 0;
  float scale = 0;
  slice->add_option("--in", in, "Volume")->required();
  slice->add_option("--axis", axis, "x, y or z")->capture_default_str()->check(CLI::IsMember({"x", "y", "z"}));
  slice->add_option("--at", at, "Coordinate of the slice")->required();
  slice->add_option("--scale", scale, "Value of full colour (default: the largest finite magnitude)");
  slice->add_option("--out", out, "Image file (e.g. .png)")->required();

  // stats
  auto *stats = app.add_subcommand("stats", "The grid, the value range and missing values");
  stats->add_option("--in", in, "Volume")->required();

  CLI11_PARSE(app, argc, argv);
  initImageIO();
  initMeshIO();

  try {
    if(fuse->parsed()) {
      fuseDepth.apply(options);
      auto tsdf = [&]() {
        if(!resume.empty())
          return TsdfVolume(loadVoxels<float>(resume), loadVoxels<float>(withSuffix(resume, "_weights")), loadVoxels<uint16_t>(withSuffix(resume, "_views")));
        auto [f, range] = fuseGrid.grid();
        return TsdfVolume(f, range);
      }();
      const auto views = readViews(viewsFile);
      size_t fused = 0;
      for(const auto &view : views) {
        if(view.mDepth.empty())
          continue;
        tsdf.fuse(view.mCamera, loadImage<uint16_t>(view.mDepth), options);
        fused++;
      }
      saveVoxels(out, tsdf.meanDistance());
      saveVoxels(withSuffix(out, "_weights"), tsdf.weights());
      saveVoxels(withSuffix(out, "_views"), tsdf.views());
      fmt::print("fused {} views into {} voxels\n", fused, tsdf.range().elements());
    } else if(count->parsed()) {
      DepthFusionOptions depthOptions;
      countDepth.apply(depthOptions);
      auto counts = [&]() {
        if(!resume.empty())
          return ViewCounts(loadVoxels<uint16_t>(withSuffix(resume, "_maskviews")), loadVoxels<uint16_t>(withSuffix(resume, "_inmask")),
                            loadVoxels<uint16_t>(withSuffix(resume, "_depthviews")), loadVoxels<uint16_t>(withSuffix(resume, "_past")));
        auto [f, range] = countGrid.grid();
        return ViewCounts(f, range);
      }();
      unsigned masks = 0;
      unsigned depths = 0;
      for(const auto &view : readViews(viewsFile)) {
        if(!view.mMask.empty()) {
          counts.addMask(view.mCamera, loadImage<uint8_t>(view.mMask), depthOptions.mMinDepth, depthOptions.mThreads);
          masks++;
        }
        if(!view.mDepth.empty()) {
          counts.addDepth(view.mCamera, loadImage<uint16_t>(view.mDepth), pastMargin, depthOptions);
          depths++;
        }
      }
      saveVoxels(withSuffix(out, "_maskviews"), counts.maskViews());
      saveVoxels(withSuffix(out, "_inmask"), counts.inMask());
      saveVoxels(withSuffix(out, "_depthviews"), counts.depthViews());
      saveVoxels(withSuffix(out, "_past"), counts.seenPast());
      fmt::print("{} masks, {} depth maps\n", masks, depths);
    } else if(hull->parsed()) {
      const ViewCounts counts(loadVoxels<uint16_t>(withSuffix(in, "_maskviews")), loadVoxels<uint16_t>(withSuffix(in, "_inmask")),
                              loadVoxels<uint16_t>(withSuffix(in, "_depthviews")), loadVoxels<uint16_t>(withSuffix(in, "_past")));
      const auto h = counts.hull(minViews, maxMissed, maxPast);
      saveVoxels(out, h);
      size_t n = 0;
      forEachVoxel(h.range(), [&](int i, int j, int k) { n += h.voxels()[i][j][k]; });
      fmt::print("{} voxels in the hull, volume {}\n", n, double(n) * std::pow(double(h.frame().mVoxelSize), 3));
    } else if(occupancy->parsed()) {
      auto [f, range] = occGrid.grid();
      const auto npy = readNpy(points);
      if(npy.mShape.size() != 2 || npy.mShape[1] != 3 || (npy.mDescr != "<f4" && npy.mDescr != "<f8"))
        throw std::runtime_error("points must be N x 3 float32 or float64");
      VoxelVolume<uint8_t> occ(f, range, uint8_t(0));
      std::vector<Point<float, 3>> pts;
      pts.reserve(npy.mShape[0]);
      for(size_t p = 0; p < npy.mShape[0]; p++) {
        std::array<double, 3> xyz {};
        for(size_t c = 0; c < 3; c++) {
          if(npy.mDescr == "<f4") {
            float v = 0;
            std::memcpy(&v, npy.mBytes.data() + (p * 3 + c) * 4, 4);
            xyz[c] = double(v);
          } else {
            std::memcpy(&xyz[c], npy.mBytes.data() + (p * 3 + c) * 8, 8);
          }
        }
        pts.push_back(toPoint<float>(float(xyz[0]), float(xyz[1]), float(xyz[2])));
      }
      const size_t outside = markPoints(occ, pts, pointSize);
      saveVoxels(out, occ);
      fmt::print("{} points, {} outside the grid\n", npy.mShape[0], outside);
    } else if(threshold->parsed()) {
      const auto v = loadVoxelsAsFloat(in);
      VoxelVolume<uint8_t> occ(v.frame(), v.range());
      forEachVoxel(v.range(), [&](int i, int j, int k) { occ.voxels()[i][j][k] = v.voxels()[i][j][k] >= minimum ? 1 : 0; });
      saveVoxels(out, occ);
    } else if(distance->parsed()) {
      auto occ = loadVoxels<uint8_t>(in);
      if(dilateRadius > 0)
        occ = dilate(occ, dilateRadius);
      if(closeRadius > 0)
        occ = close(occ, closeRadius);
      if(fill)
        occ = fillHoles(occ);
      saveVoxels(out, signedDistance(occ, toCentres ? SignedDistanceT::ToVoxelCentres : SignedDistanceT::ToSurface));
    } else if(select->parsed()) {
      auto v = loadVoxelsAsFloat(in);
      const auto counts = loadVoxelsAsFloat(viewsVolume);
      requireSameGrid(v, counts, "select");
      forEachVoxel(v.range(), [&](int i, int j, int k) {
        if(counts.voxels()[i][j][k] < float(selectViews))
          v.voxels()[i][j][k] = std::numeric_limits<float>::quiet_NaN();
      });
      saveVoxels(out, v);
    } else if(combine->parsed()) {
      auto va = loadVoxelsAsFloat(a);
      const auto vb = loadVoxelsAsFloat(b);
      requireSameGrid(va, vb, "combine");
      forEachVoxel(va.range(), [&](int i, int j, int k) {
        float &x = va.voxels()[i][j][k];
        const float y = vb.voxels()[i][j][k] + offset;
        if(op == "fill")
          x = std::isnan(x) ? y : x;
        else if(op == "max")
          x = std::isnan(x) ? x : std::max(x, y);
        else
          x = std::isnan(x) ? x : std::min(x, y);
      });
      saveVoxels(out, va);
    } else if(plane->parsed()) {
      auto v = loadVoxelsAsFloat(in);
      boundByPlane(v, toVector<float>(normal[0], normal[1], normal[2]).normalized(), offset);
      saveVoxels(out, v);
    } else if(smooth->parsed()) {
      saveVoxels(out, gaussianFilter(loadVoxelsAsFloat(in), sigma));
    } else if(mesh->parsed()) {
      auto v = loadVoxelsAsFloat(in);
      if(fillCavitiesFirst)
        fmt::print("filled {} voxels of cavities\n", fillCavities(v, level));
      auto m = marchingCubes(v, level, step);
      if(largest > 0) {
        const size_t before = m.faces().size();
        m = largestComponents(m, largest);
        fmt::print("kept the {} largest pieces: {} of {} triangles\n", largest, m.faces().size(), before);
      }
      if(!ioSave(out, m, ascii ? nlohmann::json {{"plyFormat", "ascii"}} : nlohmann::json::object()))
        throw std::runtime_error(fmt::format("Can't save '{}'", out));
      fmt::print("{} vertices, {} triangles, volume {}\n", m.vertices().size(), m.faces().size(), m.volume());
    } else if(slice->parsed()) {
      const auto v = loadVoxelsAsFloat(in);
      const unsigned ax = axis == "x" ? 0u : (axis == "y" ? 1u : 2u);
      const auto &range = v.range();
      const int index = v.frame().nearest(toPoint<float>(at, at, at))[ax];
      if(!range[ax].contains(index))
        throw std::runtime_error(fmt::format("{} = {} is outside the volume", axis, at));
      const unsigned u = ax == 0 ? 1u : 0u;
      const unsigned w = ax == 2 ? 1u : 2u;
      if(!(scale > 0)) {
        forEachVoxel(range, [&](int i, int j, int k) {
          if(std::isfinite(v.voxels()[i][j][k]))
            scale = std::max(scale, std::abs(v.voxels()[i][j][k]));
        });
        if(!(scale > 0))
          scale = 1;
      }
      // Rows along the later axis of the two, so z (or y) runs up the image.
      Array<PixelRGB8, 2> image(IndexRange<2>({range.size(w), range.size(u)}));
      for(int r = 0; r < range.size(w); r++) {
        for(int c = 0; c < range.size(u); c++) {
          Index<3> idx;
          idx[ax] = index;
          idx[u] = range[u].min() + c;
          idx[w] = range[w].max() - r;
          const float x = v[idx];
          PixelRGB8 colour(128, 128, 128);
          if(!std::isnan(x)) {
            const float s = std::clamp(x / scale, -1.0f, 1.0f);
            const auto shade = uint8_t(std::lround(255.0f * (1.0f - std::abs(s))));
            colour = s < 0 ? PixelRGB8(shade, shade, 255) : PixelRGB8(255, shade, shade);
          }
          image[r][c] = colour;
        }
      }
      if(!ioSave(out, image))
        throw std::runtime_error(fmt::format("Can't save '{}'", out));
      fmt::print("slice {} = {} (index {}), scale {}\n", axis, at, index, scale);
    } else if(stats->parsed()) {
      const auto v = loadVoxelsAsFloat(in);
      size_t nan = 0;
      size_t inf = 0;
      double lo = std::numeric_limits<double>::infinity();
      double hi = -lo;
      double sum = 0;
      size_t n = 0;
      size_t negative = 0;
      forEachVoxel(v.range(), [&](int i, int j, int k) {
        const float x = v.voxels()[i][j][k];
        if(std::isnan(x)) {
          nan++;
        } else if(std::isinf(x)) {
          inf++;
        } else {
          lo = std::min(lo, double(x));
          hi = std::max(hi, double(x));
          sum += double(x);
          n++;
          negative += x < 0 ? 1 : 0;
        }
      });
      const auto &r = v.range();
      const auto &f = v.frame();
      fmt::print("grid {} x {} x {} from ({}, {}, {}), origin ({}, {}, {}), voxel {}\n", r.size(0), r.size(1), r.size(2), r.min(0), r.min(1), r.min(2), f.mOrigin[0],
                 f.mOrigin[1], f.mOrigin[2], f.mVoxelSize);
      fmt::print("finite {} (negative {}), NaN {}, infinite {}; range [{}, {}], mean {}\n", n, negative, nan, inf, lo, hi, n ? sum / double(n) : 0.0);
    }
  } catch(const std::exception &e) {
    SPDLOG_ERROR("{}", e.what());
    return 1;
  }
  return 0;
}
