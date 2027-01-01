#include "Ravl2/Display/Viewport3DNode.hh"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <map>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <fmt/format.h>
#include <spdlog/spdlog.h>
#include "Ravl2/Display/RenderContext.hh"

#if defined(RAVL2_WITH_BGFX)
#include <bgfx/bgfx.h>
#if defined(RAVL2_WITH_MESH3D_SHADERS)
// Generated at build time by shaderc (--bin2c), one per renderer.
#include "vs_mesh3d_glsl.bin.h"
#include "fs_mesh3d_glsl.bin.h"
#include "vs_mesh3d_essl.bin.h"
#include "fs_mesh3d_essl.bin.h"
#include "vs_mesh3d_spv.bin.h"
#include "fs_mesh3d_spv.bin.h"
#include "vs_mesh3d_mtl.bin.h"
#include "fs_mesh3d_mtl.bin.h"
#include "vs_meshtex_glsl.bin.h"
#include "fs_meshtex_glsl.bin.h"
#include "vs_meshtex_essl.bin.h"
#include "fs_meshtex_essl.bin.h"
#include "vs_meshtex_spv.bin.h"
#include "fs_meshtex_spv.bin.h"
#include "vs_meshtex_mtl.bin.h"
#include "fs_meshtex_mtl.bin.h"
#endif
#endif

namespace Ravl2::DebugDisplay
{
  std::optional<Range<float, 3>> Scene3DItem::bounds() const
  {
    // Positions that aren't finite are drawn as they fall, but don't stretch the bounds (and so the camera).
    std::optional<Range<float, 3>> box;
    Eigen::Vector3f lo;
    Eigen::Vector3f hi;
    for(const auto &p : positions) {
      if(!p.allFinite())
        continue;
      if(!box) {
        lo = p;
        hi = p;
        box.emplace();
      }
      lo = lo.cwiseMin(p);
      hi = hi.cwiseMax(p);
    }
    if(box)
      box = Range<float, 3>(Point<float, 3>(lo), Point<float, 3>(hi));
    return box;
  }

#if defined(RAVL2_WITH_BGFX)
  namespace
  {
    //! What every 3D view shares: the program, its uniform and the vertex layout.
    struct Shared {
      bool tried = false;
      bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
      bgfx::UniformHandle params = BGFX_INVALID_HANDLE;
      bgfx::VertexLayout layout;
      //! Textured meshes: their program (invalid without one for this renderer), sampler and vertices.
      bgfx::ProgramHandle texProgram = BGFX_INVALID_HANDLE;
      bgfx::UniformHandle texSampler = BGFX_INVALID_HANDLE;
      bgfx::VertexLayout texLayout;
      ViewIdPool viewIds;

      //! The program, made on first use; invalid when this renderer has no 3D shaders.
      bgfx::ProgramHandle get()
      {
        if(tried)
          return program;
        tried = true;
        layout.begin()
          .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
          .add(bgfx::Attrib::Normal, 3, bgfx::AttribType::Float)
          .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
          .end();
        texLayout.begin()
          .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
          .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
          .end();
#if defined(RAVL2_WITH_MESH3D_SHADERS)
        const uint8_t *vs = nullptr;
        const uint8_t *fs = nullptr;
        uint32_t vsSize = 0;
        uint32_t fsSize = 0;
        auto use = [&](const auto &v, const auto &f) {
          vs = v;
          vsSize = sizeof(v);
          fs = f;
          fsSize = sizeof(f);
        };
        switch(bgfx::getRendererType()) {
          case bgfx::RendererType::OpenGL: use(vs_mesh3d_glsl, fs_mesh3d_glsl); break;
          case bgfx::RendererType::OpenGLES: use(vs_mesh3d_essl, fs_mesh3d_essl); break;
          case bgfx::RendererType::Vulkan: use(vs_mesh3d_spv, fs_mesh3d_spv); break;
          case bgfx::RendererType::Metal: use(vs_mesh3d_mtl, fs_mesh3d_mtl); break;
          default: break;
        }
        if(vs == nullptr) {
          SPDLOG_WARN("DebugDisplay: no 3D shaders for renderer {}; 3D views show only their grid",
                      bgfx::getRendererName(bgfx::getRendererType()));
          return program;
        }
        program = bgfx::createProgram(bgfx::createShader(bgfx::copy(vs, vsSize)), bgfx::createShader(bgfx::copy(fs, fsSize)), true);
        params = bgfx::createUniform("u_params", bgfx::UniformType::Vec4);
        if(!bgfx::isValid(program))
          SPDLOG_ERROR("DebugDisplay: the 3D shader program could not be made");
        // The textured meshes' program, for the same renderers.
        switch(bgfx::getRendererType()) {
          case bgfx::RendererType::OpenGL: use(vs_meshtex_glsl, fs_meshtex_glsl); break;
          case bgfx::RendererType::OpenGLES: use(vs_meshtex_essl, fs_meshtex_essl); break;
          case bgfx::RendererType::Vulkan: use(vs_meshtex_spv, fs_meshtex_spv); break;
          case bgfx::RendererType::Metal: use(vs_meshtex_mtl, fs_meshtex_mtl); break;
          default: break;
        }
        texProgram = bgfx::createProgram(bgfx::createShader(bgfx::copy(vs, vsSize)), bgfx::createShader(bgfx::copy(fs, fsSize)), true);
        texSampler = bgfx::createUniform("s_texColour", bgfx::UniformType::Sampler);
        if(!bgfx::isValid(texProgram))
          SPDLOG_ERROR("DebugDisplay: the textured mesh shader program could not be made");
#else
        SPDLOG_WARN("DebugDisplay: built without the 3D shaders (no shaderc); 3D views show only their grid");
#endif
        return program;
      }

      void release()
      {
        if(bgfx::isValid(program))
          bgfx::destroy(program);
        if(bgfx::isValid(params))
          bgfx::destroy(params);
        if(bgfx::isValid(texProgram))
          bgfx::destroy(texProgram);
        if(bgfx::isValid(texSampler))
          bgfx::destroy(texSampler);
        program = BGFX_INVALID_HANDLE;
        params = BGFX_INVALID_HANDLE;
        texProgram = BGFX_INVALID_HANDLE;
        texSampler = BGFX_INVALID_HANDLE;
        tried = false;
      }
    };

    Shared &shared()
    {
      static Shared s;
      return s;
    }

    //! An item's vertex as the shaders take it.
    struct GpuVertex {
      float x, y, z;
      float nx, ny, nz;
      uint32_t abgr;
    };

    //! A textured mesh's vertex.
    struct TexVertex {
      float x, y, z;
      float u, v;
    };

    //! The projection for this renderer: OrbitCamera's maps depth to [0, 1], OpenGL's clip space is [-1, 1].
    Eigen::Matrix4f rendererProjection(const OrbitCamera &camera)
    {
      Eigen::Matrix4f proj = camera.buildProjMatrix();
      if(bgfx::getCaps()->homogeneousDepth)
        proj.row(2) = 2.0f * proj.row(2) - proj.row(3);
      return proj;
    }
  }// namespace

  //! An item's buffers on the GPU.
  struct GpuItem {
    bgfx::VertexBufferHandle vertices = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle indices = BGFX_INVALID_HANDLE;
    //! For points bigger than a pixel: a square of four vertices each (made when first wanted).
    bgfx::VertexBufferHandle squares = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle squareIndices = BGFX_INVALID_HANDLE;
    //! Textured triangles: 'vertices' has positions and texture coordinates; a texture each (invalid where one
    //! couldn't be made).
    std::vector<bgfx::TextureHandle> textures;
    bool textured = false;
    Scene3DItem::Kind kind = Scene3DItem::Kind::Triangles;

    GpuItem() = default;
    GpuItem(const GpuItem &) = delete;
    GpuItem &operator=(const GpuItem &) = delete;
    GpuItem(GpuItem &&other) noexcept
        : vertices(other.vertices),
          indices(other.indices),
          squares(other.squares),
          squareIndices(other.squareIndices),
          textures(std::move(other.textures)),
          textured(other.textured),
          kind(other.kind)
    {
      other.vertices = BGFX_INVALID_HANDLE;
      other.indices = BGFX_INVALID_HANDLE;
      other.squares = BGFX_INVALID_HANDLE;
      other.squareIndices = BGFX_INVALID_HANDLE;
      other.textures.clear();
    }
    GpuItem &operator=(GpuItem &&other) noexcept
    {
      std::swap(vertices, other.vertices);// other frees what this had
      std::swap(indices, other.indices);
      std::swap(squares, other.squares);
      std::swap(squareIndices, other.squareIndices);
      std::swap(textures, other.textures);
      textured = other.textured;
      kind = other.kind;
      return *this;
    }
    ~GpuItem()
    {
      for(auto h : {vertices, squares})
        if(bgfx::isValid(h))
          bgfx::destroy(h);
      for(auto h : {indices, squareIndices})
        if(bgfx::isValid(h))
          bgfx::destroy(h);
      for(auto h : textures)
        if(bgfx::isValid(h))
          bgfx::destroy(h);
    }

    //! A texture from its levels, without copying them (bgfx holds the bytes until it has them). Levels too big
    //! for this GPU are left out: the texture starts at the first that fits.
    static bgfx::TextureHandle makeTexture(const ItemTexture &texture)
    {
      if(!texture.rgba || texture.levels <= 0)
        return BGFX_INVALID_HANDLE;
      const auto maxSize = int(bgfx::getCaps()->limits.maxTextureSize);
      int w = texture.width;
      int h = texture.height;
      size_t offset = 0;
      int skip = 0;
      while(skip + 1 < texture.levels && (w > maxSize || h > maxSize)) {
        offset += size_t(w) * size_t(h) * 4;
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
        ++skip;
      }
      if(skip > 0)
        SPDLOG_WARN("DebugDisplay: a {} x {} texture is over this GPU's {}; shown at {} x {}", texture.width, texture.height, maxSize, w, h);
      const size_t size = texture.rgba->size() - offset;
      if(size > std::numeric_limits<uint32_t>::max())
        return BGFX_INVALID_HANDLE;
      auto *keep = new std::shared_ptr<const std::vector<uint8_t>>(texture.rgba);
      const bgfx::Memory *mem = bgfx::makeRef(texture.rgba->data() + offset, uint32_t(size),
                                              [](void *, void *user) { delete static_cast<std::shared_ptr<const std::vector<uint8_t>> *>(user); }, keep);
      return bgfx::createTexture2D(uint16_t(w), uint16_t(h), texture.levels - skip > 1, 1, bgfx::TextureFormat::RGBA8,
                                   BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, mem);
    }

    //! Make the squares for points bigger than a pixel, if not made yet: each point's four corners (in the
    //! normal) and two triangles.
    void makeSquares(const Scene3DItem &item)
    {
      if(bgfx::isValid(squares) || item.positions.empty())
        return;
      const size_t n = item.positions.size();
      if(n > size_t(std::numeric_limits<uint32_t>::max() / 4))
        return;
      const bgfx::Memory *mem = bgfx::alloc(uint32_t(n * 4 * sizeof(GpuVertex)));
      auto *out = reinterpret_cast<GpuVertex *>(mem->data);
      const bgfx::Memory *idx = bgfx::alloc(uint32_t(n * 6 * sizeof(uint32_t)));
      auto *tri = reinterpret_cast<uint32_t *>(idx->data);
      const bool haveColours = item.colours.size() == n;
      constexpr float corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
      for(size_t i = 0; i < n; ++i) {
        const Eigen::Vector3f &p = item.positions[i];
        const uint32_t c = haveColours ? item.colours[i] : item.colour;
        for(size_t k = 0; k < 4; ++k)
          out[4 * i + k] = GpuVertex {p.x(), p.y(), p.z(), corners[k][0], corners[k][1], 0.0f, c};
        const auto b = uint32_t(4 * i);
        const uint32_t quad[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
        std::copy(quad, quad + 6, tri + 6 * i);
      }
      squares = bgfx::createVertexBuffer(mem, shared().layout);
      squareIndices = bgfx::createIndexBuffer(idx, BGFX_BUFFER_INDEX32);
    }

    explicit GpuItem(const Scene3DItem &item) : kind(item.kind)
    {
      if(item.positions.empty())
        return;
      if(item.textured()) {
        // Positions and texture coordinates, three a face; no indices.
        textured = true;
        const size_t n = item.positions.size();
        if(item.texcoords.size() != n || n > std::numeric_limits<uint32_t>::max() / sizeof(TexVertex))
          return;
        const bgfx::Memory *mem = bgfx::alloc(uint32_t(n * sizeof(TexVertex)));
        auto *out = reinterpret_cast<TexVertex *>(mem->data);
        for(size_t i = 0; i < n; ++i)
          out[i] = TexVertex {item.positions[i].x(), item.positions[i].y(), item.positions[i].z(), item.texcoords[i].x(), item.texcoords[i].y()};
        vertices = bgfx::createVertexBuffer(mem, shared().texLayout);
        for(const auto &texture : item.textures)
          textures.push_back(makeTexture(texture));
        return;
      }
      const bgfx::Memory *mem = bgfx::alloc(uint32_t(item.positions.size() * sizeof(GpuVertex)));
      auto *out = reinterpret_cast<GpuVertex *>(mem->data);
      const bool haveNormals = item.normals.size() == item.positions.size();
      const bool haveColours = item.colours.size() == item.positions.size();
      for(size_t i = 0; i < item.positions.size(); ++i) {
        const Eigen::Vector3f &p = item.positions[i];
        const Eigen::Vector3f n = haveNormals ? item.normals[i] : Eigen::Vector3f::Zero();
        out[i] = GpuVertex {p.x(), p.y(), p.z(), n.x(), n.y(), n.z(), haveColours ? item.colours[i] : item.colour};
      }
      vertices = bgfx::createVertexBuffer(mem, shared().layout);
      if(!item.indices.empty())
        indices = bgfx::createIndexBuffer(bgfx::copy(item.indices.data(), uint32_t(item.indices.size() * sizeof(uint32_t))),
                                          BGFX_BUFFER_INDEX32);
    }
  };
#endif

  //! A view's target texture and its items' buffers.
  //! A 3D view's target: colour and depth, and the bgfx view drawing into it.
  struct RenderTarget3D {
#if defined(RAVL2_WITH_BGFX)
    bgfx::FrameBufferHandle frameBuffer = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle colour = BGFX_INVALID_HANDLE;
    int width = 0;
    int height = 0;
    std::optional<uint16_t> viewId;

    ~RenderTarget3D()
    {
      if(bgfx::isValid(frameBuffer))
        bgfx::destroy(frameBuffer);// and its textures
      if(viewId) {
        // Give the view back, unbound, for the next 3D view to use.
        bgfx::setViewFrameBuffer(*viewId, BGFX_INVALID_HANDLE);
        bgfx::setViewClear(*viewId, BGFX_CLEAR_NONE);
        shared().viewIds.release(*viewId);
      }
    }

    //! Ready to draw 'width' by 'height': the target remade when its size changes, a view taken if it hasn't one.
    //! False (with 'why' set) when there's no view free.
    bool ready(int w, int h, std::string &why)
    {
      if(!viewId) {
        viewId = shared().viewIds.acquire();
        if(!viewId) {
          why = "Too many 3D views at once (240): grid only";
          return false;
        }
      }
      if(bgfx::isValid(frameBuffer) && width == w && height == h)
        return true;
      if(bgfx::isValid(frameBuffer))
        bgfx::destroy(frameBuffer);
      const uint64_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
      colour = bgfx::createTexture2D(uint16_t(w), uint16_t(h), false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT | clamp);
      bgfx::TextureFormat::Enum depthFormat = bgfx::TextureFormat::D24S8;
      for(auto f : {bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D32F, bgfx::TextureFormat::D16}) {
        if(bgfx::isTextureValid(0, false, 1, f, BGFX_TEXTURE_RT_WRITE_ONLY)) {
          depthFormat = f;
          break;
        }
      }
      const bgfx::TextureHandle depth = bgfx::createTexture2D(uint16_t(w), uint16_t(h), false, 1, depthFormat, BGFX_TEXTURE_RT_WRITE_ONLY);
      const bgfx::TextureHandle attachments[] = {colour, depth};
      frameBuffer = bgfx::createFrameBuffer(2, attachments, true);
      width = w;
      height = h;
      return true;
    }
#endif
  };

  void RenderTarget3DDeleter::operator()(RenderTarget3D *target) const noexcept
  {
    delete target;
  }

  struct Viewport3DNode::Gpu {
#if defined(RAVL2_WITH_BGFX)
    std::map<std::string, std::pair<unsigned, GpuItem>> items;//!< By name: the version each was made from.
    GpuItem grid;
    float gridCellSize = 0;
    int gridHalfCells = -1;
    UpAxis gridUp = UpAxis::PlusY;
#endif
  };

  std::optional<uint16_t> ViewIdPool::acquire()
  {
    if(!mFree.empty()) {
      const uint16_t id = mFree.back();
      mFree.pop_back();
      return id;
    }
    if(mNext < end)
      return mNext++;
    return std::nullopt;
  }

  void ViewIdPool::release(uint16_t id)
  {
    mFree.push_back(id);
  }

  Viewport3DNode::Viewport3DNode() = default;

  Viewport3DNode::~Viewport3DNode()
  {
    mTarget.reset();// its frame buffer and view
    mGpu.reset();
  }

  void Viewport3DNode::setItem(const std::string &name, Scene3DItem item)
  {
    const bool wasEmpty = !bounds().has_value();
    mItems[name] = std::move(item);
    mVersions[name] = ++mLastVersion;
    if(wasEmpty)
      fitCamera();
  }

  bool Viewport3DNode::removeItem(const std::string &name)
  {
    // A pose track goes with its path, and its outline with it.
    if(mTracks.erase(name) > 0) {
      mItems.erase(name + " camera");
      mVersions.erase(name + " camera");
    }
    if(mItems.erase(name) == 0)
      return false;
    mVersions.erase(name);
    return true;
  }

  std::optional<size_t> nearestTime(const std::vector<double> &times, double t)
  {
    if(times.empty())
      return std::nullopt;
    const auto at = std::lower_bound(times.begin(), times.end(), t);
    if(at == times.end())
      return times.size() - 1;
    auto i = size_t(at - times.begin());
    if(i > 0 && t - times[i - 1] <= times[i] - t)
      --i;
    return i;
  }

  void Viewport3DNode::setTime(double t)
  {
    if(!std::isfinite(t))
      return;
    mTime = t;
    for(auto &[name, track] : mTracks)
      if(nearestTime(track.track.times, t) != track.shown)
        drawCamera(name, track);
  }

  bool Viewport3DNode::setTimeWindow(const std::string &name, double halfWidth)
  {
    const auto at = mItems.find(name);
    if(at == mItems.end() || at->second.times.empty() || std::isnan(halfWidth))
      return false;
    at->second.timeWindow = std::max(0.0, halfWidth);
    return true;
  }

  namespace
  {
    //! The number of points, or faces, an item has.
    size_t elements(const Scene3DItem &item)
    {
      if(item.kind == Scene3DItem::Kind::Points)
        return item.positions.size();
      if(item.textured())
        return item.positions.size() / 3;
      return item.kind == Scene3DItem::Kind::Triangles ? item.indices.size() / 3 : item.indices.size() / 2;
    }
  }// namespace

  std::pair<size_t, size_t> Viewport3DNode::shownIn(const Scene3DItem &item, size_t begin, size_t end) const
  {
    if(item.times.size() != elements(item) || std::isinf(item.timeWindow) || end > item.times.size() || begin >= end)
      return {begin, std::max(begin, end)};
    const auto from = item.times.begin() + std::ptrdiff_t(begin);
    const auto to = item.times.begin() + std::ptrdiff_t(end);
    const auto first = std::lower_bound(from, to, mTime - item.timeWindow);
    const auto last = std::upper_bound(first, to, mTime + item.timeWindow);
    return {size_t(first - item.times.begin()), size_t(last - item.times.begin())};
  }

  std::pair<size_t, size_t> Viewport3DNode::shownPoints(const Scene3DItem &item) const
  {
    return shownIn(item, 0, elements(item));
  }

  std::pair<size_t, size_t> Viewport3DNode::shownCount(const Scene3DItem &item) const
  {
    const size_t n = elements(item);
    if(!item.textured())
      return {shownPoints(item).second - shownPoints(item).first, n};
    size_t shown = 0;
    for(size_t t = 0; t + 1 < item.textureFaces.size(); ++t) {
      const auto [first, last] = shownIn(item, item.textureFaces[t], item.textureFaces[t + 1]);
      shown += last - first;
    }
    return {shown, n};
  }

  std::vector<std::string> Viewport3DNode::notes() const
  {
    std::vector<std::string> out;
    std::string hidden;
    for(const auto &[name, item] : mItems)
      if(mHidden.contains(name))
        hidden += (hidden.empty() ? "" : ", ") + name;
    if(!hidden.empty())
      out.push_back("hidden: " + hidden);
    for(const auto &[name, item] : mItems) {
      if(!mHidden.contains(name) && !item.times.empty() && !std::isinf(item.timeWindow)) {
        const auto [shown, of] = shownCount(item);
        out.push_back(fmt::format("{}: {} of {} {}, those within {:.3g} of the time", name, shown, of,
                                  item.kind == Scene3DItem::Kind::Points ? "points" : (item.kind == Scene3DItem::Kind::Lines ? "segments" : "faces"), item.timeWindow));
      }
      if(item.leftOut > 0)
        out.push_back(fmt::format("{}: {} left out ({})", name, item.leftOut, item.leftOutWhy));
    }
    return out;
  }

  void Viewport3DNode::setPoseTrack(const std::string &name, PoseTrack3D track)
  {
    const size_t n = track.times.size();
    if(track.rotations.size() != n || track.centres.size() != n)
      throw std::invalid_argument("setPoseTrack: times, rotations and centres must be the same size");
    if(!std::is_sorted(track.times.begin(), track.times.end()))
      throw std::invalid_argument("setPoseTrack: times must increase");
    if(!(track.size > 0)) {
      // 1/20 of the path's size, or 0.1 for a track that stays put.
      Eigen::Vector3f lo = Eigen::Vector3f::Constant(std::numeric_limits<float>::infinity());
      Eigen::Vector3f hi = -lo;
      for(const auto &c : track.centres) {
        lo = lo.cwiseMin(c);
        hi = hi.cwiseMax(c);
      }
      const float across = n == 0 ? 0.0f : (hi - lo).norm();
      track.size = across > 0 ? across / 20.0f : 0.1f;
    }
    // The path through the centres.
    Scene3DItem path;
    path.kind = Scene3DItem::Kind::Lines;
    path.positions = track.centres;
    path.colour = track.pathColour;
    for(size_t i = 1; i < n; ++i)
      path.indices.insert(path.indices.end(), {uint32_t(i - 1), uint32_t(i)});
    setItem(name, std::move(path));
    auto &entry = mTracks[name];
    entry.track = std::move(track);
    drawCamera(name, entry);
  }

  std::optional<size_t> Viewport3DNode::poseShown(const std::string &name) const
  {
    const auto at = mTracks.find(name);
    return at == mTracks.end() ? std::nullopt : at->second.shown;
  }

  void Viewport3DNode::drawCamera(const std::string &name, Track &track)
  {
    const PoseTrack3D &t = track.track;
    track.shown = nearestTime(t.times, mTime);
    Scene3DItem outline;
    outline.kind = Scene3DItem::Kind::Lines;
    outline.colour = t.colour;
    if(track.shown) {
      const size_t i = *track.shown;
      const Eigen::Matrix3f &r = t.rotations[i];
      const Eigen::Vector3f &c = t.centres[i];
      const float halfH = 0.5f * t.size / std::max(t.aspect, 0.01f);
      const Eigen::Vector3f fwd = t.size * r.col(2), right = 0.5f * t.size * r.col(0), down = halfH * r.col(1);
      // The centre, the image's corners, and a triangle over its top edge to say which way is up.
      outline.positions = {c, c + fwd - right - down, c + fwd + right - down, c + fwd + right + down, c + fwd - right + down,
                           c + fwd - 1.6f * down};
      outline.indices = {0, 1, 0, 2, 0, 3, 0, 4, 1, 2, 2, 3, 3, 4, 4, 1, 1, 5, 5, 2};
    }
    // Not through setItem() when the view has nothing else: the outline alone mustn't fit the camera to itself.
    mItems.insert_or_assign(name + " camera", std::move(outline));
    mVersions[name + " camera"] = ++mLastVersion;
  }

  const char *toString(UpAxis up) noexcept
  {
    switch(up) {
      case UpAxis::PlusY: return "+Y";
      case UpAxis::MinusY: return "-Y";
      case UpAxis::PlusZ: return "+Z";
      case UpAxis::MinusZ: return "-Z";
    }
    return "+Y";
  }

  std::optional<UpAxis> parseUpAxis(std::string_view text) noexcept
  {
    std::string t;
    for(char c : text)
      t += char(std::toupper(static_cast<unsigned char>(c)));
    if(t == "+Y" || t == "Y")
      return UpAxis::PlusY;
    if(t == "-Y")
      return UpAxis::MinusY;
    if(t == "+Z" || t == "Z")
      return UpAxis::PlusZ;
    if(t == "-Z")
      return UpAxis::MinusZ;
    return std::nullopt;
  }

  Eigen::Matrix3f upRotation(UpAxis up) noexcept
  {
    // Rows are the view's x, y (up) and z in world coordinates; each a right-handed turn about x.
    Eigen::Matrix3f r;
    switch(up) {
      case UpAxis::PlusY: r << 1, 0, 0, 0, 1, 0, 0, 0, 1; break;
      case UpAxis::MinusY: r << 1, 0, 0, 0, -1, 0, 0, 0, -1; break;
      case UpAxis::PlusZ: r << 1, 0, 0, 0, 0, 1, 0, -1, 0; break;
      case UpAxis::MinusZ: r << 1, 0, 0, 0, 0, -1, 0, 1, 0; break;
    }
    return r;
  }

  bool Viewport3DNode::setPointSize(const std::string &name, float pixels)
  {
    auto at = mItems.find(name);
    if(at == mItems.end() || at->second.kind != Scene3DItem::Kind::Points)
      return false;
    at->second.pointSize = std::isfinite(pixels) ? std::clamp(pixels, 1.0f, 64.0f) : 1.0f;
    return true;
  }

  void Viewport3DNode::setVisible(const std::string &name, bool show)
  {
    if(show)
      mHidden.erase(name);
    else
      mHidden.insert(name);
  }

  void Viewport3DNode::setUp(UpAxis up)
  {
    // The same world point stays the target.
    const Eigen::Vector3f world = upRotation(mUp).transpose() * camera.target;
    mUp = up;
    camera.target = upRotation(mUp) * world;
  }

  std::optional<Range<float, 3>> Viewport3DNode::bounds() const
  {
    std::optional<Range<float, 3>> all;
    for(const auto &[name, item] : mItems) {
      if(mHidden.contains(name))
        continue;
      const auto b = item.bounds();
      if(!b)
        continue;
      if(!all) {
        all = b;
        continue;
      }
      for(unsigned i = 0; i < 3; ++i) {
        (*all)[i].involve((*b)[i]);
      }
    }
    return all;
  }

  namespace
  {
    //! The box from the (1 - keep) / 2 quantile to the (1 + keep) / 2 of positions, axis by axis.
    std::optional<Range<float, 3>> quantileBox(std::array<std::vector<float>, 3> &along, float keep);
  }// namespace

  std::optional<Range<float, 3>> Viewport3DNode::bounds(float keep) const
  {
    if(!(keep < 1.0f))
      return bounds();
    std::array<std::vector<float>, 3> along;
    for(const auto &[name, item] : mItems)
      if(!mHidden.contains(name))
        for(const auto &p : item.positions)
        if(p.allFinite())
          for(unsigned i = 0; i < 3; ++i)
            along[i].push_back(p[i]);
    return quantileBox(along, keep);
  }

  bool Viewport3DNode::hasTimeWindow() const
  {
    return std::ranges::any_of(mItems, [&](const auto &entry) {
      return !mHidden.contains(entry.first) && !entry.second.times.empty() && !std::isinf(entry.second.timeWindow);
    });
  }

  std::optional<Range<float, 3>> Viewport3DNode::shownBounds(float keep) const
  {
    std::array<std::vector<float>, 3> along;
    const auto add = [&](const Eigen::Vector3f &p) {
      if(p.allFinite())
        for(unsigned i = 0; i < 3; ++i)
          along[i].push_back(p[i]);
    };
    // With a time window anywhere, only what follows the time: the items with windows (those of their points or
    // faces drawn) and each pose track's camera at the time, not its whole path or other untimed items.
    const bool followTime = hasTimeWindow();
    for(const auto &[name, item] : mItems) {
      if(mHidden.contains(name))
        continue;
      if(followTime) {
        const bool timedItem = !item.times.empty() && !std::isinf(item.timeWindow);
        const bool poseCamera = name.ends_with(" camera") && mTracks.contains(name.substr(0, name.size() - 7));
        if(!timedItem && !poseCamera)
          continue;
      }
      if(item.times.empty()) {
        for(const auto &p : item.positions)
          add(p);
      } else if(item.kind == Scene3DItem::Kind::Lines) {
        const auto [first, last] = shownPoints(item);
        for(size_t i = 2 * first; i < 2 * last; ++i)
          if(item.indices[i] < item.positions.size())
            add(item.positions[item.indices[i]]);
      } else if(item.kind == Scene3DItem::Kind::Points) {
        const auto [first, last] = shownPoints(item);
        for(size_t i = first; i < last; ++i)
          add(item.positions[i]);
      } else if(item.textured()) {
        for(size_t t = 0; t + 1 < item.textureFaces.size(); ++t) {
          const auto [first, last] = shownIn(item, item.textureFaces[t], item.textureFaces[t + 1]);
          for(size_t i = 3 * first; i < 3 * last; ++i)
            add(item.positions[i]);
        }
      } else {
        const auto [first, last] = shownPoints(item);
        for(size_t i = 3 * first; i < 3 * last; ++i)
          if(item.indices[i] < item.positions.size())
            add(item.positions[item.indices[i]]);
      }
    }
    return quantileBox(along, keep);
  }

  void Viewport3DNode::fitShown()
  {
    if(const auto box = shownBounds(fitKeep))
      fitCamera(*box);
  }

  namespace
  {
    std::optional<Range<float, 3>> quantileBox(std::array<std::vector<float>, 3> &along, float keep)
    {
    keep = std::isnan(keep) ? 1.0f : std::clamp(keep, 0.0f, 1.0f);
    const size_t n = along[0].size();
    if(n == 0)
      return std::nullopt;
    // The quantiles, rounded outwards to whole positions.
    const float lose = 0.5f * (1.0f - keep) * float(n - 1);
    const auto lo = size_t(std::floor(lose));
    const size_t hi = std::max(lo, n - 1 - size_t(std::floor(lose)));
    Eigen::Vector3f low;
    Eigen::Vector3f high;
    for(unsigned i = 0; i < 3; ++i) {
      auto &v = along[i];
      std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(lo), v.end());
      low[i] = v[lo];
      std::nth_element(v.begin() + std::ptrdiff_t(lo), v.begin() + std::ptrdiff_t(hi), v.end());
      high[i] = v[hi];
    }
    return Range<float, 3>(Point<float, 3>(low), Point<float, 3>(high));
    }
  }// namespace

  void Viewport3DNode::fitCamera()
  {
    if(const auto box = bounds(fitKeep))
      fitCamera(*box);
  }

  void Viewport3DNode::fitCamera(const Range<float, 3> &box)
  {
    // The box in the view's coordinates: the up rotations only swap and negate axes, so it stays a box.
    const Eigen::Matrix3f r = upRotation(mUp);
    const Eigen::Vector3f size = r.cwiseAbs() * box.size();
    camera.target = r * box.center();
    // A scene of one point has no size: show a little around it (a thousandth of its distance from the origin,
    // or a unit at the origin) rather than a view too small for floats to tell the camera from its target.
    const float extent = 0.5f * size.norm();
    const float scale = std::max(extent, camera.target.norm());
    const float radius = std::max(extent, scale > 0 ? 1e-3f * scale : 1.0f);
    // Far enough for the bounding sphere to fit the narrower of the two fields of view.
    const float halfFov = 0.5f * std::min(camera.fovY, 2.0f * std::atan(std::tan(0.5f * camera.fovY) * std::min(camera.aspect, 1.0f)));
    camera.distance = radius / std::sin(halfFov) * 1.05f;
    camera.minDistance = radius * 1e-3f;
    camera.maxDistance = std::max(camera.maxDistance, camera.distance * 100.0f);
    // A grid of tens of cells across the items: a power of ten a cell.
    gridCellSize = std::pow(10.0f, std::round(std::log10(radius / 5.0f)));
    gridHalfCells = std::clamp(int(std::ceil(2.0f * radius / gridCellSize)), 1, 200);
  }

  void Viewport3DNode::setDepthRange()
  {
    // Near and far planes just around everything there is (the items and the grid) from where the camera is.
    // The grid is centred on the origin; reach is how far from the target anything is.
    float reach = camera.target.norm() + float(gridHalfCells) * gridCellSize * std::numbers::sqrt2_v<float>;
    if(const auto box = bounds())
      reach = std::max(reach, (upRotation(mUp) * box->center() - camera.target).norm() + 0.5f * box->size().norm());
    camera.nearZ = std::max(camera.distance - reach, camera.distance * 1e-3f);
    camera.farZ = camera.distance + reach;
  }

  void Viewport3DNode::setViewportRect(int x, int y, int w, int h) noexcept
  {
    rect = {x, y, w, h};
    if(w > 0 && h > 0) {
      camera.aspect = static_cast<float>(w) / static_cast<float>(h);
    }
  }

  bool Viewport3DNode::updateGpu()
  {
#if defined(RAVL2_WITH_BGFX)
    mNotDrawn.clear();
    const bgfx::ProgramHandle program = shared().get();
    if(!bgfx::isValid(program)) {
      mNotDrawn = "No 3D shaders for this renderer: grid only";
      return false;
    }
    if(!mGpu)
      mGpu = std::make_unique<Gpu>();
    Gpu &gpu = *mGpu;
    // Buffers for the items that are new or changed; those of items that have gone are freed.
    std::erase_if(gpu.items, [&](const auto &entry) { return !mItems.contains(entry.first); });
    for(const auto &[name, item] : mItems) {
      const unsigned version = mVersions.at(name);
      auto at = gpu.items.find(name);
      if(at == gpu.items.end() || at->second.first != version)
        gpu.items.insert_or_assign(name, std::pair<unsigned, GpuItem>(version, GpuItem(item)));
    }
    if(gpu.gridCellSize != gridCellSize || gpu.gridHalfCells != gridHalfCells || gpu.gridUp != mUp) {
      Scene3DItem lines;
      lines.kind = Scene3DItem::Kind::Lines;
      const float extent = float(gridHalfCells) * gridCellSize;
      for(int i = -gridHalfCells; i <= gridHalfCells; ++i) {
        const float at = float(i) * gridCellSize;
        // A line along the view's z at this x, and one along x at this z; the axes in colour, by the world axis
        // each is (x red, y green, z blue): the view's z is the world's z with y up, its y with z up. IM_COL32 order.
        const uint32_t plain = i % 10 == 0 ? 0xff9a9a9au : 0xff5a5a5au;
        const bool zUp = mUp == UpAxis::PlusZ || mUp == UpAxis::MinusZ;
        const uint32_t lineAlongZ = i == 0 ? (zUp ? 0xff40c040u : 0xffdc8040u) : plain;// at x = 0: the z (or y) axis
        const uint32_t lineAlongX = i == 0 ? 0xff4040dcu : plain;// at z = 0: the x axis
        for(const auto &[a, b, c] : {std::tuple {Eigen::Vector3f(at, 0, -extent), Eigen::Vector3f(at, 0, extent), lineAlongZ},
                                     std::tuple {Eigen::Vector3f(-extent, 0, at), Eigen::Vector3f(extent, 0, at), lineAlongX}}) {
          lines.indices.push_back(uint32_t(lines.positions.size()));
          lines.positions.push_back(a);
          lines.indices.push_back(uint32_t(lines.positions.size()));
          lines.positions.push_back(b);
          lines.colours.push_back(c);
          lines.colours.push_back(c);
        }
      }
      gpu.grid = GpuItem(lines);
      gpu.gridCellSize = gridCellSize;
      gpu.gridHalfCells = gridHalfCells;
      gpu.gridUp = mUp;
    }

    return true;
#else
    mNotDrawn = "Built without bgfx: grid only";
    return false;
#endif
  }

  std::optional<uint16_t> Viewport3DNode::drawInto(RenderTarget3DPtr &targetPtr, int width, int height,
                                                   const Eigen::Matrix4f &viewMatrix, const Eigen::Matrix4f &proj, bool grid,
                                                   const std::set<std::string> &skip, bool &flipY)
  {
#if defined(RAVL2_WITH_BGFX)
    flipY = false;
    if(!mGpu)
      return std::nullopt;
    Gpu &gpu = *mGpu;
    if(!targetPtr)
      targetPtr.reset(new RenderTarget3D);
    RenderTarget3D &target = *targetPtr;
    if(!target.ready(width, height, mNotDrawn))
      return std::nullopt;
    const bgfx::ProgramHandle program = shared().get();
    const bgfx::ViewId view = *target.viewId;
    bgfx::setViewName(view, "3D view");
    bgfx::setViewFrameBuffer(view, target.frameBuffer);
    bgfx::setViewRect(view, 0, 0, uint16_t(width), uint16_t(height));
    bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x202428ff, 1.0f, 0);
    bgfx::setViewTransform(view, viewMatrix.data(), proj.data());
    bgfx::touch(view);

    const uint64_t common = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
    // The items in world coordinates, turned into the view's; the grid is in the view's already.
    Eigen::Matrix4f model = Eigen::Matrix4f::Identity();
    model.topLeftCorner<3, 3>() = upRotation(mUp);
    auto submit = [&](GpuItem &item, bool world, const Scene3DItem *source) {
      if(!bgfx::isValid(item.vertices))
        return;
      // Textured triangles: each texture's faces, with their texture, unlit.
      if(item.textured) {
        const bgfx::ProgramHandle texProgram = shared().texProgram;
        if(source == nullptr || !bgfx::isValid(texProgram))
          return;
        for(size_t t = 0; t < item.textures.size() && t + 1 < source->textureFaces.size(); ++t) {
          // The faces near the time (all, without times): one run of this texture's.
          const auto [first, last] = shownIn(*source, source->textureFaces[t], source->textureFaces[t + 1]);
          if(first >= last || !bgfx::isValid(item.textures[t]))
            continue;
          bgfx::setVertexBuffer(0, item.vertices, uint32_t(3 * first), uint32_t(3 * (last - first)));
          bgfx::setTexture(0, shared().texSampler, item.textures[t]);
          bgfx::setState(common);
          if(world)
            bgfx::setTransform(model.data());
          bgfx::submit(view, texProgram);
        }
        return;
      }
      // Points bigger than a pixel: squares, sized in the vertex shader.
      const float pointSize = source != nullptr && item.kind == Scene3DItem::Kind::Points ? source->pointSize : 1.0f;
      // Points with times: those near the current time, one run of the buffer.
      // Points, and faces of meshes, with times: those near the time, one run of the buffer.
      const bool timed = source != nullptr && !source->times.empty();
      const auto [first, last] = source != nullptr ? shownPoints(*source) : std::pair<size_t, size_t>(0, 0);
      if(timed && first >= last)
        return;
      if(pointSize > 1.0f) {
        item.makeSquares(*source);
        if(bgfx::isValid(item.squares) && bgfx::isValid(item.squareIndices)) {
          const float params[4] = {0.0f, pointSize, 1.0f / float(width), 1.0f / float(height)};
          bgfx::setUniform(shared().params, params);
          bgfx::setVertexBuffer(0, item.squares);
          bgfx::setIndexBuffer(item.squareIndices, uint32_t(6 * first), uint32_t(6 * (last - first)));
          bgfx::setState(common);
          if(world)
            bgfx::setTransform(model.data());
          bgfx::submit(view, program);
          return;
        }
      }
      // Triangles and lines are drawn by their indices: none (every face left out) draws nothing.
      if(item.kind != Scene3DItem::Kind::Points && !bgfx::isValid(item.indices))
        return;
      uint64_t state = common;
      float lit = 0.0f;
      switch(item.kind) {
        case Scene3DItem::Kind::Triangles: lit = 1.0f; break;// no culling: open and inside out meshes show
        case Scene3DItem::Kind::Points: state |= BGFX_STATE_PT_POINTS; break;
        case Scene3DItem::Kind::Lines: state |= BGFX_STATE_PT_LINES; break;
      }
      const float params[4] = {lit, 0, 0, 0};
      bgfx::setUniform(shared().params, params);
      if(item.kind == Scene3DItem::Kind::Points)
        bgfx::setVertexBuffer(0, item.vertices, uint32_t(first), uint32_t(last - first));
      else
        bgfx::setVertexBuffer(0, item.vertices);
      if(bgfx::isValid(item.indices)) {
        if(timed && item.kind == Scene3DItem::Kind::Triangles)
          bgfx::setIndexBuffer(item.indices, uint32_t(3 * first), uint32_t(3 * (last - first)));
        else if(timed && item.kind == Scene3DItem::Kind::Lines)
          bgfx::setIndexBuffer(item.indices, uint32_t(2 * first), uint32_t(2 * (last - first)));
        else
          bgfx::setIndexBuffer(item.indices);
      }
      bgfx::setState(state);
      if(world)
        bgfx::setTransform(model.data());
      bgfx::submit(view, program);
    };
    if(grid)
      submit(gpu.grid, false, nullptr);
    for(auto &[name, entry] : gpu.items)
      if(!mHidden.contains(name) && !skip.contains(name))
        submit(entry.second, true, &mItems.at(name));
    flipY = bgfx::getCaps()->originBottomLeft;
    return target.colour.idx;
#else
    (void)targetPtr;
    (void)width;
    (void)height;
    (void)viewMatrix;
    (void)proj;
    (void)grid;
    (void)skip;
    flipY = false;
    return std::nullopt;
#endif
  }

  std::optional<uint16_t> Viewport3DNode::renderToTexture(int width, int height, bool &flipY)
  {
    flipY = false;
    if(width < 1 || height < 1 || !updateGpu())
      return std::nullopt;
    camera.aspect = float(width) / float(height);
    setDepthRange();
#if defined(RAVL2_WITH_BGFX)
    return drawInto(mTarget, width, height, camera.buildViewMatrix(), rendererProjection(camera), true, {}, flipY);
#else
    return std::nullopt;
#endif
  }

  std::optional<Eigen::Vector2f> Viewport3DNode::toPixel(const Eigen::Vector3f &world) const
  {
    if(rect.w <= 0 || rect.h <= 0)
      return std::nullopt;
    OrbitCamera cam = camera;
    cam.aspect = float(rect.w) / float(rect.h);
    const Eigen::Vector4f clip = cam.buildProjMatrix() * cam.buildViewMatrix() * (upRotation(mUp) * world).homogeneous();
    if(!(clip.w() > 0.0f))
      return std::nullopt;
    return Eigen::Vector2f((clip.x() / clip.w() + 1.0f) * 0.5f * float(rect.w), (1.0f - clip.y() / clip.w()) * 0.5f * float(rect.h));
  }

  std::optional<Viewport3DNode::PathPick> Viewport3DNode::pickPath(float x, float y, float radius) const
  {
    if(rect.w <= 0 || rect.h <= 0)
      return std::nullopt;
    OrbitCamera cam = camera;
    cam.aspect = float(rect.w) / float(rect.h);
    const Eigen::Matrix4f m = cam.buildProjMatrix() * cam.buildViewMatrix();
    const Eigen::Matrix3f u = upRotation(mUp);
    const Eigen::Vector2f at(x, y);
    // Each pass: its point nearest on screen.
    std::vector<PathPick> passes;
    for(const auto &[name, entry] : mTracks) {
      if(mHidden.contains(name))
        continue;
      const PoseTrack3D &t = entry.track;
      // Each pose's pixel and clip w (none behind the camera).
      std::vector<Eigen::Vector3f> px(t.centres.size());
      for(size_t i = 0; i < t.centres.size(); ++i) {
        const Eigen::Vector4f clip = m * (u * t.centres[i]).homogeneous();
        px[i] = Eigen::Vector3f((clip.x() / clip.w() + 1.0f) * 0.5f * float(rect.w), (1.0f - clip.y() / clip.w()) * 0.5f * float(rect.h), clip.w());
      }
      // Along the path, pose, segment, pose...: a pass is a run of them within reach.
      std::optional<PathPick> pass;
      const auto endPass = [&]() {
        if(pass)
          passes.push_back(std::move(*pass));
        pass.reset();
      };
      const auto consider = [&](float pixels, double time, const Eigen::Vector3f &world, const Eigen::Vector2f &pixel) {
        if(pixels > radius) {
          endPass();
          return;
        }
        if(!pass || pixels < pass->pixels)
          pass = PathPick {name, time, pixels, world, pixel, 0};
      };
      for(size_t i = 0; i < px.size(); ++i) {
        if(!(px[i].z() > 0.0f)) {
          endPass();
          continue;
        }
        consider((px[i].head<2>() - at).norm(), t.times[i], t.centres[i], px[i].head<2>());
        if(i + 1 == px.size() || !(px[i + 1].z() > 0.0f))
          continue;
        // The nearest point on the segment on screen, then its place along the segment in 3D (perspective
        // undone with the clip w at each end), for the time between the two poses.
        const Eigen::Vector2f a = px[i].head<2>();
        const Eigen::Vector2f d = px[i + 1].head<2>() - a;
        const float len2 = d.squaredNorm();
        if(len2 <= 0.0f)
          continue;
        const float s = std::clamp((at - a).dot(d) / len2, 0.0f, 1.0f);
        const float w0 = px[i].z();
        const float w1 = px[i + 1].z();
        const float along = (s / w1) / ((1.0f - s) / w0 + s / w1);
        consider((a + s * d - at).norm(), t.times[i] + double(along) * (t.times[i + 1] - t.times[i]),
                 t.centres[i] + along * (t.centres[i + 1] - t.centres[i]), a + s * d);
      }
      endPass();
    }
    if(passes.empty())
      return std::nullopt;
    // The pass nearest the time; of two as near, the nearer on screen.
    const auto best = std::min_element(passes.begin(), passes.end(), [&](const PathPick &p, const PathPick &q) {
      const double dp = std::abs(p.time - mTime);
      const double dq = std::abs(q.time - mTime);
      return dp != dq ? dp < dq : p.pixels < q.pixels;
    });
    PathPick pick = *best;
    pick.passes = passes.size();
    return pick;
  }

  const PoseTrack3D *Viewport3DNode::poseTrack(const std::string &track) const
  {
    const auto at = mTracks.find(track);
    return at == mTracks.end() ? nullptr : &at->second.track;
  }

  std::optional<size_t> Viewport3DNode::poseAt(const std::string &track) const
  {
    const PoseTrack3D *t = poseTrack(track);
    return t == nullptr ? std::nullopt : nearestTime(t->times, mTime);
  }

  std::optional<uint16_t> Viewport3DNode::renderFromPose(RenderTarget3DPtr &target, const std::string &track,
                                                         const CameraIntrinsics &k, int width, int height, bool &flipY)
  {
    flipY = false;
    const auto pose = poseAt(track);
    if(width < 1 || height < 1 || !pose || !k.valid() || !updateGpu())
      return std::nullopt;
    const PoseTrack3D &t = *poseTrack(track);
    const Eigen::Matrix3f &r = t.rotations[*pose];
    const Eigen::Vector3f &c = t.centres[*pose];
    // Depth: out to the far corner of everything, in to a small part of that (5000:1 suits 24-bit depth).
    float farZ = 1.0f;
    if(const auto box = bounds())
      for(int corner = 0; corner < 8; ++corner) {
        const Eigen::Vector3f p((corner & 1) ? box->max(0) : box->min(0), (corner & 2) ? box->max(1) : box->min(1),
                                (corner & 4) ? box->max(2) : box->min(2));
        farZ = std::max(farZ, 1.01f * (p - c).norm());
      }
    const float nearZ = farZ / 5000.0f;
#if defined(RAVL2_WITH_BGFX)
    const bool minusOneToOne = bgfx::getCaps()->homogeneousDepth;
#else
    const bool minusOneToOne = false;
#endif
    return drawInto(target, width, height, cameraViewMatrix(r, c, mUp), cameraProjection(k, nearZ, farZ, minusOneToOne),
                    false, {track, track + " camera"}, flipY);
  }

  Eigen::Matrix4f cameraViewMatrix(const Eigen::Matrix3f &r, const Eigen::Vector3f &c, UpAxis up)
  {
    // Items are drawn turned by the up rotation U (the model matrix), so a world point p reaches the view as U p:
    // the camera's coordinates are r^T (U^T q - c) for a point q of the view's.
    const Eigen::Matrix3f u = upRotation(up);
    Eigen::Matrix4f m = Eigen::Matrix4f::Identity();
    m.topLeftCorner<3, 3>() = r.transpose() * u.transpose();
    m.topRightCorner<3, 1>() = -(r.transpose() * c);
    return m;
  }

  Eigen::Matrix4f cameraProjection(const CameraIntrinsics &k, float nearZ, float farZ, bool minusOneToOne)
  {
    // Pixel x (its centre; the image spans -0.5 to width - 0.5) to x across the target, -1 to 1; pixel y, down, to
    // y up the target; the camera's z (ahead) is w.
    const float w = float(k.width);
    const float h = float(k.height);
    Eigen::Matrix4f p = Eigen::Matrix4f::Zero();
    p(0, 0) = 2.0f * k.fx / w;
    p(0, 2) = (2.0f * k.cx + 1.0f) / w - 1.0f;
    p(1, 1) = -2.0f * k.fy / h;
    p(1, 2) = 1.0f - (2.0f * k.cy + 1.0f) / h;
    if(minusOneToOne) {
      p(2, 2) = (farZ + nearZ) / (farZ - nearZ);
      p(2, 3) = -2.0f * farZ * nearZ / (farZ - nearZ);
    } else {
      p(2, 2) = farZ / (farZ - nearZ);
      p(2, 3) = -farZ * nearZ / (farZ - nearZ);
    }
    p(3, 2) = 1.0f;
    return p;
  }

  void Viewport3DNode::prepare(RenderContext &)
  {
  }

  void Viewport3DNode::render(RenderContext &)
  {
  }

  void shutdownRender3D()
  {
#if defined(RAVL2_WITH_BGFX)
    shared().release();
#endif
  }

}// namespace Ravl2::DebugDisplay
