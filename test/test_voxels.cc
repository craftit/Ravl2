//! Voxel sets, octrees, rays through voxels and voxelising meshes (ported from RAVL's 3D/Voxels).

#include <algorithm>
#include <cmath>
#include <map>
#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/3D/VoxelRayIter.hh"
#include "Ravl2/3D/VoxeliseMesh.hh"

namespace
{
  using namespace Ravl2;
  using Catch::Approx;

  //! The length of the part of origin + t * unit(direction), t in [tMin, tMax], inside a voxel: by slabs, in double.
  double overlap(const VoxelFrame &frame, const Index<3> &voxel, const Point<float, 3> &origin, const Vector<float, 3> &direction, double tMin, double tMax)
  {
    const Vector<double, 3> d = direction.cast<double>().normalized();
    for(unsigned a = 0; a < 3; a++) {
      const double lo = double(frame.mOrigin[a]) + double(frame.mVoxelSize) * (voxel[a] - 0.5);
      const double hi = double(frame.mOrigin[a]) + double(frame.mVoxelSize) * (voxel[a] + 0.5);
      if(d[a] == 0) {
        if(!(double(origin[a]) >= lo && double(origin[a]) < hi))
          return 0;
        continue;
      }
      double ta = (lo - double(origin[a])) / d[a];
      double tb = (hi - double(origin[a])) / d[a];
      if(ta > tb)
        std::swap(ta, tb);
      tMin = std::max(tMin, ta);
      tMax = std::min(tMax, tb);
    }
    return std::max(0.0, tMax - tMin);
  }

  //! Follow the ray, checking each step, and compare with the overlap of every voxel.
  void checkRay(const VoxelFrame &frame, const IndexRange<3> &range, const Point<float, 3> &origin, const Vector<float, 3> &direction, float tMin, float tMax)
  {
    std::map<std::array<int, 3>, double> visited;
    std::vector<Index<3>> order;
    float lastExit = 0;
    double total = 0;
    for(VoxelRayIter it(frame, range, origin, direction, tMin, tMax); it; ++it) {
      const Index<3> at = *it;
      REQUIRE(range.contains(at));
      CHECK(it.length() > 0);
      CHECK(it.entry() >= tMin - 1e-5f);
      CHECK(it.exit() <= tMax + 1e-5f);
      if(!order.empty()) {
        // Each voxel touches the last, and the ray goes on from where it left it.
        for(unsigned a = 0; a < 3; a++)
          CHECK(std::abs(at[a] - order.back()[a]) <= 1);
        CHECK(double(it.entry()) == Approx(double(lastExit)).margin(1e-6));
      }
      lastExit = it.exit();
      const std::array<int, 3> key {at[0], at[1], at[2]};
      CHECK(visited.count(key) == 0);
      visited[key] = double(it.length());
      order.push_back(at);
      total += double(it.length());
    }
    const double scale = double(frame.mVoxelSize);
    double expected = 0;
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const Index<3> voxel(i, j, k);
          const double inside = overlap(frame, voxel, origin, direction, double(tMin), double(tMax));
          expected += inside;
          const auto found = visited.find({i, j, k});
          if(inside > 1e-4 * scale) {
            INFO("voxel " << i << " " << j << " " << k << " overlap " << inside);
            REQUIRE(found != visited.end());
          }
          if(found != visited.end())
            CHECK(found->second == Approx(inside).margin(1e-4 * scale));
        }
    CHECK(total == Approx(expected).margin(1e-4 * scale));
  }
}// namespace

TEST_CASE("VoxelRayIter visits every voxel a ray crosses, in order, with where it enters and leaves")
{
  // A grid that starts at negative indices, placed off the world origin.
  const VoxelFrame frame {toPoint<float>(0.1f, -0.2f, 0.3f), 0.25f};
  const IndexRange<3> range({{-3, 4}, {-2, 6}, {1, 5}});
  std::mt19937 rng(11);
  std::uniform_real_distribution<float> where(-2.0f, 3.0f);
  std::normal_distribution<float> way(0.0f, 1.0f);
  for(int trial = 0; trial < 200; trial++) {
    const Point<float, 3> origin = toPoint<float>(where(rng), where(rng), where(rng));
    Vector<float, 3> direction(way(rng), way(rng), way(rng));
    // Some rays along an axis or in an axis plane.
    if(trial % 5 == 1)
      direction[trial % 3] = 0;
    if(trial % 10 == 3)
      direction[(trial + 1) % 3] = 0;
    const float tMin = (trial % 4 == 0) ? -std::numeric_limits<float>::infinity() : 0.0f;
    const float tMax = (trial % 3 == 0) ? 2.0f : std::numeric_limits<float>::infinity();
    INFO("trial " << trial);
    checkRay(frame, range, origin, direction, tMin, tMax);
  }
}

TEST_CASE("VoxelRayIter steps diagonally through edges and corners, and stops where told")
{
  const VoxelFrame frame {toPoint<float>(0, 0, 0), 1.0f};
  const IndexRange<3> range({{0, 4}, {0, 4}, {0, 4}});
  // Along the main diagonal from below the first voxel's corner: exactly through the corners, so one voxel a step.
  std::vector<Index<3>> seen;
  for(VoxelRayIter it(frame, range, toPoint<float>(-1, -1, -1), Vector<float, 3>(1, 1, 1)); it; ++it) {
    seen.push_back(*it);
    CHECK(it.length() == Approx(std::sqrt(3.0f)));
  }
  REQUIRE(seen.size() == 5);
  for(int i = 0; i < 5; i++)
    CHECK(seen[size_t(i)] == Index<3>(i, i, i));
  // Along an axis through voxel centres, stopping inside the third voxel.
  seen.clear();
  float entry0 = -1;
  for(VoxelRayIter it(frame, range, toPoint<float>(0, 2, 3), Vector<float, 3>(2, 0, 0), 0, 2.2f); it; ++it) {
    if(seen.empty())
      entry0 = it.entry();
    seen.push_back(*it);
  }
  REQUIRE(seen.size() == 3);
  CHECK(entry0 == 0);
  CHECK(seen.back() == Index<3>(2, 2, 3));
  // Backwards along it.
  seen.clear();
  for(VoxelRayIter it(frame, range, toPoint<float>(4, 1, 1), Vector<float, 3>(-1, 0, 0)); it; ++it)
    seen.push_back(*it);
  REQUIRE(seen.size() == 5);
  CHECK(seen.front() == Index<3>(4, 1, 1));
  CHECK(seen.back() == Index<3>(0, 1, 1));
  // Missing the grid, and an empty range.
  CHECK_FALSE(VoxelRayIter(frame, range, toPoint<float>(-3, 10, 0), Vector<float, 3>(1, 0, 0)).valid());
  CHECK_FALSE(VoxelRayIter(frame, range, toPoint<float>(-3, 1, 1), Vector<float, 3>(-1, 0, 0)).valid());
  CHECK_FALSE(VoxelRayIter(frame, IndexRange<3>(), toPoint<float>(1, 1, 1), Vector<float, 3>(1, 0, 0)).valid());
  // A segment, and a segment of no length: the voxel it is in.
  seen.clear();
  for(auto it = VoxelRayIter::segment(frame, range, toPoint<float>(0.2f, 0.1f, 0.0f), toPoint<float>(2.7f, 0.1f, 0.0f)); it; ++it)
    seen.push_back(*it);
  CHECK(seen.size() == 4);
  auto point = VoxelRayIter::segment(frame, range, toPoint<float>(1.2f, 2.9f, 0.4f), toPoint<float>(1.2f, 2.9f, 0.4f));
  REQUIRE(point.valid());
  CHECK(*point == Index<3>(1, 3, 0));
  CHECK_FALSE(point.next());
}

TEST_CASE("voxeliseMesh fills a box whose edges and corners lie on the lines it casts")
{
  // A box from 0 to 4 with its corners on voxel centres: lines along each axis pass exactly through its edges and
  // corners, where a crossing counted twice or missed would leave a streak of wrong voxels.
  const TriMesh<float> box = createTriMeshCube(4.0f, toPoint<float>(2, 2, 2));
  const VoxelFrame frame {toPoint<float>(0, 0, 0), 1.0f};
  const IndexRange<3> range({{-2, 6}, {-2, 6}, {-2, 6}});
  for(int minVotes = 1; minVotes <= 3; minVotes++) {
    INFO("minVotes " << minVotes);
    const VoxelVolume<uint8_t> occupancy = voxeliseMesh(box, frame, range, minVotes);
    REQUIRE(occupancy.range() == range);
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const auto in = [](int c) { return c >= 1 && c <= 3; };
          const auto out = [](int c) { return c < 0 || c > 4; };
          INFO(i << " " << j << " " << k);
          if(in(i) && in(j) && in(k))
            CHECK(occupancy[Index<3>(i, j, k)] == 1);
          if(out(i) || out(j) || out(k))
            CHECK(occupancy[Index<3>(i, j, k)] == 0);
        }
  }
}

TEST_CASE("voxeliseMesh agrees with an exact inside test for a turned box and a sphere")
{
  SECTION("A turned box: every voxel centre not on its surface")
  {
    TriMesh<float> box = createTriMeshCube(1.0f);
    const Isometry3<float> pose(Quaternion<float>::fromRotationVector({0.3f, -0.5f, 0.8f}), Vector<float, 3>(-0.21f, 0.13f, 0.07f));
    box.transform(pose);
    const VoxelVolume<uint8_t> occupancy = voxeliseMesh(box, 0.04f, 2);
    REQUIRE(occupancy.range().area() > 0);
    CHECK(occupancy.range(0).min() == 0);
    const Isometry3<float> back = pose.inverse();
    size_t inside = 0;
    for(int i : occupancy.range(0))
      for(int j : occupancy.range(1))
        for(int k : occupancy.range(2)) {
          const Index<3> at(i, j, k);
          const Vector<float, 3> local = back(occupancy.centre(at));
          const float depth = 0.5f - local.cwiseAbs().maxCoeff();// positive inside
          if(std::abs(depth) < 1e-4f)
            continue;
          INFO(i << " " << j << " " << k << " depth " << depth);
          CHECK(occupancy[at] == (depth > 0 ? 1 : 0));
          inside += depth > 0 ? 1u : 0u;
        }
    // The box's volume, in voxels.
    CHECK(double(inside) == Approx(1.0 / (0.04 * 0.04 * 0.04)).epsilon(0.02));
  }
  SECTION("A sphere, at offset indices, and with a face missing")
  {
    const TriMesh<float> sphere = createTriMeshSphere(48, 96, 1.0f);
    const VoxelFrame frame {toPoint<float>(0.013f, -0.021f, 0.007f), 0.05f};
    const IndexRange<3> range({{-24, 24}, {-25, 23}, {-23, 25}});
    const VoxelVolume<uint8_t> occupancy = voxeliseMesh(sphere, frame, range);
    // The mesh lies between radius cos(pi / 48) and 1.
    const float innerRadius = std::cos(std::numbers::pi_v<float> / 48.0f);
    // A hole at the equator, a few faces wide.
    TriMesh<float> holed = sphere;
    const auto middle = holed.faces().begin() + std::ptrdiff_t(holed.faces().size() / 2);
    holed.faces().erase(middle, middle + 4);
    const VoxelVolume<uint8_t> repaired = voxeliseMesh(holed, frame, range);
    const VoxelVolume<uint8_t> anyAxis = voxeliseMesh(holed, frame, range, 1);
    size_t differ = 0;
    size_t differAny = 0;
    size_t inside = 0;
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2]) {
          const Index<3> at(i, j, k);
          const float r = occupancy.centre(at).norm();
          if(r < innerRadius - 1e-4f)
            CHECK(occupancy[at] == 1);
          if(r > 1.0f + 1e-4f)
            CHECK(occupancy[at] == 0);
          inside += occupancy[at];
          differ += occupancy[at] != repaired[at] ? 1u : 0u;
          differAny += occupancy[at] != anyAxis[at] ? 1u : 0u;
        }
    // Lines pass through the hole: on their own they would get the voxels beyond it wrong. The other two axes
    // outvote them, except where the lines of two axes pass through the hole.
    INFO("differ " << differ << " with any axis " << differAny);
    CHECK(differAny > 0);
    CHECK(differ * 10 < differAny);
    CHECK(inside > 0);
  }
}
