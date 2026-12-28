# Ravl2 Debug Display -- Status and Roadmap

## Build Notes

Use the preconfigured Ninja build directory at the project root: `cmake-build-debug`.
- Build: `cmake --build cmake-build-debug`
- Clean: `ninja -C cmake-build-debug clean`
- This preset has all display stack options enabled (SDL2 + bgfx + ImGui).

## Completed

### Core Architecture (Phases 1-3)
- Command/Node pipeline: `IRenderCommand`, `ISceneNode`, `ChannelRegistry`, `ChannelState`
- Thread-safe bounded queue with backpressure / drop-oldest policy
- `display://` URL scheme with `TypeConverter` integration (`IOFormatAdapter.cc`)
- Headless mode for testing (`setHeadless()` / `setHeadlessForTests()`)
- SDL2 window + bgfx backend (`BGFXContext`) + ImGui docking (`ImguiBgfxBridge`)

### 2D Image Display (Phase 4)
- Pixel types: `uint8_t`, `float`, `PixelRGB8`, `int16_t`, `int32_t`
- Normalization policies: Auto (min/max), Fixed (user range), Percentile
- Pan/zoom via `InputController2D`
- Pixel query tooltips with type-specific formatting
- bgfx texture upload displayed via `ImGui::Image`

### 2D Overlays (Phase 5 -- partial)
- `Polyline2DNode` with Append/Replace modes, color, width, closed
- `TypeConverter`: `PolyLine<float,2>` -> `AddPolylineOverlay2D`
- `CompositeNode` composition for image + overlays

### Time Series Plots (Phase 7a-7e)
- ImPlot integration with per-channel `PlotState`
- `AddSeriesData`: Replace / Append / RingBuffer modes
- Multi-series: `map<string,float>`, `map<string,vector<float>>`
- `ClearPlot`, `SetPlotXAxis`, followMode, auto-fit axes
- TypeConverters: `Array<float,1>`, `vector<float>`, maps

### UI Framework (Phase 4.9)
- ImGui docking: `Dockspace`, `ChannelWindows`, `ControlsPanel`, `StatusBar`, `Plots`
- `InputController2D` per-channel state for pan/zoom

### Volumes as slices
- `SetVolume3D` / `SetVolumeSlice`: an `Array<float, 3>` or `VoxelVolume<float>` shown a slice at a time as the
  channel's base image, with axis and slice controls in the Controls panel (`examples/exVolumeView`)

### 3D (Phase 6a, 6c, part of 6b and 6e)
- `Viewport3DNode`: named items (triangles, points, lines) drawn by bgfx into an offscreen target with depth,
  shown as an ImGui image; the grid drawn with depth; fit to bounds (camera and grid size); near and far planes
  from the scene each frame
- `OrbitCamera`: orbit/pan/dolly with view/projection matrix math (depth converted for OpenGL's clip space)
- Shaders `shaders/mesh3d/` (and `shaders/meshtex/`, textured meshes drawn unlit) compiled by shaderc into C arrays (GLSL, ESSL, SPIR-V, Metal) at build time
- `SetMesh3D` (`TriMesh<float>`, `display://...:Name=..:Color=..`; `TexTriMesh<float>` with its images, mip
  levels made when sent; a time per face with `timedMesh()`), `SetPointCloud3D` (`PointSet<float, 3>`,
  named and coloured the same way), `SetLines3D` (`PolyLine<float, 3>` as a path, `:Closed=1`; or segments, for
  camera outlines), `FitView3D` (all, the middle fraction on each axis so strays are left out, or a given box;
  `:Fit=0.98` on any of them); `SetView3D`: items hidden and shown by name (`:Hide=`, `:Show=`, boxes in the
  Controls panel) and which way is up (`UpAxis`, `:Up=+Z`, a box in the panel); points bigger than a pixel
  (`pointSize`, `:PointSize=`, sliders in the panel), drawn as squares sized in the vertex shader
- `Grid3DOverlay`: the CPU-projected grid, now only where there are no 3D shaders

## Remaining Work

### Phase 5 -- Additional 2D Overlay Adapters
- [ ] TypeConverter: `std::vector<Point<float,2>>` -> polyline overlay
- [ ] TypeConverter: 2D line segments

### Phase 4 -- Direct bgfx Renderer (optional; ImGui path works)
- [ ] Aspect-fit textured quad via bgfx draw (shaders ready: `vs_image.sc`, `fs_image.sc`)
- [ ] Resize handling for direct quad path
- [ ] Fallback: automatic switch if bgfx shader load fails

### Phase 6 -- 3D Rendering
- [ ] 6b: Axes triad, point size (depth test and per-vertex colour are done)
- [ ] 6d: TypeConverter adapters for more Ravl2/Eigen geometry types (TriMesh and PointSet are done)
- [ ] 6e: PinholeCamera interop: draw cameras, view from one (fit-to-bounds is done)
- [ ] An up axis choice (y down for camera coordinates), picking a point, Direct3D shaders (need Windows' shaderc)
- [ ] 6g: Unit tests for camera math, AABB, adapter validation

## Deferred / Stretch

- [x] Phase 7f, part 1: the timeline (`Timeline.hh`): one current time, rows of values, spans and events, the
  Timeline window; see `TIMELINE_PLAN.md`
- [x] Phase 7f, part 2a: pose tracks and points with times (`Timed3D.hh`)
- [x] Phase 7f, part 2b: image sequences from RavlIO streams (`ImageSequence.hh`), numbered image files
  (`IO/NumberedFiles.hh`)
- [x] Phase 7f, part 3a: what isn't shown said on screen (missing values, gaps between spans, hidden items,
  points away from the time, data left out)
- [ ] Phase 7f, part 3b: picking; image sequences timed by `TimedImage`, and live
- [ ] Phase 7g: Waterfall display (2D texture accumulation with colormaps)
- [ ] Phase 8: Persistence (docking layout save/restore, JSON config)
- [ ] Phase 9: Audio (SDL2 PCM playback viewer)
- [ ] Phase 10: VR (OpenXR stereo rendering)
- [ ] Phase 11: QA stress tests (backpressure, overflow, adapter registry)
