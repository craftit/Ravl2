// Voxel grids, distance transforms, marching cubes and depth fusion.

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <sstream>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/3D/VoxelGrid.hh"
#include "Ravl2/3D/MarchingCubes.hh"
#include "Ravl2/3D/DepthFusion.hh"
#include <nlohmann/json.hpp>

namespace Ravl2
{
  namespace
  {
    //! Same range and values (NaN matching NaN).
    template <typename DataT>
    bool same(const Array<DataT, 3> &a, const Array<DataT, 3> &b)
    {
      if(a.range() != b.range())
        return false;
      for(int i : a.range(0))
        for(int j : a.range(1))
          for(int k : a.range(2)) {
            if(a[i][j][k] == b[i][j][k])
              continue;
            if constexpr(std::is_floating_point_v<DataT>) {
              if(std::isnan(a[i][j][k]) && std::isnan(b[i][j][k]))
                continue;
            }
            return false;
          }
      return true;
    }

    //! Every directed edge of every triangle appears once and its reverse once: closed and consistently oriented.
    bool closedAndOriented(const TriMesh<float> &mesh)
    {
      std::map<std::pair<unsigned, unsigned>, int> directed;
      for(const auto &face : mesh.faces()) {
        for(unsigned k = 0; k < 3; k++)
          directed[{face.vertexIndex(k), face.vertexIndex((k + 1) % 3)}]++;
      }
      for(const auto &[edge, count] : directed) {
        if(count != 1)
          return false;
        auto rev = directed.find({edge.second, edge.first});
        if(rev == directed.end() || rev->second != 1)
          return false;
      }
      return !mesh.faces().empty();
    }

    //! A grid of the signed distance to a sphere.
    VoxelVolume<float> sphereDistance(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &centre, float radius)
    {
      VoxelVolume<float> d(frame, range);
      for(int i : range[0])
        for(int j : range[1])
          for(int k : range[2])
            d.voxels()[i][j][k] = (frame.centre(Index<3>(i, j, k)) - centre).norm() - radius;
      return d;
    }

    //! A camera at position looking at the origin, with z up in the world; OpenCV intrinsics.
    PinholeCamera0<float> lookAt(const Point<float, 3> &position, float f, int rows, int cols)
    {
      const Vector<float, 3> z = (-position).normalized();
      const Vector<float, 3> up = std::abs(z[2]) > 0.99f ? toVector<float>(0, 1, 0) : toVector<float>(0, 0, 1);
      const Vector<float, 3> y = (-(up - up.dot(z) * z)).normalized();
      const Vector<float, 3> x = y.cross(z);
      Matrix<float, 3, 3> R;
      R.row(0) = x.transpose();
      R.row(1) = y.transpose();
      R.row(2) = z.transpose();
      const Vector<float, 3> t = -R * position;
      return PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(float(cols) / 2, float(rows) / 2, f, f, R, t, IndexRange<2>({rows, cols}));
    }

    //! The depth (along the optical axis, metres) a camera at position sees of a sphere at the origin.
    Array<float, 2> sphereDepth(const Point<float, 3> &position, float radius, float f, int rows, int cols)
    {
      const auto cam = lookAt(position, f, rows, cols);
      const Matrix<float, 3, 3> R = cam.extrinsicRotation();
      Array<float, 2> depth({rows, cols}, 0.0f);
      for(int r = 0; r < rows; r++)
        for(int c = 0; c < cols; c++) {
          // The ray with unit depth, in the world.
          const Vector<float, 3> ray = R.transpose() * toVector<float>((float(c) - float(cols) / 2) / f, (float(r) - float(rows) / 2) / f, 1.0f);
          const float a = ray.dot(ray);
          const float b = 2 * ray.dot(position);
          const float cc = position.dot(position) - radius * radius;
          const float disc = b * b - 4 * a * cc;
          if(disc < 0)
            continue;
          depth[r][c] = (-b - std::sqrt(disc)) / (2 * a);
        }
      return depth;
    }
  }// namespace

  TEST_CASE("The voxel distance transform is exact")
  {
    std::mt19937 rng(7);
    const IndexRange<3> range({{-3, 5}, {5, 11}, {2, 12}});
    Array<uint8_t, 3> set(range, uint8_t(0));
    std::vector<Index<3>> points;
    for(int n = 0; n < 6; n++) {
      const int i = range[0].min() + int(rng() % unsigned(range.size(0)));
      const int j = range[1].min() + int(rng() % unsigned(range.size(1)));
      const int k = range[2].min() + int(rng() % unsigned(range.size(2)));
      set[i][j][k] = 1;
      points.emplace_back(i, j, k);
    }
    const auto d = squaredDistanceToSet(set);
    bool exact = true;
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          float best = std::numeric_limits<float>::infinity();
          for(const auto &p : points) {
            const float di = float(i - p[0]);
            const float dj = float(j - p[1]);
            const float dk = float(k - p[2]);
            best = std::min(best, di * di + dj * dj + dk * dk);
          }
          exact &= d[i][j][k] == best;
        }
    CHECK(exact);
    CHECK(std::isinf(squaredDistanceToSet(Array<uint8_t, 3>(range, uint8_t(0)))[0][6][3]));
  }

  TEST_CASE("Signed distance, morphology and hole filling of voxel shapes")
  {
    // A ball of radius 6 voxels, in a grid whose range doesn't start at 0.
    const IndexRange<3> range({{-10, 10}, {20, 40}, {-30, -10}});
    const Index<3> c(0, 30, -20);
    Array<uint8_t, 3> ball(range, uint8_t(0));
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const int r2 = (i - c[0]) * (i - c[0]) + (j - c[1]) * (j - c[1]) + (k - c[2]) * (k - c[2]);
          ball[i][j][k] = r2 <= 36 ? 1 : 0;
        }
    // To the surface of the voxels' cubes: half a voxel either side of it.
    const auto sd = signedDistance(ball);
    CHECK(std::abs(sd[0][30][-20] + (std::sqrt(37.0f) - 0.5f)) < 1e-6f);// the nearest empty voxels are at (6, 1, 0)
    CHECK(sd[0][30][-13] == 0.5f); // just outside
    CHECK(sd[0][30][-14] == -0.5f);// just inside
    // Between voxel centres, as scipy.
    const auto centres = signedDistance(ball, SignedDistanceT::ToVoxelCentres);
    CHECK(centres[0][30][-13] == 1.0f);
    CHECK(centres[0][30][-14] == -1.0f);
    // On a volume, world units: 0.5 a voxel.
    const VoxelFrame half {toPoint<float>(1, 2, 3), 0.5f};
    const VoxelVolume<uint8_t> ballVolume(half, ball);
    CHECK(signedDistance(ballVolume)[Index<3>(0, 30, -13)] == 0.25f);
    CHECK(same(dilate(ballVolume, 0.75f).voxels(), dilate(ball, 1.5f)));
    CHECK(same(erode(ballVolume, 1.0f).voxels(), erode(ball, 2.0f)));

    // Dilating and eroding by the same radius gives the ball back; eroding first then dilating too.
    CHECK(same(close(ball, 2.0f), ball));
    CHECK(same(dilate(erode(ball, 2.0f), 2.0f), ball));
    auto grown = dilate(ball, 1.5f);
    CHECK(grown[0][30][-13] == 1);
    CHECK(grown[0][30][-12] == 0);

    // A hollow shell is filled; a slit through it closes.
    Array<uint8_t, 3> shell(range, uint8_t(0));
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2])
          shell[i][j][k] = (ball[i][j][k] != 0 && erode(ball, 1.0f)[i][j][k] == 0) ? 1 : 0;
    CHECK(shell[0][30][-20] == 0);
    CHECK(same(fillHoles(shell), ball));
    Array<uint8_t, 3> slit = ball;
    for(int k = -20; k <= -14; k++)
      slit[0][30][k] = 0;
    CHECK(close(slit, 1.5f)[0][30][-16] == 1);
    // Erosion treats the outside of the grid as empty.
    CHECK(erode(Array<uint8_t, 3>(range, uint8_t(1)), 1.0f)[-10][30][-20] == 0);
  }

  TEST_CASE("The Gaussian filter is separable, normalised and reflects at the edges")
  {
    const IndexRange<3> range({{1, 15}, {-7, 7}, {0, 14}});
    Array<float, 3> impulse(range, 0.0f);
    impulse[8][0][7] = 1.0f;
    const float sigma = 1.3f;
    const auto g = gaussianFilter(impulse, sigma);
    // The response is the product of three normalised 1D kernels.
    std::vector<double> k1;
    double total = 0;
    for(int x = -5; x <= 5; x++) {
      k1.push_back(std::exp(-0.5 * x * x / (double(sigma) * double(sigma))));
      total += k1.back();
    }
    CHECK(std::abs(double(g[8][0][7]) - std::pow(k1[5] / total, 3)) < 1e-6);
    CHECK(std::abs(double(g[9][1][5]) - k1[6] * k1[6] * k1[3] / (total * total * total)) < 1e-7);
    // A constant stays constant, edges included.
    const auto flat = gaussianFilter(Array<float, 3>(range, 2.5f), 2.0f);
    CHECK(std::abs(flat[1][-7][0] - 2.5f) < 1e-5f);
    CHECK(std::abs(flat[15][7][14] - 2.5f) < 1e-5f);
  }

  TEST_CASE("The Gaussian filter skips NaN voxels and keeps them NaN")
  {
    const IndexRange<3> range({{1, 15}, {-7, 7}, {0, 14}});
    // A constant with an unobserved slab, an edge included: the known voxels stay at the constant (NaN used to
    // spread 4 sigma into them), the unknown ones stay unknown.
    Array<float, 3> slab(range, 2.5f);
    for(int i : range[0])
      for(int j : range[1])
        for(int k = 10; k <= 14; k++)
          slab[i][j][k] = std::numeric_limits<float>::quiet_NaN();
    const auto smoothed = gaussianFilter(slab, 2.0f);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          if(k >= 10) {
            CHECK(std::isnan(smoothed[i][j][k]));
          } else {
            CHECK(std::abs(smoothed[i][j][k] - 2.5f) < 1e-5f);
          }
        }
    // Scattered NaN in random values: each known voxel away from the edges is the kernel-weighted mean of the
    // known voxels within 4 sigma.
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> value(-1.0f, 1.0f);
    Array<float, 3> noisy(range);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2])
          noisy[i][j][k] = (rng() % 4 == 0) ? std::numeric_limits<float>::quiet_NaN() : value(rng);
    const float sigma = 1.0f;
    const auto g = gaussianFilter(noisy, sigma);
    auto weight = [&](int x) { return std::exp(-0.5 * x * x / (double(sigma) * double(sigma))); };
    size_t checked = 0;
    for(int i = range[0].min() + 4; i <= range[0].max() - 4; i++)
      for(int j = range[1].min() + 4; j <= range[1].max() - 4; j++)
        for(int k = range[2].min() + 4; k <= range[2].max() - 4; k++) {
          if(std::isnan(noisy[i][j][k])) {
            CHECK(std::isnan(g[i][j][k]));
            continue;
          }
          double sum = 0;
          double total = 0;
          for(int di = -4; di <= 4; di++)
            for(int dj = -4; dj <= 4; dj++)
              for(int dk = -4; dk <= 4; dk++) {
                const float v = noisy[i + di][j + dj][k + dk];
                if(std::isnan(v))
                  continue;
                const double w = weight(di) * weight(dj) * weight(dk);
                sum += w * double(v);
                total += w;
              }
          CHECK(std::abs(double(g[i][j][k]) - sum / total) < 1e-5);
          checked++;
        }
    CHECK(checked > 100);
  }

  TEST_CASE("Marching cubes gives a closed outward surface")
  {
    // A sphere of radius 0.3 at 0.02 per voxel.
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-0.4f, -0.4f, -0.4f), toPoint<float>(0.4f, 0.4f, 0.4f), 0.02f);
    const Point<float, 3> centre = toPoint<float>(0.011f, -0.007f, 0.003f);
    const float radius = 0.3f;
    const auto dist = sphereDistance(frame, range, centre, radius);
    const auto mesh = marchingCubes(dist);
    CHECK(closedAndOriented(mesh));
    const double ideal = 4.0 / 3.0 * std::numbers::pi * std::pow(radius, 3);
    CHECK(std::abs(double(mesh.volume()) - ideal) / ideal < 0.01);
    float worst = 0;
    for(const auto &v : mesh.vertices()) {
      worst = std::max(worst, std::abs((v.position() - centre).norm() - radius));
      CHECK(v.normal().dot(v.position() - centre) > 0);
    }
    CHECK(worst < 0.002f);// linear interpolation of an exact distance

    // Coarser with a step; NaN cells are left out.
    const auto coarse = marchingCubes(dist, 0.0f, 3);
    CHECK(closedAndOriented(coarse));
    CHECK(coarse.faces().size() * 6 < mesh.faces().size());
    CHECK(std::abs(double(coarse.volume()) - ideal) / ideal < 0.05);
    auto holed = clone(dist);
    holed[Index<3>(range[0].min() + 35, range[1].min() + 20, range[2].min() + 20)] = std::numeric_limits<float>::quiet_NaN();
    const auto withHole = marchingCubes(holed);
    CHECK(withHole.faces().size() < mesh.faces().size());
    CHECK(!closedAndOriented(withHole));

    // A shifted level gives a bigger sphere.
    CHECK(marchingCubes(dist, 0.05f).volume() > mesh.volume());
  }

  TEST_CASE("Marching cubes stays closed on ambiguous random fields")
  {
    // Random values inside, outside (positive) on the border: every corner pattern turns up.
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    const IndexRange<3> range({{-2, 13}, {4, 17}, {0, 15}});
    Array<float, 3> field(range, 1.0f);
    for(int i = range[0].min() + 1; i < range[0].max(); i++)
      for(int j = range[1].min() + 1; j < range[1].max(); j++)
        for(int k = range[2].min() + 1; k < range[2].max(); k++)
          field[i][j][k] = u(rng);
    const VoxelFrame frame {toPoint<float>(1, 2, 3), 0.1f};
    const auto mesh = marchingCubes(VoxelVolume<float>(frame, field));
    CHECK(closedAndOriented(mesh));
    CHECK(mesh.faces().size() > 1000);
    // Outward: the enclosed volume is positive, and about the inside fraction of the interior.
    CHECK(mesh.volume() > 0.0f);
  }

  TEST_CASE("A covering grid has numpy's size")
  {
    // (hi - lo) / v just over 266: numpy's ceil((hi - lo) / v) + 1 gives 268 voxels. In float the quotient
    // rounds to 266, which would lose one.
    const double lo = 0.1;
    const double v = 0.001;
    const double hi = lo + 266 * v + 1e-9;
    REQUIRE(std::ceil((hi - lo) / v) == 267.0);
    const auto [frame, range] = VoxelFrame::covering(toPoint<double>(lo, lo, lo), toPoint<double>(hi, lo, lo + 2 * v), v);
    CHECK(range.size(0) == 268);
    CHECK(range.size(1) == 1);
    CHECK(range.size(2) == 4);// 0.1 + 0.002 is a hair over 0.102 in double, so numpy's grid has 4 here too
    CHECK(frame.mOrigin[0] == float(lo));
    CHECK(frame.mVoxelSize == float(v));
  }

  TEST_CASE("Points mark the voxels their cubes cover, once and without ties")
  {
    const VoxelFrame unit {toPoint<float>(0, 0, 0), 1.0f};
    const IndexRange<3> range({{-2, 14}, {-2, 14}, {-2, 14}});
    auto marked = [](const VoxelVolume<uint8_t> &v) {
      size_t n = 0;
      for(int i : v.range(0))
        for(int j : v.range(1))
          for(int k : v.range(2))
            n += v.voxels()[i][j][k];
      return n;
    };
    // Cubes of 2 on the even numbers: their faces fall on voxel centres, each counted on one side only, so the
    // cubes at 2..10 cover centres 1..10 exactly.
    std::vector<Point<float, 3>> even;
    for(int i = 1; i <= 5; i++)
      for(int j = 1; j <= 5; j++)
        for(int k = 1; k <= 5; k++)
          even.push_back(toPoint<float>(float(2 * i), float(2 * j), float(2 * k)));
    VoxelVolume<uint8_t> occ(unit, range, uint8_t(0));
    CHECK(markPoints(occ, even, 2.0f) == 0);
    CHECK(marked(occ) == 1000);
    CHECK(occ[Index<3>(1, 1, 1)] == 1);
    CHECK(occ[Index<3>(10, 10, 10)] == 1);
    CHECK(occ[Index<3>(0, 5, 5)] == 0);
    CHECK(occ[Index<3>(11, 5, 5)] == 0);
    // A 1.5 lattice on a unit grid (EnkiVision's hull on its 1 mm grid): every voxel under the cubes, no gaps.
    std::vector<Point<float, 3>> lattice;
    for(int i = 1; i <= 8; i++)
      for(int j = 1; j <= 8; j++)
        for(int k = 1; k <= 8; k++)
          lattice.push_back(toPoint<float>(1.5f * float(i), 1.5f * float(j), 1.5f * float(k)));
    VoxelVolume<uint8_t> hull(unit, range, uint8_t(0));
    CHECK(markPoints(hull, lattice, 1.5f) == 0);
    CHECK(marked(hull) == 12 * 12 * 12);// centres 1..12: the cubes span [0.75, 12.75)
    // The same in metres at an awkward origin: the float points put the ties a hair either side, and none may be
    // left to neither cube (a gap) or given to both.
    {
      const double s = 0.0015;
      const double x0 = 0.123456789;
      const auto [frame, metreRange] = VoxelFrame::covering(toPoint<double>(x0 - s / 2, x0 - s / 2, x0 - s / 2), toPoint<double>(x0 + 9.5 * s, x0 + s / 2, x0 + s / 2), 0.001);
      VoxelVolume<uint8_t> row(frame, metreRange, uint8_t(0));
      std::vector<Point<float, 3>> pts;
      for(int i = 0; i < 10; i++)
        pts.push_back(toPoint<float>(float(x0 + i * s), float(x0), float(x0)));
      CHECK(markPoints(row, pts, float(s)) == 0);
      CHECK(metreRange == IndexRange<3>({{0, 15}, {0, 2}, {0, 2}}));
      CHECK(marked(row) == 15 * 2 * 2);// [0, 15) along the row, [0, 1.5) across
    }
    // Size 0, or a cube holding no centre: the nearest voxel. Outside the grid: counted.
    VoxelVolume<uint8_t> single(unit, range, uint8_t(0));
    CHECK(markPoints(single, {toPoint<float>(3.2f, 4.0f, 5.0f), toPoint<float>(6.5f, 6.9f, 7.1f), toPoint<float>(40, 0, 0)}, 0.3f) == 1);
    CHECK(marked(single) == 2);
    CHECK(single[Index<3>(3, 4, 5)] == 1);
    CHECK(single[Index<3>(6, 7, 7)] == 1);// 6.5 rounds to even
  }

  TEST_CASE("Cavities fill and small pieces drop")
  {
    // A hollow ball: outer radius 0.3, a bubble of radius 0.1 inside.
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-0.4f, -0.4f, -0.4f), toPoint<float>(0.4f, 0.4f, 0.4f), 0.02f);
    VoxelVolume<float> hollow(frame, range);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const float r = frame.centre(Index<3>(i, j, k)).norm();
          hollow.voxels()[i][j][k] = std::max(r - 0.3f, 0.1f - r);
        }
    const auto both = marchingCubes(hollow);
    CHECK(closedAndOriented(both));
    const auto outer = largestComponents(both);
    CHECK(closedAndOriented(outer));
    CHECK(outer.faces().size() < both.faces().size());
    CHECK(largestComponents(both, 2).faces().size() == both.faces().size());
    auto filled = clone(hollow);
    CHECK(fillCavities(filled) > 0);
    CHECK(filled[Index<3>(20, 20, 20)] < 0);// the centre, in the bubble, now inside
    CHECK(filled[range.min()] > 0);         // the corner stays outside
    const auto solid = marchingCubes(filled);
    CHECK(closedAndOriented(solid));
    CHECK(solid.faces().size() == outer.faces().size());
    const double ideal = 4.0 / 3.0 * std::numbers::pi * std::pow(0.3, 3);
    CHECK(std::abs(double(solid.volume()) - ideal) / ideal < 0.01);
  }

  TEST_CASE("Depth fusion recovers a sphere")
  {
    const float radius = 0.08f;
    const int rows = 240;
    const int cols = 320;
    const float f = 400;
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-0.1f, -0.1f, -0.1f), toPoint<float>(0.1f, 0.1f, 0.1f), 0.002f);
    TsdfVolume tsdf(frame, range);
    TsdfVolume weighted(frame, range);
    TsdfVolume resumed(frame, range);
    DepthFusionOptions options;
    options.mTruncation = 0.008f;// float depth images are metres by default
    DepthFusionOptions weighting = options;
    weighting.mWeightByViewAngle = true;
    weighting.mWeightByDepthNoise = true;
    int views = 0;
    for(float elevation : {-0.6f, 0.0f, 0.6f}) {
      for(int a = 0; a < 8; a++) {
        const float azimuth = float(a) * std::numbers::pi_v<float> / 4 + elevation;
        const float dist = 0.4f + 0.05f * float(a % 3);
        const Point<float, 3> at = dist * toPoint<float>(std::cos(azimuth) * std::cos(elevation), std::sin(azimuth) * std::cos(elevation), std::sin(elevation));
        const auto camera = lookAt(at, f, rows, cols);
        const auto depth = sphereDepth(at, radius, f, rows, cols);
        tsdf.fuse(camera, depth, options);
        weighted.fuse(camera, depth, weighting);
        // Half way, carry on from the saved state.
        if(views == 12)
          resumed = TsdfVolume(clone(resumed.meanDistance()), clone(resumed.weights()), clone(resumed.views()));
        resumed.fuse(camera, depth, options);
        views++;
      }
    }
    // A view from above and one from below.
    for(float z : {0.45f, -0.45f}) {
      const Point<float, 3> at = toPoint<float>(0.01f, 0.0f, z);
      tsdf.fuse(lookAt(at, f, rows, cols), sphereDepth(at, radius, f, rows, cols), options);
      resumed.fuse(lookAt(at, f, rows, cols), sphereDepth(at, radius, f, rows, cols), options);
      weighted.fuse(lookAt(at, f, rows, cols), sphereDepth(at, radius, f, rows, cols), weighting);
      views++;
    }
    CHECK(views == 26);
    CHECK(same(resumed.meanDistance().voxels(), tsdf.meanDistance().voxels()));
    CHECK(same(resumed.views().voxels(), tsdf.views().voxels()));
    // The centre is behind the surface by more than the truncation from every view: unseen, so NaN, not 0
    // (which would be the surface). The corner is in front.
    CHECK(tsdf.views().voxels()[50][50][50] == 0);
    CHECK(std::isnan(tsdf.meanDistance().voxels()[50][50][50]));
    CHECK(std::isnan(tsdf.distance().voxels()[50][50][50]));
    CHECK(tsdf.views().voxels()[0][0][0] > 0);
    CHECK(std::abs(tsdf.distance(1).voxels()[0][0][0] - options.mTruncation) < 1e-7f);

    for(const auto *volume : {&tsdf, &weighted}) {
      const auto mesh = marchingCubes(volume->distance(3));
      CHECK(closedAndOriented(mesh));
      double sum = 0;
      for(const auto &v : mesh.vertices())
        sum += std::abs(double(v.position().norm() - radius));
      CHECK(sum / double(mesh.vertices().size()) < 0.0005);// a quarter of a voxel
      const double ideal = 4.0 / 3.0 * std::numbers::pi * std::pow(radius, 3);
      CHECK(std::abs(double(mesh.volume()) - ideal) / ideal < 0.03);
    }

    // Millimetre images with an offset: readings 3 mm long, taken off.
    TsdfVolume mm(frame, range);
    DepthFusionOptions mmOptions;
    mmOptions.mTruncation = 0.008f;
    mmOptions.mDepthOffset = 0.003f;
    const Point<float, 3> at = toPoint<float>(0.4f, 0.0f, 0.0f);
    const auto depth = sphereDepth(at, radius, f, rows, cols);
    Array<uint16_t, 2> depthMm(depth.range());
    for(int r = 0; r < rows; r++)
      for(int c = 0; c < cols; c++)
        depthMm[r][c] = uint16_t(std::lround(depth[r][c] > 0 ? (depth[r][c] + 0.003f) * 1000 : 0));
    mm.fuse(lookAt(at, f, rows, cols), depthMm, mmOptions);
    // On the line of sight through the centre, the surface is at x = 0.08: voxel 90.
    const auto mmDistance = mm.distance().voxels();
    CHECK(mmDistance[95][50][50] == mmOptions.mTruncation);
    CHECK(std::abs(mmDistance[91][50][50] - 0.002f) < 0.0006f);
    CHECK(std::abs(mmDistance[89][50][50] + 0.002f) < 0.0006f);
  }

  TEST_CASE("Depth fusion and view counts give the same bytes on any number of threads")
  {
    // 155^3 voxels: enough for the work to be shared.
    const float radius = 0.08f;
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-0.1f, -0.1f, -0.1f), toPoint<float>(0.1f, 0.1f, 0.1f), 0.0013f);
    REQUIRE(range.elements() > 3'000'000);
    std::vector<TsdfVolume> fused;
    std::vector<ViewCounts> counted;
    for(const unsigned threads : {1u, 3u, 0u}) {
      CAPTURE(threads);
      TsdfVolume tsdf(frame, range);
      ViewCounts counts(frame, range);
      DepthFusionOptions options;
      options.mTruncation = 0.008f;
      options.mWeightByViewAngle = true;
      options.mThreads = threads;
      for(int a = 0; a < 4; a++) {
        const float azimuth = float(a) * std::numbers::pi_v<float> / 2 + 0.3f;
        const Point<float, 3> at = 0.4f * toPoint<float>(std::cos(azimuth), std::sin(azimuth), 0.2f);
        const auto camera = lookAt(at, 400, 240, 320);
        const auto depth = sphereDepth(at, radius, 400, 240, 320);
        Array<uint8_t, 2> mask(depth.range());
        for(int r : depth.range(0))
          for(int c : depth.range(1))
            mask[r][c] = depth[r][c] > 0 ? 255 : 0;
        tsdf.fuse(camera, depth, options);
        counts.addMask(camera, mask, 0.05f, threads);
        counts.addDepth(camera, depth, 0.005f, options);
      }
      fused.push_back(std::move(tsdf));
      counted.push_back(std::move(counts));
    }
    for(size_t t = 1; t < fused.size(); t++) {
      CAPTURE(t);
      const auto &a = fused[0].meanDistance().voxels();
      const auto &b = fused[t].meanDistance().voxels();
      size_t differ = 0;
      for(int i : range[0])
        for(int j : range[1])
          differ += std::memcmp(&a[i][j][range[2].min()], &b[i][j][range[2].min()], sizeof(float) * size_t(range.size(2))) != 0 ? 1u : 0u;
      CHECK(differ == 0);
      CHECK(same(fused[0].weights().voxels(), fused[t].weights().voxels()));
      CHECK(same(fused[0].views().voxels(), fused[t].views().voxels()));
      CHECK(same(counted[0].maskViews().voxels(), counted[t].maskViews().voxels()));
      CHECK(same(counted[0].inMask().voxels(), counted[t].inMask().voxels()));
      CHECK(same(counted[0].depthViews().voxels(), counted[t].depthViews().voxels()));
      CHECK(same(counted[0].seenPast().voxels(), counted[t].seenPast().voxels()));
    }
    // Something was fused.
    size_t seen = 0;
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2])
          seen += fused[0].views().voxels()[i][j][k] > 0 ? 1u : 0u;
    CHECK(seen > range.elements() / 4);
  }

  TEST_CASE("Depth fusion and view counts give the same bytes on any machine")
  {
    // Inputs that are exact everywhere: poses as float bit patterns (each R and t is a camera at about 0.4 m looking
    // at the origin, internal frame), integer depth images. The hashes were taken on arm64 (Apple clang) and match
    // x86-64 (GCC): a change to the arithmetic that alters them changes saved volumes, so say so in the CHANGELOG.
    static constexpr float poses[3][12] = {
      {0x1.da872cp-3f, 0x1.2593d2p-4f, -0x1.f0b684p-1f, -0x1.2e9cdap-2f, 0x1.e921dep-1f, 0x0p+0f, -0x1.da872cp-1f, -0x1.2593d2p-2f, -0x1.f0b684p-3f, 0x0p+0f, 0x0p+0f, 0x1.a634bep-2f},
      {-0x1.07c3ccp-2f, 0x1.e8b0c6p-3f, -0x1.df668ap-1f, -0x1.5bf2a4p-1f, -0x1.7799eep-1f, 0x0p+0f, 0x1.5fafbap-1f, -0x1.45cb3p-1f, -0x1.678ce8p-2f, 0x0p+0f, 0x0p+0f, 0x1.b573f8p-2f},
      {-0x1.962e4cp-4f, -0x1.be8be6p-2f, -0x1.c9f25cp-1f, 0x1.f3411p-1f, -0x1.c61fbep-3f, 0x0p+0f, 0x1.962e4cp-3f, 0x1.be8be6p-1f, -0x1.c9f25cp-2f, 0x0p+0f, 0x0p+0f, 0x1.c9f25cp-2f}};
    auto hash = [](std::uint64_t h, const auto &voxels) {
      for(const auto &value : voxels) {
        unsigned char bytes[sizeof(value)];
        std::memcpy(bytes, &value, sizeof(value));
        for(unsigned char b : bytes)
          h = (h ^ b) * 0x100000001b3ull;// FNV-1a
      }
      return h;
    };
    const VoxelFrame frame{toPoint<float>(-0.128f, -0.128f, -0.128f), 0.004f};
    const IndexRange<3> range({64, 64, 64});
    for(const bool byAngle : {false, true}) {
      CAPTURE(byAngle);
      TsdfVolume tsdf(frame, range);
      ViewCounts counts(frame, range);
      DepthFusionOptions options;
      options.mTruncation = 0.01f;
      options.mWeightByViewAngle = byAngle;
      options.mWeightByDepthNoise = byAngle;
      for(const auto &pose : poses) {
        Matrix<float, 3, 3> R;
        R << pose[0], pose[1], pose[2], pose[3], pose[4], pose[5], pose[6], pose[7], pose[8];
        const PinholeCamera0<float> camera(60.0f, 80.0f, 150.0f, 150.0f, R, toVector<float>(pose[9], pose[10], pose[11]), IndexRange<2>({120, 160}));
        Array<uint16_t, 2> depth({120, 160});
        Array<uint8_t, 2> mask({120, 160});
        for(int r = 0; r < 120; r++)
          for(int c = 0; c < 160; c++) {
            depth[r][c] = (r * 5 + c * 3) % 23 == 0 ? 0 : uint16_t(330 + (r * r * 7 + c * c * 3 + r * c) % 97);
            mask[r][c] = depth[r][c] != 0 && depth[r][c] < 380 ? 255 : 0;
          }
        tsdf.fuse(camera, depth, options);
        counts.addMask(camera, mask, 0.05f, options.mThreads);
        counts.addDepth(camera, depth, 0.005f, options);
      }
      std::uint64_t fused = 0xcbf29ce484222325ull;
      fused = hash(fused, tsdf.meanDistance().voxels());
      fused = hash(fused, tsdf.weights().voxels());
      fused = hash(fused, tsdf.views().voxels());
      std::uint64_t counted = 0xcbf29ce484222325ull;
      counted = hash(counted, counts.maskViews().voxels());
      counted = hash(counted, counts.inMask().voxels());
      counted = hash(counted, counts.depthViews().voxels());
      counted = hash(counted, counts.seenPast().voxels());
      size_t seen = 0;
      for(const auto v : tsdf.views().voxels())
        seen += v > 0 ? 1u : 0u;
      CHECK(seen > range.elements() / 10);
      CHECK(fused == (byAngle ? 0xcc7d5c3b54aaa97full : 0xff35fac7b2d991f6ull));
      CHECK(counted == 0xe69188939d688077ull);
    }
  }

  TEST_CASE("Views count voxels in silhouettes and seen past")
  {
    const float radius = 0.05f;
    auto [frame, range] = VoxelFrame::covering(toPoint<float>(-0.1f, -0.1f, -0.1f), toPoint<float>(0.1f, 0.1f, 0.1f), 0.005f);
    ViewCounts counts(frame, range);
    ViewCounts longCounts(frame, range);// depth read 5 mm long, with the offset taken off
    DepthFusionOptions longOptions;
    longOptions.mDepthOffset = 0.005f;
    auto addView = [&](const Point<float, 3> &at, float f) {
      const auto camera = lookAt(at, f, 200, 200);
      const auto depth = sphereDepth(at, radius, f, 200, 200);
      Array<uint8_t, 2> mask(depth.range());
      Array<float, 2> longDepth(depth.range());
      for(int r : depth.range(0))
        for(int c : depth.range(1)) {
          mask[r][c] = depth[r][c] > 0 ? 255 : 0;
          longDepth[r][c] = depth[r][c] > 0 ? depth[r][c] + 0.005f : 0.0f;
        }
      counts.addMask(camera, mask);
      counts.addDepth(camera, depth, 0.005f, DepthFusionOptions());
      longCounts.addDepth(camera, longDepth, 0.005f, longOptions);
    };
    for(int a = 0; a < 6; a++) {
      const float azimuth = float(a) * std::numbers::pi_v<float> / 3;
      addView(0.4f * toPoint<float>(std::cos(azimuth), std::sin(azimuth), 0.1f), 300);
    }
    // A close-up from above that sees only the middle of the sphere.
    addView(toPoint<float>(0.001f, 0.0f, 0.4f), 3000);

    const auto &inMask = counts.inMask().voxels();
    const auto &maskViews = counts.maskViews().voxels();
    const auto &past = counts.seenPast().voxels();
    CHECK(maskViews[20][20][20] == 7);// the centre
    CHECK(inMask[20][20][20] == 7);
    CHECK(inMask[0][0][0] == 0);// a corner
    // Inside the sphere, off the close-up's image: six views saw it, all six in their masks.
    CHECK(maskViews[29][20][20] == 6);
    CHECK(inMask[29][20][20] == 6);
    const auto hull = counts.hull(6);
    CHECK(hull[Index<3>(20, 20, 20)] == 1);
    CHECK(hull[Index<3>(29, 20, 20)] == 1);
    CHECK(hull[Index<3>(0, 0, 0)] == 0);
    CHECK(counts.hull(7)[Index<3>(29, 20, 20)] == 0);

    CHECK(past[20][20][20] == 0);
    CHECK(past[20][20][39] == 1);// above the sphere: outside the side views' silhouettes (no reading); the
                                 // close-up from above sees past it
    CHECK(past[29][20][20] < 6); // just inside
    CHECK(counts.depthViews().voxels()[20][20][39] < counts.maskViews().voxels()[20][20][39]);
    // The offset applies to the counts as to fusion.
    CHECK(same(longCounts.seenPast().voxels(), past));
  }

  TEST_CASE("Voxel files are numpy arrays with their frame beside them")
  {
    const auto dir = std::filesystem::temp_directory_path() / "ravl2_volume_test";
    std::filesystem::create_directories(dir);
    const IndexRange<3> range({{-2, 3}, {4, 6}, {1, 7}});
    Array<float, 3> values(range);
    Array<uint8_t, 3> mask(range);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          values[i][j][k] = float(i * 100 + j * 10 + k) * 0.5f;
          mask[i][j][k] = uint8_t((i + j + k) % 2);
        }
    const VoxelFrame frame {toPoint<float>(0.5f, -1, 2), 0.25f};
    saveVoxels(dir / "values.npy", VoxelVolume<float>(frame, values));
    saveVoxels(dir / "mask.npy", VoxelVolume<uint8_t>(frame, mask));
    const auto back = loadVoxels<float>(dir / "values.npy");
    CHECK(back.range() == range);
    CHECK(same(back.voxels(), values));
    CHECK(back.frame() == frame);
    CHECK(same(loadVoxels<uint8_t>(dir / "mask.npy").voxels(), mask));
    CHECK_THROWS_AS(loadVoxels<uint16_t>(dir / "mask.npy"), std::runtime_error);
    const auto asFloat = loadVoxelsAsFloat(dir / "mask.npy");
    CHECK(asFloat.voxels()[-2][4][2] == float(mask[-2][4][2]));
    // The JSON gives numpy the centre of element [0, 0, 0].
    std::ifstream js(dir / "values.json");
    const auto meta = nlohmann::json::parse(js);
    const auto firstCentre = frame.centre(range.min());
    CHECK(meta["first"][0].get<float>() == firstCentre[0]);
    CHECK(meta["first"][2].get<float>() == firstCentre[2]);

    // The layout numpy reads: magic, header with the shape, C order.
    // (Not istreambuf_iterator: GCC 13 gives a false -Wnull-dereference inside it, failing -Werror builds.)
    std::ifstream in(dir / "values.npy", std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string text = buffer.str();
    CHECK(text.substr(1, 5) == "NUMPY");
    CHECK(text.find("'shape': (6, 3, 7)") != std::string::npos);
    CHECK(text.size() == 128 + 6 * 3 * 7 * 4);
    float first = 0;
    std::memcpy(&first, text.data() + 128 + 4, 4);// [-2][4][2]
    CHECK(first == values[-2][4][2]);
  }
}// namespace Ravl2
