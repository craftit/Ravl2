// Triangle meshes: TriMesh, TexTriMesh and the mesh shapes.

#include <algorithm>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cereal/archives/binary.hpp>
#include <cereal/archives/json.hpp>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/IO/Cereal.hh"
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/3D/TexTriMesh.hh"
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/3D/MeshIO.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"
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

  namespace
  {
    //! A fresh directory for a test's files.
    std::filesystem::path meshTestDir(const std::string &name)
    {
      auto dir = std::filesystem::temp_directory_path() / "ravl2_mesh_test" / name;
      std::filesystem::remove_all(dir);
      std::filesystem::create_directories(dir);
      return dir;
    }

    void writeText(const std::filesystem::path &file, const std::string &text)
    {
      std::ofstream out(file, std::ios::binary);
      out << text;
    }

    std::string readText(const std::filesystem::path &file)
    {
      // (Not istreambuf_iterator: GCC 13 gives a false -Wnull-dereference inside it, failing -Werror builds.)
      std::ifstream in(file, std::ios::binary);
      std::ostringstream buffer;
      buffer << in.rdbuf();
      return buffer.str();
    }

    //! A cube with two small textures, half its faces on each, and its own colours.
    TexTriMesh<float> texturedCube()
    {
      TexTriMesh<float> mesh(createTriMeshCube(2.0, toPoint<float>(0.5f, -1, 3)));
      std::vector<Array<PixelRGB8, 2>> textures;
      for(uint8_t t = 0; t < 2; t++) {
        Array<PixelRGB8, 2> image({6, 8});
        for(int r = 0; r < 6; r++)
          for(int c = 0; c < 8; c++)
            image[r][c] = PixelRGB8(uint8_t(r * 40), uint8_t(c * 30), uint8_t(100 + t));
        textures.push_back(image);
      }
      mesh.textures() = textures;
      mesh.texFilenames() = {"cube_a.png", "cube_b.png"};
      for(size_t f = 6; f < mesh.faces().size(); f++)
        mesh.faces()[f].setTextureId(1);
      return mesh;
    }

    //! Do two meshes have the same vertices, faces and texture coordinates (to a tolerance)?
    bool sameGeometry(const TriMesh<float> &a, const TriMesh<float> &b, float texTolerance)
    {
      if(a.vertices().size() != b.vertices().size() || a.faceIndices() != b.faceIndices() || a.haveTextureCoord() != b.haveTextureCoord())
        return false;
      for(size_t i = 0; i < a.vertices().size(); i++) {
        if(a.vertices()[i].position() != b.vertices()[i].position())
          return false;
        if((a.vertices()[i].normal() - b.vertices()[i].normal()).norm() > 1e-6f)
          return false;
      }
      for(size_t i = 0; i < a.faces().size(); i++) {
        if(a.faces()[i].textureId() != b.faces()[i].textureId())
          return false;
        if((a.faces()[i].faceNormal() - b.faces()[i].faceNormal()).norm() > 1e-6f)
          return false;
        for(unsigned k = 0; k < 3; k++) {
          if((a.faces()[i].textureCoord(k) - b.faces()[i].textureCoord(k)).norm() > texTolerance)
            return false;
        }
      }
      return true;
    }

    bool sameImage(const Array<PixelRGB8, 2> &a, const Array<PixelRGB8, 2> &b)
    {
      if(a.range() != b.range())
        return false;
      for(int r : a.range(0))
        for(int c : a.range(1))
          if(a[r][c] != b[r][c])
            return false;
      return true;
    }
  }// namespace

  TEST_CASE("OBJ files round trip")
  {
    const auto dir = meshTestDir("obj_round_trip");
    const TexTriMesh<float> cube = texturedCube();
    writeObj(dir / "cube.obj", cube);
    CHECK(std::filesystem::exists(dir / "cube.mtl"));
    const TexTriMesh<float> back = readObj(dir / "cube.obj");
    CHECK(sameGeometry(cube, back, 0.0f));
    CHECK(back.texFilenames() == cube.texFilenames());
    REQUIRE(back.numTextures() == 2);
    CHECK(sameImage(back.textures()[0], cube.textures()[0]));
    CHECK(sameImage(back.textures()[1], cube.textures()[1]));

    // Without textures: positions, normals and faces only.
    const TriMesh<float> sphere = createTriMeshSphere(5, 7, 1.5f);
    TriMesh<float> plain(sphere);
    plain.setTextureCoord(false);
    for(auto &face : plain.faces())
      for(unsigned k = 0; k < 3; k++)
        face.setTextureCoord(k, Point<float, 2>::Zero());
    writeObj(dir / "sphere.obj", plain);
    const auto plainBack = readObj(dir / "sphere.obj", false);
    CHECK(sameGeometry(plain, plainBack, 0.0f));
    CHECK(plainBack.numTextures() == 0);
    CHECK(readText(dir / "sphere.obj").find("vt") == std::string::npos);
  }

  TEST_CASE("The OBJ reader handles the format's variants and refuses bad files")
  {
    const auto dir = meshTestDir("obj_variants");
    writeText(dir / "m.mtl", "newmtl red\r\nKd 1 0 0\r\nnewmtl tex\r\nKd 0 0 1\r\nmap_Kd -s 1 1 1 skin.png\r\n");
    // A quad with relative indices and texture coordinates, then a triangle reusing a position with another
    // normal, in Windows line endings, with groups, smoothing and comments to ignore.
    writeText(dir / "m.obj", "# test\r\nmtllib m.mtl\r\no thing\r\ng part\r\ns 1\r\n"
                             "v 0 0 0\r\nv 1 0 0\r\nv 1 1 0\r\nv 0 1 0 0.5 0.5 0.5\r\n"
                             "vt 0 0\r\nvt 1 0\r\nvt 1 1\r\nvt 0 1\r\n"
                             "vn 0 0 1\r\nvn 0 0 -1\r\n"
                             "usemtl tex\r\nf -4/-4/1 -3/-3/1 -2/-2/1 -1/-1/1\r\n"
                             "usemtl red\r\nf 1//2 4//2 3//2\r\n"
                             "usemtl unknown\r\nf 1//1 2//1 4//1\r\n");
    const auto mesh = readObj(dir / "m.obj");
    REQUIRE(mesh.faces().size() == 4);
    CHECK(mesh.vertices().size() == 7);// four positions, three more for the -z normal
    CHECK(mesh.faceIndices() == std::vector<unsigned> {0, 1, 2, 0, 2, 3, 4, 5, 6, 0, 1, 3});
    CHECK(mesh.vertices()[0].normal() == toVector<float>(0, 0, 1));
    CHECK(mesh.vertices()[4].normal() == toVector<float>(0, 0, -1));
    CHECK(mesh.vertices()[4].position() == toPoint<float>(0, 0, 0));
    CHECK(mesh.haveTextureCoord());
    // vt (1, 1) is the top right of the image: row 0, column 1.
    CHECK(mesh.faces()[0].textureCoord(2) == toPoint<float>(0, 1));
    CHECK(mesh.faces()[0].textureCoord(0) == toPoint<float>(1, 0));
    CHECK(mesh.texFilenames() == std::vector<std::string> {"skin.png"});
    REQUIRE(mesh.numTextures() == 1);
    CHECK(mesh.textures()[0].range().empty());// skin.png isn't there: left empty, with a warning
    CHECK(mesh.faces()[0].colour() == PixelRGB8(0, 0, 255));
    CHECK(mesh.faces()[2].colour() == PixelRGB8(255, 0, 0));
    CHECK(mesh.faces()[3].colour() == PixelRGB8(196, 196, 196));
    CHECK(mesh.faces()[2].faceNormal()[2] < 0);

    // A texture named in an MTL file in a subdirectory is relative to that file.
    std::filesystem::create_directories(dir / "sub");
    writeText(dir / "sub" / "s.mtl", "newmtl a\nmap_Kd ../maps/t.png\n");
    writeText(dir / "s.obj", "mtllib sub/s.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl a\nf 1 2 3\n");
    CHECK(readObj(dir / "s.obj", false).texFilenames() == std::vector<std::string> {"maps/t.png"});

    // Without normals, they are computed.
    writeText(dir / "n.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    CHECK((readObj(dir / "n.obj").vertices()[0].normal() - toVector<float>(0, 0, 1)).norm() < 1e-6f);

    for(const std::string body : {"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 0 1 2\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 4\n",
                                  "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 -4\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2\n",
                                  "v 0 0\n", "v 0 0 x\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1/1 2/1 3/1\n"}) {
      writeText(dir / "bad.obj", body);
      CHECK_THROWS_AS(readObj(dir / "bad.obj"), std::runtime_error);
    }
    CHECK_THROWS_AS(readObj(dir / "missing.obj"), std::runtime_error);
  }

  TEST_CASE("PLY files round trip in ASCII and binary")
  {
    const auto dir = meshTestDir("ply_round_trip");
    const TexTriMesh<float> cube = texturedCube();
    for(bool ascii : {false, true}) {
      const auto file = dir / (ascii ? "cube_ascii.ply" : "cube.ply");
      writePly(file, cube, ascii);
      const auto text = readText(file);
      CHECK(text.find(ascii ? "format ascii 1.0" : "format binary_little_endian 1.0") != std::string::npos);
      CHECK(text.find("comment TextureFile cube_b.png") != std::string::npos);
      const auto back = readPly(file);
      // PLY texture coordinates are float (u, v), so (row, col) = (1 - v, u) may move by a rounding step.
      CHECK(sameGeometry(cube, back, 1e-7f));
      CHECK(back.texFilenames() == cube.texFilenames());
      REQUIRE(back.numTextures() == 2);
      CHECK(sameImage(back.textures()[1], cube.textures()[1]));
    }
    // A plain mesh has no texture or texnumber properties.
    TriMesh<float> plain = createTriMeshSphere(4, 5, 1.0f);
    plain.setTextureCoord(false);
    for(auto &face : plain.faces())
      for(unsigned k = 0; k < 3; k++)
        face.setTextureCoord(k, Point<float, 2>::Zero());
    writePly(dir / "plain.ply", plain);
    CHECK(readText(dir / "plain.ply").find("texcoord") == std::string::npos);
    CHECK(sameGeometry(plain, readPly(dir / "plain.ply", false), 0.0f));
  }

  TEST_CASE("The PLY reader reads BOP and other layouts and refuses bad files")
  {
    const auto dir = meshTestDir("ply_layouts");
    // BOP's layout: normals and texture coordinates per vertex, a TextureFile comment, a quad, extra properties.
    writeText(dir / "bop.ply", "ply\r\nformat ascii 1.0\r\ncomment TextureFile obj 1.png\r\nobj_info made by hand\r\n"
                               "element vertex 4\r\nproperty float x\r\nproperty float y\r\nproperty float z\r\n"
                               "property float nx\r\nproperty float ny\r\nproperty float nz\r\n"
                               "property uchar red\r\nproperty float texture_u\r\nproperty float texture_v\r\n"
                               "element face 1\r\nproperty list uchar int vertex_indices\r\n"
                               "element edge 1\r\nproperty int vertex1\r\nproperty int vertex2\r\nend_header\r\n"
                               "0 0 0 0 0 2 9 0 0\r\n1 0 0 0 0 2 9 1 0\r\n1 1 0 0 0 2 9 1 1\r\n0 1 0 0 0 2 9 0 1\r\n"
                               "4 0 1 2 3\r\n0 1\r\n");
    const auto bop = readPly(dir / "bop.ply");
    CHECK(bop.faceIndices() == std::vector<unsigned> {0, 1, 2, 0, 2, 3});
    CHECK(bop.vertices()[2].normal() == toVector<float>(0, 0, 1));
    CHECK(bop.haveTextureCoord());
    CHECK(bop.faces()[0].textureCoord(2) == toPoint<float>(0, 1));
    CHECK(bop.faces()[1].textureCoord(2) == toPoint<float>(0, 0));
    CHECK(bop.texFilenames() == std::vector<std::string> {"obj 1.png"});

    // Binary big endian, short indices in a uint list, double positions, no normals (so computed).
    std::string big = "ply\nformat binary_big_endian 1.0\nelement vertex 3\nproperty double x\nproperty double y\nproperty double z\n"
                      "element face 1\nproperty list uint short vertex_index\nend_header\n";
    auto putBig = [&big](auto value) {
      std::array<char, sizeof(value)> bytes {};
      std::memcpy(bytes.data(), &value, sizeof(value));
      if constexpr(std::endian::native == std::endian::little)
        std::reverse(bytes.begin(), bytes.end());
      big.append(bytes.data(), bytes.size());
    };
    for(double v : {0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0})
      putBig(v);
    putBig(uint32_t(3));
    for(int16_t i : {int16_t(0), int16_t(1), int16_t(2)})
      putBig(i);
    writeText(dir / "big.ply", big);
    const auto bigMesh = readPly(dir / "big.ply");
    CHECK(bigMesh.vertices()[1].position() == toPoint<float>(1, 0, 0));
    CHECK(bigMesh.faceIndices() == std::vector<unsigned> {0, 1, 2});
    CHECK((bigMesh.vertices()[0].normal() - toVector<float>(0, 0, 1)).norm() < 1e-6f);
    CHECK(!bigMesh.haveTextureCoord());

    // Truncated data, an index that isn't a vertex, and broken headers are refused.
    writeText(dir / "short.ply", big.substr(0, big.size() - 1));
    CHECK_THROWS_AS(readPly(dir / "short.ply"), std::runtime_error);
    const std::string header = "ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\n"
                               "element face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n1 0 0\n0 1 0\n";
    for(const std::string &text : {header + "3 0 1 3\n", header + "3 0 1 -1\n", header + "3 0 1\n", std::string("ply\nformat ascii 2.0\nend_header\n"),
                                  std::string("ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nend_header\n0\n"),
                                  std::string("PLY\n"), std::string("ply\nformat ascii 1.0\nelement vertex 1\n")}) {
      writeText(dir / "bad.ply", text);
      CHECK_THROWS_AS(readPly(dir / "bad.ply"), std::runtime_error);
    }
  }

  TEST_CASE("Meshes load and save through RavlIO")
  {
    initMeshIO();
    const auto dir = meshTestDir("ravl_io");
    const TexTriMesh<float> cube = texturedCube();
    for(const char *name : {"cube.obj", "cube.ply"}) {
      const auto file = (dir / name).string();
      REQUIRE(ioSave(file, cube));
      TexTriMesh<float> tex;
      REQUIRE(ioLoad(tex, file));
      CHECK(sameGeometry(cube, tex, 1e-7f));
      CHECK(tex.numTextures() == 2);
      TriMesh<float> mesh;
      REQUIRE(ioLoad(mesh, file));
      CHECK(sameGeometry(cube, mesh, 1e-7f));
    }
    const TriMesh<float> plain = createTriMeshCube(1.0f);
    REQUIRE(ioSave((dir / "plain.ply").string(), plain, nlohmann::json {{"plyFormat", "ascii"}}));
    CHECK(readText(dir / "plain.ply").find("format ascii 1.0") != std::string::npos);
    TriMesh<float> loaded;
    CHECK(ioLoad(loaded, (dir / "plain.ply").string()));
    CHECK(loaded.faces().size() == 12);
    CHECK(!ioLoad(loaded, (dir / "missing.ply").string()));
    writeText(dir / "notply.ply", "solid ascii\n");
    CHECK(!ioLoad(loaded, (dir / "notply.ply").string()));
  }

}// namespace Ravl2
