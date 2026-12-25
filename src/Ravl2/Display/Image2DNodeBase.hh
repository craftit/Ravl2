#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include "Ravl2/Display/ISceneNode.hh"
#include "Ravl2/Display/RenderContext.hh"

namespace Ravl2::DebugDisplay
{
  //! Which slice of a volume an image is: across 'axis' at 'index'; its rows and columns are the other two axes
  //! in order.
  struct SliceOfVolume {
    unsigned axis = 0;
    int index = 0;
  };


  //! Abstract base class for 2D image nodes with common GPU texture management.
  //! Derived classes implement type-specific data storage and GPU upload.
  class Image2DNodeBase : public ISceneNode
  {
  public:
    // Common properties
    int width = 0;
    int height = 0;
    //! The image coordinates of the first pixel: (row, col) = (originRow, originCol). Pixel queries take positions
    //! from the first pixel (0 to width - 1, 0 to height - 1); what's shown and overlays use the image's own.
    int originRow = 0;
    int originCol = 0;
    //! Set when the image is a slice of a volume: pixel queries then give the voxel's (i, j, k).
    std::optional<SliceOfVolume> slice;

    // GPU texture resources (bgfx). Always declared, even without RAVL2_WITH_BGFX,
    // because that define is PRIVATE to Ravl2Display: a conditional layout would make
    // clients see a different object size than the library. Unused without bgfx.
    uint16_t texWidth = 0;
    uint16_t texHeight = 0;
    bool gpuDirty = true;//!< Marked when CPU data changes
    // Store as uint16_t handle index to avoid including bgfx headers
    uint16_t textureHandleIdx = UINT16_MAX;//!< bgfx::kInvalidHandle as UINT16_MAX
    virtual ~Image2DNodeBase();

    //! Prepare node for rendering (handles GPU texture creation/upload)
    void prepare(RenderContext &ctx) final;

    //! Render node (currently no-op, rendering handled by ImGui)
    void render(RenderContext &ctx) final;

    //! All image nodes support pixel queries
    bool supportsPixelQuery() const final { return true; }

    //! Query pixel information - must be implemented by derived classes
    PixelQueryResult queryPixelInfo(int x, int y) const override = 0;

    //! Upload type-specific data to GPU - must be implemented by derived classes
    virtual void uploadToGPU() = 0;

    //! The text for the pixel at (x, y) from the first pixel, in the image's own coordinates.
    [[nodiscard]] std::string coordinateText(int x, int y) const;

    // Accessors
    int getWidth() const { return width; }
    int getHeight() const { return height; }

    uint16_t getTextureHandle() const { return textureHandleIdx; }
  };

}// namespace Ravl2::DebugDisplay
