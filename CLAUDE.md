# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

RAVL2 (Recognition And Vision Library 2) is a computer vision library written in C++23. It's a modernized port of the original RAVL library with efficient interoperability with OpenCV (optional) and other vision libraries. The project is work in progress with incomplete implementations that may change significantly.

## Build Commands

### Standard Build
```bash
mkdir cmake-build-debug
cd cmake-build-debug
cmake ..
cmake --build .
```

### Build Types
- **Default**: Development build
- **Debug**: Standard debug build
- **Release**: Optimized build with LTO/IPO enabled
- **RelWithDebInfo**: Release with debug symbols

### Sanitizer Builds
The `RAVL2_ENABLE_SANITIZER_*` options are OFF by default. Every library and dependency must be built with the
same sanitizer flags, so enable them in a separate, clean build directory for the whole tree:
```bash
cmake -DRAVL2_ENABLE_SANITIZER_ADDRESS=ON -DRAVL2_ENABLE_SANITIZER_UNDEFINED=ON ..
```

### Running Tests
```bash
cd cmake-build-debug
ctest
```

### Running a Single Test
Tests use Catch2 framework. To run specific tests:
```bash
./build/test/tests "test name or [tag]"
```

### Building Examples
Examples are built by default. Disable with:
```bash
cmake -DRAVL2_BUILD_EXAMPLES=OFF ..
```

## Code Structure

The library is organized into modules under `src/Ravl2/`:

- **3D**: 3D geometry, pinhole cameras, triangle meshes (faces hold vertex indices), mesh files (OBJ, PLY; `MeshIO.hh`),
  signed distance volumes: depth fusion, distance transforms, marching cubes (`DepthFusion.hh`, `VoxelGrid.hh`,
  `MarchingCubes.hh`; the `doVolume` tool), rays through voxels (`VoxelRayIter.hh`), meshes into voxels
  (`VoxeliseMesh.hh`), triangulating points from views (`Triangulate.hh`), drawing meshes into a view (depth, face, barycentrics; `Rasterise.hh`)
- **Display**: Debug visualization system with multiple backends (SDL2+bgfx+ImGui); a timeline with one current time
  and rows of signals (`Timeline.hh`, `TIMELINE_PLAN.md`), camera tracks, points, meshes and pictures that follow it (`Timed3D.hh`, `ImageSequence.hh`), and the scene seen
  from a track's camera (`CameraView3D.hh`), features over pictures and camera views in layers (`Overlays.hh`); textured meshes; volumes shown a slice at a
  time (`SetVolume3D.hh`), meshes, points and lines in 3D views (`SetMesh3D.hh`, `SetPointCloud3D.hh`, `SetLines3D.hh`,
  `Viewport3DNode.hh`; shaders compiled in)
  - `Backends/`: Rendering backend implementations
  - `Commands/`: Display command handling
  - `Ui/`: User interface components
  - `3D/`: 3D scene rendering nodes
- **DLib**: Interoperability with DLib library
- **Geometry**: Affine transforms and geometric constructions
- **Image**: Image processing, segmentation, boundaries, region growing, edges (sub-pixel chains, segments, search
  along a normal; `EdgeDetector.hh`), Hough lines (PPHT; `PPHT.hh`), calibration charts from regions
  (`ChartDetector.hh`), morphology (`Morphology.hh`), distance transforms (`DistanceTransform.hh`), remapping and
  undistorting images (`Remap.hh`); measurements against OpenCV in `src/Ravl2/Image/ReadMe.md`
- **IO**: File handling and input/output operations; numbered files (`pic/{}.jpg`) read as one stream
  (`NumberedFiles.hh`)
- **Math**: Linear algebra, statistics, optimization algorithms
- **LeastSquares**: Non-linear least squares: `solveLM` (fixed size, real time), `SparseLM` (bundle adjustment),
  manifolds, robust kernels, residuals with Jacobians (or by differences, `NumericJacobian.hh`), bounds, RANSAC, robust fits, fundamental and essential matrices, camera intrinsics
  (calibration), similarities (joining reconstructions, fixing scale), two-view starts (`TwoViewStart.hh`), a camera's pose from known points (P3P with RANSAC; `PoseFromPoints.hh`), a start from many views of a small object (`ManyViewStart.hh`), rotation averaging (`RotationAveraging.hh`); see `src/Ravl2/LeastSquares/ReadMe.md`
- **Estimation**: Kalman filters on manifold states (`KalmanFilter.hh`), motion models, an IMU error-state filter
  for legged robots (`ImuModel.hh`); see `src/Ravl2/Estimation/ReadMe.md`
- **OpenCV**: Interoperability with OpenCV (optional: built only when OpenCV is found, as are the examples and tests
  that use it)
- **OpenGL**: OpenGL rendering utilities
- **Optimise**: Optimization algorithms (Bayesian, particle swarm, random search, CMA-ES with restarts for noisy
  costs in many dimensions: `CmaesOptimise.hh`)
- **Pixel**: Pixel types and colour space handling, planar images (`PixelPlane.hh`), YCbCr families
- **GoPro**: GPMF metadata (GPS, IMU) from GoPro files (optional, needs gpmf-parser)
- **Qt**: Qt framework interoperability (optional)
- **RealSense**: Intel RealSense depth cameras through librealsense2 (optional, built when the SDK is found)
- **Video**: Video I/O using FFmpeg, frame handling, media containers, live capture (`camera://` URLs, device
  identity and discovery, native V4L2 raw formats, V4L2 controls as attributes, native macOS AVFoundation capture),
  reading ahead on a thread (`ReadAheadIterator.hh`),
  live network streams (`rtsp://`, `srt://`, `udp://`, `rtmp://`, reconnecting; `NetworkStream.hh`), RavlIO reading of images, timestamped images, audio
  (`AudioChunk`) and frames; see `src/Ravl2/Video/ReadMe.md` and `src/Ravl2/Video/CaptureDevices.md`

Core utilities at `src/Ravl2/`:
- `Array.hh`, `Array1.hh`: N-dimensional array types (thread-safe reference-counted)
- `Index.hh`, `IndexRange.hh`: Index and range types for array access
- `Configuration.hh`: JSON-based configuration system
- `IO/Attributes.hh`: live, named settings and metadata of streams and devices (json values, JSON Schema
  descriptions); separate from Configuration, see "Attributes" in `IO/ReadMe.md`
- `Types.hh`: Common type definitions and utilities
- `Threads.hh`: the process-wide thread count of Ravl2's own parallel loops (`setDefaultThreads()`; a count of 0
  means that default, 1 the calling thread only; depth fusion and view counts, and `SparseLM::setThreads()`, whose
  default is 1; not the optimisers, whose `maxThreads` 0 means single-threaded), and `availableCpus()` (the calling thread's affinity; CPU quotas not counted)
- `Numerics.hh`: repeatable (the default: the same bits on every run of a build) or fast arithmetic, process-wide
  (`setDefaultNumerics()`) or per routine (`SparseLM::setNumerics()`). Fast may use code chosen by processor (AVX2);
  check that a routine's two modes agree to rounding. Code built for other instruction sets goes in a file of its
  own with Eigen renamed (`LeastSquares/DenseCholeskyFast.cc`), so the linker can't share it.

## Array Architecture

The Array<T,N> type is fundamental to RAVL2:
- Last dimension is contiguous in memory for efficient access
- Thread-safe reference-counted handles to data
- Views can be reshaped without copying
- Support common operations: `fill()`, `copy()`, `clip()`, `clamp()`, `view()`, `access()`, `clone()`
- Image coordinates: origin at top-left, first dimension is vertical (rows), second is horizontal (columns)
- An array's range can start anywhere, including negative values (a clipped view keeps its parent's coordinates).
  Index with absolute coordinates (`for(int r : img.range(0))`, `&img[r][img.range(1).min()]`), never from 0, and
  treat an empty range as nothing to do. `test/test_offset_origins.cc` checks this; add a case for new image code.
- Eigen vectors (`Point`, `Vector`) aren't zeroed by `{}`: use `::Zero()`.
- `Array(range)` zeroes its elements (pixels too); `Array(range, uninitialised)` doesn't, for code that writes every
  element before reading any.
- Allocate array buffers with `detail::makeArrayBuffer<T>(n)` (`Array1.hh`), not `std::make_shared<T[]>`: Apple's
  libc++ under-allocates the latter, and the helper pads it.

## Pixels and colour

- RAVL2 "YUV" (`PixelYUV8`, `YUV420Image<C>`, ...) is full range BT.601 YCbCr, as JPEG uses.
- Video's other encodings have their own types, by `YCbCrFamily` (`BT601`, `BT709`, `BT601Limited`,
  `BT709Limited`): `PixelYCbCr<C, family>`, `YCbCr420Image<C, family>` (and 422/444). The type says how to convert
  to RGB; video is delivered in the file's own family without a colour pass (HD: `BT709Limited`).
  `convertYCbCrFamily` converts between families plane by plane. See `src/Ravl2/Video/ReadMe.md` ("Colour").

## Key Design Patterns

### Common Functions
- `fill(x, value)` - Fill x with value
- `copy(x, y)` - Copy y to x (output first argument)
- `clip(x, y)` - Return array x clipped to range y
- `clamp(x, y)` - Return value x limited to range y
- `view(x)` - Return a view of x that can be reshaped
- `access(x)` - Return reference with broadcast semantics
- `clone(x)` - Return deep copy
- `inverse(x)` - Return inverse: `std::optional<>` for anything that can be singular (matrices, Affine,
  Projection, ScaleTranslate); a plain value for transforms that can't (Translate, Isometry3, unit Quaternion)
- `fit(&x, y)` - Fit model x to data y

### Argument Order
Output parameters come first (e.g., `copy(output, input)`).

## Coding Conventions

### Language: C++23
- Use modern features: `std::span`, smart pointers, concepts
- No raw pointers - use `std::shared_ptr` or `std::unique_ptr`
- Source files: `.cc`, header files: `.hh`
- Use `#pragma once` instead of include guards
- RAII for resource management
- Avoid `using namespace ...` except for literals (e.g., `std::chrono_literals`)

### Naming
- Classes/namespaces: `PascalCase`
- Functions/variables: `camelCase`
- Member variables: prefix with `m` (e.g., `mPlanInterval`)
- Template arguments: suffix with `T` (e.g., `DataT`, `RealT`)

### Libraries
- **Logging**: `spdlog` with capitalized methods: `SPDLOG_INFO("Message {}", var)`
- **Math**: Eigen for vectors and matrices
- **Time**: `std::chrono`
- **Images**: RAVL2 types for image/file IO
- **JSON**: `nlohmann_json::json`
- **Formatting**: `fmt::format("{}", var)` - avoid `std::cout`/`std::cerr`
- **CLI**: CLI11 for command-line parsing
- **Serialization**: cereal
- **Testing**: Catch2

### Code Style
- Indentation: 2 spaces, no tabs
- Format with `.clang-format` in root directory
- Document with Doxygen: `//!` comments with `@` tags
- Include examples in comments if usage isn't clear
- Keep code out of headers unless templates or small inline methods
- Thread safety: Document which methods are thread-safe

### Testing
Unit tests in `test/` directory use Catch2. Write concise tests covering required functionality with minimal test cases.

- Test names must not contain `[` or `]` (Catch2 reads them as tags, and CTest discovery merges tests).
- Static registration: optimisers and sample generators are created by name only if linked; `initOptimise()` (like
  `initIO()`) pulls them into static builds. `test/test_static_registration.cc` checks it.
- Display (SDL + bgfx) can be run headless (`RAVL2_HEADLESS=1`), or on a real X display: set
  `RAVL2_DISPLAY_SCREENSHOT=file.ppm` to save the window ~2 s after start and inspect the image (window grabs with
  X tools come back black under Vulkan). Vsync is off by default (`RAVL2_DISPLAY_VSYNC=1` turns it on); with it on
  and no monitor showing the window, rendering stops after the first frame. The window comes to the front unless
  `RAVL2_DISPLAY_NO_FOCUS=1`. It opens at 80 % of the screen with text scaled to it (2x at 4K); set
  `RAVL2_DISPLAY_SIZE=WxH` and `RAVL2_DISPLAY_SCALE=1.5` to choose. Programs using `display://` must call `DebugDisplay::initDisplay()`. Closing the window doesn't end the
  program: live loops check `DebugDisplay::windowClosed()`.
- macOS (Apple clang) checks run in the EnkiVision_Mac session; there, ASan needs
  `ASAN_OPTIONS=detect_container_overflow=0` (the system libc++ isn't instrumented).

## Dependencies

Required:
- CMake 3.21+
- C++23 compiler (Clang/GCC/MSVC)

Not used: BLAS/LAPACK and xtensor (dropped in 267dc07 and earlier; on macOS `SparseLM`'s Fast numerics use
Accelerate, part of the system).

Auto-downloaded if not found:
- Eigen3, cereal, spdlog, fmt, nlohmann_json, CLI11, Catch2; gpmf-parser (GoPro; `WITH_GPMF`, not with `RAVL2_MIN_DEPS`)

Optional, each part built only when its library is found:
- OpenCV 4.5+ (the Ravl2OpenCV bridge, and the examples and tests that use it; doDisplay uses it for more file formats)
- FFmpeg (Video files and streams; `WITH_FFMPEG`)
- libjpeg, libpng (ImageIO's JPEG and PNG)
- Qt5/Qt6, DLib (interoperability; left out with `RAVL2_MIN_DEPS`)
- SDL2, bgfx, ImGui (the Display stack; bgfx is downloaded, ImGui is in `Display/ThirdParty`;
  `RAVL2_ENABLE_DISPLAY_STACK`, and left out with `RAVL2_MIN_DEPS`)
- librealsense2 (for RealSense; also found in ROS installs under `/opt/ros/*`, or set `realsense2_DIR`)

## Project Options

Key CMake options in `ProjectOptions.cmake`:
- `RAVL2_BUILD_EXAMPLES`: Build example programs (default ON)
- `RAVL2_ENABLE_CLANG_TIDY`: Static analysis (default ON)
- `RAVL2_ENABLE_CACHE`: Use ccache (default ON)
- `RAVL2_MIN_DEPS`: Minimal dependencies build (default OFF)
- `RAVL2_ENABLE_DISPLAY_STACK`: Enable SDL2+bgfx+ImGui display (default ON)
- `RAVL2_WITH_CHOLMOD`: Use CHOLMOD for `SparseLM`'s sparse factorisation (default OFF: its supernodal module is
  GPL; in `src/Ravl2/LeastSquares/CMakeLists.txt`)
- `RAVL2_WITH_REALSENSE`: Build RealSense support if librealsense2 is found (default ON; in `src/Ravl2/CMakeLists.txt`)

## Key Files

- `Dependencies.cmake`: Full dependency list and configuration
- `ProjectOptions.cmake`: Build options and compiler settings
- `.github/copilot-instructions.md`: Additional coding guidelines
- `CHANGELOG.md`: Client-visible changes, with breaking changes and data compatibility marked
- `ReviewFindings.md`: The library review checklist (bugs fixed, open gaps and improvements, pending checks)
- `ROADMAP.md`: Planned work in order (what to port from the original RAVL, what to write new)
- `.clang-format`: Code formatting rules
- `scripts/autoport_ravl.sh`: Script for porting from original RAVL library

## Licensing

Original RAVL code: LGPL
New code in this project: MIT
