//! Reading and writing triangle meshes: OBJ (with MTL) and PLY. See MeshIO.hh.

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "Ravl2/3D/MeshIO.hh"
#include "Ravl2/IO/InputFormat.hh"
#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/StreamInput.hh"
#include "Ravl2/IO/StreamOutput.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"

namespace Ravl2
{
  namespace
  {
    // ---------------------------------------------------------------- Shared

    //! Whitespace separated words of a line.
    std::vector<std::string_view> splitWords(std::string_view line)
    {
      std::vector<std::string_view> ret;
      size_t at = 0;
      while(at < line.size()) {
        while(at < line.size() && std::isspace(static_cast<unsigned char>(line[at])))
          at++;
        const size_t start = at;
        while(at < line.size() && !std::isspace(static_cast<unsigned char>(line[at])))
          at++;
        if(at > start)
          ret.push_back(line.substr(start, at - start));
      }
      return ret;
    }

    //! Parse a whole word as a number.
    template <typename NumberT>
    bool parseNumber(std::string_view word, NumberT &value)
    {
      if(!word.empty() && word.front() == '+')
        word.remove_prefix(1);
      const auto *end = word.data() + word.size();
      auto [ptr, ec] = std::from_chars(word.data(), end, value);
      return ec == std::errc() && ptr == end;
    }

    //! The line without a trailing carriage return (files written on Windows).
    void stripCr(std::string &line)
    {
      if(!line.empty() && line.back() == '\r')
        line.pop_back();
    }

    //! Texture coordinates: files hold (u, v), v up from the bottom; a Tri holds (row, col) = (1 - v, u).
    //! Done in double, so 1 - (1 - row) gives row back exactly.
    Point<float, 2> texFromUv(double u, double v)
    {
      return toPoint<float>(float(1.0 - v), float(u));
    }

    std::array<double, 2> uvFromTex(const Point<float, 2> &tex)
    {
      return {double(tex[1]), 1.0 - double(tex[0])};
    }

    //! Load the named textures, relative to dir. One that can't be loaded is left empty, with a warning.
    std::vector<Array<PixelRGB8, 2>> loadTextures(const std::filesystem::path &dir, const std::vector<std::string> &names)
    {
      std::vector<Array<PixelRGB8, 2>> ret;
      ret.reserve(names.size());
      for(const auto &name : names) {
        Array<PixelRGB8, 2> image;
        const auto file = (dir / name).string();
        if(!ioLoad(image, file)) {
          SPDLOG_WARN("Mesh texture '{}' couldn't be loaded; it is left empty.", file);
          image = Array<PixelRGB8, 2>();
        }
        ret.push_back(image);
      }
      return ret;
    }

    //! The file name to save texture n under: its own, or <stem>_<n>.png.
    std::string textureName(const TexTriMesh<float> &mesh, size_t n, const std::filesystem::path &meshFile)
    {
      if(n < mesh.texFilenames().size() && !mesh.texFilenames()[n].empty())
        return mesh.texFilenames()[n];
      return fmt::format("{}_{}.png", meshFile.stem().string(), n);
    }

    //! The number of textures a mesh names or holds.
    size_t textureCount(const TexTriMesh<float> &mesh)
    {
      return std::max(mesh.numTextures(), mesh.texFilenames().size());
    }

    //! Save a textured mesh's images beside the mesh file.
    void saveTextures(const TexTriMesh<float> &mesh, const std::filesystem::path &meshFile)
    {
      const auto dir = meshFile.parent_path();
      for(size_t i = 0; i < mesh.numTextures(); i++) {
        const auto &image = mesh.textures()[i];
        if(image.range().empty())
          continue;
        const auto file = (dir / textureName(mesh, i, meshFile)).string();
        if(!ioSave(file, image))
          throw std::runtime_error(fmt::format("Can't save mesh texture '{}'", file));
      }
    }

    //! Normals from the file are kept (made unit length); otherwise they are computed. Face normals are
    //! always computed.
    void finishNormals(TriMesh<float> &mesh, bool haveNormals)
    {
      if(haveNormals) {
        for(auto &v : mesh.vertices())
          v.makeUnitNormal();
        mesh.updateFaceNormals();
      } else {
        mesh.updateVertexNormals();
      }
    }

    bool hasNormals(const TriMesh<float> &mesh)
    {
      return std::any_of(mesh.vertices().begin(), mesh.vertices().end(), [](const Vertex<float> &v) { return v.normal() != Vector<float, 3>::Zero(); });
    }

    // ---------------------------------------------------------------- OBJ

    struct ObjMaterial {
      std::optional<PixelRGB8> mColour;
      int mTexture = -1;
    };

    //! One corner of a face: 0-based position, texture coordinate and normal indices (-1 for none).
    struct ObjCorner {
      int64_t mV = -1;
      int64_t mT = -1;
      int64_t mN = -1;
    };

    struct ObjFace {
      std::array<ObjCorner, 3> mCorners;
      const ObjMaterial *mMaterial = nullptr;
    };

    std::runtime_error objError(const std::filesystem::path &file, size_t lineNo, std::string_view msg)
    {
      return std::runtime_error(fmt::format("OBJ '{}' line {}: {}", file.string(), lineNo, msg));
    }

    //! Read an MTL file's materials; their textures are added to textureNames.
    void readMtl(const std::filesystem::path &objDir, const std::filesystem::path &file, std::map<std::string, ObjMaterial, std::less<>> &materials,
                 std::vector<std::string> &textureNames)
    {
      const auto relativeDir = file.parent_path().lexically_relative(objDir);
      std::ifstream in(file);
      if(!in) {
        SPDLOG_WARN("OBJ material library '{}' couldn't be opened; its materials are ignored.", file.string());
        return;
      }
      std::string line;
      ObjMaterial *current = nullptr;
      size_t lineNo = 0;
      while(std::getline(in, line)) {
        lineNo++;
        stripCr(line);
        const auto words = splitWords(line);
        if(words.empty() || words[0].front() == '#')
          continue;
        if(words[0] == "newmtl" && words.size() >= 2) {
          current = &materials[std::string(words[1])];
        } else if(current && words[0] == "Kd" && words.size() >= 4) {
          PixelRGB8 colour;
          for(unsigned i = 0; i < 3; i++) {
            float c = 0;
            if(!parseNumber(words[i + 1], c))
              throw std::runtime_error(fmt::format("MTL '{}' line {}: bad colour", file.string(), lineNo));
            colour[i] = uint8_t(std::lround(std::clamp(c, 0.0f, 1.0f) * 255.0f));
          }
          current->mColour = colour;
        } else if(current && words[0] == "map_Kd" && words.size() >= 2) {
          // Options (-s, -o, -bm ...) come first; the file name is last, relative to the MTL file. Names are
          // kept relative to the OBJ file.
          const std::string name = (relativeDir / std::string(words.back())).lexically_normal().generic_string();
          auto at = std::find(textureNames.begin(), textureNames.end(), name);
          if(at == textureNames.end()) {
            textureNames.push_back(name);
            at = textureNames.end() - 1;
          }
          current->mTexture = int(at - textureNames.begin());
        }
      }
    }

    //! Resolve an OBJ index (1-based, or negative counting back from the last defined) to 0-based.
    int64_t objIndex(std::string_view word, size_t count, const std::filesystem::path &file, size_t lineNo)
    {
      int64_t index = 0;
      if(!parseNumber(word, index) || index == 0)
        throw objError(file, lineNo, fmt::format("bad index '{}'", word));
      const int64_t resolved = index > 0 ? index - 1 : int64_t(count) + index;
      if(resolved < 0 || resolved >= int64_t(count))
        throw objError(file, lineNo, fmt::format("index {} refers to an element not yet defined", index));
      return resolved;
    }

    void writeObjFile(const std::filesystem::path &filename, const TriMesh<float> &mesh, const TexTriMesh<float> *texMesh)
    {
      std::ofstream out(filename);
      if(!out)
        throw std::runtime_error(fmt::format("Can't open '{}' to write", filename.string()));
      const size_t numMaterials = texMesh ? textureCount(*texMesh) : 0;
      out << "# Written by RAVL2\n";
      if(numMaterials > 0) {
        auto mtlFile = filename;
        mtlFile.replace_extension(".mtl");
        out << "mtllib " << mtlFile.filename().string() << '\n';
        std::ofstream mtl(mtlFile);
        if(!mtl)
          throw std::runtime_error(fmt::format("Can't open '{}' to write", mtlFile.string()));
        mtl << "# Written by RAVL2\n";
        for(size_t i = 0; i < numMaterials; i++) {
          mtl << fmt::format("newmtl material_{}\nKd 1 1 1\nmap_Kd {}\n", i, textureName(*texMesh, i, filename));
        }
        if(!mtl)
          throw std::runtime_error(fmt::format("Failed writing '{}'", mtlFile.string()));
        saveTextures(*texMesh, filename);
      }

      for(const auto &v : mesh.vertices()) {
        out << fmt::format("v {} {} {}\n", v.position()[0], v.position()[1], v.position()[2]);
      }
      const bool normals = hasNormals(mesh);
      if(normals) {
        for(const auto &v : mesh.vertices()) {
          out << fmt::format("vn {} {} {}\n", v.normal()[0], v.normal()[1], v.normal()[2]);
        }
      }

      // Distinct texture coordinates, numbered in the order faces use them.
      const bool texture = mesh.haveTextureCoord();
      std::vector<std::array<unsigned, 3>> faceTex;
      if(texture) {
        std::map<std::array<double, 2>, unsigned> uvIndex;
        faceTex.reserve(mesh.faces().size());
        for(const auto &face : mesh.faces()) {
          std::array<unsigned, 3> ids {};
          for(unsigned i = 0; i < 3; i++) {
            const auto uv = uvFromTex(face.textureCoord(i));
            auto [it, added] = uvIndex.try_emplace(uv, unsigned(uvIndex.size()));
            if(added)
              out << fmt::format("vt {} {}\n", uv[0], uv[1]);
            ids[i] = it->second;
          }
          faceTex.push_back(ids);
        }
      }

      int material = -1;
      for(size_t f = 0; f < mesh.faces().size(); f++) {
        const auto &face = mesh.faces()[f];
        if(numMaterials > 0 && int(face.textureId()) != material) {
          material = int(face.textureId());
          out << "usemtl material_" << material << '\n';
        }
        out << 'f';
        for(unsigned i = 0; i < 3; i++) {
          const unsigned v = face.vertexIndex(i) + 1;
          if(texture && normals)
            out << fmt::format(" {}/{}/{}", v, faceTex[f][i] + 1, v);
          else if(texture)
            out << fmt::format(" {}/{}", v, faceTex[f][i] + 1);
          else if(normals)
            out << fmt::format(" {}//{}", v, v);
          else
            out << ' ' << v;
        }
        out << '\n';
      }
      out.flush();
      if(!out)
        throw std::runtime_error(fmt::format("Failed writing '{}'", filename.string()));
    }

    // ---------------------------------------------------------------- PLY

    enum class PlyType { Int8, UInt8, Int16, UInt16, Int32, UInt32, Float32, Float64 };

    std::optional<PlyType> plyType(std::string_view name)
    {
      static const std::array<std::pair<std::string_view, PlyType>, 16> names {{
        {"char", PlyType::Int8},     {"int8", PlyType::Int8},      {"uchar", PlyType::UInt8},   {"uint8", PlyType::UInt8},
        {"short", PlyType::Int16},   {"int16", PlyType::Int16},    {"ushort", PlyType::UInt16}, {"uint16", PlyType::UInt16},
        {"int", PlyType::Int32},     {"int32", PlyType::Int32},    {"uint", PlyType::UInt32},   {"uint32", PlyType::UInt32},
        {"float", PlyType::Float32}, {"float32", PlyType::Float32}, {"double", PlyType::Float64}, {"float64", PlyType::Float64},
      }};
      for(const auto &[n, t] : names) {
        if(n == name)
          return t;
      }
      return std::nullopt;
    }

    size_t plySize(PlyType type)
    {
      switch(type) {
        case PlyType::Int8:
        case PlyType::UInt8: return 1;
        case PlyType::Int16:
        case PlyType::UInt16: return 2;
        case PlyType::Int32:
        case PlyType::UInt32:
        case PlyType::Float32: return 4;
        case PlyType::Float64: return 8;
      }
      return 0;
    }

    struct PlyProperty {
      std::string mName;
      PlyType mType = PlyType::Float32;
      bool mIsList = false;
      PlyType mCountType = PlyType::UInt8;
    };

    struct PlyElement {
      std::string mName;
      size_t mCount = 0;
      std::vector<PlyProperty> mProperties;
    };

    enum class PlyFormat { Ascii, BinaryLittle, BinaryBig };

    //! Reads PLY values as doubles, from ASCII or binary of either byte order.
    class PlyValueReader
    {
    public:
      PlyValueReader(std::istream &in, PlyFormat format, const std::filesystem::path &file)
          : mIn(in), mFormat(format), mFile(file)
      {}

      double read(PlyType type)
      {
        if(mFormat == PlyFormat::Ascii) {
          if(!(mIn >> mWord))
            throw truncated();
          double value = 0;
          if(!parseNumber(std::string_view(mWord), value))
            throw std::runtime_error(fmt::format("PLY '{}': bad number '{}'", mFile.string(), mWord));
          return value;
        }
        std::array<unsigned char, 8> bytes {};
        const size_t n = plySize(type);
        if(!mIn.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(n)))
          throw truncated();
        const bool fileLittle = mFormat == PlyFormat::BinaryLittle;
        if(fileLittle != (std::endian::native == std::endian::little))
          std::reverse(bytes.begin(), bytes.begin() + std::ptrdiff_t(n));
        switch(type) {
          case PlyType::Int8: return double(std::bit_cast<int8_t>(bytes[0]));
          case PlyType::UInt8: return double(bytes[0]);
          case PlyType::Int16: return double(as<int16_t>(bytes));
          case PlyType::UInt16: return double(as<uint16_t>(bytes));
          case PlyType::Int32: return double(as<int32_t>(bytes));
          case PlyType::UInt32: return double(as<uint32_t>(bytes));
          case PlyType::Float32: return double(as<float>(bytes));
          case PlyType::Float64: return as<double>(bytes);
        }
        return 0;
      }

    private:
      template <typename T>
      static T as(const std::array<unsigned char, 8> &bytes)
      {
        T value;
        std::memcpy(&value, bytes.data(), sizeof(T));
        return value;
      }

      [[nodiscard]] std::runtime_error truncated() const
      {
        return std::runtime_error(fmt::format("PLY '{}': the data ends early", mFile.string()));
      }

      std::istream &mIn;
      PlyFormat mFormat;
      const std::filesystem::path &mFile;
      std::string mWord;
    };

    //! Write PLY values: ASCII, or binary little endian.
    class PlyValueWriter
    {
    public:
      PlyValueWriter(std::ostream &out, bool ascii)
          : mOut(out), mAscii(ascii)
      {}

      void writeFloat(float value)
      {
        if(mAscii) {
          separate();
          mOut << fmt::format("{}", value);
        } else {
          writeLittle(std::bit_cast<uint32_t>(value));
        }
      }

      void writeInt(int32_t value)
      {
        if(mAscii) {
          separate();
          mOut << value;
        } else {
          writeLittle(std::bit_cast<uint32_t>(value));
        }
      }

      void writeUChar(uint8_t value)
      {
        if(mAscii) {
          separate();
          mOut << unsigned(value);
        } else {
          mOut.put(char(value));
        }
      }

      void endItem()
      {
        if(mAscii) {
          mOut << '\n';
          mFirst = true;
        }
      }

    private:
      void separate()
      {
        if(!mFirst)
          mOut << ' ';
        mFirst = false;
      }

      void writeLittle(uint32_t bits)
      {
        std::array<char, 4> bytes {};
        for(unsigned i = 0; i < 4; i++)
          bytes[i] = char((bits >> (8 * i)) & 0xffu);
        mOut.write(bytes.data(), 4);
      }

      std::ostream &mOut;
      bool mAscii;
      bool mFirst = true;
    };

    void writePlyFile(const std::filesystem::path &filename, const TriMesh<float> &mesh, const TexTriMesh<float> *texMesh, bool ascii)
    {
      if(mesh.vertices().size() > size_t(std::numeric_limits<int32_t>::max()))
        throw std::runtime_error("PLY: too many vertices for int indices");
      std::ofstream out(filename, std::ios::binary);
      if(!out)
        throw std::runtime_error(fmt::format("Can't open '{}' to write", filename.string()));
      const bool normals = hasNormals(mesh);
      const bool texture = mesh.haveTextureCoord();
      const bool texNumber = std::any_of(mesh.faces().begin(), mesh.faces().end(), [](const Tri<float> &f) { return f.textureId() != 0; });

      out << "ply\n" << (ascii ? "format ascii 1.0\n" : "format binary_little_endian 1.0\n") << "comment Written by RAVL2\n";
      if(texMesh) {
        for(size_t i = 0; i < textureCount(*texMesh); i++)
          out << "comment TextureFile " << textureName(*texMesh, i, filename) << '\n';
      }
      out << "element vertex " << mesh.vertices().size() << "\nproperty float x\nproperty float y\nproperty float z\n";
      if(normals)
        out << "property float nx\nproperty float ny\nproperty float nz\n";
      out << "element face " << mesh.faces().size() << "\nproperty list uchar int vertex_indices\n";
      if(texture)
        out << "property list uchar float texcoord\n";
      if(texNumber)
        out << "property int texnumber\n";
      out << "end_header\n";

      PlyValueWriter w(out, ascii);
      for(const auto &v : mesh.vertices()) {
        for(unsigned i = 0; i < 3; i++)
          w.writeFloat(v.position()[i]);
        if(normals) {
          for(unsigned i = 0; i < 3; i++)
            w.writeFloat(v.normal()[i]);
        }
        w.endItem();
      }
      for(const auto &face : mesh.faces()) {
        w.writeUChar(3);
        for(unsigned i = 0; i < 3; i++)
          w.writeInt(int32_t(face.vertexIndex(i)));
        if(texture) {
          w.writeUChar(6);
          for(unsigned i = 0; i < 3; i++) {
            const auto uv = uvFromTex(face.textureCoord(i));
            w.writeFloat(float(uv[0]));
            w.writeFloat(float(uv[1]));
          }
        }
        if(texNumber)
          w.writeInt(int32_t(face.textureId()));
        w.endItem();
      }
      out.flush();
      if(!out)
        throw std::runtime_error(fmt::format("Failed writing '{}'", filename.string()));
      if(texMesh)
        saveTextures(*texMesh, filename);
    }

    // ---------------------------------------------------------------- RavlIO

    using MeshReader = TexTriMesh<float> (*)(const std::filesystem::path &, bool);

    std::optional<StreamInputPlan> meshInputPlan(const ProbeInputContext &ctx, MeshReader reader, std::string_view formatName)
    {
      const std::string filename = ctx.mFilename;
      const std::string name(formatName);
      if(ctx.mTargetType == typeid(TexTriMesh<float>)) {
        auto strm = std::make_shared<StreamInputCall<TexTriMesh<float>>>([filename, reader, name](std::streampos &pos) -> std::optional<TexTriMesh<float>> {
          if(pos != 0)
            return std::nullopt;
          try {
            auto mesh = reader(filename, true);
            pos = 1;
            return mesh;
          } catch(const std::exception &e) {
            SPDLOG_WARN("{}: {}", name, e.what());
            return std::nullopt;
          }
        });
        return StreamInputPlan {strm, {}, 1.0f};
      }
      if(ctx.mTargetType == typeid(TriMesh<float>)) {
        auto strm = std::make_shared<StreamInputCall<TriMesh<float>>>([filename, reader, name](std::streampos &pos) -> std::optional<TriMesh<float>> {
          if(pos != 0)
            return std::nullopt;
          try {
            TriMesh<float> mesh(static_cast<TriMesh<float> &&>(reader(filename, false)));
            pos = 1;
            return mesh;
          } catch(const std::exception &e) {
            SPDLOG_WARN("{}: {}", name, e.what());
            return std::nullopt;
          }
        });
        return StreamInputPlan {strm, {}, 1.0f};
      }
      return std::nullopt;
    }

    template <typename WriteT>
    std::optional<StreamOutputPlan> meshOutputPlan(const ProbeOutputContext &ctx, WriteT write)
    {
      const std::filesystem::path filename = ctx.mFilename;
      if(ctx.mSourceType == typeid(TexTriMesh<float>)) {
        auto strm = std::make_shared<StreamOutputCall<TexTriMesh<float>>>([filename, write](const TexTriMesh<float> &mesh, std::streampos pos) -> std::streampos {
          if(pos != 0)
            throw std::runtime_error("A mesh file holds one mesh.");
          write(filename, mesh);
          return 0;
        });
        return StreamOutputPlan {strm, {}, 1.0f};
      }
      if(ctx.mSourceType == typeid(TriMesh<float>)) {
        auto strm = std::make_shared<StreamOutputCall<TriMesh<float>>>([filename, write](const TriMesh<float> &mesh, std::streampos pos) -> std::streampos {
          if(pos != 0)
            throw std::runtime_error("A mesh file holds one mesh.");
          write(filename, mesh);
          return 0;
        });
        return StreamOutputPlan {strm, {}, 1.0f};
      }
      return std::nullopt;
    }

    bool plyAsciiHint(const nlohmann::json &hint)
    {
      return hint.contains("plyFormat") && hint["plyFormat"].is_string() && hint["plyFormat"].get<std::string>() == "ascii";
    }

    bool registerMeshFormats()
    {
      static const bool done = [] {
        inputFormatMap().add(std::make_shared<InputFormatCall>("OBJ", "obj", "file", 0, [](const ProbeInputContext &ctx) { return meshInputPlan(ctx, &readObj, "OBJ"); }));
        inputFormatMap().add(std::make_shared<InputFormatCall>("PLY", "ply", "file", 0, [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan> {
          if(!ctx.mData.empty() && (ctx.mData.size() < 3 || std::memcmp(ctx.mData.data(), "ply", 3) != 0))
            return std::nullopt;
          return meshInputPlan(ctx, &readPly, "PLY");
        }));
        outputFormatMap().add(std::make_shared<OutputFormatCall>("OBJ", "obj", "file", 0, [](const ProbeOutputContext &ctx) {
          return meshOutputPlan(ctx, [](const std::filesystem::path &file, const auto &mesh) { writeObj(file, mesh); });
        }));
        outputFormatMap().add(std::make_shared<OutputFormatCall>("PLY", "ply", "file", 0, [](const ProbeOutputContext &ctx) {
          const bool ascii = plyAsciiHint(ctx.mFormatHint);
          return meshOutputPlan(ctx, [ascii](const std::filesystem::path &file, const auto &mesh) { writePly(file, mesh, ascii); });
        }));
        return true;
      }();
      return done;
    }

    [[maybe_unused]] bool g_regMeshFormats = registerMeshFormats();
  }// namespace

  // ---------------------------------------------------------------- OBJ

  TexTriMesh<float> readObj(const std::filesystem::path &filename, bool loadTextureImages)
  {
    std::ifstream in(filename);
    if(!in)
      throw std::runtime_error(fmt::format("Can't open OBJ '{}'", filename.string()));
    const auto dir = filename.parent_path();

    std::vector<Point<float, 3>> positions;
    std::vector<Vector<float, 3>> normals;
    std::vector<Point<float, 2>> texCoords;
    std::vector<ObjFace> faces;
    std::map<std::string, ObjMaterial, std::less<>> materials;
    std::vector<std::string> textureNames;
    const ObjMaterial *material = nullptr;
    bool warnedMaterial = false;

    std::string line;
    size_t lineNo = 0;
    std::vector<ObjCorner> corners;
    while(std::getline(in, line)) {
      lineNo++;
      stripCr(line);
      const auto words = splitWords(line);
      if(words.empty() || words[0].front() == '#')
        continue;
      const auto key = words[0];
      if(key == "v" || key == "vn") {
        if(words.size() < 4)
          throw objError(filename, lineNo, "a vertex needs three values");
        std::array<float, 3> xyz {};
        for(unsigned i = 0; i < 3; i++) {
          if(!parseNumber(words[i + 1], xyz[i]))
            throw objError(filename, lineNo, fmt::format("bad number '{}'", words[i + 1]));
        }
        if(key == "v")
          positions.push_back(toPoint<float>(xyz[0], xyz[1], xyz[2]));
        else
          normals.push_back(toVector<float>(xyz[0], xyz[1], xyz[2]));
      } else if(key == "vt") {
        if(words.size() < 2)
          throw objError(filename, lineNo, "a texture coordinate needs a value");
        double u = 0;
        double v = 0;
        if(!parseNumber(words[1], u) || (words.size() > 2 && !parseNumber(words[2], v)))
          throw objError(filename, lineNo, "bad texture coordinate");
        texCoords.push_back(texFromUv(u, v));
      } else if(key == "f") {
        corners.clear();
        for(size_t w = 1; w < words.size(); w++) {
          const auto word = words[w];
          ObjCorner corner;
          const auto slash1 = word.find('/');
          corner.mV = objIndex(word.substr(0, slash1), positions.size(), filename, lineNo);
          if(slash1 != std::string_view::npos) {
            const auto rest = word.substr(slash1 + 1);
            const auto slash2 = rest.find('/');
            const auto tex = rest.substr(0, slash2);
            if(!tex.empty())
              corner.mT = objIndex(tex, texCoords.size(), filename, lineNo);
            if(slash2 != std::string_view::npos)
              corner.mN = objIndex(rest.substr(slash2 + 1), normals.size(), filename, lineNo);
          }
          corners.push_back(corner);
        }
        if(corners.size() < 3)
          throw objError(filename, lineNo, "a face needs three corners");
        for(size_t i = 1; i + 1 < corners.size(); i++) {
          faces.push_back(ObjFace {{corners[0], corners[i], corners[i + 1]}, material});
        }
      } else if(key == "mtllib") {
        for(size_t w = 1; w < words.size(); w++)
          readMtl(dir, dir / std::string(words[w]), materials, textureNames);
      } else if(key == "usemtl") {
        material = nullptr;
        if(words.size() >= 2) {
          auto it = materials.find(words[1]);
          if(it != materials.end()) {
            material = &it->second;
          } else if(!warnedMaterial) {
            SPDLOG_WARN("OBJ '{}' line {}: material '{}' isn't defined; it is ignored.", filename.string(), lineNo, words[1]);
            warnedMaterial = true;
          }
        }
      }
      // Other statements (o, g, s, l, p, ...) don't affect a triangle mesh.
    }
    if(in.bad())
      throw std::runtime_error(fmt::format("Failed reading OBJ '{}'", filename.string()));
    if(textureNames.size() > 256)
      throw std::runtime_error(fmt::format("OBJ '{}': more than 256 textures", filename.string()));

    // Vertex i is position i, with the first normal it's used with; a position used with another normal is
    // a further vertex, numbered after the positions.
    const bool haveNormals = !faces.empty() && std::all_of(faces.begin(), faces.end(), [](const ObjFace &f) {
      return std::all_of(f.mCorners.begin(), f.mCorners.end(), [](const ObjCorner &c) { return c.mN >= 0; });
    });
    std::vector<Vertex<float>> vertices;
    vertices.reserve(positions.size());
    for(const auto &p : positions)
      vertices.emplace_back(p);
    constexpr int64_t unused = -2;
    std::vector<int64_t> normalOf(positions.size(), unused);
    std::map<std::pair<int64_t, int64_t>, unsigned> split;
    auto vertexFor = [&](const ObjCorner &c) -> unsigned {
      const int64_t n = haveNormals ? c.mN : -1;
      auto &first = normalOf[size_t(c.mV)];
      if(first == unused) {
        first = n;
        if(n >= 0)
          vertices[size_t(c.mV)].normal() = normals[size_t(n)];
        return unsigned(c.mV);
      }
      if(first == n)
        return unsigned(c.mV);
      auto [it, added] = split.try_emplace({c.mV, n}, unsigned(vertices.size()));
      if(added)
        vertices.emplace_back(positions[size_t(c.mV)], normals[size_t(n)]);
      return it->second;
    };

    bool haveTexture = false;
    std::vector<Tri<float>> tris;
    tris.reserve(faces.size());
    for(const auto &f : faces) {
      // One call per statement: argument order is unspecified, and the order numbers split vertices.
      const unsigned v0 = vertexFor(f.mCorners[0]);
      const unsigned v1 = vertexFor(f.mCorners[1]);
      const unsigned v2 = vertexFor(f.mCorners[2]);
      Tri<float> tri(v0, v1, v2);
      for(unsigned i = 0; i < 3; i++) {
        if(f.mCorners[i].mT >= 0) {
          tri.setTextureCoord(i, texCoords[size_t(f.mCorners[i].mT)]);
          haveTexture = true;
        }
      }
      if(f.mMaterial) {
        if(f.mMaterial->mColour)
          tri.setColour(*f.mMaterial->mColour);
        if(f.mMaterial->mTexture >= 0)
          tri.setTextureId(uint8_t(f.mMaterial->mTexture));
      }
      tris.push_back(tri);
    }

    TriMesh<float> mesh(std::move(vertices), std::move(tris), haveTexture);
    finishNormals(mesh, haveNormals);
    std::vector<Array<PixelRGB8, 2>> textures;
    if(loadTextureImages)
      textures = loadTextures(dir, textureNames);
    return TexTriMesh<float>(std::move(mesh), std::move(textures), std::move(textureNames));
  }

  void writeObj(const std::filesystem::path &filename, const TriMesh<float> &mesh)
  {
    writeObjFile(filename, mesh, nullptr);
  }

  void writeObj(const std::filesystem::path &filename, const TexTriMesh<float> &mesh)
  {
    writeObjFile(filename, mesh, &mesh);
  }

  // ---------------------------------------------------------------- PLY

  TexTriMesh<float> readPly(const std::filesystem::path &filename, bool loadTextureImages)
  {
    std::ifstream in(filename, std::ios::binary);
    if(!in)
      throw std::runtime_error(fmt::format("Can't open PLY '{}'", filename.string()));
    auto headerError = [&filename](std::string_view msg) { return std::runtime_error(fmt::format("PLY '{}' header: {}", filename.string(), msg)); };

    // Header.
    std::string line;
    if(!std::getline(in, line))
      throw headerError("empty file");
    stripCr(line);
    if(line != "ply")
      throw headerError("not a PLY file");
    std::optional<PlyFormat> format;
    std::vector<PlyElement> elements;
    std::vector<std::string> textureNames;
    bool ended = false;
    while(!ended && std::getline(in, line)) {
      stripCr(line);
      const auto words = splitWords(line);
      if(words.empty())
        continue;
      if(words[0] == "format") {
        if(words.size() < 3 || words[2] != "1.0")
          throw headerError("unsupported format line");
        if(words[1] == "ascii")
          format = PlyFormat::Ascii;
        else if(words[1] == "binary_little_endian")
          format = PlyFormat::BinaryLittle;
        else if(words[1] == "binary_big_endian")
          format = PlyFormat::BinaryBig;
        else
          throw headerError(fmt::format("unknown format '{}'", words[1]));
      } else if(words[0] == "comment") {
        if(words.size() >= 3 && words[1] == "TextureFile") {
          // The name is the rest of the line (it may hold spaces).
          const auto at = line.find("TextureFile") + std::strlen("TextureFile");
          const auto name = std::string_view(line).substr(at);
          const auto start = name.find_first_not_of(" \t");
          textureNames.emplace_back(name.substr(start));
        }
      } else if(words[0] == "obj_info") {
        continue;
      } else if(words[0] == "element") {
        PlyElement element;
        if(words.size() != 3 || !parseNumber(words[2], element.mCount))
          throw headerError(fmt::format("bad element line '{}'", line));
        element.mName = std::string(words[1]);
        elements.push_back(std::move(element));
      } else if(words[0] == "property") {
        if(elements.empty())
          throw headerError("a property before any element");
        PlyProperty prop;
        if(words.size() == 5 && words[1] == "list") {
          auto countType = plyType(words[2]);
          auto type = plyType(words[3]);
          if(!countType || !type)
            throw headerError(fmt::format("unknown type in '{}'", line));
          prop.mIsList = true;
          prop.mCountType = *countType;
          prop.mType = *type;
          prop.mName = std::string(words[4]);
        } else if(words.size() == 3) {
          auto type = plyType(words[1]);
          if(!type)
            throw headerError(fmt::format("unknown type in '{}'", line));
          prop.mType = *type;
          prop.mName = std::string(words[2]);
        } else {
          throw headerError(fmt::format("bad property line '{}'", line));
        }
        elements.back().mProperties.push_back(std::move(prop));
      } else if(words[0] == "end_header") {
        ended = true;
      } else {
        throw headerError(fmt::format("unknown line '{}'", line));
      }
    }
    if(!ended)
      throw headerError("no end_header");
    if(!format)
      throw headerError("no format line");
    if(textureNames.size() > 256)
      throw headerError("more than 256 textures");

    // Data.
    PlyValueReader reader(in, *format, filename);
    constexpr size_t maxReserve = 1u << 20;// Counts come from the file: don't trust them for allocation.
    constexpr double maxListLength = 1u << 16;
    std::vector<Vertex<float>> vertices;
    std::vector<std::optional<Point<float, 2>>> vertexTex;
    bool haveNormals = false;
    bool haveTexture = false;
    size_t vertexCount = 0;
    for(const auto &element : elements) {
      if(element.mName == "vertex") {
        vertexCount = element.mCount;
        break;
      }
    }
    std::vector<Tri<float>> tris;
    bool warnedShortFace = false;
    std::vector<double> values;
    std::vector<std::vector<double>> lists;

    for(const auto &element : elements) {
      const auto &props = element.mProperties;
      auto find = [&props](std::initializer_list<std::string_view> names) -> int {
        for(auto name : names) {
          for(size_t i = 0; i < props.size(); i++) {
            if(!props[i].mIsList && props[i].mName == name)
              return int(i);
          }
        }
        return -1;
      };
      auto findList = [&props](std::initializer_list<std::string_view> names) -> int {
        for(auto name : names) {
          for(size_t i = 0; i < props.size(); i++) {
            if(props[i].mIsList && props[i].mName == name)
              return int(i);
          }
        }
        return -1;
      };
      const bool isVertex = element.mName == "vertex";
      const bool isFace = element.mName == "face";
      const std::array<int, 3> xyz {find({"x"}), find({"y"}), find({"z"})};
      const std::array<int, 3> nxyz {find({"nx"}), find({"ny"}), find({"nz"})};
      const std::array<int, 2> uv {find({"texture_u", "u", "s"}), find({"texture_v", "v", "t"})};
      const int indicesProp = findList({"vertex_indices", "vertex_index"});
      const int texcoordProp = findList({"texcoord"});
      const int texnumberProp = find({"texnumber"});
      if(isVertex) {
        if(xyz[0] < 0 || xyz[1] < 0 || xyz[2] < 0)
          throw headerError("the vertices have no x, y and z");
        haveNormals = nxyz[0] >= 0 && nxyz[1] >= 0 && nxyz[2] >= 0;
        if(uv[0] >= 0 && uv[1] >= 0)
          haveTexture = true;
        vertices.reserve(std::min(element.mCount, maxReserve));
      }
      if(isFace) {
        if(indicesProp < 0)
          throw headerError("the faces have no vertex_indices");
        tris.reserve(std::min(element.mCount, maxReserve));
        if(texcoordProp >= 0)
          haveTexture = true;
      }
      values.assign(props.size(), 0.0);
      lists.resize(props.size());
      for(size_t item = 0; item < element.mCount; item++) {
        for(size_t p = 0; p < props.size(); p++) {
          if(props[p].mIsList) {
            const double count = reader.read(props[p].mCountType);
            if(!(count >= 0) || count > maxListLength || count != std::floor(count))
              throw std::runtime_error(fmt::format("PLY '{}': bad list length {}", filename.string(), count));
            lists[p].resize(size_t(count));
            for(auto &v : lists[p])
              v = reader.read(props[p].mType);
          } else {
            values[p] = reader.read(props[p].mType);
          }
        }
        auto at = [&values](int p) { return values[size_t(p)]; };
        if(isVertex) {
          Vertex<float> v(toPoint<float>(float(at(xyz[0])), float(at(xyz[1])), float(at(xyz[2]))));
          if(haveNormals)
            v.normal() = toVector<float>(float(at(nxyz[0])), float(at(nxyz[1])), float(at(nxyz[2])));
          vertices.push_back(v);
          if(uv[0] >= 0 && uv[1] >= 0)
            vertexTex.push_back(texFromUv(at(uv[0]), at(uv[1])));
        } else if(isFace) {
          const auto &indices = lists[size_t(indicesProp)];
          if(indices.size() < 3) {
            if(!warnedShortFace)
              SPDLOG_WARN("PLY '{}': faces with fewer than three corners are skipped.", filename.string());
            warnedShortFace = true;
            continue;
          }
          std::vector<unsigned> corners(indices.size());
          for(size_t i = 0; i < indices.size(); i++) {
            const double index = indices[i];
            if(!(index >= 0) || index >= double(vertexCount) || index != std::floor(index))
              throw std::runtime_error(fmt::format("PLY '{}': face index {} isn't a vertex", filename.string(), index));
            corners[i] = unsigned(index);
          }
          const std::vector<double> *texcoord = texcoordProp >= 0 ? &lists[size_t(texcoordProp)] : nullptr;
          if(texcoord && !texcoord->empty() && texcoord->size() != indices.size() * 2)
            throw std::runtime_error(fmt::format("PLY '{}': a face's texcoord list doesn't match its corners", filename.string()));
          double texNumber = 0;
          if(texnumberProp >= 0) {
            texNumber = at(texnumberProp);
            if(!(texNumber >= 0) || texNumber > 255 || texNumber != std::floor(texNumber))
              throw std::runtime_error(fmt::format("PLY '{}': bad texnumber {}", filename.string(), texNumber));
          }
          for(size_t i = 1; i + 1 < corners.size(); i++) {
            const std::array<size_t, 3> c {0, i, i + 1};
            Tri<float> tri(corners[c[0]], corners[c[1]], corners[c[2]]);
            tri.setTextureId(uint8_t(texNumber));
            if(texcoord && !texcoord->empty()) {
              for(unsigned k = 0; k < 3; k++)
                tri.setTextureCoord(k, texFromUv((*texcoord)[c[k] * 2], (*texcoord)[c[k] * 2 + 1]));
            }
            tris.push_back(tri);
          }
        }
      }
    }

    // Per vertex texture coordinates go to the face corners (a face's own texcoord wins).
    if(!vertexTex.empty() && vertexTex.size() == vertices.size()) {
      const bool faceTex = std::any_of(elements.begin(), elements.end(), [](const PlyElement &e) {
        return e.mName == "face" && std::any_of(e.mProperties.begin(), e.mProperties.end(), [](const PlyProperty &p) { return p.mIsList && p.mName == "texcoord"; });
      });
      if(!faceTex) {
        for(auto &tri : tris) {
          for(unsigned k = 0; k < 3; k++)
            tri.setTextureCoord(k, *vertexTex[tri.vertexIndex(k)]);
        }
      }
    }

    TriMesh<float> mesh(std::move(vertices), std::move(tris), haveTexture);
    finishNormals(mesh, haveNormals);
    std::vector<Array<PixelRGB8, 2>> textures;
    if(loadTextureImages)
      textures = loadTextures(filename.parent_path(), textureNames);
    return TexTriMesh<float>(std::move(mesh), std::move(textures), std::move(textureNames));
  }

  void writePly(const std::filesystem::path &filename, const TriMesh<float> &mesh, bool ascii)
  {
    writePlyFile(filename, mesh, nullptr, ascii);
  }

  void writePly(const std::filesystem::path &filename, const TexTriMesh<float> &mesh, bool ascii)
  {
    writePlyFile(filename, mesh, &mesh, ascii);
  }

  void initMeshIO()
  {
    registerMeshFormats();
  }

}// namespace Ravl2
