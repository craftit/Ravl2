#include <algorithm>
#include <cmath>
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

  void SetMesh3D::apply(ChannelRegistry &channels)
  {
    auto &ch = channels.getOrCreateChannel(channel);
    Scene3DItem item = meshItem(mesh);
    if(colour)
      item.colour = *colour;
    viewport3D(ch).setItem(name, std::move(item));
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
    else
      vp.fitCamera();
  }
}// namespace Ravl2::DebugDisplay
