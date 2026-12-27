//! @file
//! @brief Showing a triangle mesh in a channel's 3D view.

#pragma once

#include <optional>
#include <string>
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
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

  //! @brief Fit a channel's 3D view to what it shows, or to a box.
  //! 'keep', when given, sets the view's fitKeep first (here and for later fits, the window's Fit button too):
  //! the middle 'keep' of the positions on each axis, so a few stray points don't shrink the rest to a dot.
  //! From a URL, :Fit=0.98 sends one after the mesh, points or lines it comes with.
  struct FitView3D : public IRenderCommand {
    std::string channel;
    std::optional<float> keep;           //!< 0 to 1; 1 fits everything.
    std::optional<Range<float, 3>> box;  //!< Fit this box instead of the items.
    explicit FitView3D(std::string ch) : channel(std::move(ch)) {}
    void apply(ChannelRegistry &channels) override;
  };

  //! @brief Choose which way is drawn up in a channel's 3D view (see UpAxis), and show or hide its items by name.
  //! From a URL, :Up=+Z with a mesh, points or lines sets the way up before they're shown, and :Hide=a,b hides
  //! items (:Show=a,b shows them).
  struct SetView3D : public IRenderCommand {
    std::string channel;
    std::optional<UpAxis> up;
    std::vector<std::string> hide;
    std::vector<std::string> show;
    explicit SetView3D(std::string ch) : channel(std::move(ch)) {}
    void apply(ChannelRegistry &channels) override;
  };

  //! The channel's 3D view, made (replacing any 2D content) if it hasn't one.
  struct Viewport3DNode;
  struct ChannelState;
  Viewport3DNode &viewport3D(ChannelState &channel);
}// namespace Ravl2::DebugDisplay
