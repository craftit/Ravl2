# Ravl2 review findings (2026-11-28, updated 2026-11-30)

Library-wide review for bugs, gaps and improvements. Line numbers are as of commit 8808ebf.
Tick items off (`[x]`) as they are fixed, noting the commit. Items marked *(verified)* were
reproduced with a scratch program (ASan/UBSan/valgrind) during the review; the rest are from
reading the code.

Work order: Batch 1 → 4, then the remaining bugs by area, then gaps/improvements.

Fixes that change APIs, behaviour callers may rely on, or saved data are listed in `CHANGELOG.md` (under Changed and Data compatibility).

---

## Batch 1 — silent failures in IO, Video and image files

- [x] **IO-1** `IO/StreamInput.hh:27,73,103,139,155`, `StreamOutput.hh:28,76,159`, `VideoIO.cc:264`, `Cereal.hh` — `std::numeric_limits<std::streampos>::max()` is 0 (not specialised), so the default end offset is 0, `begin()==end()` and range-for over a video/file stream runs 0 times. *(verified)*
- [x] **IO-2** `IO/Cereal.hh:223-251` — writing >1 object to a binary cereal stream overwrites the header (seekp to object index, caused by IO-1); line 243 tests `BinaryInputArchive` in the output class so `mEnd` counts objects not bytes; input `get()` re-reads object 0. *(verified)*
- [x] **IO-3** `IO/TypeConverter.cc:38` — `findInternal` pops the *lowest*-quality chain from the multimap (higher is better), so the lossiest conversion route wins. *(verified)*
- [x] **VID-1** `Video/VideoIO.cc:61-81` + `FfmpegMultiStreamIterator.cc:424-428` — at EOS `next()` keeps `mCurrentFrame`; the RavlIO reader returns the last frame forever. *(verified)*
- [x] **IMG-IO-1** `ImageIO/JpegTurboImageIO.cc:74,488,535` — libjpeg default `error_exit` calls `exit()`; a corrupt JPEG terminates the process. *(verified)*
- [x] **IMG-IO-2** `ImageIO/PngImageIO.cc:118-194` — row bytes never checked against destination pixel size; grey+alpha → `uint8_t` corrupts the heap; `png_get_color_type` read before `png_read_update_info` so strip_alpha skipped for RGB. *(verified)*
- [x] **IMG-IO-3** `ImageIO/PngImageIO.cc:127,194` — Gray16 lacks `png_set_swap` (byte-swapped on little-endian); `png_read_image` called once per interlace pass so Adam7 PNGs fail. *(verified)*
- [x] **IMG-IO-4** `ImageIO/PngImageIO.cc:389+`, `JpegTurboImageIO.cc:509,557` — encoders index `img[{y,0}]`; non-zero-origin images assert / read out of bounds. *(verified)*
- [x] **IMG-IO-5** `ImageIO/JpegTurboImageIO.cc:232` — planar YUV decode writes chroma rows at `r` instead of `yPosChroma+r`.

- [x] **IMG-IO-6** *(found while fixing)* `ImageIO/PngImageIO.cc` — the writer called `png_set_swap()` before `png_write_info()`, where it has no effect, so 16-bit PNGs were written little-endian (the reader's missing swap hid it in round trips). **Data impact:** 16-bit PNGs saved since 9b41d17 (2025-11-19) are byte-swapped and now read back swapped; see "Compatibility notes" in `ImageIO/ImageIO_Overview.md` for how to repair them.
- [x] **PIX-2** *(found while fixing)* `Pixel/PixelPlane.hh:756` — `YUV422Image` chroma planes were scaled (2,1), halving rows; 4:2:2 halves columns. Broke FFmpeg yuv422p frames, the JPEG 4:2:2 path and contradicted `convertYUYV2Planar422`. Test rewritten in (row, col) order.

## Batch 2 — core array iteration and ranges

- [x] **CORE-1** `Array1.hh:545-566` — 1-D `begin()/end()` start at `m_data` (index 0) not `range.min()`; non-zero-origin 1-D arrays iterate wrong memory. *(verified)*
- [x] **CORE-2** Empty ranges: `Array.hh:250,303-310` 0-column 2-D array loops forever; `IndexRange1.hh:461-470` `end()` is `max+1` compared with `!=` so `{6,3}` runs to overflow; `IndexRange.hh:609-612` `valid()` checks only dim 0; `Array.hh:244` `begin()` on default array asserts. *(verified)*
- [x] **CORE-3** `Array.hh:877-886` — `copy(dest, src)` with dest larger than src overruns src; same in `Pixel/Colour.hh:207-219` `convert()`; `zip()` checks no sizes. *(verified)* — fixed copy/convert; `zip()` size checks still to do (IMP-1).
- [x] **CORE-4** `Array.hh:377-380`, `ArrayIterZip.hh:94-97` — `window()` stores a pointer to a temporary range; `ScanWindow.hh:104,112` keeps a pointer to its own member (breaks on copy). *(verified for first two)*
- [x] **CORE-5** Iterator distance: `Array.hh:431`, `IndexRange.hh:631-633` use `range(0).size()` not the row width; `Array1.hh:195-198` `operator-(it,n)` adds n. *(verified)*
- [x] **CORE-6** `IndexRange.hh:121-148` — `elements()`/`area()` multiply signed sizes (two negative dims → 1); int overflow above 2^31 elements; strides/offsets are int. *(verified sign issue)* — sign issue and `elements()` overflow fixed; strides/`area()` widened in IMP-4.
- [x] **CORE-7** `Array.hh:127,134` — `ArrayAccess::operator()(i,j)` returns by value; writes lost. *(verified)*
- [x] **CORE-8** `ScanWindow.hh:82` — `ScanWindow<T,1>::index()` inverted.
- [x] **CORE-9** `ThreadedQueue.hh:112-114,130-139` — `wait()`/`popWait()` have no predicate loop; spurious wakeup / competing consumer pops empty queue (UB).
- [x] **CORE-10** `Array.hh:79-83,116-121,604-608,616-620` — debug bounds checks skip the last dimension.

Batch 2 note: `IndexRange<1>::size()` now returns 0 for empty ranges (was negative), and iterators over empty
ranges start at the end. 1-D `copy()` still copies a prefix to `dest`'s min rather than matching indices.

## Batch 3 — interop and Display crashes

- [x] **CV-1** `OpenCV/Image.hh:21`, `Image.cc` BGR spec., `ImageIO.cc:301` — `toCvMat` passes no step; clipped views read with wrong pitch. *(verified)*
- [x] **CV-2** `OpenCV/Image.cc:61` — `toArray<PixelBGRA8>` divides step by `sizeof(PixelBGR8)`. *(verified)*
- [x] **CV-3** `OpenCV/ImageIO.cc:290-297` — Array→cv::Mat conversions return non-owning Mats of by-value temporaries; multi-step save chains read freed memory.
- [x] **DSP-1** `Display/Image2DNodeBase.cc:17`, `DebugDisplay.cc:295,975` — static `g_channels` destroys bgfx textures after `bgfx::shutdown()`; crash at exit.
- [x] **DSP-2** `Display/DebugDisplay.cc:853,877` — GUI thread uses blocking `g_queue.push` on the queue only it drains; deadlock under streaming.
- [x] **DSP-3** `Display/DebugDisplay.cc:843-844` — per-frame scroll delta passed where bgfx imgui expects cumulative; ImGui/ImPlot/3D scroll cancels out.
- [x] **DSP-4** `Display/IOFormatAdapter.cc:432` — `:Clear` substring match also matches `:ClearOverlays` etc.
- [x] **DSP-5** `Display/IOFormatAdapter.cc:478,516,559,590` — mode values compared case-sensitively (`replace`, `ringbuffer` ignored).
- [x] **DSP-6** `Display/IOFormatAdapter.cc:330-333,359` — `Norm=Pct:1,99` arguments truncated at `:`; percentile unsupported in bgfx upload (`Image2DNode.cc:166`).
- [x] **DSP-7** `Display/SetNormalization2D.cc:16`, `SetBaseImage2D.hh:33` — only top-level node inspected; overlays (CompositeNode) break normalisation and get wiped on image update.
- [x] **DSP-8** `Display/AddPolylineOverlay2D.cc:19`, `Polyline2DNode.cc` — polylines treated as (x,y), RAVL2 points are (row,col). *(convention decision)*
- [x] **DSP-9** `Display/DebugDisplay.cc:1075` — macOS `runMainLoop` spins forever if the app never displays.
- [x] **DSP-10** `Display/DebugDisplay.cc:670` — SDL fallback uses `RGBA8888` for byte-order RGBA (should be `ABGR8888`/`RGBA32`).
- [x] **QT-1** `Qt/Image.hh:69,99,121,157` — width/height swapped both directions. *(verified)*
- [x] **QT-2** `Qt/Image.hh:60,64,73,80,149` — `if constexpr(cond, "msg")` always true; `toArrayView` doesn't compile; Grayscale8 asserted for all types; copy loop drops last row. *(verified)*
- [x] **DLIB-1** `Dlib/Image.hh:75` — `set_image_size` makes (rows-1)x(cols-1); dlib overruns.
- [x] **DLIB-2** `Dlib/Image.cc:19`, `Dlib/Image.hh:179` — RGB conversion and `operator[]` ignore array origin.

Batch 3 notes: DSP-1, DSP-2, DSP-9 and DSP-10 change GUI-thread code that needs a display to run; they were
checked by reading and build, not at runtime. The Dlib fixes were compiled and run against a dlib checkout
(dlib isn't a dependency of the test build). DSP-8: overlay points are now (row, col), matching the rest of RAVL2.
Also fixed: the default overlay colour was yellow, not the magenta documented.

## Batch 4 — maths and geometry correctness

- [x] **MATH-1** `Math/MeanVariance.hh:154,191` — mean-difference term not squared in merge/remove; test at `test_math.cc:87` (`i % 1`) never exercises it. *(verified)*
- [x] **MATH-2** `Math/Sums1d2.hh:95` — `operator-=` adds counts. *(verified)*
- [x] **MATH-3** `Math/PrimeFactors.cc:91-108,65-66` — n=0/1 never terminates (FFT of size 1 hangs); `kpf[310]` read out of bounds. *(verified)*
- [x] **PIX-1** `Pixel/Pixel.hh:142` — unsigned chroma offset 127/32767 not 128/32768. *(verified)*
- [x] **GEO-1** `Geometry/Range.hh:121-130` — `mostEmpty()`/`largest()` use `min()` not `lowest()`.
- [x] **GEO-2** `Geometry/Circle.hh:37,107` — 3-point ctor discards fit; `Angle()` wrong (NaN). *(verified)*
- [x] **GEO-3** `Geometry/Line2ABC.hh:185-200` — `intersects()` boundary lines have wrong sign. *(verified)*
- [x] **GEO-4** `Geometry/Projection.hh:254` — `atInfinity()` uses translation column; `projectedBounds()` returns `largest()` for affine warps. *(verified)*
- [x] **GEO-5** `Geometry/Affine.hh:93-97` — `operator/` wrong composition; unchecked optional deref. *(verified)*
- [x] **GEO-6** `Geometry/FitSimilarity.hh:82,150` — `fitIsometry` still applies computed scale.
- [x] **GEO-7** `Geometry/Polygon.cc:271-303,114-130` — `isSelfIntersecting()` tests against infinite lines (and UB for size<3); `contains()` wrong along collinear edges. *(verified)*
- [x] **GEO-8** Lower impact *(verified)*: `Projection.hh:204` `isNearAffine()` always false; `LinePP.hh:192` `ParClosest` 2-D only; `Geometry.hh:171` `sumOfSqr(scalar)` returns abs; `Geometry.hh:102` `angle()` unclamped acos; `Quaternion.hh:205` `angle()` half-angle; `fromAngleAxis` normalises 4-vector; `Ellipse.hh:66` unchecked optional; `PinholeCameraArray.hh:91` rejects perpendicular rays; `Affine.hh:179` scale axes swapped (check intent).
- [x] **3D-1** `3D/TriMesh.hh:173,201,225,301,311,436` — `for(auto it : …)` copies; Flip/normalise/load do nothing. *(verified)*
- [x] **3D-2** `3D/TriMesh.hh:347-349` — `operator+` cross-array pointer subtraction. *(verified)*
- [x] **3D-3** `3D/TriMesh.hh:32` — copy assignment / move not defined; faces dangle. *(verified)*
- [x] **3D-4** `3D/TriMesh.hh:192` — assert on empty `faces`; no index bounds checks.
- [x] **3D-5** `3D/TriMesh.hh`, `Tri.hh`, `TexTriMesh.hh` (2026-12-21 review) — degenerate faces gave NaN vertex normals; `operator+` lost texture data; loading didn't check face indices; uninitialised texture coordinates and vertex pointers; `Vertex.hh` had no `#pragma once`; stream operators and `TexTriMesh::Textures()` didn't compile for use; `TexTriMesh` copy deep but assignment shallow, and an unasked-for 1024² texture. Fixed with the move to index faces.
- [x] **3D-5** `3D/PinholeCamera1.hh:82,102,135-140`, `PinholeCamera2.hh:96` — k1 inverse skipped for k1≤0; Jacobian dr/dX wrong; `projectCheck` uses isNearZero not nearPlane.

Batch 4 notes: GEO-8 partly done — fixed `sumOfSqr(scalar)`, `angle()` clamping, `ParClosest` in N-D,
`fromAngleAxis` axis normalisation and `Ellipse(Vector6)`. Also fixed since: `Quaternion::angle()` returns the full angle, and
`affineFromScaleAngleTranslation` applies scale[i] to axis i. `isNearAffine()` also had a double default argument that didn't compile for float.
`test_geometry.cc` FitSimilarity/FitIsometry now use fixed seeds (part of GAP-12).

## Remaining bugs by area

### Image
- [x] **IMG-1** `Image/Segmentation/SegmentExtrema.cc:54,116` — `mRegionMap` sized area/2; checkerboard/1x1 overflow; negative levels index `mHist`. *(verified)*
- [x] **IMG-2** `Image/DrawFrame.hh:111+` — rect overload swaps row/col; breaks `extendImageFill` and `FloodRegionC::GrowRegion` with padding. *(verified)*
- [x] **IMG-3** `Image/WarpScale.hh:139,251` — output footprint runs past image edge. *(verified)*
- [x] **IMG-4** `Image/WarpScale.hh:276` — index compared with size; non-zero origins. *(verified)*
- [x] **IMG-5** `Image/Warp.hh:241` — Clamp/Wrap/Mirror slow path never samples.
- [x] **IMG-6** `Image/PeakDetector.hh:190,244` — sub-pixel correction row/col swapped; `test_image.cc:263` asserts the bug. *(verified)*
- [x] **IMG-7** `Image/SummedAreaTable2.hh:94`, `MatchNormalisedCorrelation.cc:19,69` — `Sum` ignores decremented min; NCC ignores search area, unreachable threshold, int overflow. *(verified)*
- [x] **IMG-8** `Image/EdgeSobel.hh:34,51` — kernel uses `[c-1]` twice. *(verified)*
- [x] **IMG-9** `Image/Segmentation/Segmentation.cc:33,84,191` — adjacency/boundary length miss first window per row; `MergeComponents` iter>1 size mismatch. *(verified)*
- [x] **IMG-10** `Image/Segmentation/ConnectedComponents.hh:246` — returns provisional label count; 1xN asserts; test masks it. *(verified)*
- [x] **IMG-11** `Image/SummedAreaTable.hh:155` — `verticalDifference2` sign flipped. *(verified)*
- [x] **IMG-12** `Image/Segmentation/Boundary.hh:225` — `toPolygon` adds half-pixel offset twice to first vertex. *(verified)*
- [x] **IMG-13** `Image/CornerDetectorSusan.cc:304` — dVert/dHor swapped.
- [x] **IMG-14** `Image/DCT2d.cc:93` — absolute indices in cosine terms; non-zero origins wrong.

Image notes: IMG-1 fixed the region map size; negative pixel levels in the generic `sortPixels` are still unchecked.
Warp Clamp/Wrap/Mirror had never compiled; `wrapPoint`/`mirrorPoint` were also rewritten (mirror could leave
the range). The fast DCT classes still need a zero-origin power-of-two square (GAP).
- [x] **IMG-15** *(found while fixing)* `Image/MatchPatch.hh:54-55` — `rat = LocatePeakSubPixel(...)` is
  immediately overwritten by `rat = minAt`, so the sub-pixel result is discarded. Neither this nor
  `searchMinAbsDifference` (which compared against the whole image) had ever compiled; both fixed and tested.
- [ ] **TEST-2** *(observed once; not reproduced)* `RealSense depth aligned to colour` failed once in a full
  `ctest -j16` run on dragon (2026-12-19) and passed 5 times alone and in the next full run. It uses librealsense's
  software device, not FFmpeg; the failure's message wasn't captured. Reopen with the output if it's seen again.
  *(2026-12-22: `RealSense frames, depth scale and calibration from a recording` failed once the same way, in a full
  `ctest -j8` with the load average about 15; it passed 3 times alone and in the next full run. Two RealSense tests
  now: next time run `ctest --output-on-failure`.)* *(2026-12-26: `depth aligned to colour` again, once in 8 full
  `ctest -j8` runs; the output was lost again. It passed 20 times alone and 24 times as 24 copies at once, so load
  alone doesn't bring it out. Each test's recording has its own name, from the clock in nanoseconds.)*
- [x] **TEST-1** *(observed; not reproduced)* `VideoStreamIO` and `FfmpegMultiStreamIterator_Successive_Frame_Timecodes`
  failed once under `ctest -j16`. After the video fixes (seek, EOF, iterator start) it didn't recur in 5 full
  parallel runs plus 15 parallel runs of the video tests. Cause unconfirmed; reopen if it's seen again.

### Video / GoPro
- [x] **VID-2** `FfmpegMultiStreamIterator.cc:507-516,537-549,741` — single-stream seek no-ops yet reports success; "Precise" doesn't decode forward. *(verified)*
- [x] **VID-3** `FfmpegMediaWriter.cc:828,848` — channel count checked only on first chunk; mono after stereo init over-reads. *(verified, valgrind)*
- [x] **VID-4** `FfmpegMediaWriter.cc:370-375` — packets freed but left in `pendingPackets` on failure; double free.
- [x] **VID-5** `FfmpegMultiStreamIterator.cc:845-853` — `getFrameById` temp iterator mutates shared demuxer/decoders.
- [x] **VID-6** `FfmpegMediaWriter.cc:389,515,530` — failed init leaks codec context; audio retry adds a second stream. *(verified, valgrind)*
- [x] **VID-7** `FfmpegMultiStreamIterator.cc:123` — active-iterator count leaks when the constructor throws.
- [x] **VID-8** `FfmpegMultiStreamIterator.cc:1474-1500` — macOS cloned frame leaked every frame.
- [x] **VID-9** `MediaContainer.cc:24-28`, `FfmpegMultiStreamIterator.cc:1089-1108` — audio type registration/dataType mismatch; typed audio iteration throws.
- [x] **VID-10** `FfmpegMediaWriter.cc:200,773` — sws_scale reads past unpadded buffer. *(verified, valgrind)*
- [x] **VID-11** `FfmpegMultiStreamIterator.hh` `PacketInfoComparator` — frames with equal times (all 0 in raw H.264) left the presentation heap out of order; no times were synthesised. *(verified, EnkiVision-People report, 2026-12-12)*
- [x] **VID-12** `FfmpegMediaContainer.cc` `openDevice` — macOS: rates inside a camera's range but below its top refused (FFmpeg avfoundation matches `maxFrameRate` only). Now opened faster and thinned. *(EnkiVision_Mac report, 2026-12-12; not yet run on the Mac.)* Then a native AVFoundation driver, `AVFoundationCapture`, which sets the camera's frame duration itself; FFmpeg with frame dropping stays as `RAVL2_MACOS_CAPTURE=ffmpeg`. *(Written on dragon, which can't build it: not yet compiled or run on the Mac.)*
- [x] **VID-13** `FfmpegMultiStreamIterator.cc` `seek`, `previous`, `seekToIndex` — open-GOP video (x264 open-gop,
  x265's default): a precise seek to a frame shown before its GOP's keyframe returned success 1 to 3 frames late, and
  `previous()` stuck there; `seekToIndex()` was an unflagged estimate (280 of 300 wrong across a 1 s gap, 293 for a
  file starting at 5 s). Fixed in `6be1074` (seek starts further back) and `7c9f6c3` (`FileOptions::frameIndex`, exact).
  *(EnkiAnnotate report, 2026-12-18; 0 wrong of 300 per clip on its 11 test clips, Mac, at `fecdeae`.)*
- [x] **VID-14** Video file reading speed: decoders ran on one thread; every decoded frame (32+ read ahead, and
  those a seek passes over) was converted, and `moveChromaSamples` interpolated even unmoved planes; `next()` filled
  the read-ahead queue before returning. Fixed in `6be1074`, `fecdeae`, `80a0ed9`, `e8d594f`. GoPro 4K HEVC (11.9 GB)
  on the Mac at `fecdeae`: `next()` 59 -> 6 ms, seek 2.6 s -> 0.32 s, `previous()` 5.8 s -> 0.72 s; the last two
  commits not yet measured there (on dragon: seek 169 -> 67 ms, `previous()` 307 -> 54 ms on a 4K HEVC clip).
- [x] **VID-15** `latest=1` cameras decoded every frame on the reader thread; MJPEG and raw YUYV through FFmpeg now
  decode only the frames taken (`dc030a0`). Frood: 640x480 MJPEG read 4 times a second, 5.8% -> 1.6% of a core.
- [x] **GOPRO-1** `GoPro/GpmfParser.cc:151,725-756` — GPS5 uses one SCAL for all fields; SCAL read as uint32 for int16 data.

Video notes: VID-8 and GOPRO-1 were checked by reading only (macOS capture, and no GoPro sample file). Fixing
these also showed that a new iterator on a container started wherever the shared demuxer was left, and that
`isAtEnd()` was true while decoded frames were still queued; both fixed. The keyframe index used by the old seek
(`buildKeyframeIndex`, `findNearestKeyframe`) is now unused.

### Display / OpenGL
- [x] **GL-1** `OpenGL/GLWindow.cc:132,252`, `GLWindow.hh:37-50` — use after `glfwTerminate`; move ops leave stale user pointer and leak.
- [x] **GL-2** `OpenGL/View3D.cc:564-572` — rotation pivot sign, null scene, missing lock; `DTriMesh.cc:125` `GL_LINE` not a primitive.

### Optimise
- [x] **OPT-1** `Optimise/GaussianProcess.hh:55`, `BayesianOptimise.cc:166` — `adaptiveLengthScale` crashes (K_inv cleared before predict). *(verified)*
- [x] **OPT-2** `GaussianProcess.cc:67`, `BayesianOptimise.cc:202` — BO with defaults stalls at first point (no normalisation, 1 initial point, early stop). *(verified)*
- [x] **OPT-3** `SampleGenerators.cc:102` — Grid ignores `mPointsPerDim`. *(verified)*
- [x] **OPT-4** `BayesianOptimise.cc:475,493` — length-scale factors compound.
- [x] **OPT-5** *(not a bug — see note)* `OptimisePowell.cc:168` — `fP` overwritten before direction-replacement test.
- [x] **OPT-6** `BayesianOptimise.cc:94` — explicit all-zero start ignored. *(verified)*

Optimise notes: OPT-5 was not substantiated. Because `fP` is already the current minimum, the old test's `t` is
always <= 0, so it replaces a direction whenever the extrapolated point beats the current minimum: more aggressive
than Numerical Recipes, not suppressed. On a rotated 5-D quadratic it converged better than the NR form, so the
code is unchanged (a rotated-valley convergence test was added). OPT-2: the GP now standardises targets and works
on inputs scaled to the domain, and the initial design has max(batch, 2*dim+1) points; the remaining imprecision
comes from the candidate pool being reset each iteration (IMP-9).

### Core / Config
- [x] **CFG-1** `Configuration.hh:66,85,104`, `Configuration.cc:56-68` — noexcept register functions can terminate on duplicate; empty "default" factory → bad_function_call.
- [x] **CFG-2** `Configuration.cc:349` — `setValue` locks type before assigning.

GL notes: GL-1/GL-2 were checked by build and reading only (no display here).

### Build
- [x] **BLD-1** `CMakeLists.txt`, `src/Ravl2/CMakeLists.txt:7-8,28,38-43` — `RAVL2_MIN_DEPS` doesn't disable Qt/dlib; Display added without bgfx.

---

## Review of 2026-12-26 (the work since `a224af7`)

Four independent reviewers: LeastSquares bounds and numeric Jacobians, the Estimation module, CMA-ES, and the
smaller fixes (video decoder recovery, two-view start, 3D view input, threads, rasteriser, quaternions).

- [x] **VID-16** `FfmpegMultiStreamIterator.cc` `queueFrame()` — when a replaced decoder had to seek back a second
  time, other streams' frames queued since the first seek were decoded and queued again (audio 189 to 191 frames
  for 188, times going back). *(verified; the test now has an audio track and fails without the fix)*
- [x] **VID-17** `FfmpegMultiStreamIterator.cc` `seekForRecovery()` — in a file without timestamps, frames
  decoded again would be timed from the time asked for, not the keyframe the demuxer landed on. Checked: it can't
  happen, since the formats that seek give timestamps (AVI's demuxer gives each frame's index) and raw streams,
  which don't, can't seek (`seek()` fails on them). Found instead, on raw H.264 with `simulateDecoderFailure()`:
  without a seek the failed decoder's frames are lost (as documented), and the frames after them came out early
  by as many as were lost (frame 26 at frame 10's time). Fixed: packets without timestamps carry their time in
  decoding order through the replacement decoder (`AV_CODEC_FLAG_COPY_OPAQUE`), and the first frame after the gap
  takes it. *(verified; a test of failures after 3, 14 and 25 packets, which fails without it)*
- [x] **LSQ-1** `SparseLM` — with `finalLinearisation` off, `heldAtBounds()` describes the state before the last
  step (the final one isn't linearised): documented, and tested.
- [x] **LSQ-2** `SparseLM::clearBounds(block)` cleared every block's holds: now only that block's.
- [x] **LSQ-3** Equal bounds were said to be like `setFixed()`; they hold the element in each step but leave it an
  unknown of the covariance and the pivot reports: documented. `numericJacobian()` now refuses a state outside
  its bounds and bounds the wrong way round. Tests added: equal bounds, a free element at its bound pushed
  outwards, bounds with sparse (interior) elimination.
- [x] **LSQ-4** A step cut short by a bound kept the uncut step's predicted gain, so damping rose more than it
  should. Fixed: the promise is corrected for the cut c (less damping d.c and c^T H c / 2, H from the reduced
  system as the terms left it); on linear problems it now equals the actual fall. *(verified; a test in four
  layouts, and leaving out either term fails it)*
- [x] **EST-1** **Heading of the IMU filter**: on a robot standing still with feet that may slip, the heading's
  variance shrank though nothing measures it, and the gyro's z bias settled wrong (seed 1: heading -0.83 rad
  against sigma 0.018 after 120 s). Cause: an update moved the estimate but left the covariance where it was, in
  steps whose meaning depends on the estimate. Fixed: the covariance is carried to the new estimate after each
  update, making it the invariant filter's to first order (200 runs: heading NEES 75 -> 0.76). *(verified; the
  test passes, and a new test checks each update against the invariant filter's)*
- [x] **EST-2** A foot walk that isn't finite is refused; `setVarianceLimit()` refuses limits not above 0; the
  motion models refuse a negative or non-finite time step.
- [x] **EST-3** `chiSquareGate()` used `std::lgamma`, which writes the global `signgam` (a data race between
  threads): log Gamma at whole and half numbers is now computed directly.
- [x] **EST-4** `updateUpDirection()`'s innovation has 2 degrees of freedom, not 3: its gate's doc says so.
- [x] **EST-5** Tests: F is checked block by block against each block's size (deleting the smallest block passed
  before), Q against the white-noise model, a known foot velocity leaves F and Q alone, feet need a walk to
  compile.
- [x] **OPT-7** `CmaesOptimise` — a budget under one generation returned the domain's centre with an infinite cost
  and no evaluation, and noisy with 0 final repeats a NaN cost: both now throw.
- [x] **OPT-8** `CmaesOptimise` claimed the same answer with any standard library; it goes through the platform's
  log, sin and cos and Eigen's eigensolver, so it is the same for a build and any thread count, close but not
  bit-identical across platforms: documented. The stop tests' docs completed; a configured seed is 32 bits.
- [x] **OPT-9** `CmaesOptimise` uses reflected steps in its updates unclipped (Hansen clips a repaired step's
  Mahalanobis length). Measured, not adopted: on a turned ellipsoid (axes 1 to 1e-3, 10 and 20 unknowns) with its
  minimum on or beyond the bounds, the clip changed nothing beyond the seeds' spread (within 1e-3 of the best in
  218, 225, 255, 244 of 300 against 227, 219, 261, 253 unclipped), and updating with the unreflected step was much
  worse (19 and 35 of 100 against 71 and 90). The finding and the figures are in a comment at the sampling.
- [x] **TEST-3** `Display_Input3D_tests.cc` left bgfx and ImGui up and headless off if a REQUIRE failed: now put
  back by a guard.
- [x] **TEST-4** *(found on macOS)* Three new tests passed on dragon and failed on the Mac: their data came from
  `std::normal_distribution`/`std::uniform_real_distribution` (libc++ and libstdc++ differ) and from several draws
  in one call's arguments (GCC and clang take them in different orders), and their limits had been tuned to
  dragon's data. One run of CMA-ES on Rosenbrock got stuck only without fused multiply-adds. Now:
  `test/PortableRandom.hh` (deviates from the generator's raw output), each draw its own statement, the
  Rosenbrock run started in the false minimum, and limits from sweeps of 30 scenes and 40 noisy runs.
- [x] **LSQ-5** `startManyViews()` with 30% wrong tracks sometimes never reached the right answer (the Mac: 2 of
  12 old scenes 52 and 58 degrees off, told apart), though the truth scores better. On dragon, 32 of 600 such
  scenes, 23 told apart. Causes: the core with the most views (9 or 10, with 12 to 26 tracks seen in all, a third
  wrong) left too few right tracks to factorise; and a core over a short arc fixes its depths poorly, so views
  posed from its shape came out turned more the further they were. Fixed: cores scored by tracks times sqrt(views),
  at the same speed: 600 scenes 12 wrong, 7 told apart; the ReadMe's benchmark at 0.3 px 117 of 120 (was 109). Also,
  off by default, `coreRelief`: each refined core continued with its depths scaled (4 wrong, 2 told apart; 119 of
  120; 2.2 times the time), off because real tracks were unchanged with it (50 of 146, and 51 without it, against 53
  for the old code run alongside: the search wasn't what limited them). *(verified; a test of three scenes that failed, which fails on the old code. On the Mac (Apple clang) the
  tests pass, and its two original scenes now end 2.9 and 1.7 degrees off, both told apart)*

## Gaps

- [ ] **GAP-1** Region growing stack (`RegionGrow*.hh`, `RegionSet.hh`, `SegmentRegion.hh`, `PixelClassify*`, `PixelSelectStack`, `BlueScreen`, `ChromaThreshold`) is unported RAVL1 code, not built.
- [x] **GAP-2** Templates that don't compile when instantiated: `forEachIndexFirst`, `fft2`/`fftgr` for double, `Types.hh:87` `span(const Vector&)`, `Sums1d2 operator<<`, `ArrayView<T,1>(const vector&)`, `PixelY8(uint8_t)`, `PinholeCameraArray::Triangulate`, `ImagePyramid::findLevel`, OpenCV `toAffine`/`toCvAffine`, several geometry `operator<<`/`>>`, SegmentExtrema ROI overloads. *(Done; `test/test_instantiation.cc` uses each. `Geometry/LinePP3d.hh` is unported RAVL1 code, included by nothing; left as is.)*
- [ ] **GAP-3** *(install/export of the core done — see README_building.md; static registration done: `initOptimise()` covers every optimiser and sample generator, checked by `test/test_static_registration.cc`, a program linked only to Ravl2Optimise. Shared libs remain)* Build: install/export of library targets is a stub; `BUILD_SHARED_LIBS` not viable (no export macros, shared `Ravl2Core_export.hpp`); static link drops PSO/Bayes/RandomSearch registration.
- [x] **GAP-4** Video: ~~no sws_scale fallback for unsupported pixel formats (ProRes, gbrp, gray16, …); no `YUV420Image<uint16_t>` plan; grey video unreadable~~ (done: swscale fallback, full-range YUV, plans for every delivered type; also fixed limited/full range handling both ways, P010 brightness, PlanarImage ranges, 16-bit pixel conversion overflow). Remaining: ~~timestamps through RavlIO~~ (done: `Video::TimedImage`); ~~`previous()` unimplemented; RavlIO video ignores `pos`; no audio/Frame via RavlIO; writer assumes sample rate~~ (done: `previous()` by keyframe seek and decode; positions are frame indices, so streams re-read from the start; `AudioChunk<T>` and `shared_ptr<Frame>` through RavlIO; chunks carry their sample rate and the writer resamples from it); ~~YUV is delivered in the file's matrix (BT.709 for HD), while RAVL2's YUV conversions assume BT.601~~ (done: RAVL2 YUV was analogue PAL YUV, not YCbCr, so every file's YUV converted to RGB wrongly; it is now full range BT.601 YCbCr, and video comes in typed YCbCr families (BT.601/709, full/limited) with no colour pass, see `YCbCrFamily`).
- [x] **GAP-5** OpenCV IO: ~~video/camera input only single-channel and reuses one buffer~~ (done: BGR/BGRA capture, a new buffer per frame; FFmpeg is now the primary `camera://` handler, see `Video/CaptureDevices.md`); RGBA loads drop alpha; 16-bit colour unsupported. *(Done: alpha kept on load and save, BGRA to RGBA registered; 16-bit RGB/RGBA load and save; tested through TIFF.)*
- [x] **GAP-6** Math: `LeastSquares` QR/fixed-rank `#if 0`; FFT limited to primes ≤2053, 1/n scaling undocumented; `SobolSequence<double>` UB; "Sobol" generator is Halton with 15 primes. *(Done: `leastSquaresQR`/`leastSquaresFixedRank` on Eigen; FFT factors by trial division (any length) and documents its scaling; Sobol bits capped at the mantissa and 30; the Halton generator is documented as such and has a prime per dimension.)*
- [x] **GAP-7** Geometry: fit routines never detect rank deficiency; `fitEllipse` `#if 0`; PinholeCamera1/2 lack `isInView`/`unprojectZ`/Jacobians; 3-D line utilities missing; `Circle(vector)` unimplemented. *(Done: degenerate points make the fits return `std::nullopt`; `fitEllipse` (Halir–Flusser); `Circle(points)`. PinholeCamera1/2 inherited PinholeCamera0's `isInView`/`unprojectZ` (and camera 2 its `projectJacobian`), which ignore distortion and so gave wrong results; they now have their own, checked by the same tests as cameras 3, 4 and fisheye, and the virtual `PinholeCamera` interface has `isInView`/`unprojectZ`. `Plane3ABCD::projection(Line3PV)` replaces RAVL1's `ProjectionInto`; the dead `Line3PV.cc` is removed. `LinePP3d.hh` stays unported: `LinePV`/`Line3PV` cover it.)*
- [x] **GAP-8** Config: `checkAllFieldsUsed()` is an empty stub. *(No change needed: the base `ConfigNode` has no external source, so it can hold no unused fields; `ConfigNodeJSON` implements the check. Documented.)*
- [x] **GAP-9** JSON cereal unregistered/untested; probe reads only 256 bytes. *(Done: JSON formats registered for the binary-registered types; the JSON probe reads the header from the file; reading no longer stops at once (the archive reads the whole file, so the stream was always at EOF). Tested with a file over 256 bytes.)*
- [ ] **GAP-10** Display: 3D view scaffolding only; ~~no keyboard input on bgfx path~~; SDL fallback effectively dead; several plot options stored but unused; ~~status bar stub~~. OpenGL module uses fixed-function GL in a core-profile context. *(Done: keyboard and text input forwarded to ImGui; the status bar shows the pixel under the mouse; also fixed: window layout and first-image fit, the Fit button compounding, vsync freezing the display with no monitor, SIGINT/SIGTERM swallowed by SDL, and the empty screenshot callback (now `requestScreenshot()`/`RAVL2_DISPLAY_SCREENSHOT`). The display can be checked on dragon's own X display (`DISPLAY=:0`) with screenshots. Keyboard and hover are untested (no input injection here). Left: the 3D view, the SDL fallback, unused plot options, OpenGL.)*
- [x] **GAP-11** Image: small images (1-wide, smaller than kernel) not handled in SummedAreaTable, ConnectedComponents, extendImageMirror; `Boundary::ConvexHull` undeclared; `FloodRegion` maxSize handling. *(Done; ConnectedComponents thin images were already fixed. `Boundary::ConvexHull` replaced by `convexHull()`.)*
- [x] **GAP-12** Tests: no coverage for the cases above; tests that encode bugs (MeanVariance `i % 1`, PeakDetector, ConnectedComponents, Bayesian domain); `test_geometry.cc:610,687` nondeterministic seeds; Display URL parsing untested. *(Done: the bug-encoding tests were corrected with their fixes; every test RNG has a fixed seed (geometry, quaternion, index, lines); Display URL parsing has tests.)*
- [x] **GAP-13** *(reported by EnkiVision, 2026-11-28)* No output that keeps a physical size: no PDF/SVG (vector/document) writer for printing calibration boards at exact millimetres (page size and units, rectangles, lines, polylines, text, `ioSave("x.pdf", ...)`); the PNG writer records no resolution (no `pHYs` chunk). EnkiVision has a ~90-line PDF 1.4 writer (`doCalibrateCamera.cc`, `writeBoardPdf`) to replace. *(Done: `Geometry/VectorDocument.hh` (PDF/SVG via ioSave) and the PNG `dpi` save option.)*
- [x] **GAP-14** *(reported by EnkiVision)* OpenCV interop has `toArray`/`toCvMat` for `PixelBGR8`/`PixelBGRA8` but not `PixelRGB8`/`PixelRGBA8` (with the channel swap), though RGB8 is what video input and the display use; tools copy pixel by pixel instead. *(Done: RGB/RGBA `toCvMat` and `toArray`.)*
- [x] **GAP-15** *(reported by EnkiVision)* Camera models: no OpenCV-compatible distortion (k1, k2, k3 radial plus p1, p2 tangential) and no fisheye model; `PinholeCamera1/2/3` are radial only (k1; k3,k5; k1,k2). Needed for wide-angle cameras (GoPro). *(Done: `PinholeCamera4` (OpenCV standard model) and `PinholeCameraFisheye` (cv::fisheye).)*

## Improvements

- [x] **IMP-1** One rule for empty ranges and non-zero origins, plus an offset-origin test per module. *(Done: the rule (index with absolute coordinates; an empty range means nothing to do) is stated in `test/test_offset_origins.cc`, which tests each fix and checks filters, conversions and the writer on offset views. An audit found and fixed: DrawFilledPolygon column clip, YUYV-to-planar origin and asserts, warpScale with offset origins, ZigZag parity, SummedAreaTable2C on thin images, traceBoundary on unpadded masks, writer chroma with odd origins, masterToPlane flooring and odd-origin chroma sampling, SegmentExtrema on empty images, and uninitialised Eigen `{}` in pointCentroid/Quad/NSphere. Left: degenerate inputs that throw or return NaN (structureTensor/Harris on images under 3 px, Polygon::centroid of a zero-area polygon, Sums1d2C with n = 0, fit(ScaleTranslate) with no points, warp Clamp/Wrap/Mirror of an empty image), and code assuming unit column stride (MatchPatch, Array2Sqr2Iter, Qt row copy), which only matters for column-strided views.)*
- [x] **IMP-2** `inverse()` returns `std::optional` everywhere (Affine, Projection, ScaleTranslate, line intersections). *(Done for the transforms that can be singular and `Line2ABC::intersection`; always-invertible ones (Translate, Isometry3, Quaternion) return a value. `GeometryTransform` accepts either. `Line3PV`/`Plane3ABCD` intersections still throw on parallel input.)*
- [x] **IMP-3** *(FFmpeg part done: `Video/FfmpegResource.hh`, used by the writer and the iterator)* RAII for FFmpeg resources (`unique_ptr` + deleters); index-based TriMesh faces; vector-based SegmentExtrema histograms. *(Done: SegmentExtrema histograms are `unique_ptr<uint32_t[]>`. TriMesh: faces hold vertex indices since 2026-12-21, with camelCase names; see CHANGELOG.)*
- [x] **IMP-4** Use `ptrdiff_t`/`size_t` for strides, offsets and element counts. Strides, `stride()`, origin offsets and N-D `area()` are now `std::ptrdiff_t` (signed: strides may be negative); `elements()` is `size_t`; indices and per-dimension `size()` stay `int`.
- [x] **IMP-5** Fix `Concepts.hh:23` `IndexType` (accepts any type). *(Done: integers only; static_asserts in `test_types.cc`.)*
- [ ] **IMP-6** Display: GUI-thread-only registry, GPU lifetime tied to context, single tokenised URL parser, remove dead code, ~~fewer per-frame copies, bound default plot memory, runtime X11/Wayland selection~~. *(Done: one row copy per image, moved into the node (two per-pixel copies, 1 fps at 1080p in debug, now ~22); Append plots capped; window system from SDL at run time. Left: registry threading, GPU lifetime, URL parser consolidation, dead code.)*
- [x] **IMP-7** Video: one end-of-stream contract for StreamIterator; smaller probe queue; seek via `av_seek_frame` + decode forward; optional hardware decode; `best_effort_timestamp`; less hot-path logging; fix recursive `shared_mutex` lock in `createIterator`. *(Done: end-of-stream contract on both iterators; seek was done under VID-2; `hwDecode` option; `best_effort_timestamp`; hot-path logging at debug; lock released before construction. The probe/packet queue size (32-64 packets for B-frame reordering) was left as is.)*
- [x] **IMP-8** Numerics: Welford/compensated variance, relative tolerances for singularity and parallel tests, centred TLS line fit, Umeyama scale. *(Done: `computeMeanVariance` two-pass compensated (per-sample `+=` was already Welford); relative tolerances in `Line2ABC`, `Line3PV`, `Plane3ABCD`; centred TLS `fit(Line2ABC&)`; Umeyama scale, checked against `Eigen::umeyama`.)*
- [x] **IMP-9** Optimise: normalise GP inputs/outputs, LLT solves, avoid n×n `K_ss`, use `explorationWeight`, diverse batches, per-call RNG in RandomSearch, drop ambiguous bool constructors, guard `hardware_concurrency()==0`. *(Done: GP normalisation, LLT and diagonal-only variance were already in place; explorationWeight is an EI margin; batches skip near-duplicates; RandomSearch already reseeds per call; the verbose constructors take only `bool` (removing them made `BayesianOptimise(false)` mean maxIters 0); PSO uses at least one thread.)*
- [x] **IMP-10** Interop: owning conversions to cv::Mat/QImage/dlib, or a documented lifetime contract. *(Done: `toCvMat(Array)` gives a Mat that holds the array's buffer (a custom `cv::MatAllocator`, as OpenCV's NumPy bridge does); views document that their owner must outlive the Mat. `toQImage` already held the array; dlib uses the RAVL2 array directly.)*
- [x] **IMP-11** ImageIO: collapse the six PNG writer lambdas; libjpeg/libpng errors via exceptions or status, no objects across `longjmp`.
- [x] **IMP-12** Minor: `fromString<bool>` case-insensitivity, `Base64` 0xFF, unlocked global type map with `std::cerr`, `ThreadedQueue::push(const T&&)`, Convolve rounding for integer output, single Sobel implementation, `Sums1d2.hh` missing `#pragma once`. *(Done; `Sums1d2.hh` already had it. The edge detector uses `edgeSobel`. The type map keeps `std::cerr` deliberately: registration runs in global constructors, before the application configures logging; with spdlog those messages were missed in practice.)*
- [ ] **IMP-13** *(tried 2026-12-04, reverted; retry with a 16-bit/HDR benchmark load)* SegmentExtrema: replace each region's per-level `(limit+2)`-entry area/perimeter histogram (about 2 KB per region for 8-bit, about 512 KB for full 16-bit) with level checkpoints. Each region keeps a running area/perimeter and the level it last changed at; when it first changes at a new level (pixel added or merge), it appends `{level, area, perimeter, prev}` to a shared per-frame vector, linked back through `prev`. `thresholds()` rebuilds the cumulative histogram by following the chain and carrying each value up to the next checkpoint. This removes the histogram pool, the `memset`s and the per-pixel histogram write, and the output was identical (all four benchmark checksums matched). On the 8-bit MP4 clip it gave no speed-up: the region pass was unchanged (about 7.6 s for 171 frames), because the histogram lines of the few active regions stay in cache, and `thresholds()` was about 50% slower (335 to about 505 ms) from following the scattered chain. Before retrying: copy each region's checkpoints into one contiguous run when it closes so `thresholds()` reads them in order, and measure on 16-bit images, where the memory saving should matter.
- [ ] **IMP-14** *(overall state, reference checksums and current timings: `src/Ravl2/Image/Segmentation/SegmentExtrema.md`)* SegmentExtrema single-thread performance (measure each change against the MP4 benchmark and preserve output checksums): (1) [x] avoid rewriting a pixel label in `findLabel()` when it already holds the root; (2) [x] resolve each distinct raw neighbour label only once in `connectedLabels()`; (3) [x] split hot region counters from cold threshold/seed state (Regions about 1% faster for Matas, about 3% for linear; within noise); (4) prefetch labels for upcoming sorted pixels; (5) clear labels during sorting instead of in a separate pass; (6) inspect inlining/compiler output and evaluate `__restrict`, native CPU tuning and LTO; (7) [x] stop threshold search at `mTouchLevel` when border rejection is enabled; (8) stop histogram updates after their last useful level without changing margins; (9) retry level checkpoints in `SegmentExtremaLinear` (see IMP-13); (10) merge the linear extractor's perimeter-neighbour check into its pixel exploration. Boundary-tracer follow-ups: [x] replace hole-search hash sets (2026-12-27, a flat set: about 4%, output identical; with the linear flood's neighbour loop unrolled, about 9% of the linear class on EnkiVision's ride frames: 75.3 to 68.2 ms a frame on dragon, OpenCV 75.4) and avoid rereading contour corner pixels. In two full-clip runs per configuration, callback `Regions` averaged 7,054 ms before and 6,676 ms after (5.4% faster); boundary averaged 6,794 to 6,712 ms (1.2%), and boundary with border rejection 6,884 to 6,699 ms (2.7%). Checksums were unchanged; these timings are indicative, not a robust benchmark.

  *(Items 4–5 trialled 2026-12-04 and not adopted: prefetch distances 8 and 16 preserved tested checksums but did not improve callback throughput (20.76–20.99 frames/s vs baseline 21.11–21.34); folding full-image label clearing into sorting preserved callback/boundary/rejection checksums, but timing differences were within run-to-run variation (callback 21.35–21.45, boundary 17.90–18.12, boundary with rejection 19.86–21.13 frames/s). Both code experiments were reverted.)*

  *(Item 7 trialled 2026-12-04: border rejection off preserves callback/boundary checksums (`6277540767703492383` / `11162639860117908659`). With rejection on, the search now keeps 237,944 thresholds (previously 237,943); avoiding later border-invalid candidates prevents one from displacing an interior threshold during de-duplication, so the rejection-on checksums intentionally change to `8432561831500291725` / `10815101456019115060`. Across three callback passes, `Regions` averaged 39.4 ms/frame and `Thresholds` 2.0 ms/frame; across four boundary passes with rejection, `Regions` averaged 39.5 ms/frame, `Thresholds` 2.0 ms/frame and `Grow` 1.2 ms/frame. No clear end-to-end speedup was measurable.)*

  *(Same-level run handling considered 2026-12-05 and not adopted: process a horizontal run of equal-valued pixels (adjacent entries in `mSortedPixels`, offsets decreasing by 1) as one unit, reusing the right neighbour's root and batching area/perimeter updates. Measured on the luma plane: the MP4 clip has mean run length 1.24, 71.2% of pixels in single-pixel runs and only 19.5% continuing a run; of those, 95% still have a labelled up/down neighbour, so the cheap "just join the run's region" case is about 1% of pixels. `lena.jpg` is shorter still (mean 1.10, 9.2% continuing). Expected gain 0–4% of the region pass, within noise, against extra per-pixel run checks. Natural camera images are expected to behave like this. Revisit only for generated or flat content such as screenshots, synthetic targets or document scans; prototype if over half the pixels continue a run (mean run length above about 2).)*

- [ ] **IMP-15** Experimental ER-style region selection: `SegmentExtremaER` adds per-level Euler/hole measurements and permits filtering MSER thresholds or replacing the margin search with a rule. The bundled MP4 is a throughput and candidate-count workload, not a repeatability benchmark: ER-MSER preserved Matas's callback checksum and selected the same 259,243 levels, while the initial stable rule (`delta=5`, max variation `0.25`) selected 343,084 levels. Euler tracking added about 16 ms/frame on that clip. Before judging stability or choosing defaults, build a dataset with known regions and repeated captures/controlled intensity noise and transformations, then measure repeatability, localization/overlap, false positives and runtime; retain the MP4 only for throughput and hole-count profiling.

  *(2026-12-05: the Euler update now reads a 1-bit "labelled" bitmap (about 260 KB at 1080p) with a 512-entry delta table instead of extra label-image reads; ER callback `Regions` fell from 59.1 to 51.6–52.4 ms/frame with the MSER checksum unchanged. Not yet tried in the Matas pass, where it could only skip unlabelled up/down neighbour reads; the expected gain is within noise, so it is deferred.)*

  *(2026-12-05: ER Euler histories now clear only each slot's previously written level interval; released histories are zeroed before pooling, and histories are discarded if the level limit changes. Three alternating full-clip Release runs gave median `Regions` times of 50.71 → 47.70 ms/frame for MSER and 50.50 → 48.25 ms/frame for the stable selector (about 5.9% and 4.5% faster). Threshold counts and checksums were unchanged: MSER 259,243 / `6277540767703492383`; stable 343,084 / `9173906401237470793`.)*

  *(2026-12-05: tried deferring per-pixel Euler-history writes until the region advances to another level, to avoid touching a separate history cache line for each pixel. Three paired full-clip Release runs preserved outputs, but median `Regions` time was 49.04 → 49.89 ms/frame for MSER and 49.02 → 49.64 ms/frame for the stable selector; the extra bookkeeping outweighed any memory-traffic reduction, so the code change was reverted. Checksums/candidate counts: MSER `6277540767703492383` / 259,243; stable `9173906401237470793` / 343,084.)*

  *(2026-12-05: considered and deferred 16-bit Euler histories. Saturating arithmetic would corrupt every cumulative total above a clamped level; wrap-around `uint16_t` changes read back as `int16_t` are exact while the true Euler number fits in `int16`, which is guaranteed when `P(t) < 131,072` since `holes <= P(t)/4`. For 8-bit images the expected gain is 0–1 ms/frame: the written-range clear already removed the main clearing cost, and the deferred-write trial showed history writes are not the bottleneck. It would add wrap-around handling, an exactness check, a fallback for huge noisy regions and a >32,768-hole test. For 16-bit/HDR the 8-byte core area/perimeter history (about 512 KB per region at a 65,535 limit) dominates, so revisit via IMP-13 level checkpoints for both the core and Euler histories once there is an HDR benchmark load, and only then reconsider 16-bit Euler entries. The remaining ER-vs-Matas `Regions` gap on 8-bit (about 48 vs 41 ms/frame) is mostly per-pixel Euler work, not history storage.)*

- [x] **IMP-16** `searchAlongNormal()` placed an edge up to 0.03 pixel off at gradient sigma 1 (0.017 at 1.5),
  depending on where its samples fell between rows: bicubic interpolation across the gradient's narrow profile.
  *(Fixed 2026-12-22: samples are on whole rows (or columns), interpolated only along them; on blurred steps the
  error is now 0.001 at every start, the search's spread 0.015 -> 0.002 pixel at sigma 1, and chart corners at
  sigma 1 0.041 -> 0.030 pixel RMS, worst 0.15 -> 0.10. The ±0.08 first reported was mostly the test renderer:
  8 x 8 point sampling moves a sharp step in eighths of a pixel.)*
- [ ] **IMP-17** Chart detector on real video: the inset of black squares differs between the chart's two axes
  (frame 20 of the S20 ChArUco capture: 0.011 square along one, 0.005 along the other), likely blur along the
  motion under gamma. `ChartMatch::inset` is one number; an inset that depends on the edge's direction in the image
  (a + b cos 2θ + c sin 2θ) would fit such frames, where the two corners at a shared point now differ by 1.0-1.6
  pixels. Also: OpenCV 4.6's ChArUco corners (`interpolateCornersCharuco`) come out (+0.5, +0.5) pixel from a
  convention-consistent position (a half turn of the image moves them by 1 pixel); EnkiVision calibrates from them.
  Confirmed by EnkiVision on a rendered board: +0.47 to +0.50 with 4.6.0, +0.48 to +0.49 with 4.13.0
  (`CharucoDetector::detectBoard`); `cv::cornerSubPix` from the same corners is within 0.01, so it's the ChArUco path.
- [ ] **IMP-18** Same bytes on every machine beyond depth fusion. Eigen's arm64 (NEON) kernels use fused
  multiply-adds and their own order of sums whatever `-ffp-contract` says, so Eigen products (`R * x`, `dot`,
  `normalized`) round differently on Apple silicon and x86-64; Apple clang also fuses `a * b + c` by default. Depth
  fusion now writes its arithmetic out and builds without contraction (`3D/CMakeLists.txt`), and its bytes match
  across machines (checked by hash in `test_volume.cc`). Elsewhere (cameras' projections, `SparseLM`, the
  essential matrix fits) results match only to rounding. Where a routine should match exactly, do the same: write
  out its sums, and turn off contraction for its file. A global `-ffp-contract=off` alone costs 5-7% on the Mac
  and isn't enough.

## Pending checks and follow-ups (2026-11-30)

Work that can't be finished or verified on the development machine, dragon (no camera; it has an X display, `:0`,
where Display can be run and checked with `RAVL2_DISPLAY_SCREENSHOT`, but no mouse or keyboard input can be sent).
The hardware checks run on frood (the EnkiVision_Frood session: a StreamCam, a D455 and a generic webcam).

- [ ] **D455 checks** for `e8d97cc` (sent to frood, not yet run):
  - (a) Depth scale and depth values against a tape measure.
  - (b) The colour stream's distortion model, and whether `toCamera()` converts it. *(Model checked on frood
    2026-12-07 against librealsense 2.59.1: "Inverse Brown Conrady" projects as a forward distortion, and all five
    coefficients beat k1, k2. The fixed `convertCamera()` (d5c7554) hasn't been checked on the camera.)*
  - (c) Depth aligned to colour.
  - (d) `camera://...,role=depth?format=z16`: frames, timestamps and latency. This is the first run of `V4L2RawCapture` streaming.
    *(At 32bd350 frood streamed depth 848x480 at 30 fps, 98 frames, none lost, while checking controls; depth
    values and this URL weren't checked.)*
  - (e) Infrared with `y8i` and with `gray`.
- [ ] **Generic webcam failing open** (`fef9e27`): should now fail after one timeout (about 5 s) instead of about 35 s.
- [ ] **Fisheye check:** calibrate a GoPro with `cv::fisheye` in EnkiVision, save it as `PinholeCameraFisheye`, and compare projected corners with the detected ones.
- [x] **Sanitizer test run:** add a LeakSanitizer suppression for `libcuda`. *(Done: `test/lsan.supp`, set for every test through `LSAN_OPTIONS`; the ASan+UBSan build passes all 250 tests.)* NVIDIA's `cuInit` leaks 816 bytes when a test opens a second NVDEC decoder, which fails "getFrameById leaves the iterator where it was" every run.
- [ ] **Audio capture:** designed but not implemented (see `CaptureDevices.md`). Plan: an audio `openDevice` via ALSA/Pulse, a bounded queue that counts overruns, tests with the FFmpeg `lavfi` sine source, then a clock shared with video. (RavlIO reads audio from files since `a3cd0a7`: `AudioChunk<T>` with its sample rate and start time, which live audio can use too.)
- [ ] **Discovery on macOS/Windows:** `listMediaDevices()` is Linux only; elsewhere use `FfmpegMediaContainer::enumerateDevices()`. Merge the two.
- [ ] **RealSense:**
  - not part of `cmake --install`;
  - no RavlIO `realsense://` URL;
  - the "Inverse Brown Conrady" colour model is fitted with OpenCV's (`convertCamera()`: 0.01 px worst case with a D455's coefficients).
    It was applied the wrong way round until 2026-12-07 (up to 18 px off at the edges; found by EnkiVision's
    turntable measurements); the test now compares with `rs2_project_point_to_pixel()`.
- [x] **Display overlays and images not starting at (0, 0):** *(Fixed: images keep their origin; overlays and the pixel
  readout use it. 16- and 32-bit images were also copied from (0, 0).)* Overlays were off by the image's origin.
- [x] **Chroma positions:** *(Fixed: `PixelPlane::sampleOffset()` says where samples are, centred for the full range
  families (JPEG) and in line with the left pixel for the limited ones (video), `chromaCositedLeft()`. Converting to
  4:2:x filters each sample from its pixels (block average, or 1, 2, 1 for video); converting from it interpolates;
  `convertYCbCrFamily` resamples when the position changes. 1080p 4:2:0 to RGB went from 17 to 38 ms, RGB to 4:2:0
  from 58 to 25 ms.)* Conversions took colour from one pixel of each block and copied it back to all of them.
- [x] **Chroma positions in files:** the reader doesn't read FFmpeg's `chroma_location` (it assumes the family's), and
  the writer passes full range RAVL2 4:2:0 (centred) to limited range output (left) without moving the samples, or
  tagging where they are. Half a pixel of colour, only for files that differ from the usual. *(Done: the reader
  reads the tag and moves the samples; the writer converts 4:2:0 in RAVL2 and tags it. Also found: swscale took
  all chroma as centred, so ordinary video read as RGB had colour half a pixel left; it's now told where it is.)*
- [x] **RealSense options on a D455** (`RealSense/SensorAttributes.hh`): checked on frood up to `7747716` (librealsense
  2.59.1, firmware 5.17.3.10). **Don't try presets 6 or 7:** the USB controller failed soon after they were set through
  librealsense (see `Video/CaptureDevices.md`).
- [x] **RealSense `apply()` while streaming and `advanced_mode`:** passed on frood's D455 at `32bd350`: stored settings
  undo a preset and changed options while streaming (no frames lost, one waited for 411 ms) and when idle; a real change of
  `auto_exposure_mode` while streaming is still refused; `--reset` finishes. Temperatures read as null when idle since.
- [x] `PinholeCamera0::fromFrameOrigin` uses size - 1 for the focal length where `fromFrame` uses size. *(Fixed: size, as
  `fromFrame`; EnkiVision checked its uses: nothing stored depends on it.)*
- [ ] **D455 follow-ups** from frood:
  - *(Confirmed on frood, 1d86752)* `Camera::open` with the USB (ASIC) serial works; `asicSerial` is the USB
    serial. Per-stream capture times let the recorder write each stream at its own time.
  - Colour + depth + both IR imagers at 1280x720@30 loses frames before RAVL2 sees them (frame numbers jump;
    depth/IR ~15/s, colour ~10/s and stalls). Colour + depth, or depth + IR, alone are clean at 30/s; IR at
    848x480 fixes depth/IR but colour stalls. Not exposure (auto exposure priority off doesn't help).
    librealsense's rs-data-collect shows the same loss without RAVL2 (colour YUYV no better), so it's below the
    API (USB, host or firmware); with the left IR imager only, all streams are clean at 30/s
    (`Options::infraredRight = false`). Not yet checked: dmesg (no permission on frood), another USB controller.
- [ ] **Colour on real cameras and files** for `49351e7` (sent to frood, not yet run): (a) StreamCam and the generic webcam read as RGB look right; (b) the same read as `YUV420Image` and converted match (a), and which YCbCr family each camera delivers; (c) an HD/GoPro file read as RGB matches a reference player.
- [x] **EnkiVision and IMP-2:** *(Done: Foundation `767cd47` and EnkiVision `b73a0f53` pin Ravl2 `a6a7fad`; EnkiVision 405/405 and Foundation 114/114 on dragon, and the Mac on the same pins.)* EnkiVision has about ten `inverse()` calls on Affine/Projection/ScaleTranslate (Flecks/GeometryAffine.cc, Reprojection.hh, doFleckMatchBench.cc, several tests). Each needs a decision on what a singular transform means there. Build EnkiVision before moving Foundation's Ravl2 pin past `7c4bd6f`.
- [ ] **Display input** for `9b10f7e` (untested: no input injection on dragon): typing into ImGui fields (e.g. the
  Controls panel's scale) on the bgfx path, and the status bar showing the pixel under the mouse.
- [x] **EnkiVision and newer breaking changes:** *(Done with the pin move to `a6a7fad`; no EnkiVision source changes were needed.)* besides IMP-2, `TriMesh::Vertices()` now returns a span (no
  push_back), ZigZag/DCT packing changed for odd-sum origins, video arrives in the file's YCbCr family (reading
  `YUV420Image` converts), and the writer's audio rate follows the first chunk without `audio.sampleRate`.
- [x] **libc++ `make_shared<T[]>` under-allocation** (`d2d3018`): verified on the Mac (Apple clang 21, libc++ 22.1.6)
  under ASan and Guard Malloc; the rosbag2 test that failed about 1 run in 8 passes every run.
- [x] **Mac (Apple clang) build of Ravl2's own tests** (reported by EnkiVision_Mac). *(Done: at `a6a7fad` the
  Mac builds with -Werror and passes all 283 tests under ASan, the two live-camera tests skipped.)* `f7f5e85` fixed the first
  list; the Mac then found FFmpeg's Homebrew headers failing -Werror (now SYSTEM includes), a GPMF float promotion,
  a read past the row end in `WarpScale.hh` (ASan; Linux ASan doesn't see it), and three sysfs tests that need
  Linux (now Linux only); all fixed. Catch2's XML writer trips ASan's
  container-overflow check through the system libc++ (not instrumented): run with `detect_container_overflow=0`.
  Original list:
  - warnings as errors: `-Wdouble-promotion` in `PinholeCamera0.hh:626` and `Quaternion.hh:250-251` (from
    `4fe8c1e`); `-Wunused-function` for `readAttribute` / `usbDeviceDir` in `CaptureDevice.cc`; and
    `-Wunused-private-field` in `V4L2RawCapture.hh` (Linux-only members not guarded on macOS);
  - `test/test_opencv.cc` lines 63 and 102 don't compile against OpenCV 5.1 (`cv::Mat_<double>(3,3) << ...`);
  - bgfx's shaderc aborts under ASan (stack overflow in its bundled preprocessor): build shaderc without sanitizers.
- [x] **macOS display and camera** (EnkiVision_Mac):
  - [x] Metal screenshots had red and blue swapped (`29d7056`; confirmed on the Mac).
  - [x] The display window opened behind the terminal: it now comes to the front (`RAVL2_DISPLAY_NO_FOCUS=1` to
    opt out). (`b584c73`; confirmed on the Mac.)
  - [x] `camera://0` without a format printed FFmpeg's yuv420p warning: it now asks for `nv12`. (`b584c73`;
    confirmed on the Mac.)
- [ ] **Native V4L2 backend:** camera controls (exposure, focus, white balance) and a small fixed buffer count. The native reader for raw formats is a start.

