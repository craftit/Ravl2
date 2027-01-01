#pragma once

#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Display/ISceneNode.hh"
#include "Ravl2/Display/OrbitCamera.hh"
#include "Ravl2/Display/CameraView3D.hh"

namespace Ravl2::DebugDisplay
{
  //! @brief A texture's image as the GPU takes it: RGBA bytes with every mip level, largest first (each half the
  //! last, rounded down, to 1 by 1). Made off the display's thread (makeItemTexture(), SetMesh3D.hh); shared, not
  //! copied, by copies of the item.
  struct ItemTexture {
    int width = 0;
    int height = 0;
    int levels = 0;
    std::shared_ptr<const std::vector<uint8_t>> rgba;
  };

  //! @brief One thing in a 3D view: a triangle mesh, a set of points or a set of line segments.
  //! Colours are packed as IM_COL32 (0xAABBGGRR).
  struct Scene3DItem {
    enum class Kind { Triangles, Points, Lines };
    Kind kind = Kind::Triangles;
    std::vector<Eigen::Vector3f> positions;
    std::vector<Eigen::Vector3f> normals;   //!< Per vertex, for triangles; zero where unknown (drawn unlit).
    std::vector<uint32_t> indices;          //!< Three to a triangle, two to a line; none for points.
    std::vector<uint32_t> colours;          //!< Per vertex; empty for 'colour' everywhere.
    uint32_t colour = 0xffd0d0d0u;          //!< Light grey.
    float pointSize = 1.0f;                 //!< For points: each a square this many pixels across (1 to 64).
    //! @brief Textured triangles: no indices, three positions a face, each with its texture coordinates (u along
    //! a row, v down the image, both 0 to 1); drawn unlit in the textures' colours.
    std::vector<Eigen::Vector2f> texcoords;
    std::vector<ItemTexture> textures;
    //! Textured triangles: the faces are grouped by texture; texture t's are faces textureFaces[t] to
    //! textureFaces[t + 1] (so textures.size() + 1 entries).
    std::vector<uint32_t> textureFaces;
    //! True for textured triangles.
    [[nodiscard]] bool textured() const { return !texcoords.empty(); }
    //! @brief A time for each point, or each face of a mesh, or none. With times, only those within timeWindow of
    //! the current time are drawn (all are still fitted). In increasing order: points (and their colours) sorted
    //! with them; a mesh's faces (its indices) too; a textured mesh's within each texture's faces.
    std::vector<double> times;
    double timeWindow = std::numeric_limits<double>::infinity();//!< Half the width, in the timeline's units.
    //! How many of what was sent were left out (points without a time, or not finite; lines between positions
    //! that aren't there), and why, for the view to say.
    size_t leftOut = 0;
    std::string leftOutWhy;

    //! The smallest box holding every position; none when empty.
    [[nodiscard]] std::optional<Range<float, 3>> bounds() const;
  };

  //! @brief Camera poses against time, drawn as a path through the cameras' centres and one camera's outline: the
  //! one at the pose nearest the current time. Cameras look along their z, with x right and y down (OpenCV's).
  struct PoseTrack3D {
    std::vector<double> times;              //!< Increasing.
    std::vector<Eigen::Matrix3f> rotations; //!< Camera to world: the columns are the camera's axes in the world.
    std::vector<Eigen::Vector3f> centres;   //!< The cameras' centres in the world.
    float size = 0;                         //!< The outline's depth, in world units; 0 for 1/20 of the path's size.
    float aspect = 4.0f / 3.0f;             //!< The outline's width over its height.
    uint32_t colour = 0xff40ffffu;          //!< The outline's colour (IM_COL32 packing): yellow.
    uint32_t pathColour = 0xff40a0a0u;      //!< The path's: dark yellow.
  };

  //! The index of the time in 'times' (increasing) nearest 't'; none when there are none.
  [[nodiscard]] std::optional<size_t> nearestTime(const std::vector<double> &times, double t);

  //! @brief Which way is drawn up in a 3D view: the grid lies across it. +Y, the default, suits graphics; -Y suits
  //! camera frames (OpenCV's: x right, y down, z ahead); +Z suits maps and robots.
  enum class UpAxis { PlusY, MinusY, PlusZ, MinusZ };

  //! "+Y", "-Y", "+Z" or "-Z".
  [[nodiscard]] const char *toString(UpAxis up) noexcept;

  //! From "+Y", "-Y", "+Z", "-Z" (or "Y", "Z"), in either case; none for anything else.
  [[nodiscard]] std::optional<UpAxis> parseUpAxis(std::string_view text) noexcept;

  //! @brief The rotation from world coordinates to the view's, whose +Y is up: x stays x, and the up axis goes to y.
  [[nodiscard]] Eigen::Matrix3f upRotation(UpAxis up) noexcept;

  //! @brief The bgfx views the 3D views draw in: below ImGui's (255) so their textures are drawn before it reads
  //! them, and given back when a view goes. GUI thread only.
  class ViewIdPool
  {
  public:
    static constexpr uint16_t first = 10;
    static constexpr uint16_t end = 250;//!< One past the last.

    //! A view no other 3D view has; none when all are taken.
    [[nodiscard]] std::optional<uint16_t> acquire();
    //! Give a view back.
    void release(uint16_t id);

  private:
    uint16_t mNext = first;
    std::vector<uint16_t> mFree;
  };

  //! @brief Where a 3D view draws: a colour and depth target and a bgfx view. Made when first drawn into;
  //! destroyed (and its view given back) with its owner, on the GUI thread.
  struct RenderTarget3D;
  struct RenderTarget3DDeleter {
    void operator()(RenderTarget3D *target) const noexcept;
  };
  using RenderTarget3DPtr = std::unique_ptr<RenderTarget3D, RenderTarget3DDeleter>;

  //! @brief The view matrix for a camera at pose (cameraToWorld rotation r, centre c) in a 3D view drawn with 'up':
  //! from the view's coordinates (the world turned by the up rotation) to the camera's (OpenCV's: x right, y down,
  //! z ahead).
  [[nodiscard]] Eigen::Matrix4f cameraViewMatrix(const Eigen::Matrix3f &r, const Eigen::Vector3f &c, UpAxis up);

  //! @brief The projection from a camera's coordinates (OpenCV's) to clip space for intrinsics 'k': a point at
  //! pixel (x, y) lands at the matching place in a k.width by k.height target, depth 'nearZ' to 'farZ' mapped to
  //! 0 to 1, or -1 to 1 when 'minusOneToOne' (OpenGL).
  [[nodiscard]] Eigen::Matrix4f cameraProjection(const CameraIntrinsics &k, float nearZ, float farZ, bool minusOneToOne);

  //! @brief A 3D view: named items drawn with depth under an orbit camera, into a texture shown in the channel's
  //! window. Without the 3D shaders (no shaderc at build time, or a renderer with none) only the grid is drawn.
  //! @threadsafe No. GUI thread only.
  struct Viewport3DNode final : public ISceneNode {
    // View rectangle in framebuffer coordinates
    struct Rect {
      int x = 0, y = 0, w = 0, h = 0;
    };

    Viewport3DNode();
    ~Viewport3DNode() override;
    Viewport3DNode(const Viewport3DNode &) = delete;
    Viewport3DNode &operator=(const Viewport3DNode &) = delete;

    // Orbit camera state
    OrbitCamera camera;

    // Current viewport rect
    Rect rect = {};

    // Grid settings (XZ plane)
    float gridCellSize = 0.5f;// world units
    int gridHalfCells = 20;   // extent in cells from origin

    // Test scaffolding: last applied point cloud size (CPU-side only)
    std::optional<size_t> lastPointCount;

    //! Add or replace an item. The first item in an empty view fits the camera to it.
    void setItem(const std::string &name, Scene3DItem item);

    //! Remove an item; false if there was none of that name.
    bool removeItem(const std::string &name);

    //! The items, by name.
    [[nodiscard]] const std::map<std::string, Scene3DItem> &items() const { return mItems; }

    //! Show or hide an item, by name. A name that has no item yet is remembered, so an item sent later under it
    //! starts hidden; replacing an item keeps it as it was. Hidden items are neither drawn nor fitted.
    void setVisible(const std::string &name, bool visible);

    //! Set the size, in pixels (clamped to 1 to 64), of the points of the item of that name, without sending them
    //! to the GPU again. False if there's no item of that name, or it isn't points.
    bool setPointSize(const std::string &name, float pixels);

    //! @brief Set the current time, for items with times (points, pose tracks); each frame, from the timeline.
    void setTime(double t);
    //! The current time; 0 until set.
    [[nodiscard]] double time() const noexcept { return mTime; }
    //! Set how far either side of the current time an item's points or faces are shown (see Scene3DItem::times);
    //! infinite for all. False if there's no item of that name, or it has no times.
    bool setTimeWindow(const std::string &name, double halfWidth);
    //! @brief Of the points or faces [begin, end) of an item (one run sorted by time), those drawn at the current
    //! time, as [first, last): all of them without times, or with an infinite window.
    [[nodiscard]] std::pair<size_t, size_t> shownIn(const Scene3DItem &item, size_t begin, size_t end) const;
    //! The points (or faces) of an item drawn at the current time, as [first, last); for a textured mesh, see
    //! shownCount().
    [[nodiscard]] std::pair<size_t, size_t> shownPoints(const Scene3DItem &item) const;
    //! How many of an item's points (or faces) are drawn at the current time, and of how many.
    [[nodiscard]] std::pair<size_t, size_t> shownCount(const Scene3DItem &item) const;
    //! @brief Add or replace a pose track: the item 'name' is its path and "<name> camera" its camera's outline.
    //! Sizes must agree and times increase (else std::invalid_argument).
    void setPoseTrack(const std::string &name, PoseTrack3D track);
    //! The pose a track's outline is drawn at: none when there's no track of that name, or it's empty.
    [[nodiscard]] std::optional<size_t> poseShown(const std::string &name) const;

    //! @brief What the view isn't drawing, a line each, for the window to say: hidden items; points shown near the
    //! time, of all; and what was left out when sent. Empty when it draws everything it was sent.
    [[nodiscard]] std::vector<std::string> notes() const;

    //! False if the item of that name is hidden.
    [[nodiscard]] bool visible(const std::string &name) const { return !mHidden.contains(name); }

    //! Which way is drawn up. The camera, grid and fit work in the view's coordinates (upRotation(up()) of the
    //! world's), so the grid lies across the up axis.
    [[nodiscard]] UpAxis up() const noexcept { return mUp; }

    //! Choose which way is drawn up; the camera keeps looking at the same point of the world.
    void setUp(UpAxis up);

    //! The smallest box holding every shown item, in world coordinates; none when there are none.
    [[nodiscard]] std::optional<Range<float, 3>> bounds() const;

    //! @brief The box holding the middle 'keep' (0 to 1) of every item's positions, axis by axis: from the
    //! (1 - keep) / 2 quantile to the (1 + keep) / 2. With keep 1, bounds(). None when there are no positions.
    [[nodiscard]] std::optional<Range<float, 3>> bounds(float keep) const;

    //! @brief As bounds(float), of only what's drawn at the current time. When an item shown has a time window:
    //! the points or faces within each such window (see Scene3DItem::times), and each pose track's camera outline
    //! at the time, not paths or other items without times. Otherwise, all the items. None when nothing is drawn.
    [[nodiscard]] std::optional<Range<float, 3>> shownBounds(float keep) const;

    //! True if an item shown has times and a finite window, so shownBounds() can differ from bounds().
    [[nodiscard]] bool hasTimeWindow() const;

    //! Point the camera at what's drawn at the current time (shownBounds(fitKeep)), as fitCamera() does; does
    //! nothing when nothing is drawn.
    void fitShown();

    //! @brief How much of the items fitCamera() fits: the middle fitKeep of the positions on each axis (see
    //! bounds(float)), so a few stray points far away don't shrink the rest to a dot. 1, the default, fits all.
    //! Set by FitView3D (URL :Fit=0.98). Strays are still drawn.
    float fitKeep = 1.0f;

    //! Point the camera at the middle of the items (as fitKeep says) from far enough to see them, keeping its
    //! direction, and size the grid to them. Does nothing without items.
    void fitCamera();

    //! Point the camera at the middle of 'box' (world coordinates) from far enough to see it, keeping its
    //! direction, and size the grid to it.
    void fitCamera(const Range<float, 3> &box);

    //! Set the camera's near and far planes just around the items and the grid, from where the camera is.
    void setDepthRange();

    // Update viewport; also updates camera aspect if size is positive
    void setViewportRect(int x, int y, int w, int h) noexcept;

    //! @brief Draw the items into this node's texture, 'width' by 'height' pixels, for the frame being built.
    //! @return The texture's bgfx handle index, or none when nothing can be drawn (no renderer or no shaders).
    //! 'flipY' is set when the texture's first row is its bottom (OpenGL).
    std::optional<uint16_t> renderToTexture(int width, int height, bool &flipY);

    //! @brief Draw the items as pose track 'track''s camera saw them at the current time (the nearest pose), with
    //! intrinsics 'k', into 'target' (made if null), 'width' by 'height' pixels; not the track's path or outline,
    //! nor the grid. @return As renderToTexture(); none too when there's no such track or pose.
    std::optional<uint16_t> renderFromPose(RenderTarget3DPtr &target, const std::string &track, const CameraIntrinsics &k,
                                           int width, int height, bool &flipY);

    //! The pose of track 'track' nearest the current time, as its index; none when there's no such track or pose.
    [[nodiscard]] std::optional<size_t> poseAt(const std::string &track) const;

    //! A place picked on a pose track's path (pickPath()).
    struct PathPick {
      std::string track;    //!< The track's name.
      double time = 0;      //!< The time there: between two poses, in proportion along the path between them.
      float pixels = 0;     //!< How far from the path the point picked was, in pixels.
      Eigen::Vector3f world = Eigen::Vector3f::Zero();//!< The point on the path (world coordinates).
      Eigen::Vector2f pixel = Eigen::Vector2f::Zero();//!< Its pixel in the view, from its top left.
      size_t passes = 0;    //!< How many times the paths pass within 'radius' (this one among them).
    };

    //! @brief Where pixel (x, y) of the view (from its top left, as rect gives its size) is on a shown pose track's
    //! path, as the orbit camera draws it. Each pass of a path within 'radius' pixels (a run of it that near: where
    //! paths cross or come back, there are several) offers its point nearest on screen; of those, the one whose
    //! time is nearest the view's time (time()) is picked, so a click stays on the trip being watched. None if no
    //! path is that near. Parts of a path behind the camera aren't picked.
    [[nodiscard]] std::optional<PathPick> pickPath(float x, float y, float radius = 8.0f) const;

    //! A world point's pixel in the view (from its top left), as the orbit camera draws it; none if it's behind
    //! the camera or the view has no size.
    [[nodiscard]] std::optional<Eigen::Vector2f> toPixel(const Eigen::Vector3f &world) const;

    //! A pose track, by name; null when there's none.
    [[nodiscard]] const PoseTrack3D *poseTrack(const std::string &track) const;

    //! Why the last renderToTexture() drew nothing, for the window to say; empty when it drew, or the view had
    //! no size.
    [[nodiscard]] const std::string &notDrawnReason() const { return mNotDrawn; }

    // ISceneNode
    void prepare(RenderContext &) override;
    void render(RenderContext &) override;

  private:
    std::map<std::string, Scene3DItem> mItems;
    struct Track {
      PoseTrack3D track;
      std::optional<size_t> shown;
    };
    std::map<std::string, Track> mTracks;
    double mTime = 0;
    void drawCamera(const std::string &name, Track &track);
    std::set<std::string> mHidden;
    UpAxis mUp = UpAxis::PlusY;
    std::map<std::string, unsigned> mVersions;//!< Each item's version, so only changed items are uploaded again.
    unsigned mLastVersion = 0;
    std::string mNotDrawn;
    struct Gpu;
    std::unique_ptr<Gpu> mGpu;
    RenderTarget3DPtr mTarget;//!< Where renderToTexture() draws.
    //! Make or update the GPU's copies of the items; false (with mNotDrawn set) when nothing can be drawn.
    bool updateGpu();
    //! Draw the items into 'target' with these matrices, leaving out 'skip' (and the grid unless 'grid').
    std::optional<uint16_t> drawInto(RenderTarget3DPtr &target, int width, int height, const Eigen::Matrix4f &viewMatrix,
                                     const Eigen::Matrix4f &proj, bool grid, const std::set<std::string> &skip, bool &flipY);
  };

  //! @brief A channel's view of another channel's 3D view from a pose track's camera (cameraView(),
  //! CameraView3D.hh). The channel window draws it with the scene channel's Viewport3DNode::renderFromPose().
  struct CameraViewNode final : public ISceneNode {
    std::string sceneChannel;
    std::string track;
    CameraIntrinsics intrinsics;
    RenderTarget3DPtr target;
  };

  //! Release what every 3D view shares on the GPU (the shader program). Called before the renderer shuts down.
  void shutdownRender3D();

}// namespace Ravl2::DebugDisplay
