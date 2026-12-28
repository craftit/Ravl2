#include <algorithm>
#include <cmath>
#include <fmt/format.h>
#include <spdlog/spdlog.h>
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/Viewport3DNode.hh"

namespace Ravl2::DebugDisplay
{
  Viewport3DNode &viewport3D(ChannelState &ch)
  {
    ch.viewMode = ViewMode::View3D;
    if(auto *vp = dynamic_cast<Viewport3DNode *>(ch.sceneContent.get()))
      return *vp;
    auto made = std::make_unique<Viewport3DNode>();
    Viewport3DNode &vp = *made;
    ch.sceneContent = std::move(made);
    ch.volume.reset();
    ch.flags.wantsFocus3D = true;
    return vp;
  }

  namespace
  {
    //! The faces of a mesh drawn, by number, in the order an item has them.
    std::vector<size_t> drawnFaces(const TriMesh<float> &mesh, bool textured, size_t numTextures)
    {
      const size_t nv = mesh.vertices().size();
      std::vector<std::vector<size_t>> groups(textured ? numTextures : 1);
      for(size_t i = 0; i < mesh.faces().size(); ++i) {
        const auto &f = mesh.faces()[i];
        if(f.vertexIndex(0) >= nv || f.vertexIndex(1) >= nv || f.vertexIndex(2) >= nv)
          continue;
        if(textured && f.textureId() >= numTextures)
          continue;
        groups[textured ? f.textureId() : 0].push_back(i);
      }
      std::vector<size_t> out;
      for(const auto &g : groups)
        out.insert(out.end(), g.begin(), g.end());
      return out;
    }

    //! Times for an item's faces, from times for its mesh's faces; empty if they don't match.
    std::vector<double> itemFaceTimes(const TriMesh<float> &mesh, bool textured, size_t numTextures,
                                      std::span<const double> faceTimes, const std::string &name)
    {
      if(faceTimes.empty())
        return {};
      if(faceTimes.size() != mesh.faces().size()) {
        SPDLOG_WARN("DebugDisplay: mesh '{}': {} times for {} faces; times left out", name, faceTimes.size(), mesh.faces().size());
        return {};
      }
      std::vector<double> out;
      for(size_t i : drawnFaces(mesh, textured, numTextures))
        out.push_back(faceTimes[i]);
      return out;
    }
  }// namespace

  void timeFaces(Scene3DItem &item, std::span<const double> times, double window, const std::string &name)
  {
    const bool textured = item.textured();
    const size_t faces = textured ? item.positions.size() / 3 : item.indices.size() / 3;
    if(times.empty())
      return;
    if(times.size() != faces) {
      SPDLOG_WARN("DebugDisplay: mesh '{}': {} times for {} faces; times left out", name, times.size(), faces);
      return;
    }
    // The groups sorted within: each texture's faces, or all of a plain mesh's.
    std::vector<uint32_t> groups = textured ? item.textureFaces : std::vector<uint32_t> {0, uint32_t(faces)};
    std::vector<uint32_t> newGroups {0};
    std::vector<size_t> order;
    size_t noTime = 0;
    for(size_t g = 0; g + 1 < groups.size(); ++g) {
      const size_t start = order.size();
      for(size_t f = groups[g]; f < groups[g + 1]; ++f) {
        if(std::isnan(times[f]))
          ++noTime;
        else
          order.push_back(f);
      }
      std::stable_sort(order.begin() + std::ptrdiff_t(start), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
      newGroups.push_back(uint32_t(order.size()));
    }
    item.times.clear();
    item.times.reserve(order.size());
    for(size_t f : order)
      item.times.push_back(times[f]);
    if(textured) {
      std::vector<Eigen::Vector3f> positions;
      std::vector<Eigen::Vector2f> texcoords;
      positions.reserve(order.size() * 3);
      texcoords.reserve(order.size() * 3);
      for(size_t f : order)
        for(size_t k = 0; k < 3; ++k) {
          positions.push_back(item.positions[3 * f + k]);
          texcoords.push_back(item.texcoords[3 * f + k]);
        }
      item.positions = std::move(positions);
      item.texcoords = std::move(texcoords);
      item.textureFaces = std::move(newGroups);
    } else {
      std::vector<uint32_t> indices;
      indices.reserve(order.size() * 3);
      for(size_t f : order)
        indices.insert(indices.end(), {item.indices[3 * f], item.indices[3 * f + 1], item.indices[3 * f + 2]});
      item.indices = std::move(indices);
    }
    item.timeWindow = std::isnan(window) ? std::numeric_limits<double>::infinity() : std::max(0.0, window);
    if(noTime > 0) {
      item.leftOutWhy = item.leftOut > 0 ? fmt::format("{}; {} without a time", item.leftOutWhy, noTime) : "faces without a time";
      item.leftOut += noTime;
    }
  }

  Scene3DItem meshItem(const TriMesh<float> &mesh)
  {
    Scene3DItem item;
    item.kind = Scene3DItem::Kind::Triangles;
    const auto &vertices = mesh.vertices();
    // The faces to draw: those whose vertices the mesh has (a mesh's faces can be changed after it's made).
    std::vector<Tri<float>> faces;
    faces.reserve(mesh.faces().size());
    for(const auto &face : mesh.faces()) {
      if(face.vertexIndex(0) < vertices.size() && face.vertexIndex(1) < vertices.size() && face.vertexIndex(2) < vertices.size())
        faces.push_back(face);
    }
    if(faces.size() < mesh.faces().size())
      SPDLOG_WARN("DebugDisplay: {} faces of a mesh refer to vertices it hasn't got; left out", mesh.faces().size() - faces.size());

    const bool haveNormals = std::ranges::any_of(vertices, [](const auto &v) { return v.normal().squaredNorm() > 0; });
    item.positions.reserve(vertices.size());
    item.normals.reserve(vertices.size());
    if(haveNormals) {
      for(const auto &v : vertices) {
        item.positions.push_back(v.position());
        item.normals.push_back(v.normal());
      }
    } else {
      // None given: each vertex's the area weighted mean of its faces' normals.
      TriMesh<float> withNormals(vertices, faces);
      withNormals.updateVertexNormals();
      for(const auto &v : withNormals.vertices()) {
        item.positions.push_back(v.position());
        item.normals.push_back(v.normal());
      }
    }
    item.indices.reserve(faces.size() * 3);
    for(const auto &face : faces)
      item.indices.insert(item.indices.end(), {face.vertexIndex(0), face.vertexIndex(1), face.vertexIndex(2)});
    return item;
  }

  ItemTexture makeItemTexture(const Array<PixelRGB8, 2> &image)
  {
    ItemTexture texture;
    if(image.range().empty())
      return texture;
    const int w = image.range(1).size();
    const int h = image.range(0).size();
    // The level sizes, and where each starts.
    std::vector<std::pair<int, int>> sizes {{w, h}};
    while(sizes.back().first > 1 || sizes.back().second > 1)
      sizes.emplace_back(std::max(1, sizes.back().first / 2), std::max(1, sizes.back().second / 2));
    size_t total = 0;
    for(const auto &[lw, lh] : sizes)
      total += size_t(lw) * size_t(lh) * 4;
    auto bytes = std::make_shared<std::vector<uint8_t>>(total);
    uint8_t *out = bytes->data();
    // The image itself, by its own coordinates (its range can start anywhere).
    for(int r : image.range(0)) {
      const PixelRGB8 *row = &image[r][image.range(1).min()];
      for(int c = 0; c < w; ++c) {
        *out++ = row[c][0];
        *out++ = row[c][1];
        *out++ = row[c][2];
        *out++ = 255;
      }
    }
    // Each level the mean of 2 x 2 of the last (an odd last row or column folded into the one before).
    const uint8_t *prev = bytes->data();
    for(size_t l = 1; l < sizes.size(); ++l) {
      const auto [pw, ph] = sizes[l - 1];
      const auto [lw, lh] = sizes[l];
      for(int y = 0; y < lh; ++y) {
        const int y0 = std::min(2 * y, ph - 1);
        const int y1 = std::min(2 * y + 1, ph - 1);
        for(int x = 0; x < lw; ++x) {
          const int x0 = std::min(2 * x, pw - 1);
          const int x1 = std::min(2 * x + 1, pw - 1);
          for(int k = 0; k < 4; ++k) {
            const unsigned sum = unsigned(prev[(size_t(y0) * size_t(pw) + size_t(x0)) * 4 + size_t(k)])
                               + prev[(size_t(y0) * size_t(pw) + size_t(x1)) * 4 + size_t(k)]
                               + prev[(size_t(y1) * size_t(pw) + size_t(x0)) * 4 + size_t(k)]
                               + prev[(size_t(y1) * size_t(pw) + size_t(x1)) * 4 + size_t(k)];
            *out++ = uint8_t((sum + 2) / 4);
          }
        }
      }
      prev += size_t(pw) * size_t(ph) * 4;
    }
    texture.width = w;
    texture.height = h;
    texture.levels = int(sizes.size());
    texture.rgba = std::move(bytes);
    return texture;
  }

  Scene3DItem texMeshItem(const TexTriMesh<float> &mesh)
  {
    Scene3DItem item;
    item.kind = Scene3DItem::Kind::Triangles;
    const auto &vertices = mesh.vertices();
    const size_t numTextures = mesh.numTextures();
    // The faces that can be drawn, grouped by texture (in order within each).
    std::vector<std::vector<const Tri<float> *>> byTexture(numTextures);
    size_t leftOut = 0;
    for(const auto &face : mesh.faces()) {
      const bool ok = face.vertexIndex(0) < vertices.size() && face.vertexIndex(1) < vertices.size()
                      && face.vertexIndex(2) < vertices.size() && face.textureId() < numTextures;
      if(ok)
        byTexture[face.textureId()].push_back(&face);
      else
        ++leftOut;
    }
    if(leftOut > 0) {
      SPDLOG_WARN("DebugDisplay: {} faces of a textured mesh refer to vertices or textures it hasn't got; left out", leftOut);
      item.leftOut = leftOut;
      item.leftOutWhy = "faces with vertices or textures that aren't there";
    }
    const size_t drawn = mesh.faces().size() - leftOut;
    item.positions.reserve(drawn * 3);
    item.texcoords.reserve(drawn * 3);
    item.textureFaces.push_back(0);
    for(size_t t = 0; t < numTextures; ++t) {
      for(const auto *face : byTexture[t])
        for(unsigned k = 0; k < 3; ++k) {
          item.positions.push_back(vertices[face->vertexIndex(k)].position());
          // A face holds (row, col); the shader takes (u, v) = (col, row).
          const auto &rc = face->textureCoord(k);
          item.texcoords.emplace_back(rc[1], rc[0]);
        }
      item.textureFaces.push_back(uint32_t(item.positions.size() / 3));
      item.textures.push_back(makeItemTexture(mesh.textures()[t]));
    }
    return item;
  }

  SetMesh3D::SetMesh3D(std::string ch, const TexTriMesh<float> &m, std::span<const double> times, double window)
      : channel(std::move(ch)),
        timeWindow(window)
  {
    // Without textures, a plain (lit) mesh.
    if(m.numTextures() == 0) {
      mesh = TriMesh<float>(m);
      faceTimes.assign(times.begin(), times.end());
      return;
    }
    textured = std::make_shared<Scene3DItem>(texMeshItem(m));
    timeFaces(*textured, itemFaceTimes(m, true, m.numTextures(), times, name), window, name);
  }

  void SetMesh3D::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    if(textured) {
      Viewport3DNode &view = viewport3D(ch);
      view.setTime(channels.timeline.time());
      view.setItem(name, std::move(*textured));
      textured.reset();
      return;
    }
    Scene3DItem item = meshItem(mesh);
    timeFaces(item, itemFaceTimes(mesh, false, 0, faceTimes, name), timeWindow, name);
    if(colour)
      item.colour = *colour;
    Viewport3DNode &view = viewport3D(ch);
    view.setTime(channels.timeline.time());
    view.setItem(name, std::move(item));
    SPDLOG_DEBUG("DebugDisplay: mesh '{}' ({} vertices, {} faces) on channel '{}'", name, mesh.vertices().size(), mesh.faces().size(), channel);
  }

  void SetView3D::apply(ChannelRegistry &channels)
  {
    Viewport3DNode &vp = viewport3D(channels.getOrCreateChannel(channel));
    if(up)
      vp.setUp(*up);
    for(const auto &name : hide)
      vp.setVisible(name, false);
    for(const auto &name : show)
      vp.setVisible(name, true);
  }

  void FitView3D::apply(ChannelRegistry &channels)
  {
    Viewport3DNode &vp = viewport3D(channels.getOrCreateChannel(channel));
    if(keep)
      vp.fitKeep = std::isfinite(*keep) ? std::clamp(*keep, 0.0f, 1.0f) : 1.0f;
    if(box)
      vp.fitCamera(*box);
    else if(shownOnly) {
      vp.setTime(channels.timeline.time());
      vp.fitShown();
    } else
      vp.fitCamera();
  }
}// namespace Ravl2::DebugDisplay
