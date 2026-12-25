//! @file
//! @brief Showing a triangle mesh in a channel's 3D view.

#pragma once

#include <optional>
#include <string>
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/Display/IRenderCommand.hh"

namespace Ravl2::DebugDisplay
{
  struct Scene3DItem;

  //! @brief The item a 3D view draws for a mesh: its positions, faces and vertex normals (computed when the mesh
  //! has none). Faces referring to vertices the mesh hasn't got are left out.
  [[nodiscard]] Scene3DItem meshItem(const TriMesh<float> &mesh);

  //! @brief Show a mesh in a channel's 3D view, under a name (URL :Name=, default "mesh"): sending another under the
  //! same name replaces it. The first thing shown in a view fits the camera to it.
  struct SetMesh3D : public IRenderCommand {
    std::string channel;
    std::string name = "mesh";
    TriMesh<float> mesh;
    std::optional<uint32_t> colour;//!< IM_COL32 packing (URL :Color=#RRGGBBAA); default light grey.

    SetMesh3D(std::string ch, TriMesh<float> m) : channel(std::move(ch)), mesh(std::move(m)) {}
    void apply(ChannelRegistry &channels) override;
  };

  //! Fit a channel's 3D view to what it shows.
  struct FitView3D : public IRenderCommand {
    std::string channel;
    explicit FitView3D(std::string ch) : channel(std::move(ch)) {}
    void apply(ChannelRegistry &channels) override;
  };

  //! The channel's 3D view, made (replacing any 2D content) if it hasn't one.
  struct Viewport3DNode;
  struct ChannelState;
  Viewport3DNode &viewport3D(ChannelState &channel);
}// namespace Ravl2::DebugDisplay
