//! @file
//! @brief Showing a triangle mesh in a channel's 3D view.

#pragma once

#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <memory>
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/3D/TexTriMesh.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/IRenderCommand.hh"

namespace Ravl2::DebugDisplay
{
  struct Scene3DItem;

  //! @brief The item a 3D view draws for a mesh: its positions, faces and vertex normals (computed when the mesh
  //! has none). Faces referring to vertices the mesh hasn't got are left out.
  [[nodiscard]] Scene3DItem meshItem(const TriMesh<float> &mesh);

  //! @brief An image as a 3D view's texture: RGBA with its mip levels (so a large texture seen from afar doesn't
  //! shimmer). About a third more than the image's pixels at 4 bytes each; for an 8192 x 6624 image, 290 MB and a
  //! few hundred milliseconds. Done by the caller's thread when a textured mesh is sent.
  [[nodiscard]] ItemTexture makeItemTexture(const Array<PixelRGB8, 2> &image);

  //! @brief The item a 3D view draws for a textured mesh: three positions a face with their texture coordinates,
  //! the faces grouped by texture, and the textures (makeItemTexture()). Faces referring to vertices or textures
  //! the mesh hasn't got are left out (counted in leftOut). Drawn unlit.
  [[nodiscard]] Scene3DItem texMeshItem(const TexTriMesh<float> &mesh);

  //! @brief Give a mesh item (from meshItem() or texMeshItem()) a time per face, as made from 'faceTimes' (one
  //! for each face of the mesh it was made from, so those left out are skipped): only the faces within 'window'
  //! of the current time are drawn. Faces are sorted by time (within each texture's); those with a NaN time are
  //! left out and counted. Times of the wrong count are ignored, with a warning.
  void timeFaces(Scene3DItem &item, std::span<const double> faceTimes, double window, const std::string &name);

  //! @brief Show a mesh in a channel's 3D view, under a name (URL :Name=, default "mesh"): sending another under the
  //! same name replaces it. The first thing shown in a view fits the camera to it. A textured mesh (TexTriMesh,
  //! also by ioSave("display://...")) is drawn unlit with its images; its item is made when the command is.
  struct SetMesh3D : public IRenderCommand {
    std::string channel;
    std::string name = "mesh";
    TriMesh<float> mesh;
    std::optional<uint32_t> colour;//!< IM_COL32 packing (URL :Color=#RRGGBBAA); default light grey. Not for textured.
    std::shared_ptr<Scene3DItem> textured;//!< A textured mesh's item, made from it; null for a plain mesh.
    //! A plain mesh's time for each face, or none (see timeFaces()); a textured mesh's are given to its constructor.
    std::vector<double> faceTimes;
    double timeWindow = std::numeric_limits<double>::infinity();//!< Half the width; infinite shows all.

    SetMesh3D(std::string ch, TriMesh<float> m) : channel(std::move(ch)), mesh(std::move(m)) {}
    //! A textured mesh: its item is made here, on the caller's thread, with a time for each face if given (see
    //! timeFaces()). One without textures is shown as a plain mesh.
    SetMesh3D(std::string ch, const TexTriMesh<float> &m, std::span<const double> faceTimes = {},
              double timeWindow = std::numeric_limits<double>::infinity());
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
    bool shownOnly = false;              //!< Fit only what's drawn at the timeline's time (Viewport3DNode::fitShown()).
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
