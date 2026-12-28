#include <algorithm>
#include <cstring>
#include <type_traits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <spdlog/spdlog.h>
#include <SDL2/SDL.h>

#include "Ravl2/Array.hh"
#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/Display/UrlControls.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/SetBaseImage2D.hh"
#include "Ravl2/Display/SetNormalization2D.hh"
#include "Ravl2/Display/AddPolylineOverlay2D.hh"
#include "Ravl2/Geometry/PolyLine.hh"
#include "Ravl2/Geometry/PointSet.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/Display/SetPointCloud3D.hh"
#include "Ravl2/Display/SetVolume3D.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/SetLines3D.hh"
#include "Ravl2/3D/VoxelGrid.hh"
#include "Ravl2/Display/AddSeriesData.hh"
#include "Ravl2/Display/ClearPlot.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/Colour.hh"

namespace Ravl2::DebugDisplay
{
  void initDisplay()
  {
    // In headless mode we do not initialize SDL at all.
    if(isHeadless()) {
      SPDLOG_INFO("DebugDisplay: headless mode — skipping SDL initialization");
      return;
    }
    // Initialize SDL on the main thread (required for macOS)
    // macOS requires SDL initialization, particularly for window/menu system, on main thread
#ifdef __APPLE__
    // On macOS, set hint to reduce restrictions on secondary thread window creation
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
#endif

    if(SDL_WasInit(0) == 0) {
      // Leave SIGINT/SIGTERM to the program: SDL's handlers turned them into a quit event for the display only,
      // so Ctrl-C or kill closed the window and the program carried on.
      SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
      if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        SPDLOG_ERROR("DebugDisplay: SDL_Init failed on main thread: {}", SDL_GetError());
        return;
      }
      SPDLOG_INFO("DebugDisplay: SDL initialized on main thread");
    }
    Ravl2::initColourConversion();
  }

  namespace
  {

    // Parse @debug URL of the form "@debug:Channel[:Control[:Control...]]"
    struct DebugUrlParse {
      std::string channel;
      std::string controls;// concatenated suffix starting from first ':' after channel
    };

    std::optional<DebugUrlParse> parseDisplayUrl(const std::string &url)
    {
      constexpr std::string_view kPrefix = "display://";
      SPDLOG_DEBUG("Parsing url: '{}' ", url);
      if(url.rfind(kPrefix.data(), 0) != 0) return std::nullopt;
      DebugUrlParse out;
      std::string rest = url.substr(kPrefix.size());
      // Channel is up to next ':' or end
      auto pos = rest.find(':');
      if(pos == std::string::npos) {
        out.channel = rest;
        out.controls.clear();
      } else {
        out.channel = rest.substr(0, pos);
        out.controls = rest.substr(pos);// includes ':'
      }
      return out;
    }

    // Local clear command kept internal to avoid using deprecated shim
    struct ClearChannelCommand : public IRenderCommand {
      std::string channel;
      explicit ClearChannelCommand(std::string ch) : channel(std::move(ch)) {}
      void apply(ChannelRegistry &channels) override
      {
        channels.clearChannel(channel);
        SPDLOG_INFO("DebugDisplay: cleared channel '{}'", channel);
      }
    };

    // Converters: Array<uint8_t,2> -> shared_ptr<IRenderCommand>

    std::shared_ptr<IRenderCommand> makeCmdFromU8Array(const Array<uint8_t, 2> &img)
    {
      return makeSetBaseImage2D(img);
    }

    // Converters: Array<float,2> -> shared_ptr<IRenderCommand>
    std::shared_ptr<IRenderCommand> makeCmdFromF32Array(const Array<float, 2> &img)
    {
      return makeSetBaseImage2D(img);
    }

    // Converter: Array<PixelRGB8,2> -> shared_ptr<IRenderCommand>
    std::shared_ptr<IRenderCommand> makeCmdFromRGB8Array(const Array<PixelRGB8, 2> &img)
    {
      return makeSetBaseImage2D(img);
    }

#if 0
  // Converter: Array<PixelRGB8,2> -> shared_ptr<IRenderCommand>
  std::shared_ptr<IRenderCommand> makeCmdFromRGB32FArray(const Array<PixelRGB32F,2> &img)
{
  auto cmd = std::make_shared<SetBaseImage2D_RGB32F>(std::string{} /*channel set by sink from URL*/);
  cmd->width = img.range()[1].size();
  cmd->height = img.range()[0].size();
  cmd->data.resize(static_cast<size_t>(cmd->width) * static_cast<size_t>(cmd->height));
  for (int y=0; y<cmd->height; ++y) {
    for (int x=0; x<cmd->width; ++x) {
      cmd->data[size_t(y)*size_t(cmd->width) + size_t(x)] = img[{y, x}];
    }
  }
  return cmd;
}
#endif

    // Converter: Array<int16_t,2> -> shared_ptr<IRenderCommand>
    std::shared_ptr<IRenderCommand> makeCmdFromI16Array(const Array<int16_t, 2> &img)
    {
      return makeSetBaseImage2D(img);// (Indexed from (0, 0), it read the wrong pixels of an image not starting there.)
    }

    // Converter: Array<int32_t,2> -> shared_ptr<IRenderCommand>
    std::shared_ptr<IRenderCommand> makeCmdFromI32Array(const Array<int32_t, 2> &img)
    {
      return makeSetBaseImage2D(img);// (Indexed from (0, 0), it read the wrong pixels of an image not starting there.)
    }

    // Converter: PolyLine<float,2> -> shared_ptr<IRenderCommand> (AddPolylineOverlay2D)
    std::shared_ptr<IRenderCommand> makeCmdFromPolyLine2f(const Ravl2::PolyLine<float, 2> &poly)
    {
      auto cmd = std::make_shared<AddPolylineOverlay2D>(poly);
      // Channel + style hints configured by sink from URL
      return cmd;
    }

    // Converter: PointSet<float,3> -> shared_ptr<IRenderCommand> (SetPointCloud3D)
    std::shared_ptr<IRenderCommand> makeCmdFromPointSet3f(const Ravl2::PointSet<float, 3> &ps)
    {
      auto cmd = std::make_shared<SetPointCloud3D>(std::string {} /*channel set by sink from URL*/);
      cmd->positions.reserve(ps.size());
      for(const auto &p : ps) {
        if(!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) continue;
        cmd->positions.emplace_back(p[0], p[1], p[2]);
      }
      return cmd;
    }

    // Converter: Array<float,1> -> shared_ptr<IRenderCommand> (AddSeriesData)
    std::shared_ptr<IRenderCommand> makeCmdFromF32Array1D(const Array<float, 1> &arr)
    {
      // Default series name will be "data", channel and mode set by sink from URL
      auto cmd = std::make_shared<AddSeriesData>(std::string{}, "data");
      int size = arr.range()[0].size();
      cmd->y.reserve(static_cast<size_t>(size));
      for(int i = 0; i < size; ++i) {
        float val = arr[i];
        if(std::isfinite(val)) {
          cmd->y.push_back(val);
        }
      }
      // X values will be auto-generated by AddSeriesData command
      return cmd;
    }

    // Converter: std::vector<float> -> shared_ptr<IRenderCommand> (AddSeriesData)
    std::shared_ptr<IRenderCommand> makeCmdFromVectorFloat(const std::vector<float> &vec)
    {
      auto cmd = std::make_shared<AddSeriesData>(std::string{}, "data");
      cmd->y.reserve(vec.size());
      for(float val : vec) {
        if(std::isfinite(val)) {
          cmd->y.push_back(val);
        }
      }
      return cmd;
    }

    // Converter: std::unordered_map<std::string, float> -> shared_ptr<IRenderCommand> (AddMultiSeriesData)
    std::shared_ptr<IRenderCommand> makeCmdFromStringFloatMap(const std::unordered_map<std::string, float> &map)
    {
      auto cmd = std::make_shared<AddMultiSeriesData>(std::string{});
      cmd->seriesValues = map;
      // Channel and mode will be set by sink from URL
      return cmd;
    }

    // Converter: std::unordered_map<std::string, std::vector<float>> -> shared_ptr<IRenderCommand> (AddMultiSeriesVectors)
    std::shared_ptr<IRenderCommand> makeCmdFromStringVectorFloatMap(const std::unordered_map<std::string, std::vector<float>> &map)
    {
      auto cmd = std::make_shared<AddMultiSeriesVectors>(std::string{});
      cmd->seriesData = map;
      // Channel and mode will be set by sink from URL
      return cmd;
    }

    // Converters: a volume -> SetVolume3D (copied, so the caller may go on changing its own).
    std::shared_ptr<IRenderCommand> makeCmdFromF32Volume(const Array<float, 3> &volume)
    {
      return std::make_shared<SetVolume3D>(std::string {}, clone(volume));
    }

    std::shared_ptr<IRenderCommand> makeCmdFromVoxelVolume(const VoxelVolume<float> &volume)
    {
      return std::make_shared<SetVolume3D>(std::string {}, clone(volume.voxels()));
    }

    // Converter: PolyLine<float,3> -> SetLines3D, a path through its points (:Closed=1 closes it). Points that
    // aren't finite are kept, so the path's points keep their numbers; the view leaves them out of its fit.
    std::shared_ptr<IRenderCommand> makeCmdFromPolyLine3f(const Ravl2::PolyLine<float, 3> &line)
    {
      auto cmd = std::make_shared<SetLines3D>(std::string {});
      cmd->positions.reserve(line.size());
      for(const auto &p : line)
        cmd->positions.emplace_back(p[0], p[1], p[2]);
      return cmd;
    }

    // Converter: a mesh -> SetMesh3D (copied).
    std::shared_ptr<IRenderCommand> makeCmdFromTriMesh(const TriMesh<float> &mesh)
    {
      return std::make_shared<SetMesh3D>(std::string {}, mesh);
    }

    // Converter: a textured mesh -> SetMesh3D, its item (and its textures' levels) made here.
    std::shared_ptr<IRenderCommand> makeCmdFromTexTriMesh(const TexTriMesh<float> &mesh)
    {
      return std::make_shared<SetMesh3D>(std::string {}, mesh);
    }

    // Register type conversions when this TU is loaded.
    [[maybe_unused]] bool g_registerConverters = []() {
      SPDLOG_DEBUG("Registering TypeConverter: Array<u8,2>/Array<f32,2>/Array<RGB8,2>/Array<i16,2>/Array<i32,2>/PolyLine2f/PointSet3f/Array<f32,1>/vector<float>/map<string,float>/map<string,vector<float>> -> shared_ptr<IRenderCommand>");
      [[maybe_unused]] bool okVolume = registerConversion(makeCmdFromF32Volume, 1.0f);
      [[maybe_unused]] bool okVoxels = registerConversion(makeCmdFromVoxelVolume, 1.0f);
      [[maybe_unused]] bool okMesh = registerConversion(makeCmdFromTriMesh, 1.0f);
      [[maybe_unused]] bool okTexMesh = registerConversion(makeCmdFromTexTriMesh, 1.0f);
      [[maybe_unused]] bool okLines = registerConversion(makeCmdFromPolyLine3f, 1.0f);
      [[maybe_unused]] bool ok1 = registerConversion(makeCmdFromU8Array, 1.0f);
      [[maybe_unused]] bool ok2 = registerConversion(makeCmdFromF32Array, 0.95f);
      [[maybe_unused]] bool ok3 = registerConversion(makeCmdFromRGB8Array, 1.0f);
      [[maybe_unused]] bool ok4 = registerConversion(makeCmdFromI16Array, 1.0f);
      [[maybe_unused]] bool ok5 = registerConversion(makeCmdFromI32Array, 1.0f);
      [[maybe_unused]] bool ok6 = registerConversion(makeCmdFromPolyLine2f, 1.0f);
      [[maybe_unused]] bool ok7 = registerConversion(makeCmdFromPointSet3f, 1.0f);
      [[maybe_unused]] bool ok8 = registerConversion(makeCmdFromF32Array1D, 1.0f);
      [[maybe_unused]] bool ok9 = registerConversion(makeCmdFromVectorFloat, 1.0f);
      [[maybe_unused]] bool ok10 = registerConversion(makeCmdFromStringFloatMap, 1.0f);
      [[maybe_unused]] bool ok11 = registerConversion(makeCmdFromStringVectorFloatMap, 1.0f);
      //[[maybe_unused]] bool ok12 = registerConversion(makeCmdFromRGB32FArray, 1.0f);
      return true;
    }();

    inline uint32_t packColorRGBA255(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept
    {
      return (uint32_t(a) << 24) | (uint32_t(b) << 16) | (uint32_t(g) << 8) | uint32_t(r);
    }

    inline bool parseColorRgba(std::string val, uint32_t &out)
    {
      // Accept #RRGGBBAA or r,g,b,a (floats 0..1)
      if(!val.empty() && val[0] == '#') {
        if(val.size() == 9) {
          auto hex = [&](char c) -> int { if (c>='0'&&c<='9') return c-'0'; if (c>='a'&&c<='f') return 10+(c-'a'); if (c>='A'&&c<='F') return 10+(c-'A'); return -1; };
          auto byteAt = [&](size_t i) -> int { int hi=hex(val[i]); int lo=hex(val[i+1]); if (hi<0||lo<0) return -1; return (hi<<4)|lo; };
          int r = byteAt(1), g = byteAt(3), b = byteAt(5), a = byteAt(7);
          if(r >= 0 && g >= 0 && b >= 0 && a >= 0) {
            out = packColorRGBA255(uint8_t(r), uint8_t(g), uint8_t(b), uint8_t(a));
            return true;
          }
        }
        return false;
      }
      // r,g,b,a floats
      float rf = 0, gf = 0, bf = 0, af = 1;
      try {
        size_t p1 = val.find(',');
        if(p1 == std::string::npos) return false;
        rf = std::stof(val.substr(0, p1));
        size_t p2 = val.find(',', p1 + 1);
        if(p2 == std::string::npos) return false;
        gf = std::stof(val.substr(p1 + 1, p2 - (p1 + 1)));
        size_t p3 = val.find(',', p2 + 1);
        if(p3 == std::string::npos) return false;
        bf = std::stof(val.substr(p2 + 1, p3 - (p2 + 1)));
        af = std::stof(val.substr(p3 + 1));
      } catch(...) {
        return false;
      }
      auto clamp01 = [&](float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); };
      uint8_t r = uint8_t(clamp01(rf) * 255.f + 0.5f);
      uint8_t g = uint8_t(clamp01(gf) * 255.f + 0.5f);
      uint8_t b = uint8_t(clamp01(bf) * 255.f + 0.5f);
      uint8_t a = uint8_t(clamp01(af) * 255.f + 0.5f);
      out = packColorRGBA255(r, g, b, a);
      return true;
    }

    struct OutputFormatDebugDisplayCmdSink : public Ravl2::OutputFormat {
      OutputFormatDebugDisplayCmdSink() : OutputFormat("DebugDisplayCmdSink", "", "display", 1100) {}

      static std::optional<NormalizationSettings> parseNormControls(const std::string &controls)
      {
        return UrlControls::parseNormalization(controls);
      }

      //! Value of a "Key=value" control, matched as a whole key (case-insensitive).
      static std::optional<std::string> getControlValue(const std::string &controls, std::string_view key)
      {
        return UrlControls::value(controls, key);
      }

      //! True if a control flag is present as a whole token (case-insensitive): ":Clear" doesn't match ":ClearPlot".
      static bool hasControl(const std::string &controls, std::string_view flag)
      {
        return UrlControls::hasFlag(controls, flag);
      }

      //! The 3D items' :Name= and :Color= controls.
      static void name3D(const std::string &controls, std::string &name, std::optional<uint32_t> &colour)
      {
        if(auto nv = getControlValue(controls, ":Name="))
          name = *nv;
        if(auto colv = getControlValue(controls, ":Color=")) {
          uint32_t rgba {};
          if(parseColorRgba(*colv, rgba))
            colour = rgba;
          else
            SPDLOG_WARN("DebugDisplay: invalid :Color spec '{}', keeping default", *colv);
        }
      }

      //! Before a 3D item: :Up=+Z (which way is drawn up), :Hide=a,b and :Show=a,b (items by name).
      static void view3D(const std::string &channel, const std::string &controls)
      {
        auto cmd = std::make_shared<SetView3D>(channel);
        if(auto uv = getControlValue(controls, ":Up=")) {
          cmd->up = parseUpAxis(*uv);
          if(!cmd->up)
            SPDLOG_WARN("DebugDisplay: invalid :Up value '{}' (+Y, -Y, +Z or -Z); ignored", *uv);
        }
        const auto names = [&](std::string_view key, std::vector<std::string> &out) {
          auto v = getControlValue(controls, key);
          if(!v)
            return;
          size_t at = 0;
          while(at <= v->size()) {
            const size_t comma = std::min(v->find(',', at), v->size());
            if(comma > at)
              out.push_back(v->substr(at, comma - at));
            at = comma + 1;
          }
        };
        names(":Hide=", cmd->hide);
        names(":Show=", cmd->show);
        if(cmd->up || !cmd->hide.empty() || !cmd->show.empty())
          DebugDisplay::enqueue(cmd);
      }

      //! After a 3D item: :Fit=keep (0 to 1) fits the view to the middle 'keep' of the positions on each axis.
      static void fit3D(const std::string &channel, const std::string &controls)
      {
        auto fv = getControlValue(controls, ":Fit=");
        if(!fv)
          return;
        auto fit = std::make_shared<FitView3D>(channel);
        try {
          fit->keep = std::stof(*fv);
        } catch(...) {
          SPDLOG_WARN("DebugDisplay: invalid :Fit value '{}'; fitting everything", *fv);
          fit->keep = 1.0f;
        }
        DebugDisplay::enqueue(fit);
      }

      std::optional<StreamOutputPlan> probe(const ProbeOutputContext &ctx) override
      {
        auto parsed = parseDisplayUrl(ctx.mUrl);
        if(!parsed) return std::nullopt;

        // Target sink type: shared_ptr<IRenderCommand>
        using CmdPtr = std::shared_ptr<IRenderCommand>;

        std::optional<ConversionChain> conv;
        if(ctx.mSourceType != typeid(CmdPtr)) {
          conv = typeConverterMap().find(typeid(CmdPtr), ctx.mSourceType);
          if(!conv.has_value()) {
            return std::nullopt;// we only accept types convertible to CmdPtr
          }
        }

        auto stream = std::make_shared<StreamOutputCall<CmdPtr>>([url = ctx.mUrl](const CmdPtr &cmd, std::streampos pos) -> std::streampos {
          (void)pos;
          auto parsed2 = parseDisplayUrl(url);
          if(!parsed2) return std::streampos(0);

          DebugDisplay::ensureStarted({});

          // Handle :Clear first if present
          if(!parsed2->controls.empty() && hasControl(parsed2->controls, ":Clear")) {
            auto clearCmd = std::make_shared<ClearChannelCommand>(parsed2->channel);
            DebugDisplay::enqueue(clearCmd);
          }

          // Handle normalization controls if present
          if(!parsed2->controls.empty()) {
            if(auto ns = parseNormControls(parsed2->controls)) {
              auto normCmd = std::make_shared<SetNormalization2D>(parsed2->channel, *ns);
              DebugDisplay::enqueue(normCmd);
            }
          }

          // If this is a recognized command, adjust with URL context
          if(cmd) {
            // Check if it's any of the SetBaseImage2D template instantiations
            bool isImageCmd = false;
            if(auto *setImgU8 = dynamic_cast<SetBaseImage2D_U8 *>(cmd.get())) {
              setImgU8->channel = parsed2->channel;
              isImageCmd = true;
            } else if(auto *setImgF32 = dynamic_cast<SetBaseImage2D_F32 *>(cmd.get())) {
              setImgF32->channel = parsed2->channel;
              isImageCmd = true;
            } else if(auto *setImgRGB = dynamic_cast<SetBaseImage2D_RGB8 *>(cmd.get())) {
              setImgRGB->channel = parsed2->channel;
              isImageCmd = true;
            } else if(auto *setImgI16 = dynamic_cast<SetBaseImage2D_I16 *>(cmd.get())) {
              setImgI16->channel = parsed2->channel;
              isImageCmd = true;
            } else if(auto *setImgI32 = dynamic_cast<SetBaseImage2D_I32 *>(cmd.get())) {
              setImgI32->channel = parsed2->channel;
              isImageCmd = true;
            }

            if(isImageCmd) {
              DebugDisplay::enqueue(cmd);
            } else if(auto *poly = dynamic_cast<AddPolylineOverlay2D *>(cmd.get())) {
              // Optional: clear overlays first
              if(!parsed2->controls.empty() && hasControl(parsed2->controls, ":ClearOverlays")) {
                auto clearOv = std::make_shared<ClearOverlays2D>(parsed2->channel);
                DebugDisplay::enqueue(clearOv);
              }
              // Set channel and style hints from controls
              poly->channel = parsed2->channel;
              // Mode
              if(auto mv = getControlValue(parsed2->controls, ":Mode=")) {
                if(UrlControls::iequals(*mv, "Replace")) poly->mode = AddPolylineOverlay2D::Mode::Replace;
                else
                  poly->mode = AddPolylineOverlay2D::Mode::Append;
              }
              // Closed
              if(auto cv = getControlValue(parsed2->controls, ":Closed=")) {
                poly->closed = (UrlControls::iequals(*cv, "true") || *cv == "1");
              }
              // Width
              if(auto wv = getControlValue(parsed2->controls, ":Width=")) {
                try {
                  poly->widthPx = std::max(0.1f, std::stof(*wv));
                } catch(...) {}
              }
              // Color
              if(auto colv = getControlValue(parsed2->controls, ":Color=")) {
                uint32_t rgba {};
                if(parseColorRgba(*colv, rgba)) poly->rgba = rgba;
                else {
                  SPDLOG_WARN("DebugDisplay: invalid :Color spec '{}', keeping default", *colv);
                }
              }
              DebugDisplay::enqueue(cmd);
            } else if(auto *volume = dynamic_cast<SetVolume3D *>(cmd.get())) {
              // A volume, shown a slice at a time. :Axis=0|1|2 and :Slice=n choose the slice.
              volume->channel = parsed2->channel;
              try {
                if(auto av = getControlValue(parsed2->controls, ":Axis="))
                  volume->axis = unsigned(std::clamp(std::stoi(*av), 0, 2));
                if(auto sv = getControlValue(parsed2->controls, ":Slice="))
                  volume->index = std::stoi(*sv);
              } catch(...) {
                SPDLOG_WARN("DebugDisplay: invalid :Axis or :Slice in '{}', ignored", url);
              }
              DebugDisplay::enqueue(cmd);
            } else if(auto *mesh = dynamic_cast<SetMesh3D *>(cmd.get())) {
              // A mesh in the channel's 3D view. :Name=n replaces the mesh of that name (default "mesh");
              // :Color=#RRGGBBAA or r,g,b,a colours it. With points and lines too: :Up=, :Hide=, :Show=, :Fit=.
              mesh->channel = parsed2->channel;
              name3D(parsed2->controls, mesh->name, mesh->colour);
              view3D(parsed2->channel, parsed2->controls);
              DebugDisplay::enqueue(cmd);
              fit3D(parsed2->channel, parsed2->controls);
            } else if(auto *pc3d = dynamic_cast<SetPointCloud3D *>(cmd.get())) {
              // Points in the channel's 3D view: :Name=n (default "points"), :Color=, :PointSize=3, :Up=, :Hide=, :Show=, :Fit=.
              pc3d->channel = parsed2->channel;
              name3D(parsed2->controls, pc3d->name, pc3d->colour);
              if(auto sv = getControlValue(parsed2->controls, ":PointSize=")) {
                try {
                  pc3d->pointSize = std::stof(*sv);
                } catch(...) {
                  SPDLOG_WARN("DebugDisplay: invalid :PointSize value '{}'; one pixel", *sv);
                }
              }
              view3D(parsed2->channel, parsed2->controls);
              DebugDisplay::enqueue(cmd);
              fit3D(parsed2->channel, parsed2->controls);
            } else if(auto *lines = dynamic_cast<SetLines3D *>(cmd.get())) {
              // Lines in the channel's 3D view: :Name=n (default "lines"), :Color=, :Closed=1, :Up=, :Hide=, :Show=, :Fit=.
              lines->channel = parsed2->channel;
              name3D(parsed2->controls, lines->name, lines->colour);
              if(auto cv = getControlValue(parsed2->controls, ":Closed="))
                lines->closed = UrlControls::iequals(*cv, "true") || *cv == "1";
              view3D(parsed2->channel, parsed2->controls);
              DebugDisplay::enqueue(cmd);
              fit3D(parsed2->channel, parsed2->controls);
            } else if(auto *plotCmd = dynamic_cast<AddSeriesData *>(cmd.get())) {
              // Handle plot series data with URL controls
              plotCmd->channel = parsed2->channel;

              // :Series=<name> - series identifier (default: "data")
              if(auto sv = getControlValue(parsed2->controls, ":Series=")) {
                plotCmd->seriesName = *sv;
              }

              // :Mode=Replace|Append|RingBuffer (default: Append)
              if(auto mv = getControlValue(parsed2->controls, ":Mode=")) {
                if(UrlControls::iequals(*mv, "Replace")) plotCmd->mode = SeriesUpdateMode::Replace;
                else if(UrlControls::iequals(*mv, "RingBuffer")) plotCmd->mode = SeriesUpdateMode::RingBuffer;
                else plotCmd->mode = SeriesUpdateMode::Append;
              }

              // :MaxPoints=<n> - ring buffer size limit
              if(auto mp = getControlValue(parsed2->controls, ":MaxPoints=")) {
                try {
#pragma GCC diagnostic push
#ifndef __clang__
#pragma GCC diagnostic ignored "-Wuseless-cast"
#endif
                  [[maybe_unused]] size_t maxPts = std::max(static_cast<size_t>(10), static_cast<size_t>(std::stoul(*mp)));
#pragma GCC diagnostic pop
                  // Note: maxPoints is per-channel, not per-command. We'll need to handle this
                  // by setting it via a separate control or defaulting in the channel state.
                  // For now, just log it.
                  SPDLOG_DEBUG("DebugDisplay: :MaxPoints={} specified (applied per-channel)", maxPts);
                } catch(...) {}
              }

              // :ClearPlot or :ClearSeries - clear before adding
              if(hasControl(parsed2->controls, ":ClearPlot")) {
                auto clearCmd = std::make_shared<ClearPlot>(parsed2->channel);
                DebugDisplay::enqueue(clearCmd);
              } else if(hasControl(parsed2->controls, ":ClearSeries")) {
                auto clearCmd = std::make_shared<ClearPlot>(parsed2->channel, plotCmd->seriesName);
                DebugDisplay::enqueue(clearCmd);
              }

              // :XAxis=<series_name> - use specified series as x-axis
              if(auto xaxis = getControlValue(parsed2->controls, ":XAxis=")) {
                auto xaxisCmd = std::make_shared<SetPlotXAxis>(parsed2->channel, *xaxis);
                DebugDisplay::enqueue(xaxisCmd);
              }

              DebugDisplay::enqueue(cmd);
            } else if(auto *multiPlotCmd = dynamic_cast<AddMultiSeriesData *>(cmd.get())) {
              // Handle multi-series plot data with URL controls
              multiPlotCmd->channel = parsed2->channel;

              // :Mode=Replace|Append|RingBuffer (default: Append)
              if(auto mv = getControlValue(parsed2->controls, ":Mode=")) {
                if(UrlControls::iequals(*mv, "Replace")) multiPlotCmd->mode = SeriesUpdateMode::Replace;
                else if(UrlControls::iequals(*mv, "RingBuffer")) multiPlotCmd->mode = SeriesUpdateMode::RingBuffer;
                else multiPlotCmd->mode = SeriesUpdateMode::Append;
              }

              // :X=<value> - optional shared x-value
              if(auto xv = getControlValue(parsed2->controls, ":X=")) {
                try {
                  multiPlotCmd->xValue = std::stof(*xv);
                } catch(...) {}
              }

              // :ClearPlot - clear before adding
              if(hasControl(parsed2->controls, ":ClearPlot")) {
                auto clearCmd = std::make_shared<ClearPlot>(parsed2->channel);
                DebugDisplay::enqueue(clearCmd);
              }

              // :XAxis=<series_name> - use specified series as x-axis
              if(auto xaxis = getControlValue(parsed2->controls, ":XAxis=")) {
                auto xaxisCmd = std::make_shared<SetPlotXAxis>(parsed2->channel, *xaxis);
                DebugDisplay::enqueue(xaxisCmd);
              }

              DebugDisplay::enqueue(cmd);
            } else if(auto *multiVecCmd = dynamic_cast<AddMultiSeriesVectors *>(cmd.get())) {
              // Handle multi-series vector data with URL controls
              multiVecCmd->channel = parsed2->channel;

              // :Mode=Replace|Append|RingBuffer (default: Append)
              if(auto mv = getControlValue(parsed2->controls, ":Mode=")) {
                if(UrlControls::iequals(*mv, "Replace")) multiVecCmd->mode = SeriesUpdateMode::Replace;
                else if(UrlControls::iequals(*mv, "RingBuffer")) multiVecCmd->mode = SeriesUpdateMode::RingBuffer;
                else multiVecCmd->mode = SeriesUpdateMode::Append;
              }

              // :ClearPlot - clear before adding
              if(hasControl(parsed2->controls, ":ClearPlot")) {
                auto clearCmd = std::make_shared<ClearPlot>(parsed2->channel);
                DebugDisplay::enqueue(clearCmd);
              }

              // :XAxis=<series_name> - use specified series as x-axis
              if(auto xaxis = getControlValue(parsed2->controls, ":XAxis=")) {
                auto xaxisCmd = std::make_shared<SetPlotXAxis>(parsed2->channel, *xaxis);
                DebugDisplay::enqueue(xaxisCmd);
              }

              DebugDisplay::enqueue(cmd);
            } else {
              // For other commands we just enqueue as-is.
              DebugDisplay::enqueue(cmd);
            }
          }
          return std::streampos(0);
        });

        if(ctx.mSourceType == typeid(CmdPtr)) {
          return StreamOutputPlan {.mStream = stream, .mConversion = {}, .mCost = 1.0f};
        }
        return StreamOutputPlan {.mStream = stream, .mConversion = conv.value(), .mCost = conv->conversionLoss()};
      }
    };

    [[maybe_unused]] bool g_registerCmdSink = []() {
      SPDLOG_DEBUG("Registering DebugDisplay 'display' command sink (shared_ptr<IRenderCommand>)");
      return outputFormatMap().add(std::make_shared<OutputFormatDebugDisplayCmdSink>());
    }();

  }// namespace
}// namespace Ravl2::DebugDisplay
