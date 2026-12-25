#include "Ravl2/Display/Viewport3DNode.hh"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>
#include <utility>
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
#endif
#endif

namespace Ravl2::DebugDisplay
{
  std::optional<Range<float, 3>> Scene3DItem::bounds() const
  {
    if(positions.empty())
      return std::nullopt;
    Eigen::Vector3f lo = positions.front();
    Eigen::Vector3f hi = lo;
    for(const auto &p : positions) {
      lo = lo.cwiseMin(p);
      hi = hi.cwiseMax(p);
    }
    return Range<float, 3>(Point<float, 3>(lo), Point<float, 3>(hi));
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
      uint16_t nextViewId = 10;//!< Views below ImGui's (255), so their textures are drawn before it reads them.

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
        program = BGFX_INVALID_HANDLE;
        params = BGFX_INVALID_HANDLE;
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
    Scene3DItem::Kind kind = Scene3DItem::Kind::Triangles;

    GpuItem() = default;
    GpuItem(const GpuItem &) = delete;
    GpuItem &operator=(const GpuItem &) = delete;
    GpuItem(GpuItem &&other) noexcept : vertices(other.vertices), indices(other.indices), kind(other.kind)
    {
      other.vertices = BGFX_INVALID_HANDLE;
      other.indices = BGFX_INVALID_HANDLE;
    }
    GpuItem &operator=(GpuItem &&other) noexcept
    {
      std::swap(vertices, other.vertices);// other frees what this had
      std::swap(indices, other.indices);
      kind = other.kind;
      return *this;
    }
    ~GpuItem()
    {
      if(bgfx::isValid(vertices))
        bgfx::destroy(vertices);
      if(bgfx::isValid(indices))
        bgfx::destroy(indices);
    }

    explicit GpuItem(const Scene3DItem &item) : kind(item.kind)
    {
      if(item.positions.empty())
        return;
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
  struct Viewport3DNode::Gpu {
#if defined(RAVL2_WITH_BGFX)
    bgfx::FrameBufferHandle frameBuffer = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle colour = BGFX_INVALID_HANDLE;
    int width = 0;
    int height = 0;
    std::vector<GpuItem> items;
    std::optional<unsigned> itemsFor;//!< The mItemsChanged count 'items' were made for.
    GpuItem grid;
    float gridCellSize = 0;
    int gridHalfCells = -1;

    ~Gpu()
    {
      if(bgfx::isValid(frameBuffer))
        bgfx::destroy(frameBuffer);// and its textures
    }
#endif
  };

  Viewport3DNode::Viewport3DNode() = default;
  Viewport3DNode::~Viewport3DNode() = default;

  void Viewport3DNode::setItem(const std::string &name, Scene3DItem item)
  {
    const bool wasEmpty = !bounds().has_value();
    mItems[name] = std::move(item);
    mItemsChanged++;
    if(wasEmpty)
      fitCamera();
  }

  bool Viewport3DNode::removeItem(const std::string &name)
  {
    if(mItems.erase(name) == 0)
      return false;
    mItemsChanged++;
    return true;
  }

  std::optional<Range<float, 3>> Viewport3DNode::bounds() const
  {
    std::optional<Range<float, 3>> all;
    for(const auto &[name, item] : mItems) {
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

  void Viewport3DNode::fitCamera()
  {
    const auto box = bounds();
    if(!box)
      return;
    const Eigen::Vector3f size = box->size();
    const float radius = std::max(0.5f * size.norm(), 1e-6f);
    camera.target = box->center();
    // Far enough for the bounding sphere to fit the narrower of the two fields of view.
    const float halfFov = 0.5f * std::min(camera.fovY, 2.0f * std::atan(std::tan(0.5f * camera.fovY) * std::min(camera.aspect, 1.0f)));
    camera.distance = radius / std::sin(halfFov) * 1.05f;
    camera.minDistance = radius * 1e-3f;
    camera.maxDistance = std::max(camera.maxDistance, camera.distance * 100.0f);
    // A grid of tens of cells across the items: a power of ten a cell.
    gridCellSize = std::pow(10.0f, std::round(std::log10(radius / 5.0f)));
    gridHalfCells = int(std::ceil(2.0f * radius / gridCellSize));
  }

  void Viewport3DNode::setDepthRange()
  {
    // Near and far planes just around everything there is (the items and the grid) from where the camera is.
    // The grid is centred on the origin; reach is how far from the target anything is.
    float reach = camera.target.norm() + float(gridHalfCells) * gridCellSize * std::numbers::sqrt2_v<float>;
    if(const auto box = bounds())
      reach = std::max(reach, (box->center() - camera.target).norm() + 0.5f * box->size().norm());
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

  std::optional<uint16_t> Viewport3DNode::renderToTexture(int width, int height, bool &flipY)
  {
#if defined(RAVL2_WITH_BGFX)
    flipY = false;
    if(width < 1 || height < 1)
      return std::nullopt;
    const bgfx::ProgramHandle program = shared().get();
    if(!bgfx::isValid(program))
      return std::nullopt;
    if(!mGpu)
      mGpu = std::make_unique<Gpu>();
    Gpu &gpu = *mGpu;
    if(!viewId) {
      if(shared().nextViewId >= 250) {
        SPDLOG_WARN("DebugDisplay: too many 3D views; this one isn't drawn");
        return std::nullopt;
      }
      viewId = shared().nextViewId++;
    }

    // The target, remade when the view changes size.
    if(!bgfx::isValid(gpu.frameBuffer) || gpu.width != width || gpu.height != height) {
      if(bgfx::isValid(gpu.frameBuffer))
        bgfx::destroy(gpu.frameBuffer);
      const uint64_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
      gpu.colour = bgfx::createTexture2D(uint16_t(width), uint16_t(height), false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT | clamp);
      bgfx::TextureFormat::Enum depthFormat = bgfx::TextureFormat::D24S8;
      for(auto f : {bgfx::TextureFormat::D24S8, bgfx::TextureFormat::D32F, bgfx::TextureFormat::D16}) {
        if(bgfx::isTextureValid(0, false, 1, f, BGFX_TEXTURE_RT_WRITE_ONLY)) {
          depthFormat = f;
          break;
        }
      }
      const bgfx::TextureHandle depth = bgfx::createTexture2D(uint16_t(width), uint16_t(height), false, 1, depthFormat, BGFX_TEXTURE_RT_WRITE_ONLY);
      const bgfx::TextureHandle attachments[] = {gpu.colour, depth};
      gpu.frameBuffer = bgfx::createFrameBuffer(2, attachments, true);
      gpu.width = width;
      gpu.height = height;
    }

    // Buffers, remade when the items change.
    if(gpu.itemsFor != mItemsChanged) {
      gpu.items.clear();
      for(const auto &[name, item] : mItems)
        gpu.items.emplace_back(item);
      gpu.itemsFor = mItemsChanged;
    }
    if(gpu.gridCellSize != gridCellSize || gpu.gridHalfCells != gridHalfCells) {
      Scene3DItem lines;
      lines.kind = Scene3DItem::Kind::Lines;
      const float extent = float(gridHalfCells) * gridCellSize;
      for(int i = -gridHalfCells; i <= gridHalfCells; ++i) {
        const float at = float(i) * gridCellSize;
        // A line along z at this x, and one along x at this z; the axes in colour (x red, z blue). IM_COL32 order.
        const uint32_t plain = i % 10 == 0 ? 0xff9a9a9au : 0xff5a5a5au;
        const uint32_t lineAlongZ = i == 0 ? 0xffdc8040u : plain;// at x = 0: the z axis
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
    }

    const bgfx::ViewId view = *viewId;
    camera.aspect = float(width) / float(height);
    setDepthRange();
    const Eigen::Matrix4f viewMatrix = camera.buildViewMatrix();
    const Eigen::Matrix4f proj = rendererProjection(camera);
    bgfx::setViewName(view, "3D view");
    bgfx::setViewFrameBuffer(view, gpu.frameBuffer);
    bgfx::setViewRect(view, 0, 0, uint16_t(width), uint16_t(height));
    bgfx::setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x202428ff, 1.0f, 0);
    bgfx::setViewTransform(view, viewMatrix.data(), proj.data());
    bgfx::touch(view);

    const uint64_t common = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS;
    auto submit = [&](const GpuItem &item) {
      if(!bgfx::isValid(item.vertices))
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
      bgfx::setVertexBuffer(0, item.vertices);
      if(bgfx::isValid(item.indices))
        bgfx::setIndexBuffer(item.indices);
      bgfx::setState(state);
      bgfx::submit(view, program);
    };
    submit(gpu.grid);
    for(const auto &item : gpu.items)
      submit(item);
    flipY = bgfx::getCaps()->originBottomLeft;
    return gpu.colour.idx;
#else
    (void)width;
    (void)height;
    flipY = false;
    return std::nullopt;
#endif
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
