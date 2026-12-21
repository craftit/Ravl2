// Triangle meshes: TriMesh, TexTriMesh and the mesh shapes.

#include <sstream>
#include <cereal/archives/binary.hpp>
#include <cereal/archives/json.hpp>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/IO/Cereal.hh"
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/3D/TexTriMesh.hh"
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Geometry/Polygon.hh"
#include "Ravl2/Image/DrawPolygon.hh"
#include "Ravl2/Array.hh"

namespace Ravl2
{
  namespace
  {
    //! Are a mesh's texture coordinates in the unit square, and each face's patch of non-zero area?
    bool testTexCoords(const TriMesh<float> &mesh)
    {
      Array<uint8_t, 2> img({512, 512});
      fill(img, 0);
      Range<float, 2> texRect({0, 0}, {1, 1});
      for(const auto &face : mesh.faces()) {
        Polygon<float> poly;
        for(unsigned i = 0; i < 3; i++) {
          if(!texRect.contains(face.textureCoord(i)))
            return false;
          poly.push_back(face.textureCoord(i) * 512);
        }
        if(poly.area() == 0) {
          SPDLOG_WARN("Texture map for tri has zero area.");
          return false;
        }
        DrawPolygon(img, uint8_t(255), poly);
      }
      return true;
    }

    //! Does every face of a closed, star-shaped mesh face away from its centroid, with unit normals that
    //! agree with the faces' winding?
    bool facesPointOutwards(const TriMesh<float> &mesh)
    {
      const auto centre = mesh.centroid();
      for(const auto &face : mesh.faces()) {
        const Point<float, 3> faceCentre = (mesh.position(face, 0) + mesh.position(face, 1) + mesh.position(face, 2)) / 3.0f;
        const Vector<float, 3> wound = Vector<float, 3>(mesh.position(face, 1) - mesh.position(face, 0))
                                         .cross(Vector<float, 3>(mesh.position(face, 2) - mesh.position(face, 0)));
        if(face.faceNormal().dot(faceCentre - centre) <= 0 || wound.dot(face.faceNormal()) <= 0)
          return false;
        if(std::abs(face.faceNormal().norm() - 1.0f) > 1e-5f)
          return false;
      }
      for(const auto &v : mesh.vertices()) {
        if(v.normal().dot(v.position() - centre) <= 0 || std::abs(v.normal().norm() - 1.0f) > 1e-5f)
          return false;
      }
      return true;
    }

    //! Two triangles sharing an edge, in the z=0 plane, facing +z.
    TriMesh<float> twoTriangles()
    {
      std::vector<Point<float, 3>> verts {toPoint<float>(0, 0, 0), toPoint<float>(1, 0, 0), toPoint<float>(0, 1, 0), toPoint<float>(1, 1, 0)};
      return TriMesh<float>(verts, std::vector<Index<3>> {Index<3>(0, 1, 2), Index<3>(1, 3, 2)});
    }

    //! A mesh saved by RAVL2 before faces held indices (2026-12-21, commit e2a21d9): the layout is unchanged.
    const char *gMeshSavedBeforeIndices = R"({"mesh": {
      "vertices": [{"at": {"data": [0.0, 0.0, 0.0]}, "normal": {"data": [0.0, 0.0, 1.0]}},
                   {"at": {"data": [1.0, 0.0, 0.0]}, "normal": {"data": [0.0, 0.0, 1.0]}},
                   {"at": {"data": [0.0, 1.0, 0.0]}, "normal": {"data": [0.0, 0.0, 1.0]}},
                   {"at": {"data": [1.0, 1.0, 0.0]}, "normal": {"data": [0.0, 0.0, 1.0]}}],
      "faces": [{"texture": {"value0": {"data": [1.0, 0.0]}, "value1": {"data": [1.0, 1.0]}, "value2": {"data": [0.0, 0.0]}},
                 "normal": {"data": [0.0, 0.0, 1.0]}, "colour": {"data": [196, 196, 196]}, "textureID": 0},
                {"texture": {"value0": {"data": [1.0, 1.0]}, "value1": {"data": [0.0, 1.0]}, "value2": {"data": [0.0, 0.0]}},
                 "normal": {"data": [0.0, -0.0, 1.0]}, "colour": {"data": [196, 196, 196]}, "textureID": 0}],
      "haveTexture": true,
      "faceIndices": [0, 1, 2, 1, 3, 2]}})";

    template <typename OutArchiveT, typename InArchiveT, typename MeshT>
    MeshT roundTrip(const MeshT &mesh)
    {
      std::stringstream ss;
      {
        OutArchiveT out(ss);
        out(cereal::make_nvp("mesh", mesh));
      }
      MeshT ret;
      InArchiveT in(ss);
      in(cereal::make_nvp("mesh", ret));
      return ret;
    }

    bool sameMesh(const TriMesh<float> &a, const TriMesh<float> &b)
    {
      if(a.vertices().size() != b.vertices().size() || a.faceIndices() != b.faceIndices() || a.haveTextureCoord() != b.haveTextureCoord())
        return false;
      for(size_t i = 0; i < a.vertices().size(); i++) {
        if(a.vertices()[i].position() != b.vertices()[i].position() || a.vertices()[i].normal() != b.vertices()[i].normal())
          return false;
      }
      for(size_t i = 0; i < a.faces().size(); i++) {
        if(a.faces()[i].textureCoords() != b.faces()[i].textureCoords() || a.faces()[i].faceNormal() != b.faces()[i].faceNormal()
           || a.faces()[i].textureId() != b.faces()[i].textureId() || a.faces()[i].colour() != b.faces()[i].colour())
          return false;
      }
      return true;
    }
  }// namespace

  TEST_CASE("Mesh shapes have legal texture coordinates and outward normals")
  {
    TriMesh<float> plane = createTriMeshPlane(1.0);
    CHECK(testTexCoords(plane));
    plane.updateVertexNormals();
    CHECK((plane.vertices()[0].normal() - toVector<float>(0, 0, 1)).norm() < 1e-6f);

    TriMesh<float> cube = createTriMeshCube(2.0, toPoint<float>(1, 2, 3));
    CHECK(testTexCoords(cube));
    CHECK(facesPointOutwards(cube));
    auto box = cube.bounds();
    REQUIRE(box.has_value());
    CHECK(box->min(0) == 0.0f);
    CHECK(box->max(2) == 4.0f);

    TriMesh<float> sphere = createTriMeshSphere(3, 8, 1.0);
    CHECK(testTexCoords(sphere));
    CHECK(facesPointOutwards(sphere));
    CHECK(createTriMeshSphere(3, 2, 1.0).faces().empty());

    CHECK(!TriMesh<float>().bounds().has_value());
  }

  TEST_CASE("Mesh faces hold vertex indices through edits, copies and joins")
  {
    TriMesh<float> mesh = twoTriangles();
    CHECK(mesh.faceIndices() == std::vector<unsigned> {0, 1, 2, 1, 3, 2});
    CHECK(std::abs(mesh.vertices()[1].normal().norm() - 1.0f) < 1e-5f);

    // The vertex list can grow without disturbing the faces.
    mesh.vertices().emplace_back(toPoint<float>(2, 0, 0));
    for(int i = 0; i < 100; i++)
      mesh.vertices().emplace_back(toPoint<float>(float(i), 5, 0));
    mesh.faces().emplace_back(1, 4, 3);
    CHECK(mesh.isValid());
    CHECK(mesh.position(mesh.faces()[2], 1) == toPoint<float>(2, 0, 0));
    mesh.faces().emplace_back(1, 4, 999);
    CHECK(!mesh.isValid());
    mesh.faces().pop_back();

    // Flipping reverses the winding and the normals.
    mesh.updateVertexNormals();
    mesh.flipTriangles();
    CHECK(mesh.faces()[0].vertexIndices() == std::array<unsigned, 3> {2, 1, 0});
    CHECK(mesh.faces()[0].faceNormal()[2] < 0);
    CHECK(mesh.vertices()[0].normal()[2] < 0);

    // Copies are independent.
    TriMesh<float> copy;
    copy = mesh;
    copy.vertices()[0].position()[0] = 7;
    CHECK(mesh.vertices()[0].position()[0] == 0);

    // Joining offsets the second mesh's indices and keeps texture data.
    TriMesh<float> textured = createTriMeshPlane(1.0);
    textured.faces()[1].setColour(PixelRGB8(1, 2, 3));
    TriMesh<float> joined = twoTriangles() + textured;
    REQUIRE(joined.vertices().size() == 8);
    REQUIRE(joined.faces().size() == 4);
    CHECK(joined.haveTextureCoord());
    CHECK(joined.faces()[2].vertexIndex(1) == textured.faces()[0].vertexIndex(1) + 4);
    CHECK(joined.faces()[3].textureCoords() == textured.faces()[1].textureCoords());
    CHECK(joined.faces()[3].colour() == PixelRGB8(1, 2, 3));

    // Bad input is refused.
    std::vector<Point<float, 3>> verts {toPoint<float>(0, 0, 0), toPoint<float>(1, 0, 0), toPoint<float>(0, 1, 0)};
    CHECK_THROWS_AS(TriMesh<float>(verts, std::vector<Index<3>> {Index<3>(0, 1, 9)}), std::out_of_range);
    CHECK_THROWS_AS(TriMesh<float>(verts, std::vector<Index<3>> {Index<3>(0, -1, 2)}), std::out_of_range);
    CHECK_THROWS_AS(TriMesh<float>(verts, std::vector<unsigned> {0, 1}), std::invalid_argument);
    CHECK_THROWS_AS(TriMesh<float>(verts, std::vector<unsigned> {0, 1, 3}), std::out_of_range);
    CHECK_THROWS_AS(TriMesh<float>(std::vector<Vertex<float>>(2), std::vector<Tri<float>> {Tri<float>(0, 1, 2)}), std::out_of_range);
  }

  TEST_CASE("A degenerate face doesn't spoil the normals")
  {
    // A good face, and a face with three points on a line (zero area) sharing two of its vertices.
    std::vector<Point<float, 3>> verts {toPoint<float>(0, 0, 0), toPoint<float>(1, 0, 0), toPoint<float>(0, 1, 0), toPoint<float>(2, 0, 0)};
    TriMesh<float> mesh(verts, std::vector<unsigned> {0, 1, 2, 0, 1, 3});
    for(unsigned i = 0; i < 3; i++) {
      CHECK((mesh.vertices()[i].normal() - toVector<float>(0, 0, 1)).norm() < 1e-6f);
    }
    CHECK(mesh.vertices()[3].normal() == Vector<float, 3>::Zero());
    CHECK(mesh.faces()[1].faceNormal() == Vector<float, 3>::Zero());
    mesh.updateFaceNormals();
    CHECK(mesh.faces()[1].faceNormal() == Vector<float, 3>::Zero());
    CHECK((mesh.faces()[0].faceNormal() - toVector<float>(0, 0, 1)).norm() < 1e-6f);
  }

  TEST_CASE("Moving a mesh keeps its normals pointing outwards")
  {
    TriMesh<float> cube = createTriMeshCube(1.0);
    cube.transform(Isometry3<float>::fromEulerXYZTranslation({0.3f, -0.2f, 1.0f}, {1.0f, 2.0f, 3.0f}));
    CHECK(facesPointOutwards(cube));
    CHECK((cube.centroid() - toPoint<float>(1, 2, 3)).norm() < 1e-5f);

    // A negative scale reflects the mesh: the faces are flipped so they still face out.
    cube.offsetScale(toVector<float>(-1, -2, -3), -2.0f);
    CHECK(facesPointOutwards(cube));
    const auto stored = cube.vertices()[5].normal();
    cube.updateVertexNormals();
    CHECK((stored - cube.vertices()[5].normal()).norm() < 1e-5f);
  }

  TEST_CASE("Mesh archives keep their layout and are checked on loading")
  {
    TriMesh<float> sphere = createTriMeshSphere(4, 6, 2.0);
    sphere.faces()[3].setTextureId(2);
    CHECK(sameMesh(sphere, roundTrip<cereal::BinaryOutputArchive, cereal::BinaryInputArchive>(sphere)));
    CHECK(sameMesh(sphere, roundTrip<cereal::JSONOutputArchive, cereal::JSONInputArchive>(sphere)));

    // A file saved before faces held indices loads unchanged.
    {
      std::istringstream in(gMeshSavedBeforeIndices);
      cereal::JSONInputArchive archive(in);
      TriMesh<float> old;
      archive(cereal::make_nvp("mesh", old));
      CHECK(old.faceIndices() == std::vector<unsigned> {0, 1, 2, 1, 3, 2});
      CHECK(old.haveTextureCoord());
      CHECK(old.faces()[0].textureCoord(1) == toPoint<float>(1, 1));
      CHECK(old.vertices()[3].position() == toPoint<float>(1, 1, 0));
      // and saves the same way.
      std::ostringstream out;
      {
        cereal::JSONOutputArchive archiveOut(out);
        archiveOut(cereal::make_nvp("mesh", old));
      }
      CHECK(out.str().find("\"faceIndices\"") != std::string::npos);
    }

    // Indices that aren't vertices, or a list that doesn't match the faces, are refused.
    for(const auto &[from, to] : {std::pair<std::string, std::string> {"[0, 1, 2, 1, 3, 2]", "[0, 1, 2, 1, 4, 2]"},
                                  std::pair<std::string, std::string> {"[0, 1, 2, 1, 3, 2]", "[0, 1, 2, 1, 3]"}}) {
      std::string text = gMeshSavedBeforeIndices;
      text.replace(text.find(from), from.size(), to);
      std::istringstream in(text);
      cereal::JSONInputArchive archive(in);
      TriMesh<float> bad;
      CHECK_THROWS_AS(archive(cereal::make_nvp("mesh", bad)), std::out_of_range);
    }
  }

  TEST_CASE("TexTriMesh copies its textures")
  {
    TexTriMesh<float> mesh(createTriMeshCube(1.0));
    REQUIRE(mesh.generateTextureMap(16));
    REQUIRE(mesh.numTextures() == 1);
    CHECK(mesh.haveTextureCoord());
    CHECK(mesh.texFilenames() == std::vector<std::string> {"texture.png"});
    CHECK(mesh.textures()[0][3][4] == PixelRGB8(196, 196, 196));

    TexTriMesh<float> copy(mesh);
    copy.textures()[0][3][4] = PixelRGB8(1, 2, 3);
    TexTriMesh<float> assigned;
    assigned = mesh;
    assigned.textures()[0][3][4] = PixelRGB8(4, 5, 6);
    CHECK(mesh.textures()[0][3][4] == PixelRGB8(196, 196, 196));
    CHECK(copy.faceIndices() == mesh.faceIndices());

    auto loaded = roundTrip<cereal::BinaryOutputArchive, cereal::BinaryInputArchive>(mesh);
    CHECK(sameMesh(loaded, mesh));
    REQUIRE(loaded.numTextures() == 1);
    CHECK(loaded.textures()[0].range() == mesh.textures()[0].range());
  }

}// namespace Ravl2
