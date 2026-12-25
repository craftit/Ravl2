
#include <cmath>
#include <optional>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/3D/Rasterise.hh"
#include "Ravl2/Geometry/Isometry3.hh"

namespace
{
  using namespace Ravl2;

  //! A camera with OpenCV intrinsics (cv*: x = col, y = row) looking along +z from 'centre' (world), turned by 'R'.
  PinholeCamera0<double> makeCamera(const IndexRange<2> &frame, double cvF, double cvCx, double cvCy, const Matrix<double, 3, 3> &R,
                                    const Vector<double, 3> &centre)
  {
    return PinholeCamera0<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(cvCx, cvCy, cvF, cvF, R, -(R * centre), frame);
  }

  struct Hit {
    int32_t face = -1;
    double depth = 0;
    std::array<double, 3> bary {};
  };

  //! The nearest face hit by the ray through pixel (row, col), worked out directly (Moller-Trumbore), in the OpenCV
  //! camera frame: x = (col - cvCx) / f, y = (row - cvCy) / f, z = 1.
  template <typename RealT>
  std::optional<Hit> castRay(const TriMesh<RealT> &mesh, const Matrix<double, 3, 3> &R, const Vector<double, 3> &centre, double cvF, double cvCx,
                             double cvCy, int row, int col, bool cullBack, double nearZ)
  {
    const Vector<double, 3> dCam((col - cvCx) / cvF, (row - cvCy) / cvF, 1.0);
    const Vector<double, 3> d = R.transpose() * dCam;// world direction; a point centre + s d has camera z = s
    std::optional<Hit> best;
    for(size_t f = 0; f < mesh.faces().size(); f++) {
      const auto &tri = mesh.faces()[f];
      const Vector<double, 3> v0 = mesh.position(tri, 0).template cast<double>();
      const Vector<double, 3> v1 = mesh.position(tri, 1).template cast<double>();
      const Vector<double, 3> v2 = mesh.position(tri, 2).template cast<double>();
      const Vector<double, 3> normal = (v1 - v0).cross(v2 - v0);
      const double facing = normal.dot(centre - v0);
      if(facing == 0 || (cullBack && facing < 0))
        continue;
      const Vector<double, 3> e1 = v1 - v0, e2 = v2 - v0;
      const Vector<double, 3> p = d.cross(e2);
      const double det = e1.dot(p);
      if(std::abs(det) < 1e-15)
        continue;
      const Vector<double, 3> s = centre - v0;
      const double u = s.dot(p) / det;
      const Vector<double, 3> q = s.cross(e1);
      const double v = d.dot(q) / det;
      const double z = e2.dot(q) / det;
      if(u < 0 || v < 0 || u + v > 1 || z < nearZ)
        continue;
      if(!best || z < best->depth)
        best = Hit {int32_t(f), z, {1 - u - v, u, v}};
    }
    return best;
  }

  //! A camera's view of a mesh against the ray cast at every pixel: faces and depths agree away from edges, and
  //! every pixel well inside a face is drawn, and none well outside every face.
  void checkAgainstRays(const TriMesh<double> &mesh, const Matrix<double, 3, 3> &R, const Vector<double, 3> &centre, const RasteriseOptions &options)
  {
    const IndexRange<2> frame({120, 160});
    const double cvF = 150, cvCx = 79.3, cvCy = 61.7;
    const auto camera = makeCamera(frame, cvF, cvCx, cvCy, R, centre);
    MeshRender render;
    rasterise(render, mesh, camera, frame, options);
    size_t checked = 0, faceWrong = 0, missing = 0, extra = 0;
    double worstDepth = 0, worstBary = 0;
    for(int r : frame[0])
      for(int c : frame[1]) {
        const auto hit = castRay(mesh, R, centre, cvF, cvCx, cvCy, r, c, options.culling == FaceCulling::BackFaces, options.nearZ);
        const bool drawn = render.region.contains(Index<2>(r, c)) && render.face[r][c] >= 0;
        if(!hit) {
          // Not drawn, unless the ray passes within rounding of an edge (fixed point covers 1/256 pixel).
          if(drawn) {
            const auto nearby = castRay(mesh, R, centre, cvF, cvCx, cvCy, r, c, options.culling == FaceCulling::BackFaces, options.nearZ - 1e-3);
            extra += !nearby;
          }
          continue;
        }
        const double margin = std::min({hit->bary[0], hit->bary[1], hit->bary[2]});
        if(margin < 1e-2)
          continue;// near an edge: either face may be drawn
        checked++;
        if(!drawn) {
          missing++;
          continue;
        }
        if(render.face[r][c] != hit->face) {
          faceWrong++;
          continue;
        }
        worstDepth = std::max(worstDepth, std::abs(double(render.depth[r][c]) - hit->depth) / hit->depth);
        for(Eigen::Index k = 0; k < 3; k++)
          worstBary = std::max(worstBary, std::abs(double(render.barycentric[r][c][k]) - hit->bary[size_t(k)]));
      }
    CHECK(checked > 500);
    CHECK(missing == 0);
    CHECK(extra == 0);
    CHECK(faceWrong == 0);
    CHECK(worstDepth < 2e-7);// float's rounding
    CHECK(worstBary < 1e-5);
  }

  //! A float mesh in double, so that it is drawn and checked with the same corners.
  TriMesh<double> inDouble(const TriMesh<float> &mesh)
  {
    std::vector<Point<double, 3>> positions;
    for(const auto &v : mesh.vertices())
      positions.push_back(v.position().cast<double>());
    std::vector<Index<3>> faces;
    for(const auto &f : mesh.faces())
      faces.push_back(Index<3>(int(f.vertexIndex(0)), int(f.vertexIndex(1)), int(f.vertexIndex(2))));
    return TriMesh<double>(positions, faces);
  }

  Matrix<double, 3, 3> turn(double ax, double ay)
  {
    return (Eigen::AngleAxisd(ax, Vector<double, 3>::UnitX()) * Eigen::AngleAxisd(ay, Vector<double, 3>::UnitY())).toRotationMatrix();
  }
}// namespace

TEST_CASE("Rasterise draws the nearest face with its depth and barycentrics, as rays through the pixel centres find")
{
  SECTION("A sphere, from in front and from an angle")
  {
    const auto sphere = inDouble(createTriMeshSphere(10, 14, 0.2f));
    checkAgainstRays(sphere, Matrix<double, 3, 3>::Identity(), Vector<double, 3>(0.01, -0.02, -0.7), {});
    checkAgainstRays(sphere, turn(0.4, -0.3), turn(0.4, -0.3).transpose() * Vector<double, 3>(0.0, 0.0, -0.8), {});
  }
  SECTION("A cube, both sides of every face: the nearest wins")
  {
    const auto cube = inDouble(createTriMeshCube(0.3f));
    RasteriseOptions both;
    both.culling = FaceCulling::None;
    checkAgainstRays(cube, turn(0.5, 0.6), turn(0.5, 0.6).transpose() * Vector<double, 3>(0.02, 0.01, -0.9), both);
  }
  SECTION("A float mesh and camera, to float's precision")
  {
    const auto sphere = createTriMeshSphere(10, 14, 0.2f);
    MeshRender render, renderDouble;
    const IndexRange<2> frame({120, 160});
    const Vector<double, 3> centre(0.01, -0.02, -0.7);
    rasterise(render, sphere,
              PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(79.3f, 61.7f, 150.0f, 150.0f, Matrix<float, 3, 3>::Identity(),
                                                                                     (-centre).cast<float>(), frame),
              frame);
    rasterise(renderDouble, inDouble(sphere), makeCamera(frame, 150, 79.3, 61.7, Matrix<double, 3, 3>::Identity(), centre), frame);
    REQUIRE(render.region == renderDouble.region);
    double worst = 0;
    size_t faceDiffer = 0;
    for(int r : render.region[0])
      for(int c : render.region[1]) {
        faceDiffer += render.face[r][c] != renderDouble.face[r][c];
        if(render.face[r][c] >= 0 && render.face[r][c] == renderDouble.face[r][c])
          worst = std::max(worst, double(std::abs(render.depth[r][c] - renderDouble.depth[r][c])) / double(renderDouble.depth[r][c]));
      }
    CHECK(faceDiffer < 20);// only along edges
    CHECK(worst < 1e-5);
  }
  SECTION("Faces cut by the near plane, the camera inside a cube")
  {
    const auto cube = inDouble(createTriMeshCube(2.0f));
    RasteriseOptions inside;
    inside.culling = FaceCulling::None;
    inside.nearZ = 0.3;
    checkAgainstRays(cube, turn(0.3, 0.2), Vector<double, 3>(0.4, -0.3, 0.2), inside);
  }
}

TEST_CASE("Rasterise draws each pixel of a surface once, with centres exactly on edges and corners")
{
  // A flat grid at z = 1 facing the camera, corners every 5 pixels on pixel centres, so that many centres lie
  // exactly on edges (the diagonals included) and corners.
  const IndexRange<2> frame({60, 80});
  const auto camera = makeCamera(frame, 100, 40, 30, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero());
  std::vector<Point<double, 3>> positions;
  std::vector<Index<3>> faces;
  const int n = 8;// cells across
  for(int i = 0; i <= n; i++)
    for(int j = 0; j <= n; j++)
      positions.push_back(toPoint<double>(-0.2 + 0.05 * j, -0.2 + 0.05 * i, 1.0));// x (cols), y (rows)
  for(int i = 0; i < n; i++)
    for(int j = 0; j < n; j++) {
      const int a = i * (n + 1) + j, b = a + 1, c = a + n + 1, d = c + 1;
      // Seen from -z: x right, y down; counter-clockwise from the camera.
      faces.push_back(Index<3>(a, c, b));
      faces.push_back(Index<3>(b, c, d));
    }
  const TriMesh<double> grid(positions, faces);

  MeshRender whole;
  rasterise(whole, grid, camera, frame);
  // The grid covers rows 10 to 50 and cols 20 to 60 (pixel centres): its outer edges are on centres too.
  REQUIRE(whole.region == IndexRange<2>({{10, 50}, {20, 60}}));

  // Each triangle alone: every centre of the grid is drawn by exactly one of them, except those on the outer
  // edges a triangle doesn't own (the fill rule keeps two of the four sides).
  Array<int, 2> count(frame, 0);
  MeshRender one;
  for(const auto &face : grid.faces()) {
    const TriMesh<double> single(grid.vertices(), {face});
    rasterise(one, single, camera, frame);
    for(int r : one.region[0])
      for(int c : one.region[1])
        count[r][c] += one.face[r][c] >= 0;
  }
  bool once = true, sameAsWhole = true;
  for(int r = 11; r <= 49; r++)
    for(int c = 21; c <= 59; c++)
      once = once && count[r][c] == 1;
  for(int r : frame[0])
    for(int c : frame[1]) {
      const bool drawn = whole.region.contains(Index<2>(r, c)) && whole.face[r][c] >= 0;
      sameAsWhole = sameAsWhole && (count[r][c] > 0) == drawn && count[r][c] <= 1;
    }
  CHECK(once);
  CHECK(sameAsWhole);
  // Depth is 1 everywhere drawn, barycentrics sum to 1.
  bool flat = true;
  for(int r : whole.region[0])
    for(int c : whole.region[1])
      if(whole.face[r][c] >= 0)
        flat = flat && std::abs(whole.depth[r][c] - 1.0f) < 1e-6f && std::abs(whole.barycentric[r][c].sum() - 1.0f) < 1e-5f;
  CHECK(flat);
}

TEST_CASE("Rasterise culls back faces, covers only the region drawn, and reuses its buffers")
{
  const IndexRange<2> frame({100, 140});
  const auto camera = makeCamera(frame, 120, 70, 50, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero());
  // One triangle at z = 2, counter-clockwise as the camera sees it (x right, y down).
  const std::vector<Point<double, 3>> corners {toPoint<double>(-0.3, -0.2, 2.0), toPoint<double>(-0.2, 0.3, 2.0), toPoint<double>(0.4, 0.1, 2.0)};
  const TriMesh<double> front(corners, std::vector<Index<3>> {Index<3>(0, 1, 2)});
  const TriMesh<double> back(corners, std::vector<Index<3>> {Index<3>(0, 2, 1)});

  MeshRender render;
  rasterise(render, back, camera, frame);
  CHECK(render.region.empty());
  RasteriseOptions both;
  both.culling = FaceCulling::None;
  rasterise(render, back, camera, frame, both);
  CHECK(!render.region.empty());

  rasterise(render, front, camera, frame);
  REQUIRE(!render.region.empty());
  // The region is the box of the projected corners' pixel centres: the drawn pixels reach within a pixel of each
  // side (a corner between centres may leave its row or column empty).
  const IndexRange<2> region = render.region;
  int top = region.max(0), bottom = region.min(0), left = region.max(1), right = region.min(1);
  for(int r : region[0])
    for(int c : region[1])
      if(render.face[r][c] >= 0) {
        top = std::min(top, r);
        bottom = std::max(bottom, r);
        left = std::min(left, c);
        right = std::max(right, c);
      }
  CHECK(top - region.min(0) <= 1);
  CHECK(region.max(0) - bottom <= 1);
  CHECK(left - region.min(1) <= 1);
  CHECK(region.max(1) - right <= 1);
  CHECK(region.size(0) < 40);

  // Drawn again, moved: the same storage, and nothing left of the first drawing outside the new triangle.
  const int32_t *storage = render.face.buffer().get();
  TriMesh<double> moved = front;
  for(auto &v : moved.vertices())
    v.position()[0] += 0.05;
  rasterise(render, moved, camera, frame);
  CHECK(render.face.buffer().get() == storage);
  MeshRender fresh;
  rasterise(fresh, moved, camera, frame);
  REQUIRE(fresh.region == render.region);
  bool same = true;
  for(int r : fresh.region[0])
    for(int c : fresh.region[1])
      same = same && fresh.face[r][c] == render.face[r][c] && fresh.depth[r][c] == render.depth[r][c];
  CHECK(same);

  // Out of view (behind the camera): nothing.
  TriMesh<double> behind = front;
  for(auto &v : behind.vertices())
    v.position()[2] = -2.0;
  rasterise(render, behind, camera, frame, both);
  CHECK(render.region.empty());
}

TEST_CASE("Rasterise keeps a face's front whichever way the camera's frame is handed, and can leave out barycentrics")
{
  const IndexRange<2> frame({{0, 99}, {0, 139}});
  const Eigen::Matrix3d turn = Eigen::AngleAxisd(0.3, Eigen::Vector3d(0.2, 1.0, -0.4).normalized()).toRotationMatrix();
  // An OpenCV camera (its internal (row, col, depth) frame a reflection of the world's) and one built on that
  // frame directly (the world's axes are row, col and depth: no reflection).
  const auto opencv = PinholeCamera0<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(70.0, 50.0, 120.0, 120.0, turn, Vector<double, 3>(0.1, -0.05, 2.0), frame);
  const PinholeCamera0<double> native(50.0, 70.0, 120.0, 120.0, turn, Vector<double, 3>(0.1, -0.05, 2.0), frame);
  REQUIRE(opencv.R().determinant() < 0);
  REQUIRE(native.R().determinant() > 0);
  const std::vector<Point<double, 3>> corners {toPoint<double>(-0.3, -0.2, 0.0), toPoint<double>(-0.2, 0.3, 0.1), toPoint<double>(0.4, 0.1, -0.1)};
  for(const auto *camera : {&opencv, &native}) {
    // The front by the world's geometry: the normal (counter-clockwise winding) towards the camera's centre.
    const Vector<double, 3> centre = -(camera->R().inverse() * camera->t());
    for(const Index<3> &winding : {Index<3>(0, 1, 2), Index<3>(0, 2, 1)}) {
      const TriMesh<double> mesh(corners, std::vector<Index<3>> {winding});
      const Vector<double, 3> a = corners[size_t(winding[0])], b = corners[size_t(winding[1])], c = corners[size_t(winding[2])];
      const bool front = (b - a).cross(c - a).dot(centre - a) > 0;
      MeshRender render;
      rasterise(render, mesh, *camera, frame);
      CAPTURE(camera == &native, winding[1]);
      CHECK(render.region.empty() == !front);
    }
  }

  // Without barycentrics: the same faces and depths, and no barycentric array.
  const auto sphere = inDouble(createTriMeshSphere(10, 14, 0.2f));
  MeshRender with;
  MeshRender without;
  RasteriseOptions noBarycentrics;
  noBarycentrics.barycentrics = false;
  rasterise(with, sphere, opencv, frame);
  rasterise(without, sphere, opencv, frame, noBarycentrics);
  REQUIRE(!with.region.empty());
  REQUIRE(with.region == without.region);
  CHECK(without.barycentric.range().empty());
  bool same = true;
  for(int r : with.region[0])
    for(int c : with.region[1])
      same = same && with.face[r][c] == without.face[r][c] && with.depth[r][c] == without.depth[r][c];
  CHECK(same);
  // And with them again, into the same render.
  rasterise(without, sphere, opencv, frame);
  REQUIRE(without.barycentric.range() == with.region);
  CHECK(without.barycentric[with.region.min()] == with.barycentric[with.region.min()]);
}
