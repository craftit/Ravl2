
#include <tuple>
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>
#include <spdlog/spdlog.h>
#include <thread>
#include <SDL2/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "Ravl2/EntryPnt.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/Image2DNode.hh"
#include "Ravl2/Display/Normalization.hh"
#include "Ravl2/ThreadedQueue.hh"

#include "Ravl2/Display/Backends/BGFXContext.hh"
#include "Ravl2/Display/Backends/ImguiBgfxBridge.hh"
#include "Ravl2/Display/Ui/Dockspace.hh"
#include "Ravl2/Display/Ui/ControlsPanel.hh"
#include "Ravl2/Display/Ui/ChannelWindows.hh"
#include "Ravl2/Display/Ui/StatusBar.hh"
#include "Ravl2/Display/Ui/Plots.hh"
#include "Ravl2/Display/Ui/Checks.hh"
#include "Ravl2/Display/Ui/Scale.hh"
#include "Ravl2/Display/Ui/Timeline.hh"
#include "Ravl2/Display/Timeline.hh"
#include "Ravl2/Display/InputController2D.hh"

#if defined(RAVL2_WITH_BGFX)
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#endif

#if defined(RAVL2_WITH_BGFX)
namespace
{

  struct NonImGuiBgfxRenderer {
    bgfx::ProgramHandle program {bgfx::kInvalidHandle};
    bgfx::UniformHandle uSampler {bgfx::kInvalidHandle};
    bgfx::VertexLayout layout {};
    bool initialized = false;

    static const char *shaderDir() noexcept
    {
#ifdef RAVL2_SHADER_DIR
      return RAVL2_SHADER_DIR;
#else
      return "";
#endif
    }

    static std::string shaderPath(const char *base)
    {
      const bgfx::RendererType::Enum rt = bgfx::getRendererType();
      const char *ext = nullptr;
      switch(rt) {
        case bgfx::RendererType::OpenGL: ext = "glsl.bin"; break;
        case bgfx::RendererType::Vulkan: ext = "spv.bin"; break;
        default: ext = "glsl.bin"; break;// best effort
      }
      std::string p = std::string(shaderDir()) + "/" + base + "." + ext;
      return p;
    }

    static bgfx::ShaderHandle loadShaderFile(const std::string &path)
    {
      FILE *f = fopen(path.c_str(), "rb");
      if(!f) {
        SPDLOG_ERROR("NonImGuiBgfxRenderer: failed to open shader '{}'", path);
        return BGFX_INVALID_HANDLE;
      }
      fseek(f, 0, SEEK_END);
      long len = ftell(f);
      fseek(f, 0, SEEK_SET);
      if(len <= 0) {
        fclose(f);
        return BGFX_INVALID_HANDLE;
      }
      const bgfx::Memory *mem = bgfx::alloc(static_cast<uint32_t>(len + 1));
      if(fread(mem->data, 1, static_cast<size_t>(len), f) != static_cast<size_t>(len)) {
        fclose(f);
        return BGFX_INVALID_HANDLE;
      }
      fclose(f);
      mem->data[len] = '\0';
      return bgfx::createShader(mem);
    }

    bool init()
    {
      if(initialized) return true;
      // Vertex layout: vec2 position, vec2 uv
      layout.begin()
        .add(bgfx::Attrib::Position, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .end();
      uSampler = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
      if(!bgfx::isValid(uSampler)) {
        SPDLOG_ERROR("NonImGuiBgfxRenderer: failed to create sampler uniform");
        return false;
      }
      const std::string vs = shaderPath("vs_image");
      const std::string fs = shaderPath("fs_image");
      bgfx::ShaderHandle vsh = loadShaderFile(vs);
      bgfx::ShaderHandle fsh = loadShaderFile(fs);
      if(!bgfx::isValid(vsh) || !bgfx::isValid(fsh)) {
        if(bgfx::isValid(vsh)) bgfx::destroy(vsh);
        if(bgfx::isValid(fsh)) bgfx::destroy(fsh);
        SPDLOG_ERROR("NonImGuiBgfxRenderer: failed to load shaders ({} , {})", vs, fs);
        return false;
      }
      program = bgfx::createProgram(vsh, fsh, true /*destroy shaders*/);
      if(!bgfx::isValid(program)) {
        SPDLOG_ERROR("NonImGuiBgfxRenderer: failed to create program");
        return false;
      }
      initialized = true;
      SPDLOG_INFO("NonImGuiBgfxRenderer: program initialized (renderer={})", static_cast<int>(bgfx::getRendererType()));
      return true;
    }

    void shutdown()
    {
      if(bgfx::isValid(program)) {
        bgfx::destroy(program);
        program = BGFX_INVALID_HANDLE;
      }
      if(bgfx::isValid(uSampler)) {
        bgfx::destroy(uSampler);
        uSampler = BGFX_INVALID_HANDLE;
      }
      initialized = false;
    }

    void submitTexturedQuad(uint16_t fbw, uint16_t fbh,
                            uint16_t texHandleIdx,
                            int imgW, int imgH,
                            float sx, float sy, float tx, float ty)
    {
      if(!initialized && !init()) return;
      if(texHandleIdx == UINT16_MAX) return;
      bgfx::TextureHandle th {texHandleIdx};
      if(!bgfx::isValid(th)) return;

      // Compute destination rectangle in pixels using view2D params
      float dstW = static_cast<float>(imgW) * sx;
      float dstH = static_cast<float>(imgH) * sy;
      float dstX = tx;// pixels from left
      float dstY = ty;// pixels from top

      // Convert to NDC vertices (origin center, y up). SDL uses top-left origin.
      auto toNdcX = [&](float px) { return (px / float(fbw)) * 2.0f - 1.0f; };
      auto toNdcY = [&](float py) { return 1.0f - (py / float(fbh)) * 2.0f; };

      float x0 = toNdcX(dstX);
      float y0 = toNdcY(dstY);
      float x1 = toNdcX(dstX + dstW);
      float y1 = toNdcY(dstY + dstH);

      struct Vtx {
        float x, y, u, v;
      };
      Vtx *vtx = nullptr;
      const uint16_t numVerts = 4;
      const uint16_t numInds = 6;
      bgfx::TransientVertexBuffer tvb;
      bgfx::TransientIndexBuffer tib;
      if(bgfx::getAvailTransientVertexBuffer(numVerts, layout) < numVerts || bgfx::getAvailTransientIndexBuffer(numInds) < numInds) {
        SPDLOG_WARN("NonImGuiBgfxRenderer: transient buffer alloc unavailable");
        return;
      }
      bgfx::allocTransientVertexBuffer(&tvb, numVerts, layout);
      bgfx::allocTransientIndexBuffer(&tib, numInds);
      vtx = reinterpret_cast<Vtx *>(tvb.data);
      // Triangle strip order (we'll use indices for two triangles)
      vtx[0] = {x0, y0, 0.0f, 0.0f};// top-left
      vtx[1] = {x1, y0, 1.0f, 0.0f};// top-right
      vtx[2] = {x1, y1, 1.0f, 1.0f};// bottom-right
      vtx[3] = {x0, y1, 0.0f, 1.0f};// bottom-left
      uint16_t *idx = reinterpret_cast<uint16_t *>(tib.data);
      idx[0] = 0;
      idx[1] = 1;
      idx[2] = 2;
      idx[3] = 0;
      idx[4] = 2;
      idx[5] = 3;

      uint64_t state = 0
        | BGFX_STATE_WRITE_RGB
        | BGFX_STATE_WRITE_A
        | BGFX_STATE_MSAA;
      bgfx::setState(state);
      bgfx::setVertexBuffer(0, &tvb, 0, numVerts);
      bgfx::setIndexBuffer(&tib, 0, numInds);
      bgfx::setTexture(0, uSampler, th);
      bgfx::submit(0, program);
    }
  };

  NonImGuiBgfxRenderer g_nonImguiRenderer;
}// namespace
#endif

#if defined(RAVL2_WITH_BGFX)
// ImGui (bgfx path): UI API; bridge wraps bgfx backend. Keep SDL backends for fallback and include bgfx helper for button masks.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#include <implot.h>
#include <backends/imgui_impl_sdl2.h>
#include <backends/imgui_impl_sdlrenderer2.h>
#include "Ravl2/Display/ThirdParty/bgfx_imgui/ImGUI/imgui.hh"
#include "Ravl2/Display/SetNormalization2D.hh"
#pragma GCC diagnostic pop
#else
// ImGui (SDL2 + SDL_Renderer2 backend)
#include <imgui.h>
#include <implot.h>
#include <backends/imgui_impl_sdl2.h>
#include <backends/imgui_impl_sdlrenderer2.h>
#include "Ravl2/Display/SetNormalization2D.hh"
#endif

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#endif

namespace Ravl2::DebugDisplay
{

  // Headless/test mode toggle
  static std::atomic_bool g_headless {false};

  namespace
  {
    std::mutex g_screenshotMutex;
    std::string g_screenshotPath;// requested, not yet passed to bgfx
  }// namespace

  void requestScreenshot(const std::string &path)
  {
    std::lock_guard lock(g_screenshotMutex);
    g_screenshotPath = path;
  }

  void setHeadlessForTests(bool on) noexcept
  {
    g_headless.store(on, std::memory_order_release);
  }

  void setHeadless(bool on) noexcept
  {
    g_headless.store(on, std::memory_order_release);
  }

  bool isHeadless() noexcept
  {
    return g_headless.load(std::memory_order_acquire);
  }

  // Simple Clear command used by shim and controls parsing
  namespace Commands
  {
    struct ClearChannelCommand : public IRenderCommand {
      std::string channel;
      explicit ClearChannelCommand(std::string ch) : channel(std::move(ch)) {}
      void apply(ChannelRegistry &channels) override
      {
        channels.clearChannel(channel);
        SPDLOG_INFO("DebugDisplay: cleared channel '{}'", channel);
      }
    };
  }// namespace Commands

  namespace
  {
    std::once_flag g_startOnce;
    std::atomic_bool g_started {false};
    std::atomic_bool g_windowClosing {false};//!< The user closed the window: commands are dropped from now on.
    std::atomic_bool g_windowClosed {false}; //!< ... and the display has finished shutting down: see windowClosed().

#ifdef __APPLE__
    // On macOS, track whether we're running on main thread
    std::atomic_bool g_runningOnMainThread {false};
#endif

    // Constants for timings and UI layout
    constexpr int kHeartbeatMs = 33;
    constexpr int kMaxCommandsPerTick = 64;
    constexpr int kRendererInitWaitMs = 250;
    constexpr float kControlsPosX = 10.0f;
    constexpr float kControlsPosY = 10.0f;
    constexpr float kControlsInitialWidth = 360.0f;
    constexpr float kZoomMin = 0.05f;
    constexpr float kZoomMax = 32.0f;

    // Bounded queue of commands
    ThreadedQueue<std::shared_ptr<IRenderCommand>> g_queue {128};

    // Channel registry lives on the GUI thread
    ChannelRegistry g_channels;
    //! Commands raised by the UI on the GUI thread. They can't go through g_queue: only the GUI thread drains it,
    //! so a blocking push from the GUI thread deadlocks when the queue is full.
    std::vector<std::shared_ptr<IRenderCommand>> g_guiPending;

    // Background thread (GUI thread)
    std::unique_ptr<std::jthread> g_guiThread;

    // SDL window and state (will be owned by SdlApp wrapper)
    SDL_Window *g_window = nullptr;
    SDL_Renderer *g_renderer = nullptr;
    std::atomic_bool g_invalidated {true};
    bool g_needSDLRenderer = true;

    // bgfx context (initialised against SDL window)
    BGFXContext g_bgfx;

    // Mouse interaction state
    bool g_dragging = false;
    int g_lastMouseX = 0;
    int g_lastMouseY = 0;
    std::string g_activeChannel;// channel under cursor or being dragged

    // Input controller for pan/zoom (Step 8)
    InputController2D g_input(g_invalidated, kZoomMin, kZoomMax);

    // Per-channel texture cache (SDL fallback when bgfx not initialised)
    struct TextureEntry {
      SDL_Texture *tex = nullptr;
      int w = 0;
      int h = 0;
    };
    std::unordered_map<std::string, TextureEntry> g_textures;
    std::unordered_map<std::string, SDL_FRect> g_lastRects;    // last drawn image rect per channel (screen space)
    std::unordered_map<std::string, SDL_FPoint> g_imageOrigins;// per-channel image origin = content cursor screen pos
    std::unordered_map<std::string, SDL_FRect> g_contentRects; // per-channel window content rect (screen space)
    std::string g_hoveredChannel;                              // top-most hovered channel window name (if any)
    std::string g_hoveredImageChannel;                         // top-most hovered image item (channel) this frame
    Ui::Timeline::View g_timelineView;                         // what the Timeline window shows of the time

    // ImGui state
    bool g_imguiInitialized = false;
    bool g_implotInitialized = false;
#if defined(RAVL2_WITH_BGFX)
    ImguiBgfxBridge g_imguiBridge;
    uint8_t g_mouseButtons = 0;
    int32_t g_scroll = 0;
#endif

    // Forward declarations for mouse helpers used in event processing
    static inline void getMouseScreenPos(int &mx, int &my) noexcept;

    // Minimal SDL wrapper (Step 5): encapsulates init/shutdown/event processing without changing globals
#if defined(RAVL2_WITH_BGFX)
    //! ImGui key for an SDL keycode (the keys ImGui widgets and shortcuts use); ImGuiKey_None for others.
    static ImGuiKey toImGuiKey(SDL_Keycode key)
    {
      if(key >= SDLK_a && key <= SDLK_z)
        return static_cast<ImGuiKey>(ImGuiKey_A + (key - SDLK_a));
      if(key >= SDLK_0 && key <= SDLK_9)
        return static_cast<ImGuiKey>(ImGuiKey_0 + (key - SDLK_0));
      if(key >= SDLK_F1 && key <= SDLK_F12)
        return static_cast<ImGuiKey>(ImGuiKey_F1 + (key - SDLK_F1));
      switch(key) {
        case SDLK_TAB: return ImGuiKey_Tab;
        case SDLK_LEFT: return ImGuiKey_LeftArrow;
        case SDLK_RIGHT: return ImGuiKey_RightArrow;
        case SDLK_UP: return ImGuiKey_UpArrow;
        case SDLK_DOWN: return ImGuiKey_DownArrow;
        case SDLK_PAGEUP: return ImGuiKey_PageUp;
        case SDLK_PAGEDOWN: return ImGuiKey_PageDown;
        case SDLK_HOME: return ImGuiKey_Home;
        case SDLK_END: return ImGuiKey_End;
        case SDLK_INSERT: return ImGuiKey_Insert;
        case SDLK_DELETE: return ImGuiKey_Delete;
        case SDLK_BACKSPACE: return ImGuiKey_Backspace;
        case SDLK_SPACE: return ImGuiKey_Space;
        case SDLK_RETURN: return ImGuiKey_Enter;
        case SDLK_KP_ENTER: return ImGuiKey_KeypadEnter;
        case SDLK_ESCAPE: return ImGuiKey_Escape;
        case SDLK_MINUS: return ImGuiKey_Minus;
        case SDLK_EQUALS: return ImGuiKey_Equal;
        case SDLK_PERIOD: return ImGuiKey_Period;
        case SDLK_COMMA: return ImGuiKey_Comma;
        case SDLK_SLASH: return ImGuiKey_Slash;
        case SDLK_LCTRL: return ImGuiKey_LeftCtrl;
        case SDLK_RCTRL: return ImGuiKey_RightCtrl;
        case SDLK_LSHIFT: return ImGuiKey_LeftShift;
        case SDLK_RSHIFT: return ImGuiKey_RightShift;
        case SDLK_LALT: return ImGuiKey_LeftAlt;
        case SDLK_RALT: return ImGuiKey_RightAlt;
        case SDLK_LGUI: return ImGuiKey_LeftSuper;
        case SDLK_RGUI: return ImGuiKey_RightSuper;
        default: return ImGuiKey_None;
      }
    }

    //! Keyboard to ImGui. The bgfx ImGui integration reads keys only through bgfx's 'entry' framework, which RAVL2
    //! doesn't use, so text fields and keyboard shortcuts got nothing.
    static void forwardKeyboardToImGui(const SDL_Event &e)
    {
      if(!g_imguiInitialized)
        return;
      ImGuiIO &io = ImGui::GetIO();
      if(e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
        const SDL_Keymod mod = static_cast<SDL_Keymod>(e.key.keysym.mod);
        io.AddKeyEvent(ImGuiMod_Ctrl, (mod & KMOD_CTRL) != 0);
        io.AddKeyEvent(ImGuiMod_Shift, (mod & KMOD_SHIFT) != 0);
        io.AddKeyEvent(ImGuiMod_Alt, (mod & KMOD_ALT) != 0);
        io.AddKeyEvent(ImGuiMod_Super, (mod & KMOD_GUI) != 0);
        const ImGuiKey key = toImGuiKey(e.key.keysym.sym);
        if(key != ImGuiKey_None)
          io.AddKeyEvent(key, e.type == SDL_KEYDOWN);
      } else if(e.type == SDL_TEXTINPUT) {
        io.AddInputCharactersUTF8(e.text.text);
      }
    }
#endif

    //! Raise a new window and give it the focus, unless RAVL2_DISPLAY_NO_FOCUS=1. On macOS a program started from
    //! a terminal isn't made the active application, so its window opened behind the terminal; activate it (from
    //! the main thread, where AppKit allows it, which is where the display runs under RAVL2_MAIN).
    void bringToFront(SDL_Window *window)
    {
      const char *noFocus = std::getenv("RAVL2_DISPLAY_NO_FOCUS");
      if(noFocus != nullptr && noFocus[0] == '1')
        return;
#ifdef __APPLE__
      if(pthread_main_np() != 0) {
        id app = reinterpret_cast<id (*)(Class, SEL)>(objc_msgSend)(objc_getClass("NSApplication"), sel_registerName("sharedApplication"));
        if(app != nullptr)
          reinterpret_cast<void (*)(id, SEL, BOOL)>(objc_msgSend)(app, sel_registerName("activateIgnoringOtherApps:"), YES);
      }
#endif
      SDL_RaiseWindow(window);
    }

    struct SdlApp {
      bool init()
      {
        // Note: SDL should already be initialised on the main thread before this is called
        if(SDL_WasInit(0) == 0) {
          SPDLOG_ERROR("DebugDisplay: SDL was not initialized before GUI thread started");
          return false;
        }
        // Create a resizable, high-DPI aware window
        // On macOS, add SDL_WINDOW_METAL to allow creation from non-main thread
        uint32_t windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_SHOWN;
#ifdef __APPLE__
        windowFlags |= SDL_WINDOW_METAL;
#endif
        // The size: RAVL2_DISPLAY_SIZE=WxH, or 80 % of the screen's usable area (at least 1280 x 720 where it fits).
        // The scale of text and widgets: RAVL2_DISPLAY_SCALE, or from the screen's height (2 on a 4K screen).
        SDL_Rect usable {0, 0, 0, 0};
        if(SDL_GetDisplayUsableBounds(0, &usable) != 0)
          usable = SDL_Rect {0, 0, 0, 0};
        auto [openW, openH] = Ui::windowSizeForScreen(usable.w, usable.h);
        if(const char *env = std::getenv("RAVL2_DISPLAY_SIZE"); env != nullptr) {
          if(const auto size = Ui::parseWindowSize(env))
            std::tie(openW, openH) = *size;
          else
            SPDLOG_WARN("DebugDisplay: RAVL2_DISPLAY_SIZE='{}' isn't a size like 2560x1440 (320 to 16384 each); using {}x{}", env, openW, openH);
        }
        float scale = Ui::scaleForScreen(usable.h);
        if(const char *env = std::getenv("RAVL2_DISPLAY_SCALE"); env != nullptr) {
          if(const auto s = Ui::parseScale(env))
            scale = *s;
          else
            SPDLOG_WARN("DebugDisplay: RAVL2_DISPLAY_SCALE='{}' isn't a number from 0.5 to 4; using {}", env, scale);
        }
        Ui::setUiScale(scale);
        SPDLOG_INFO("DebugDisplay: window {}x{} on a usable {}x{}, text and widgets at {}x", openW, openH, usable.w, usable.h, scale);
        g_window = SDL_CreateWindow(
          "Ravl2 Debug Display",
          SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
          openW, openH,
          windowFlags);
        if(!g_window) {
          SPDLOG_ERROR("DebugDisplay: SDL_CreateWindow failed: {}", SDL_GetError());
          return false;
        }
        bringToFront(g_window);

        // Determine initial window size
        int winW = 0, winH = 0;
        SDL_GetWindowSize(g_window, &winW, &winH);

        // Try bgfx first on non-Apple platforms, before creating any SDL_Renderer to avoid GL context conflicts
#if !defined(__APPLE__) || true
        BGFXContext::InitParams ip {};
        ip.backend = BGFXContext::Backend::Auto;// let bgfx choose the best available backend
        ip.width = winW > 0 ? winW : openW;
        ip.height = winH > 0 ? winH : openH;
        ip.nativeWindow = g_window;
        if(!g_bgfx.init(ip)) {
          SPDLOG_WARN("DebugDisplay: bgfx init failed; falling back to SDL_Renderer path");
        }
#else
        SPDLOG_INFO("DebugDisplay: skipping bgfx init on macOS for now; using SDL renderer for images");
#endif

        // Decide if we need SDL renderer (fallback) when bgfx isn't usable for 2D blit
        g_needSDLRenderer = !g_bgfx.initialized();

        if(g_needSDLRenderer) {
#ifdef __APPLE__
          // Prefer Metal renderer on macOS for correct pixel format ordering
          SDL_SetHint(SDL_HINT_RENDER_DRIVER, "metal");
#endif
          // Prefer accelerated renderer with vsync; fallback to software if unavailable
          g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
          if(!g_renderer) {
            // As a fallback, try accelerated with vsync (may still conflict with GL backends)
            SPDLOG_WARN("DebugDisplay: SDL_CreateRenderer (accelerated) failed ({}). Trying software.", SDL_GetError());
            g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
            if(!g_renderer) {
              SPDLOG_ERROR("DebugDisplay: SDL_CreateRenderer failed: {}", SDL_GetError());
              return false;
            }
          }

          // Some platforms (Wayland/HiDPI) report a 0x0 drawable until the first expose/resize.
          // Wait briefly for a non-zero renderer output size so the first frame is visible without moving the window.
          SDL_PumpEvents();
          int outW = 0, outH = 0;
          const uint32_t startTicks = SDL_GetTicks();
          while(true) {
            SDL_GetRendererOutputSize(g_renderer, &outW, &outH);
            if(outW > 0 && outH > 0) break;
            if(SDL_GetTicks() - startTicks > kRendererInitWaitMs) {// give up after configured ms
              break;
            }
            // Wait for any window config event briefly
            SDL_WaitEventTimeout(nullptr, 5);
          }
          if(outW <= 0 || outH <= 0) {
            SPDLOG_WARN("DebugDisplay: renderer output size is {}x{} at startup; first frame may be delayed.", outW, outH);
          } else {
            SPDLOG_INFO("DebugDisplay: SDL window+renderer created (drawable {}x{})", outW, outH);
          }
        } else {
          SPDLOG_INFO("DebugDisplay: bgfx initialized; SDL_Renderer not created to avoid conflicts");
        }

        // Initialize Dear ImGui
#if  defined(RAVL2_WITH_BGFX)
        if(!g_imguiInitialized) {
          if(g_bgfx.initialized()) {
            // The font made at the scaled size (sharp, not stretched), and ImGui's padding and spacing scaled.
            if(auto res = g_imguiBridge.initEx(18.0f * Ui::uiScale()); res.has_value()) {
              ImGui::GetStyle().ScaleAllSizes(Ui::uiScale());
              // Only move windows from their title bars to avoid accidental drags while panning images.
              ImGuiIO &io = ImGui::GetIO();
              io.ConfigWindowsMoveFromTitleBarOnly = true;
              io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;// windows tiled into one layout (Ui/Dockspace.hh)
              g_imguiInitialized = true;
              SPDLOG_INFO("DebugDisplay: Dear ImGui initialized (bgfx backend via ImguiBgfxBridge)");

              // Initialize ImPlot context
              if(!g_implotInitialized) {
                ImPlot::CreateContext();
                g_implotInitialized = true;
                SPDLOG_INFO("DebugDisplay: ImPlot initialized");
              }
            } else {
              SPDLOG_WARN("DebugDisplay: ImguiBgfxBridge init failed while bgfx is initialized: {}", res.error());
            }
          } else {
            IMGUI_CHECKVERSION();
            ImGui::CreateContext();
            ImGuiIO &io = ImGui::GetIO();
            (void)io;
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            ImGui::StyleColorsDark();
            if(!ImGui_ImplSDL2_InitForSDLRenderer(g_window, g_renderer)) {
              SPDLOG_WARN("DebugDisplay: ImGui_ImplSDL2_InitForSDLRenderer failed");
            }
            if(!ImGui_ImplSDLRenderer2_Init(g_renderer)) {
              SPDLOG_WARN("DebugDisplay: ImGui_ImplSDLRenderer2_Init failed");
            } else {
              g_imguiInitialized = true;
              SPDLOG_INFO("DebugDisplay: Dear ImGui initialized (SDL_Renderer backend, bgfx init failed)");

              // Initialize ImPlot context
              if(!g_implotInitialized) {
                ImPlot::CreateContext();
                g_implotInitialized = true;
                SPDLOG_INFO("DebugDisplay: ImPlot initialized");
              }
            }
          }
        }
#else
        if(!g_imguiInitialized) {
          IMGUI_CHECKVERSION();
          ImGui::CreateContext();
          ImGuiIO &io = ImGui::GetIO();
          (void)io;
          io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
          io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
          ImGui::StyleColorsDark();
          if(!ImGui_ImplSDL2_InitForSDLRenderer(g_window, g_renderer)) {
            SPDLOG_WARN("DebugDisplay: ImGui_ImplSDL2_InitForSDLRenderer failed");
          }
          if(!ImGui_ImplSDLRenderer2_Init(g_renderer)) {
            SPDLOG_WARN("DebugDisplay: ImGui_ImplSDLRenderer2_Init failed");
          } else {
            g_imguiInitialized = true;
            SPDLOG_INFO("DebugDisplay: Dear ImGui initialized (SDL_Renderer backend)");

            // Initialize ImPlot context
            if(!g_implotInitialized) {
              ImPlot::CreateContext();
              g_implotInitialized = true;
              SPDLOG_INFO("DebugDisplay: ImPlot initialized");
            }
          }
        }
#endif

        // Invalidate to force an immediate first render once the loop starts
        g_invalidated.store(true, std::memory_order_release);
        return true;
      }

      void shutdown()
      {
        // Shutdown ImGui if initialized
        // Destroy ImPlot context first (before ImGui)
        if(g_implotInitialized) {
          ImPlot::DestroyContext();
          g_implotInitialized = false;
          SPDLOG_INFO("DebugDisplay: ImPlot context destroyed");
        }

#if  defined(RAVL2_WITH_BGFX)
        if(g_imguiInitialized) {
          g_imguiBridge.shutdown();
          g_imguiInitialized = false;
        }
#else
        if(g_imguiInitialized) {
          ImGui_ImplSDLRenderer2_Shutdown();
          ImGui_ImplSDL2_Shutdown();
          ImGui::DestroyContext();
          g_imguiInitialized = false;
        }
#endif

        // Clean up SDL textures (used for fallback rendering)
        for(auto &kv : g_textures) {
          if(kv.second.tex) SDL_DestroyTexture(kv.second.tex);
        }
        g_textures.clear();

        if(g_renderer) {
          SDL_DestroyRenderer(g_renderer);
          g_renderer = nullptr;
        }
        if(g_window) {
          SDL_DestroyWindow(g_window);
          g_window = nullptr;
        }
        if(SDL_WasInit(0)) {
          SDL_Quit();
        }
      }

      bool processEvents(std::stop_token st)
      {
        (void)st;// unused for now; reserved for future stop-aware processing
        SDL_Event e;
        while(SDL_PollEvent(&e)) {
#if !defined(RAVL2_WITH_BGFX)
          // Forward events to ImGui (SDL backend)
          ImGui_ImplSDL2_ProcessEvent(&e);
#else
          forwardKeyboardToImGui(e);
#endif
          if(e.type == SDL_QUIT) {
            // Signal quit - return false to break main loop. The program carries on: it can ask windowClosed().
            SPDLOG_INFO("DebugDisplay: SDL_QUIT received (window closed), shutting the display down");
            g_windowClosing.store(true, std::memory_order_release);
            if(g_guiThread) {
              g_guiThread->request_stop();
            }
            return false;
          }
          if(e.type == SDL_WINDOWEVENT) {
            if(e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED || e.window.event == SDL_WINDOWEVENT_SHOWN || e.window.event == SDL_WINDOWEVENT_EXPOSED) {
              if(e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED) {
                const int nw = static_cast<int>(e.window.data1);
                const int nh = static_cast<int>(e.window.data2);
                if(nw > 0 && nh > 0) {
                  g_bgfx.resize(nw, nh);
                }
              }
              g_invalidated.store(true, std::memory_order_release);
            } else if(e.window.event == SDL_WINDOWEVENT_LEAVE || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
              // Safety: cancel any ongoing drag if the mouse leaves the window or focus is lost.
              g_dragging = false;
              g_activeChannel.clear();
              g_input.onMouseButtonUp(SDL_BUTTON_LEFT);
            }
          } else if(e.type == SDL_MOUSEBUTTONDOWN) {
            if(e.button.button == SDL_BUTTON_LEFT) {
              g_dragging = true;
              int mx = 0, my = 0;
              getMouseScreenPos(mx, my);
              g_lastMouseX = mx;
              g_lastMouseY = my;
              g_activeChannel.clear();
              // Start drag only on the top-most hovered image item (if any)
              if(!g_hoveredImageChannel.empty()) {
                g_input.onMouseButtonDown(mx, my, g_hoveredImageChannel, g_lastRects, g_contentRects);
                g_activeChannel = g_input.activeChannel();
              }
            }
#if defined(RAVL2_WITH_BGFX)
            if(e.button.button == SDL_BUTTON_LEFT) g_mouseButtons |= IMGUI_MBUT_LEFT;
            if(e.button.button == SDL_BUTTON_RIGHT) g_mouseButtons |= IMGUI_MBUT_RIGHT;
            if(e.button.button == SDL_BUTTON_MIDDLE) g_mouseButtons |= IMGUI_MBUT_MIDDLE;
#endif
          } else if(e.type == SDL_MOUSEBUTTONUP) {
            if(e.button.button == SDL_BUTTON_LEFT) {
              g_dragging = false;
            }
            // Always notify our input controller on button release to stop any panning/dragging,
            // regardless of ImGui capture state.
            g_input.onMouseButtonUp(e.button.button);
#if defined(RAVL2_WITH_BGFX)
            if(e.button.button == SDL_BUTTON_LEFT) g_mouseButtons &= static_cast<uint8_t>(~IMGUI_MBUT_LEFT);
            if(e.button.button == SDL_BUTTON_RIGHT) g_mouseButtons &= static_cast<uint8_t>(~IMGUI_MBUT_RIGHT);
            if(e.button.button == SDL_BUTTON_MIDDLE) g_mouseButtons &= static_cast<uint8_t>(~IMGUI_MBUT_MIDDLE);
#endif
          } else if(e.type == SDL_MOUSEMOTION) {
            {
              int mx = 0, my = 0;
              getMouseScreenPos(mx, my);
              // Only move the image that started the drag (activeChannel)
              if(!g_activeChannel.empty() && g_activeChannel == g_hoveredImageChannel) {
                g_input.onMouseMotion(mx, my, g_channels);
              }
            }
          } else if(e.type == SDL_MOUSEWHEEL) {
            // Zoom in/out around cursor for channel under mouse
            int mx = 0, my = 0;
            getMouseScreenPos(mx, my);
            // Zoom only the top-most hovered image item (if any)
            if(!g_hoveredImageChannel.empty()) {
              g_input.onMouseWheel(e.wheel.y, mx, my, g_hoveredImageChannel, g_lastRects, g_contentRects, g_channels);
            }
#if defined(RAVL2_WITH_BGFX)
            // Forward scroll to ImGui bgfx backend (accumulate this frame)
            g_scroll += e.wheel.y;
#endif
          }
        }
        return true;  // Continue running
      }
    };

    // Mouse helpers: fetch screen-space mouse position and test against channel rects
    static inline void getMouseScreenPos(int &mx, int &my) noexcept
    {
      if(g_imguiInitialized) {
        ImVec2 mp = ImGui::GetMousePos();
        mx = static_cast<int>(mp.x);
        my = static_cast<int>(mp.y);
        return;
      }
      SDL_GetMouseState(&mx, &my);
    }

    static SdlApp g_sdlApp;// single instance for GUI thread

    static void ensureTextureFor(const std::string &channel, int w, int h)
    {
      auto &entry = g_textures[channel];
      if(entry.tex && (entry.w != w || entry.h != h)) {
        SDL_DestroyTexture(entry.tex);
        entry.tex = nullptr;
        entry.w = entry.h = 0;
      }
      if(!entry.tex) {
        // The upload writes bytes in R,G,B,A order. SDL_PIXELFORMAT_RGBA32 names that byte order on any
        // endianness; RGBA8888 is a packed-integer layout, which is A,B,G,R in memory on little-endian.
        Uint32 pf = SDL_PIXELFORMAT_RGBA32;
        entry.tex = SDL_CreateTexture(g_renderer, pf, SDL_TEXTUREACCESS_STREAMING, w, h);
        if(!entry.tex) {
          SPDLOG_ERROR("DebugDisplay: SDL_CreateTexture failed: {}", SDL_GetError());
          return;
        }
        entry.w = w;
        entry.h = h;
      }
    }

    static void uploadGrayscaleToTexture(SDL_Texture *tex, const uint8_t *gray, int w, int h)
    {
      void *pixels = nullptr;
      int pitch = 0;
      if(SDL_LockTexture(tex, nullptr, &pixels, &pitch) != 0) {
        SPDLOG_ERROR("DebugDisplay: SDL_LockTexture failed: {}", SDL_GetError());
        return;
      }
      // Expand to RGBA8888
      auto *dst = static_cast<uint8_t *>(pixels);
      for(int y = 0; y < h; ++y) {
        uint8_t *row = dst + y * pitch;
        const uint8_t *srcRow = gray + y * w;
        for(int x = 0; x < w; ++x) {
          uint8_t v = srcRow[x];
          size_t off = static_cast<size_t>(x) * 4;
          row[off + 0] = v;  // R
          row[off + 1] = v;  // G
          row[off + 2] = v;  // B
          row[off + 3] = 255;// A
        }
      }
      SDL_UnlockTexture(tex);
    }

    static void uploadFloatToTexture(SDL_Texture *tex, const float *f32, int w, int h, float mn, float mx)
    {
      if(mx <= mn) {
        mx = mn + 1.0f;
      }
      std::vector<uint8_t> tmp(static_cast<size_t>(w) * static_cast<size_t>(h));
      for(int i = 0, n = w * h; i < n; ++i) {
        float v = (f32[i] - mn) / (mx - mn);
        if(v < 0.0f) v = 0.0f;
        if(v > 1.0f) v = 1.0f;
        tmp[static_cast<size_t>(i)] = static_cast<uint8_t>(v * 255.0f + 0.5f);
      }
      uploadGrayscaleToTexture(tex, tmp.data(), w, h);
    }

    void renderAll()
    {
      // SDL fallback rendering (used when bgfx is not initialised)
      if(!g_renderer) return;
      SDL_SetRenderDrawColor(g_renderer, 16, 16, 24, 255);
      SDL_RenderClear(g_renderer);

      // Clear last rects before drawing
      g_lastRects.clear();

      // Enumerate channels and render their base images with view transform
      g_channels.forEachChannel([](ChannelState &ch) {
        if(!ch.sceneContent) return;
        auto *node = dynamic_cast<Image2DNodeBase *>(ch.sceneContent.get());
        if(!node) return;
        const int w = node->width, h = node->height;
        if(w <= 0 || h <= 0) return;

        ensureTextureFor(ch.name, w, h);
        auto it = g_textures.find(ch.name);
        if(it == g_textures.end() || !it->second.tex) return;

        // Try uint8 node
        if(auto *u8node = dynamic_cast<Image2DNode<uint8_t> *>(node)) {
          const auto &data = u8node->getData();
          if(!data.empty()) {
            uploadGrayscaleToTexture(it->second.tex, data.data(), w, h);
          }
        }
        // Try float node
        else if(auto *f32node = dynamic_cast<Image2DNode<float> *>(node)) {
          const auto &data = f32node->getData();
          if(!data.empty()) {
            // Choose normalization based on channel settings
            float mn = f32node->getCachedMin(), mx = f32node->getCachedMax();
            switch(ch.norm.policy) {
              case NormalizationPolicy::Auto:
                // already set via cachedMin/Max
                break;
              case NormalizationPolicy::Fixed:
                mn = ch.norm.minVal;
                mx = ch.norm.maxVal;
                break;
              case NormalizationPolicy::Percentile: {
                auto mm = percentiles(data.data(), w, h, w * int(sizeof(float)), ch.norm.lowPct, ch.norm.highPct);
                mn = mm.first;
                mx = mm.second;
                break;
              }
            }
            uploadFloatToTexture(it->second.tex, data.data(), w, h, mn, mx);
          }
        } else {
          return;
        }

        // Compute destination rect from view2D (scale+translate)
        const auto &st = ch.view2D;
        const float sx = st.scaleVector()[0];
        const float sy = st.scaleVector()[1];
        const float tx = st.translation()[0];
        const float ty = st.translation()[1];
        SDL_FRect dst {tx, ty, static_cast<float>(w) * sx, static_cast<float>(h) * sy};
        g_lastRects[ch.name] = dst;

        SDL_RenderCopyF(g_renderer, it->second.tex, nullptr, &dst);
      });

      // Note: SDL_RenderPresent is called after ImGui rendering in guiThreadMain.
    }

    [[maybe_unused]] void renderAllBgfxNonImGui(uint16_t fbw, uint16_t fbh)
    {
#if defined(RAVL2_WITH_BGFX)
      g_lastRects.clear();
      RenderContext rc {};
      rc.framebufferWidth = fbw;
      rc.framebufferHeight = fbh;
      g_channels.forEachChannel([&](ChannelState &ch) {
        if(!ch.sceneContent) return;
        auto *node = dynamic_cast<Image2DNodeBase *>(ch.sceneContent.get());
        if(!node) return;
        node->prepare(rc);
        if(node->width > 0 && node->height > 0 && node->textureHandleIdx != UINT16_MAX) {
          const float sx = ch.view2D.scaleVector()[0];
          const float sy = ch.view2D.scaleVector()[1];
          const float tx = ch.view2D.translation()[0];
          const float ty = ch.view2D.translation()[1];
          g_nonImguiRenderer.submitTexturedQuad(fbw, fbh, node->textureHandleIdx, node->width, node->height, sx, sy, tx, ty);
          SDL_FRect r {tx, ty, static_cast<float>(node->width) * sx, static_cast<float>(node->height) * sy};
          g_lastRects[ch.name] = r;
        }
      });
#endif
    }

    // --- Loop helpers extracted in Phase 4.9 Step 4 ---
    static inline void drainCommandsOnce(int maxPerTick)
    {
      // UI commands from the previous frame first; they were raised on this thread.
      for(auto &pending : g_guiPending) {
        if(pending) {
          pending->apply(g_channels);
          g_invalidated.store(true, std::memory_order_release);
        }
      }
      g_guiPending.clear();

      int drained = 0;
      std::shared_ptr<IRenderCommand> cmd;
      while(drained < maxPerTick && g_queue.tryPop(cmd)) {
        if(cmd) {
          cmd->apply(g_channels);
          g_invalidated.store(true, std::memory_order_release);
        }
        ++drained;
      }
    }

    static void runImGuiFrame()
    {
#if defined(RAVL2_WITH_BGFX)
      if(g_imguiInitialized && g_bgfx.initialized()) {
        int mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
        uint16_t fbw = 0, fbh = 0;
        int winW = 0, winH = 0;
        SDL_GetWindowSize(g_window, &winW, &winH);
        fbw = static_cast<uint16_t>(winW);
        fbh = static_cast<uint16_t>(winH);
        SPDLOG_DEBUG("ImGui frame begin: fb={}x{}, mouse=({},{}), buttons=0x{:x}, scroll={}", fbw, fbh, mx, my, static_cast<unsigned>(g_mouseButtons), static_cast<int>(g_scroll));
        // The bgfx ImGui helper takes the cumulative wheel position and computes the per-frame delta itself.
        g_imguiBridge.beginFrame(mx, my, g_mouseButtons, g_scroll, fbw, fbh);

        Ui::buildDockspace();

        // Controls window (now dockable; only position on first use)
        ImGui::SetNextWindowPos(ImVec2(kControlsPosX, kControlsPosY), ImGuiCond_Once);
        ImGui::SetNextWindowSize(ImVec2(kControlsInitialWidth, 0), ImGuiCond_FirstUseEver);
        ImGui::Begin("Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        SPDLOG_DEBUG("ImGui Controls window built");
        Ui::buildControlsPanel(static_cast<float>(fbw), static_cast<float>(fbh), g_channels, [&](std::shared_ptr<IRenderCommand> cmd) { g_guiPending.push_back(std::move(cmd)); }, g_invalidated, kZoomMin, kZoomMax);
        ImGui::End();

        Ui::ChannelWindows::build(fbw, fbh, g_channels, g_lastRects, g_imageOrigins, g_contentRects, g_invalidated, g_hoveredChannel, g_hoveredImageChannel);

        // The timeline, when it has rows; then those who asked are told if the time moved.
        Ui::Timeline::build(g_channels.timeline, g_timelineView, static_cast<float>(fbw), static_cast<float>(fbh), g_invalidated);
        // Its lists of things to look at, when there are any.
        Ui::Checks::build(g_channels.timeline, g_invalidated);

        // Bottom status bar with live inspector info
        Ui::StatusBar::build(g_lastRects, g_imageOrigins, g_channels);

        g_imguiBridge.endFrame();
        SPDLOG_DEBUG("ImGui frame submitted");
      }
#else
      if(g_imguiInitialized) {
        ImGui_ImplSDL2_NewFrame();
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui::NewFrame();

        Ui::buildDockspace();

        ImGui::SetNextWindowPos(ImVec2(kControlsPosX, kControlsPosY), ImGuiCond_Once);
        ImGui::SetNextWindowSize(ImVec2(kControlsInitialWidth, 0), ImGuiCond_FirstUseEver);
        if(ImGui::Begin("Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
          int winW = 0, winH = 0;
          SDL_GetWindowSize(g_window, &winW, &winH);
          Ui::buildControlsPanel(static_cast<float>(winW), static_cast<float>(winH), g_channels, [&](std::shared_ptr<IRenderCommand> cmd) { g_guiPending.push_back(std::move(cmd)); }, g_invalidated, kZoomMin, kZoomMax);
        }
        ImGui::End();

        // Bottom status bar with live inspector info (SDL path)
        Ui::StatusBar::build(g_lastRects, g_imageOrigins, g_channels);

        ImGui::Render();
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), g_renderer);
      }
#endif
    }

    static inline void renderFallbackIfNeeded()
    {
      if(!g_bgfx.initialized()) {
        g_invalidated.exchange(false, std::memory_order_acq_rel);
        renderAll();
      }
    }

    static inline void renderNonImguiBgfxIfEnabled()
    {
    }

    void guiThreadMain(std::stop_token st)
    {
      SPDLOG_INFO("DebugDisplay: GUI thread started (SDL window+renderer)");
      if(!g_sdlApp.init()) {
        SPDLOG_ERROR("DebugDisplay: failed to initialize SDL window/renderer; GUI thread exiting");
        return;
      }

      while(!st.stop_requested()) {
        // Wait for events with timeout to keep CPU low when idle
        SDL_WaitEventTimeout(nullptr, kHeartbeatMs);// ~30 FPS heartbeat
        if(st.stop_requested()) {
          SPDLOG_INFO("DebugDisplay: GUI loop detected stop request, exiting");
#if defined(RAVL2_WITH_BGFX)
          if(g_bgfx.initialized()) {
            // Disable bgfx debug markers and flush a final frame to avoid GL debug group calls after teardown
            bgfx::setDebug(BGFX_DEBUG_NONE);
            bgfx::touch(0);
            g_bgfx.frame();
          }
#endif
          break;// Check immediately after wait
        }
        if(!g_sdlApp.processEvents(st)) {
          SPDLOG_INFO("DebugDisplay: processEvents signaled quit");
          break;
        }

        // Drain commands and run one UI/render tick
        drainCommandsOnce(kMaxCommandsPerTick);
        runImGuiFrame();
        publishTime(g_channels.timeline);
        renderFallbackIfNeeded();
        renderNonImguiBgfxIfEnabled();

        // Render UI and present
#if defined(RAVL2_WITH_BGFX)
        if(g_imguiInitialized && g_bgfx.initialized()) {
          // ImGui bgfx backend submits during imguiEndFrame via bgfx calls; nothing to do here
        }
#else
        if(g_imguiInitialized) {
          ImGui::Render();
          ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), g_renderer);
        }
#endif
        // Use SDL_RenderPresent when bgfx is not initialised
        if(!g_bgfx.initialized()) {
          SDL_RenderPresent(g_renderer);
        }

#if defined(RAVL2_WITH_BGFX)
        // Show bgfx debug text only when ImGui is not initialised to avoid confusing draw order during diagnosis.
        if(g_bgfx.initialized() && !g_imguiInitialized) {
          bgfx::dbgTextClear();
          bgfx::dbgTextPrintf(0, 0, 0x0f, "Ravl2 DebugDisplay — backend=%s", BGFXContext::backendName(g_bgfx.backend()));
          bgfx::touch(0);
        }
#endif

        // Submit bgfx frame boundary (only if initialised)
        if(g_bgfx.initialized()) {
          // A screenshot asked for by RAVL2_DISPLAY_SCREENSHOT, once, after ~2 s of frames.
          static const char *envShot = std::getenv("RAVL2_DISPLAY_SCREENSHOT");
          static const auto envShotAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          static bool envShotDone = false;
          if(envShot != nullptr && envShot[0] != '\0' && !envShotDone && std::chrono::steady_clock::now() >= envShotAt) {
            envShotDone = true;
            requestScreenshot(envShot);
          }
          std::string shot;
          {
            std::lock_guard lock(g_screenshotMutex);
            shot.swap(g_screenshotPath);
          }
          if(!shot.empty()) {
            SPDLOG_INFO("DebugDisplay: screenshot requested: '{}'", shot);
            bgfx::requestScreenShot(BGFX_INVALID_HANDLE, shot.c_str());// written by BGFXContext's callback
          }
          g_bgfx.frame();
        }
      }

      // Commands still queued (images...) will never be shown: free them. Once the window is closed, enqueue()
      // takes no more.
      {
        std::shared_ptr<IRenderCommand> dropped;
        while(g_queue.tryPop(dropped))
          dropped.reset();
      }

      // Scene nodes own bgfx textures. g_channels is a static, so left alone it would be destroyed during static
      // destruction, after bgfx::shutdown() and off this thread. Release them here while the renderer is alive.
      g_guiPending.clear();
      g_channels.clearAll();

      // Destroy ImGui (bgfx backend) before shutting down bgfx to avoid use-after-shutdown
#if defined(RAVL2_WITH_BGFX)
      if(g_imguiInitialized && g_bgfx.initialized()) {
        g_imguiBridge.shutdown();
        g_imguiInitialized = false;
      }
#endif
      shutdownRender3D();
      // Shutdown bgfx before SDL teardown
      g_bgfx.shutdown();

      g_sdlApp.shutdown();
      // Only now, with the renderer gone: a program that ends as soon as it sees windowClosed() doesn't race the
      // teardown (bgfx, Vulkan) into static destruction.
      if(g_windowClosing.load(std::memory_order_acquire))
        g_windowClosed.store(true, std::memory_order_release);
      SPDLOG_INFO("DebugDisplay: GUI thread exiting");
    }
  }// namespace

  void ensureStarted(const InitOptions &opts)
  {
    (void)opts;
    std::call_once(g_startOnce, []() {
      // Optionally honor environment variable to force headless in CI
      if(!g_headless.load(std::memory_order_acquire)) {
        if(const char *env = std::getenv("RAVL2_HEADLESS"); env && env[0] == '1') {
          g_headless.store(true, std::memory_order_release);
          SPDLOG_INFO("DebugDisplay: headless enabled via environment RAVL2_HEADLESS=1");
        }
      }
      // Note: SDL should be initialised on the main thread before this is called (via initDisplay())
#ifdef __APPLE__
      // On macOS, when using RAVL2_MAIN, the GUI thread is the main thread
      // Skip creating a background thread; GUI will run on main via runMainLoop
      if(g_runningOnMainThread) {
        SPDLOG_INFO("DebugDisplay: will run on main thread (macOS)");
        g_started.store(true, std::memory_order_release);
        return;
      }
#endif
      // Headless mode: do not start GUI thread or create a window
      if(g_headless.load(std::memory_order_acquire)) {
        SPDLOG_INFO("DebugDisplay: headless mode enabled — no GUI thread/window");
        g_started.store(true, std::memory_order_release);
        return;
      }
      // Start the background GUI thread (SDL window + simple renderer)
      g_guiThread = std::make_unique<std::jthread>(guiThreadMain);
      SPDLOG_INFO("DebugDisplay: starting — background GUI thread created");
      g_started.store(true, std::memory_order_release);
      // Ensure clean shutdown
      std::atexit([]() {
        if(g_guiThread) {
          g_guiThread->request_stop();
          // Let the thread run down; destructor will join
          g_guiThread.reset();
        }
        SPDLOG_INFO("DebugDisplay: stopped");
      });
    });
  }

  bool windowClosed() noexcept
  {
    return g_windowClosed.load(std::memory_order_acquire);
  }

  void setWindowClosedForTests(bool closed) noexcept
  {
    g_windowClosing.store(closed, std::memory_order_release);
    g_windowClosed.store(closed, std::memory_order_release);
  }

  size_t applyQueuedForTests(ChannelRegistry &channels)
  {
    size_t applied = 0;
    std::shared_ptr<IRenderCommand> cmd;
    while(g_queue.tryPop(cmd)) {
      if(cmd)
        cmd->apply(channels);
      cmd.reset();
      applied++;
    }
    publishTime(channels.timeline);
    return applied;
  }

  std::expected<void, std::string> enqueue(std::shared_ptr<IRenderCommand> command)
  {
    if(!g_started.load(std::memory_order_acquire)) {
      ensureStarted({});
    }
    if(!command) {
      return std::unexpected(std::string {"DebugDisplay enqueue: null command"});
    }
    if(g_windowClosing.load(std::memory_order_acquire)) {
      static std::once_flag logged;
      std::call_once(logged, [] { SPDLOG_INFO("DebugDisplay: the window has been closed; display commands are dropped"); });
      return std::unexpected(std::string {"DebugDisplay enqueue: the window has been closed"});
    }

    if(!g_queue.tryPush(std::move(command))) {
      SPDLOG_WARN("DebugDisplay: queue overflow; dropping command");
    } else {
      g_invalidated.store(true, std::memory_order_release);
    }
    return {};
  }

  namespace
  {
#ifdef __APPLE__
    int runMainLoop(int argc, char **argv, FuncMainCallT appMain)
    {
      SPDLOG_INFO("DebugDisplay: runMainLoop called on main thread (macOS)");
      g_runningOnMainThread.store(true, std::memory_order_release);

      // Initialize SDL on the main thread (must happen here on macOS)
      // This is done outside RenderCommandSink::initDisplay since we need it before app thread
      if(SDL_WasInit(0) == 0) {
        SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
        // Leave SIGINT/SIGTERM to the program: SDL's handlers turned them into a quit event for the display only,
        // so Ctrl-C or kill closed the window and the program carried on.
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
        if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
          SPDLOG_ERROR("DebugDisplay: SDL_Init failed on main thread: {}", SDL_GetError());
          return 1;
        }
        SPDLOG_INFO("DebugDisplay: SDL initialized on main thread (via runMainLoop)");
      }

      // Start the main application in a background thread
      int exitCode = 0;
      std::stop_source stopSource;
      std::stop_token stopToken = stopSource.get_token();

      std::atomic<bool> appDone {false};
      std::thread appThread([&]() {
        exitCode = appMain(argc, argv);
        appDone.store(true, std::memory_order_release);
        // Signal the GUI thread to stop when app completes
        SPDLOG_INFO("DebugDisplay: app thread finished, requesting GUI stop");
        stopSource.request_stop();
        SPDLOG_INFO("DebugDisplay: stop requested, stop_requested={}", stopToken.stop_requested());
      });

      // Wait for ensureStarted to be called by the app thread; an app that never displays anything just finishes.
      while(!g_started.load(std::memory_order_acquire) && !appDone.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }

      // Run the GUI loop on the main thread until app signals stop
      if(g_started.load(std::memory_order_acquire)) {
        guiThreadMain(stopToken);
      }

      // Wait for app thread to complete
      if(appThread.joinable()) {
        appThread.join();
      }

      return exitCode;
    }

    [[maybe_unused]] bool gRegisterCallback = Ravl2::setMainCall(runMainLoop);
#endif
  }// namespace

}// namespace Ravl2::DebugDisplay
