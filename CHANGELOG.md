# Changelog

All notable changes to RAVL2 are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). RAVL2 has not made a tagged release yet, so everything
is under [Unreleased]; when a version is tagged, that heading becomes the version and date.

Entries marked **Breaking** may stop client code compiling. Entries under *Changed* alter results that callers
may have relied on or worked around: check code that uses them.

## [Unreleased]

### Data compatibility
- **RAVL2 "YUV" is now full range BT.601 YCbCr** (JPEG/JFIF's), not analogue PAL YUV
  (U = 0.492 (B−Y), V = 0.877 (R−Y)). YUV values computed from RGB by RAVL2 change, and YUV stored by RAVL2
  before this change converts back to different colours. YUV read from JPEG and video was always YCbCr, so it
  converted to RGB with red ~20% weak and blue ~15% strong; that is now right.
- **16-bit PNGs written since 2025-11-19 (9b41d17) are byte-swapped.** On little-endian machines the writer stored
  Gray16/RGB16/RGBA16 samples little-endian; PNG requires big-endian. The old reader had the matching mistake, so
  round trips looked correct, but other tools always read these files swapped, and now RAVL2 does too. Repair by
  loading, swapping each sample's bytes (`v = uint16_t((v >> 8) | (v << 8))`) and saving again. 8-bit PNGs are
  unaffected. See "Compatibility notes" in `src/Ravl2/ImageIO/ImageIO_Overview.md`.
- **Videos written with RAVL2 `YUV420Image` input** stored RAVL2's full-range YUV as if it were limited range
  (contrast reduced, blacks lifted, in other players), and full-range video read as YUV came back unexpanded. RGB
  input was unaffected. Files can't be told apart afterwards; re-encode from source if it matters.
- **Binary cereal files holding more than one object** were corrupted when written (the header was overwritten) and
  can't be read; re-create them. Single-object files are unaffected.

### Changed
- `SparseLM` Fast numerics: a dense reduced system is factorised in blocks, the trailing updates shared among the
  solver's threads (`setThreads()`), on every processor: AVX2 and FMA code on x86-64 that has them, the baseline
  elsewhere (ARM's NEON), and Apple's Accelerate on macOS. 11,172 unknowns: 16.4 s Repeatable, 1.4 s Fast on 16
  threads (dragon); 10.1 s to 1.1 s with Accelerate (an M1 Max). Fast was Repeatable on processors without AVX2 before. Results still agree with
  Repeatable's to rounding, and don't depend on the thread count (Accelerate aside). `detail::choleskySolveFast`
  takes a thread count.
- Display window: opens at 80 % of the screen's usable area (at least 1280 x 720 where it fits) instead of always
  1280 x 720, or at `RAVL2_DISPLAY_SIZE=WxH`; text and widgets are scaled to the screen (the usable height over
  1080, to a quarter: 2 on a 4K screen, 1 on a Mac's Retina screen, whose size is in points), or by
  `RAVL2_DISPLAY_SCALE`. The font is made at that size, so it stays sharp. Overlay rings and lines, and how near a
  click on a path must be, scale with it. The status bar has room of its own, so the Timeline's time axis is no
  longer drawn under it; the speed box fits its text.
- Display 3D views: where a camera's path passes a click more than once (crossing itself, or coming back), the
  pass whose time is nearest the current time is picked, so a click stays on the trip being watched; hovering
  shows a ring where a click would go, and says when there were several passes.
- Display timeline keys (arrows step, Home and End, space plays) work whichever pane has the focus, not only the
  Timeline window: not while text is typed, a widget is held, a popup is open, or the Controls have the focus.
  Picture panes, 3D views, the Checks and the Timeline no longer take ImGui keyboard navigation.
- **`SegmentExtremaER` with a region selector (`selectStableLevels()` too) now honours `setMinAreaRatio()` once
  it's called**; it was ignored. Of a region's chosen levels nearer in area than the ratio, the one with the larger
  margin is kept, as MSER selection does. If it's never called, a selector's levels aren't thinned, as before (MSER
  selection keeps its default of 1.15). Code that calls it whatever the algorithm changes: 1.15 about halves the
  regions the stable selector reports (278,329 to 129,984 on 15 ride pictures, delta 5, maxVariation 0.25), and
  `setMinAreaRatio(1)` gives the old results. `setStableLevelsOnly(true)` with a selector, also ignored before, now
  throws `std::invalid_argument` (from `setRegionSelector()`, or from `apply()` if set afterwards), and
  `setMinAreaRatio()` throws for a ratio under 1 or not finite. See "How the settings relate" in `src/Ravl2/Image/Segmentation/SegmentExtrema.md`.
- `TsdfVolume::fuse()`, `ViewCounts`: about 1.5x faster on Apple M1 and 2.2x on x86-64 (17 million voxels,
  640x480 views: 52 to 35 ms a view on M1, 80 to 36 ms on a Ryzen 7950X, one thread), and now the same bytes on
  arm64 and x86-64 for the same inputs (before, Eigen's arm64 kernels and fused multiply-adds made them differ at
  rounding). Each line of voxels is projected in one vectorised pass, each position computed from the line's
  start rather than by adding a step, so a few voxels near a pixel edge take the neighbouring pixel (732 of 13.8
  million on a 24-view test; mean distances change by at most 0.9 mm there). **Data compatibility:** volumes and
  view counts fused now differ from those fused before at that level, so saved results won't match byte for byte.
- `startManyViews()`: documented that `poses` and `points` are sized by the sightings given (one past the largest
  view or track number seen), not by the caller's own counts; a track numbered past every one seen has no entry.
  Its own test read past the end of `points` that way (it showed when its scene was made smaller). New:
  `ManyViewOptions::views` and `tracks`, the caller's counts, to size them by (views and tracks never seen have
  empty entries; a sighting outside them throws `std::invalid_argument`). 0, the default, sizes as before.
- `SegmentExtrema`, `SegmentExtremaLinear`: about 4% (Matas) and 9% (linear) faster on ride footage, with the
  same output: regions with holes are traced with a flat set of edges, and the linear flood's neighbour loop is
  unrolled.
- **The IMU filter's covariance after each measurement** (`Estimation/ImuModel.hh`): it is now carried to the
  new estimate, which makes it the invariant filter's (to first order). Before, the filter gained information on
  its heading that nothing measured: on a robot standing still, the heading ended far outside its covariance
  (NEES 75 over 200 simulated runs, 145 beyond 3.29 sigma) and the gyro's z bias settled wrong. Now NEES 0.76,
  none beyond. Estimates and covariances change for every filter that uses these measurements; the state, the
  steps and the API are as they were. New: `KalmanFilter::changeSteps()`, which does the carry in O(N^2).
- `CmaesOptimise::minimise()` throws `std::invalid_argument` for a budget too small for one generation (it
  answered an unevaluated point) and for noisy mode with 0 final repeats (it answered NaN).
- `numericJacobian()` throws `std::invalid_argument` for a state outside its bounds, or bounds the wrong way round.
- `SparseLM::clearBounds(block)` keeps the other blocks' holds (it cleared all of them).
- `startManyViews()` chooses cores with more tracks (scored by tracks times the square root of views, not views
  times the square root of tracks): in simulation wrong answers fell from 9% to 2% (0.3 px) and from 27% to 20%
  (1 px), at the same speed. Results change for the same input and seed. New, off by default:
  `ManyViewOptions::coreRelief` continues each refined core with its depths scaled (wrong answers 1% and 13%), at
  about 2.2 times the time; on real tracks it changed nothing.
- `SparseLM`: a step that a bound cuts short is judged against what the model promised for the cut step (it was
  the uncut step's promise, so the damping rose when it should have fallen). Solves with bounds may take
  different steps; results without bounds are unchanged.
- `KalmanFilter::setVarianceLimit()` refuses limits not above 0, `predictConstantVelocity()` and
  `predictConstantAcceleration()` a negative or non-finite time step, `imuStep()`/`imuPredict()` a walk that isn't
  finite.
- `ApplyAngularVelocity()` (`Geometry/Quaternion.hh`) turns by the rotation vector angularVelocity * duration,
  exactly, applied on the right as before (body frame). It took that vector as Euler angles, right only for a turn
  about one axis or a small one: about (1,1,1), 10 degrees came out 0.5 degrees wrong and 90 degrees 33. Results
  change for turns about more than one axis. It is no longer `constexpr`. Reported by EnkiKinematics.
- `gaussianFilter()` on voxels skips NaN (unobserved) voxels: each known voxel becomes the weighted mean of the
  known voxels around it, and NaN voxels stay NaN. Before, NaN spread 4 sigma into the known voxels around it.
  Volumes without NaN give the same bytes as before.
- `PinholeCameraArray::Triangulate()` uses `triangulate()`: refined in pixels with step halving, so it no
  longer stops at a worse point when a full step overshoots. It returns false only when all the rays are
  parallel (it used to whenever the first two were).
- The Jacobian of a projection with respect to the camera's intrinsics (`projectIntrinsicsJacobian()`, and so
  `reprojectionResidual()` with `Jcamera`) is analytic for every camera in `CameraIntrinsics.hh`, instead of
  central differences: `PinholeCamera4` 512 -> 12 ns, the fisheye 43 us -> 50 ns. Values change by the central
  differences' error (about 1e-7 relative). The numerical one is `projectIntrinsicsJacobianNumerical()`, used for
  camera types whose `CameraIntrinsics` has no `jacobian()`.
- `previous()` on video files keeps the frames it decodes on its way to the frame before (up to
  `FileOptions::stepBackFrames`, 32 by default; load hint `"stepBackFrames"`), so the next steps back take one
  instead of decoding from the keyframe again, and stepping forward with `next()` and back again stays cheap. A
  step back into the previous GOP no longer searches several times from just before the keyframe (in files with
  B-frames that found the same keyframe). A 4K HEVC clip, a keyframe every 30 frames: 260 -> 5 ms a step, 1.9 s ->
  0.4 s into the previous GOP. The kept frames cost memory (4K: about 12 MB each, 0.4 GB at most by default); set 0
  to keep none.
- `fitRobust()` for an `EssentialMatrix` samples five matches, not eight, with the new five-point solver, and
  counts a match that meets behind either camera as an outlier. It needs fewer samples, now works for points on a
  plane (where the eight-point method gave a wrong pose), and needs at least six matches, not eight. Results
  differ in detail from before (other samples are drawn); the minimum of `options.ransac.minInliers` is now 6.
- Linux GCC builds (Debug, RelWithDebInfo; top level only) keep debug information once, compressed, in `.dwo` files
  beside the objects (`cmake/SplitDebugInfo.cmake`, `-gsplit-dwarf -gz=zstd`), for much smaller build folders.
  Programs copied elsewhere or packaged have only basic backtraces: configure those with `-DSPLIT_DEBUG_INFO=OFF`.
  The first build after updating is a full rebuild.
- `SparseLM`: eliminated blocks linked to many rows of a dense reduced system (other than points linked only to
  poses) are taken off in batches by a rank-k update: 2 to 2.4 times faster on EnkiVision's surface adjustment.
  Results change to rounding.
- `searchAlongNormal()` samples where the line crosses whole rows (or columns), 1 to 1.4 pixels apart, and
  interpolates only along them: edges no longer move by up to 0.03 pixel (sigma 1) with where the search starts.
  Offsets change by that much; candidates closer than about two sigma still merge. The chart detector's corners at
  sigma 1 are 25% closer (0.030 pixel RMS on rendered charts).

- **Breaking: `detectEdgeChains()` is replaced by `detectEdges()`** (`Image/EdgeDetector.hh`), which returns
  `EdgeChain`s (edgels and whether the chain is a closed loop) with sub-pixel positions. The gradient is a
  derivative of Gaussian at `EdgeDetectorParams::sigma`, in the image's units per pixel (Sobel's was 8 times a
  ramp's slope), so thresholds are new: `lowThreshold` 5, `highThreshold` 15 by default. It takes uint8, uint16
  and float images, or an `ImageGradient`.
- RealSense recordings play as fast as they are read, dropping no frames (`Options::playbackRealTime`, off by
  default). At recorded speed, a busy machine could drop frames, or all of a short recording's.
- Video read from files is converted when a frame becomes the current one, not when it's decoded: frames read ahead
  (32 or more) and frames a seek passes over on the way to its target are never converted. A 4K HEVC clip: a precise
  seek 955 -> 168 ms, `previous()` 1735 -> 307 ms. Planes whose samples don't move when chroma is relocated
  (`moveChromaSamples`, `moveOrigin`) are shared or copied rather than interpolated, and the rest are interpolated
  row by row: 45 -> 15 ms for a 4K frame, the same values. EnkiAnnotate found these took most of a seek's time.
- `FfmpegMultiStreamIterator::next()` returns a frame as soon as it's known to come next (its stream's decoder gives
  frames in order; with several streams, once every other one has reached its time), instead of first filling the
  read-ahead queue to its depth (32 or more frames). The queue still fills, a packet a call, so frames are decoded
  ahead. A seek in 4K HEVC: 169 -> 67 ms; `previous()` 172 -> 54 ms.
- `previous()` keeps the frame before the current one as it decodes forward to find it, instead of seeking to it
  again and decoding the same frames twice: 307 -> 172 ms on a 4K HEVC clip.
- Video files decode with FFmpeg's threads (one per core) instead of one thread: a 1080p H.264 clip went from 3.0 to
  0.3 ms a frame (EnkiAnnotate measured 59 to 5.6 ms for 4K HEVC). `FileOptions::decodeThreads` (load hint
  `"decodeThreads"`) sets the number; 1 is the old behaviour, which may suit many files decoded at once. Live devices
  and network streams still decode on one thread.
- `FfmpegMultiStreamIterator::seekToIndex()` counts from the stream's first frame (a file starting at 5 s went to
  the time index/fps, before it) and aims half a frame early (Matroska's millisecond times put some frames one
  late). It's still an estimate from the average frame rate: exact for constant-rate video without gaps, and now
  documented as such.
- `latest=1` cameras with MJPEG or raw YUYV (through FFmpeg) decode only the frames that are taken: the background
  thread copies each frame's data and keeps the newest, and `get()` decodes it (`LatestFrameReader` with
  `DecodeWhenTaken`, `FfmpegMultiStreamIterator::readPending()`). Frames now decode on the reading thread, not the
  background one. A 30 fps camera read 4 times a second decodes 4 frames a second, not 30.
- The FFmpeg writer's MJPEG defaults to full-range `yuvj420p` (its encoder refused the default limited range),
  with the standard Huffman tables when sent over RTP/RTSP (RFC 2435).
- Faster RGB8/BGR8 to grey (`convert()` to `Array<uint8_t, 2>` or `Array<PixelY8, 2>`) when built for AVX2 or ARM:
  the rows vectorise (`ColorConversion::rgbRowToGrey()`), bit-identical for every colour; 720p in 0.23 ms against
  about 0.6-1.0 ms on a 7950X with `-march=native`. `SummedAreaTable::buildTable()` adds the row above in a
  separate, vectorised pass (about 20% faster).
- `TimedImage` has a fourth member, `arrival`: code brace-initialising one with three values and
  `-Wmissing-field-initializers` needs `{}` added. FFmpeg's interrupted reads (`AVERROR_EXIT`) and connection
  errors map to `VideoErrorCode::ResourceUnavailable` rather than `DecodingError`.
- `Array<PixelYUYV8, 2>` and `Array<PixelUYVY8, 2>` convert to RGB and BGR through `packed422ToRgb()`: each pixel's
  colour is now interpolated from the chroma samples either side (taken as centred on each pair, as RAVL2's full
  range 4:2:2 is), where both pixels took their own pair's; the same as converting through `YUV422Image`, within a level,
  and about twice as fast. The YUYV conversions to `PixelYUV8` and `PixelY8` now write from the array's first column
  rather than column 0 (they wrote outside the row for arrays not starting at 0).
- **Video colour edges move half a pixel right when read as RGB:** swscale took every file's chroma as centred, but
  video's (limited range) is in line with the left pixel of each pair, so colour edges came out half a pixel left.
  It is now told where the chroma is: the file's `chroma_location`, or its range's convention.
- **Video read as YCbCr** whose file tags chroma somewhere other than the delivered family's position (centred
  limited range video, 4K HEVC's top-left, ...) has the samples interpolated to the family's position.
- **The video writer converts 4:2:0 output in RAVL2** (RGB and every YCbCr family) to the output's matrix, range and
  chroma positions, and tags the positions (`chroma_location`). swscale averaged pairs of RGB pixels (centred) for
  limited range output, which is read as left co-sited, and copied RAVL2's centred 4:2:0 samples unmoved.
- Converting between chroma positions at the same subsampling (JPEG-style to video's and back) interpolates the
  samples at their new positions; it used to filter pixels interpolated from them, blurring a second time.
- New: `moveOrigin()` (a planar image at another origin, chroma interpolated onto the new grid where needed) and
  `moveChromaSamples()`.
- **Faster colour conversions (720p, dragon):** RGB (planar or packed) to a YCbCr planar family (`YUV420Image`,
  `YCbCr420Image<C, family>`, 4:2:2, 4:4:4) is a direct row loop: 9 to 1.8 ms. `convert()` between two YCbCr planar
  families with the same subsampling goes through `convertYCbCrFamily` (3.5 ms). Video and JPEG-style 4:2:0 to RGB8:
  3.1 ms (7 and 23 ms before). Same-type channel reorders (RGB8 to BGR8, RGBA8) copy the bytes (0.7 to 0.4 ms);
  RGB8 to YUV8 3 ms (7.5). Grey and YUV8 from RGB8 are bit-identical to before; the others can differ by one level.
- `convert(planar, packed)` converts colour: from packed RGB to a YCbCr family directly, otherwise through the
  packed image's own planar form. (It only compiled when the planes matched the pixel's channels.)
- **YCbCr planar to packed RGB is a row-based float conversion for every family** (times above). Chroma is used as
  interpolated, not rounded to a code first, and RAVL2's own YUV goes through the same float formula as the other
  families instead of integer tables: values can differ by one level.
- `PinholeCamera0::fromFrameOrigin` takes `horizontalSize` from edge to edge of the image, as `fromFrame` does: its focal
  length was (width - 1) * distance / horizontalSize, now width * distance / horizontalSize (0.16% longer at 640 pixels).
- **SegmentExtrema (all three classes) no longer reports a region twice:** thresholds with no pixels between their
  levels gave the same pixels, and both were reported (3% of thresholds on the benchmark clip). The more stable is kept.
- Subsampled chroma (4:2:2, 4:2:0) is put where JPEG and video put it: converting to it averages the pixels each
  sample stands for (it took the top-left one), and converting from it interpolates (it copied each sample to all
  its pixels). Full range families (RAVL2's YUV, JPEG) are centred on each pair of pixels, limited range (video) in
  line with the left one; `convertYCbCrFamily` moves the samples when that changes. Colours change slightly, mostly
  at edges. 4:2:0 to RGB is about twice as slow in RAVL2 (1080p: 38 ms); RGB to 4:2:0 is faster.
- **`fit(Projection, to, from)` with four points returns false if three of them are in line**, in either set, and leaves
  the projection unchanged. It used to return true with a meaningless one: check the result if you ignored it. It is now
  worked out in closed form, in double: more accurate with `float`, faster, and right when the origin maps to infinity.
- **`warpScale` and `warpScaleBilinear` place pixels the same way whether enlarging or reducing**, and as
  `cv::resize` does: output position p is at input position (p + 0.5) s − 0.5, for s input pixels per output pixel.
  Enlarging used to sample at p s (`warpScaleBilinear`), or to line up the first and last pixels (`warpScale`), and
  with one dimension enlarged and the other reduced the reduced one was shifted by 0.5 (s − 1) input pixels. The output
  size `warpScaleBilinear` chooses when enlarging is now the input size divided by the scale, one or more pixels larger
  than before. Reducing both dimensions is unchanged.
- **`warpNormalisedPatch` (and `HarrisAffineDetector` patches) of an even size are centred on the region.** They were
  sampled half a patch pixel off, as the centre was rounded to a whole pixel. Descriptors made from even-sized patches
  change, so rebuild any that are stored. Odd sizes are unchanged.
- **Breaking: the real range of an `IndexRange` is [min − 0.5, max + 0.5]**, the area its pixels cover with pixel
  centres at whole numbers; it was [min, max + 1]. This is the same size but centred on the pixels, where it was half a
  pixel down and right of them. It applies to `toRange()`, `toPolygon()` and `toQuad()` of an `IndexRange`, the
  `Range` and `Polygon` constructors taking one, and `PinholeCamera0::fromFrame()`, whose centre moves by −0.5 to the
  centre of the image. Code still compiles, so check its uses: to get the limits for interpolation use [min, max],
  and for pyramid level ranges use the new `pyramidLevelRange()`. Bilinear warps, lines and pyramid images are unchanged. The
  convention is described at `toPoint(const Index &)`.
- `toIndexRange(cv::Rect)` and `toCvRect(IndexRange<2>)` convert rectangles of whole pixels exactly. `toRange()` of a
  `cv::Rect_` and `toCvRect()` of a `Range` are for real types only: an integer `cv::Rect` gave a `Range<int, 2>` that
  ended one past the last pixel.
- **`buildImagePyramid` level transforms include the half-pixel term.** A level pixel averages image cells
  [i s, (i+1) s), centred at image (i + 0.5) s − 0.5, so `transformFrom()` is now image = s·level + 0.5 (s − 1)
  (and `transformTo()` its inverse); it was a pure scale, which put level points 0.5 (s − 1) image pixels up and
  left (0.5 px at 2×, 1.5 at 4×, 7.5 at 16×). Level images and `scaleVector()` are unchanged. Code that mapped
  through the level transforms and compensated for the offset should drop the compensation.
- A `camera://` query key that isn't a capture option is now a device control to set, not an immediate error.
  A misspelt option is still refused, when the device opens, with a list of its controls;
  `CaptureRequest::settings` holds them.
- `RealSense::Camera::next()` skips sets with no new frame (librealsense re-sends sets when one stream lags).
- 16-bit (and 9-15 bit) grey video is delivered as `Array<uint16_t, 2>`; it was reduced to 8-bit `Array<PixelI8, 2>`.
- RavlIO video streams follow stream positions (frame indices): reading a stream again from `begin()` starts at the
  first frame; it carried on from wherever the last pass stopped (so a second pass found nothing).
- The video writer resamples audio from each chunk's `sampleRate()`, and without an `audio.sampleRate` option writes
  at the rate of the first chunk; it assumed its input was at the output rate (48 kHz by default), so other rates
  played at the wrong speed. Codecs that allow it get a short last audio frame instead of one padded with silence.
- Display windows open beside the Controls panel, filling the window, and a channel's first image is fitted to its
  window below the Reset/Fit buttons (they opened over the Controls panel, at 1:1, drawn over the buttons).
- Display plot series in Append mode keep at most `PlotState::maxAppendPoints` (1,000,000) points, dropping the
  oldest with a warning; they grew without bound.
- The display doesn't wait for vsync by default (`RAVL2_DISPLAY_VSYNC=1` turns it on). With vsync, a display with
  no monitor showing it (switched off, asleep, or used remotely) rendered one frame and then froze.
- Programs using the display stop on Ctrl-C and SIGTERM: SDL's signal handlers turned them into a "close window"
  event, which closed the display while the program carried on.
- **Breaking: a mesh's faces hold vertex indices, not pointers,** and the mesh classes use camelCase names.
  `Tri` holds three indices into its mesh's vertex list (`vertexIndex()`, `setVertexIndex()`, `vertexIndices()`),
  so vertices and faces can be added and removed freely (`vertices()`, `faces()` return the vectors); positions
  are reached through the mesh (`mesh.position(face, n)`). Renamed: `Vertices`, `Faces`, `FlipTriangles`,
  `Centroid`, `Transform`, `FaceIndices`, `UpdateVertexNormals`, `OffsetScale`, `HaveTextureCoord`,
  `SetTextureCoord`, `GenerateTextureCoords` to camelCase; `Tri`'s `Flip`, `FaceNormal`, `SetFaceNormal`,
  `TextureID`, `SetTextureID`, `TextureCoord(s)`, `Colour`, `SetColour` to `flip`, `faceNormal`, ...,
  `textureId`, `setTextureId`, `textureCoord(s)`, `colour`, `setColour`; `TexTriMesh`'s `Textures`,
  `NumTextures`, `TexFilenames` to `textures`, `numTextures`, `texFilenames`. `Limits(min, max)` is
  `bounds()`, returning an optional `Range<RealT,3>`. Removed: `Tri`'s vertex accessors (`vertex()`,
  `operator[]`, `Position()`, `normal(n)`, `VertexPtr()`), `TriMesh::index()`, the `TriMesh(nVertices, nFaces)`
  constructor, and the stream operators of `Vertex` and `TriMesh` (they didn't compile). `TexTriMesh` no longer
  makes a blank 1024 x 1024 texture when built from vertices and faces; it is built from a `TriMesh` and its
  textures, and `generateTextureMap()` makes one when asked. Saved meshes keep their layout: files load either
  way.
- Mesh normals: a vertex normal is the area weighted mean of its faces' normals (it was the unweighted sum).
  A degenerate face (zero area) has a zero normal and adds nothing; it used to give NaN normals to its corners.
  A vertex with no faces has a zero normal (it was NaN or uninitialised). `flipTriangles()` negates vertex
  normals too, and `offsetScale()` with a negative scale flips the faces so they still face out.
- `TriMesh` + `TriMesh` keeps texture coordinates, colours and texture numbers (they were lost, and the texture
  coordinates left uninitialised). Loading a mesh checks its face indices (a damaged file read out of bounds).
  `TexTriMesh` copies are deep both ways (assignment shared the textures); `textures()` has the mesh's pixel
  type (it was always `PixelRGB8`).
- `BayesianOptimise` batches are spread out: candidates closer than half the local search radius to one already
  in the batch are skipped while others remain (the best expected improvements cluster around one optimum).
- The `BayesianOptimise(bool verbose)` and `ParticleSwarmOptimise(bool verbose)` constructors take only a `bool`,
  so `BayesianOptimise(50)` means 50 iterations instead of being ambiguous.
- `BayesianOptimise`'s `explorationWeight` is used: expected improvement is measured over a margin of
  `explorationWeight` times the spread of the values seen, so a larger weight explores more. It was stored and
  ignored, so results with the default (0.1) change.
- A component missing from a JSON configuration is created as its default type with default settings, when
  `useComponent` names one (it threw "Expected a object in field"). `RandomSearchOptimise` couldn't be created
  from a configuration without a `sampleGenerator` entry.
- **Breaking:** video is delivered as decoded, in the file's own YCbCr family: planar video comes as
  `YCbCr420Image<C, family>` (and 4:2:2/4:4:4), with the family from the stream's tags: BT.601 or BT.709 matrix,
  limited or full range. Most HD video is `YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>`. Untagged video is
  taken as BT.709 from 720 lines up and BT.601 below, as players do; other matrices (BT.2020, ...) are delivered as
  RGB. It used to be expanded to full range and delivered as `YUV420Image` in whatever matrix the file used, which
  RAVL2 then converted with BT.601 coefficients. Asking for `YUV420Image` (RAVL2's full range BT.601) still works,
  through a fast plane-wise conversion (`convertYCbCrFamily`). RavlIO reads of `Array<PixelRGB8, 2>` have FFmpeg
  convert straight to RGB (`FileOptions::deliverRgb`), in the file's matrix. swscale uses accurate rounding and
  full chroma interpolation.
- The video writer takes `YCbCr420Image` of any family, and writes frames already in the output's matrix and range
  without a colour pass. The output matrix follows the first YCbCr frame (BT.601 for other input), or the new
  `colourMatrix` option (`"bt601"`/`"bt709"`); BT.709 output is tagged as such.
- **Breaking:** `inverse()` of `Affine`, `Projection` and `ScaleTranslate` (members and free functions) returns
  `std::optional`, `std::nullopt` for a singular transform. They threw `std::runtime_error`, threw
  `std::bad_optional_access`, and returned infinities respectively. `Translate`, `Isometry3` and unit
  `Quaternion` are always invertible and still return the transform. `Line2ABC::intersection(line)` returns
  `std::optional<Point>`, `std::nullopt` for parallel lines (it returned (0,0)).
- **Breaking:** `fit(Line2ABC&, points)` is a total least squares fit (perpendicular distances, points centred
  first) and returns `std::optional<RealT>`: the RMS distance of the points from the line, or `std::nullopt` for
  fewer than two distinct points. It was a y-on-x (or x-on-y) regression from raw moments, which lost precision
  far from the origin, and it returned the correlation coefficient.
- `fitSimilarity` (and its `Affine` overload) uses Umeyama's least-squares scale. The old ratio of the
  point spreads was only right without noise and over-estimated the scale as noise grew. Results now match
  `Eigen::umeyama`.
- `fit(Circle&, points)` returns the RMS distance of the points from the circle (it returned 0), and
  `std::nullopt` for collinear points. `fit(Conic2&, points)` and `fitProjection` fail on degenerate points
  instead of returning an arbitrary solution (`LeastSquaresEq0Mag1` checks the null space is one-dimensional).
- `computeMeanVariance` uses two passes with compensation, accumulated in at least double precision; the one-pass
  formula lost all precision when the mean was large compared with the spread.
- Integer outputs of `convolveHorizontal`/`convolveVertical`/`gaussianBlur` are rounded to nearest and saturated
  (they were truncated and wrapped).
- `SobolSequence`'s default bit count is the type's mantissa capped at 30: 24 for float (whose points could
  round up to 1.0), 30 for double (the old default of 62 shifted past 32 bits: undefined behaviour). Float
  sequences now end after 2^24 - 1 points.
- The quasi-random sample generator (`SobolSampleGenerator`, registered as "Sobol") is documented as the Halton
  sequence it is, and uses a distinct prime for every dimension; from the 16th dimension on, coordinates used to
  copy earlier ones.
- Parallel and singularity tests in `Line2ABC`, `Line3PV` and `Plane3ABCD` are relative to the vectors' lengths
  (an angle), so they no longer depend on how the lines or planes are scaled. `Line2ABC::isParallel` and
  `intersection` are no longer `constexpr`.
- `PinholeCamera1` and `PinholeCamera2` `isInView()` and `unprojectZ()`, and `PinholeCamera2::projectJacobian()`,
  include the lens distortion. They were inherited from `PinholeCamera0`, which ignores it, so points near the
  image edge were misjudged and unprojected points were off by the distortion.
- **Breaking:** the virtual `PinholeCamera` interface has `isInView()` and `unprojectZ()`; classes deriving from it
  directly (not through `PinholeCameraImpl`) must implement them.
- `fromString<bool>` accepts "true"/"false" in any case.
- **Breaking:** the `IndexType` concept accepts integer types only; it accepted any type.
- `base64Decode` skips byte 0xFF like other non-alphabet bytes (it decoded it as 'A').

- **Breaking:** one end-of-stream rule for `StreamIterator` (see `next()`): when there is no next frame, `next()`
  returns `EndOfStream` and the iterator is then at the end, with `isAtEnd()` true and `currentFrame()` null.
  The in-memory iterator used to return success on stepping past the last frame and report the end on the call
  after, and the FFmpeg iterator kept its last frame and reported `isAtEnd()` while still on it (so
  `while(!isAtEnd())` loops, such as the GoPro sampler's, skipped the last frame).
- FFmpeg frame timestamps use `best_effort_timestamp` (falling back to `pts`), which FFmpeg reconstructs when a
  stream's own timestamps are missing or out of order.
- Per-frame and per-open video logging moved from info to debug level.
- **Breaking:** video read through FFmpeg as YUV is **full range** (0-255), RAVL2's YUV convention, instead of the
  file's usual limited range (16-235). Pixel values of YUV frames change for nearly all video; code that assumed
  limited range (or compensated for it) must be checked. The matrix is left as in the file (BT.709 for most HD).
  Frames delivered as RGB use the file's own range and matrix, so their colours are now correct.
- **Breaking:** video read through FFmpeg as RGB/RGBA is `Array<PixelRGB8, 2>` / `Array<PixelRGBA8, 2>` (was
  `RGBPlanarImage`/`RGBAPlanarImage`, which `dataType()` reported but was never what the frames held). 10/12-bit
  YUV is delivered as `YUV420Image<uint16_t>` scaled to the full 16-bit range (P010 frames were 64x too bright).
- The FFmpeg writer tags YUV output as limited range BT.601 (`tv`, `smpte170m`), matching what it writes.
- **Breaking:** `camera://` URLs go to the FFmpeg capture handler first (priority 0, was -2); OpenCV's camera handler
  (-1) only takes a bare index, as a fallback. A device path or index with unsupported options now throws
  `std::invalid_argument` naming the option and listing the device's modes, instead of opening in another mode.
  See `src/Ravl2/Video/CaptureDevices.md`.
- `FloodRegionC::GrowRegion(..., maxSize)` fails for regions larger than `maxSize` (false, or 0 and an empty
  mask), stopping the flood there. It was ignored for boundaries, and masks were left partly unwritten.
- `SummedAreaTable`: the extra row and column after the image hold the totals (they held running sums of the last
  image column and row), which changes `sampleGrid()` at the far edges.
- `extendImageMirror()`/`mirrorEdges()` work for any border width and image size, reflecting repeatedly
  (`... 1 | 0 1 2 | 1 0 ...`); a 1-pixel image is replicated. They threw, or read unwritten border.
- `ImagePyramid::findLevel()` picks the level with the closest per-axis scale (summed |log ratio|).
- Geometry `operator>>` read back what `operator<<` writes: `Affine` (new), `LinePP`, `LinePV` (it read two points;
  `<<` writes a point and a direction), `Plane3PVV`, `VectorOffset`, `Conic2`, `Ellipse`, `Projection`, `Moments2`.
- **Breaking:** `Boundary::ConvexHull()` (declared, never defined) is replaced by `convexHull<RealT>(boundary)`,
  returning a `Polygon`. The `Pixel` value constructor needs one value per channel.
- `warpScale(result, image)` places enlarged samples corner to corner, step (in-1)/(out-1): the first and last
  output pixels sample the first and last image pixels. It threw `std::out_of_range` on every enlargement.
- **Breaking:** array strides, `stride()`, `strides()` and origin offsets are `std::ptrdiff_t` (were `int`), and
  the `WindowedArray` concept requires `strides() -> const std::ptrdiff_t *`. Strides stay signed (they may be
  negative). `IndexRange<N>::area()` and `IndexRangeSet::area()` return `std::ptrdiff_t`. Check code that stores
  strides or areas in `int`.
- **Breaking:** `ArrayIter::window()` and the zip iterator's `window()` return an `ArrayView`, which owns its
  range (was an `ArrayAccess` pointing at a temporary).
- **Breaking:** `ScanWindow<T,N>` for N >= 2 is not copyable; its iterator refers to its own scan area.
- **Breaking:** Qt `toArrayView(QImage)` returns `ArrayView<const T, 2>` and throws if the format doesn't match the
  pixel type. (It didn't compile before.)
- **Breaking:** polyline overlay points sent to the display are (row, col), like other RAVL2 points (were (x, y)).
  Swap any overlays built as (x, y); boundaries and polygons can now be passed directly.
- `IndexRange<1>::size()` is 0 for an empty range (was negative, e.g. -3 for `{6,3}`); use `empty()` to test.
  Iterating an empty range or array now visits nothing, and `end() == begin()` for an empty 1-D range.
- N-D `copy(dest, src)` writes to the same indices in `dest` (was `dest`'s first rows), and `convert()` only covers
  `src`'s range. 1-D `copy()` still copies a prefix.
- `ArrayAccess::operator()` returns a reference for a full index, so `acc(i, j) = v` writes (it wrote a copy).
- The type converter picks the least lossy conversion chain (it picked the lossiest), so some loads and saves take
  different routes; e.g. colour no longer goes through grey, and JPEG may decode via planar YUV.
- `YUV422Image` chroma planes are half width and full height (were half height). FFmpeg yuv422p, JPEG 4:2:2 and
  webcam YUYV now agree. Check code that indexes 4:2:2 chroma directly.
- Unsigned chroma zero is 128 / 32768 (was 127 / 32767), so YUV values may differ by one; grey round-trips exactly.
- OpenCV `toCvMat()` honours the row step of sub-arrays and throws `std::invalid_argument` for negative strides.
  The registered `Array -> cv::Mat` conversions return deep copies (`toCvMat()` itself still returns a view).
- Qt `toQImage()` and `toArray()` use rows as height and columns as width (were swapped). `toArray()` in Auto mode
  shares the QImage's pixels; `toQImage()` keeps the Array alive. Use `CopyModeT::Always` for independent copies.
- Dlib `set_image_size()` gives the requested size (was one smaller in each dimension).
- `display://` controls match whole tokens, so `:Clear` no longer also matches `:ClearOverlays`, `:ClearPlot`, etc.
  Keys and values are case-insensitive (`mode=replace` now works), and `Norm=Pct:low,high` keeps its arguments.
- Display image updates replace only the base image under overlays, and new float images take the channel's
  normalisation. The default overlay colour is magenta, as documented (was yellow).
- `Quaternion::angle()` returns the full rotation angle in [0, pi] (was half the angle).
- `affineFromScaleAngleTranslation(scale, ...)` applies `scale[i]` to axis i (`scale[0]` was applied to axis 1).
- `Affine` `a / b` is `a o b^-1`, so `(a / b)(b(x)) == a(x)`.
- `Circle(p1, p2, p3)` throws `std::invalid_argument` for collinear points (use `Circle::fit()` to test without
  exceptions). `Ellipse(Vector<.,6>)` throws for a conic that isn't an ellipse. `Affine` division throws
  `std::domain_error` for a singular divisor. `TriMesh` constructors throw `std::out_of_range` for bad face indices.
- `PinholeCamera1`/`PinholeCamera2` `projectCheck()` reject points nearer than `nearPlane()` (was only z near 0).
- `LocatePeakSubPixel()` returns (row, col) with the sub-pixel correction on the right axes (they were swapped);
  this affects Harris, Harris-affine and patch matching positions.
- `ConnectedComponents::apply()` returns the number of label values used including the reserved 0 (it returned
  the number of provisional labels); with `ignoreZero` it is the renumbered count.
- `warpSubsample()` only produces output pixels whose footprint lies inside the image (one fewer at the far edge),
  and reallocates a result that is larger than that; `warpScaleBilinear()` throws `std::out_of_range` for such a
  result.
- `MatchNormalisedCorrelation`: scores are correlations in [-1, 1], `searchArea` restricts the template positions,
  and the default threshold is 0.5 (it was 10, so no match was ever reported); `SetThreshold()` added.
- Susan corners report (vertical, horizontal) gradients in that order (they were swapped).
- `Segmentation::Areas()` has one entry per label (it had one extra).
- Video seeking finds the keyframe at or before the target (at or after for `SeekFlags::Next`); `Precise` then
  decodes forward to the first frame at or after the target. Seeking past the end fails (it reported success).
- A new `FfmpegMultiStreamIterator` on a container that has already been read starts at the beginning (seekable
  inputs); `isAtEnd()` is only true once no decoded frames remain; `getFrameById()` opens the file again rather
  than disturbing the calling iterator.
- FFmpeg audio streams report `AudioChunk<SampleT>` as their data type (was `Array<SampleT, 2>`), matching the
  frames, so typed audio iterators work.
- The FFmpeg writer rejects audio chunks whose channel count doesn't match the encoder.
- `BayesianOptimise`: the GP works on inputs scaled to the domain, so `gpLengthScale` is a fraction of the domain
  (it was in raw units), and on standardised targets; the initial design has at least 2*dim+1 points; an explicit
  all-zero start point is used (it was ignored).
- `RandomSearchOptimise` grid sampling uses `gridPointsPerDim` (it was sized from the batch).
- `ConfigFactory` registration functions return false for duplicates (they terminated the program), and creating
  a type with no default constructor registered is a clear `std::runtime_error`.
- **Breaking:** `GLWindow` is not movable (the old moves left GLFW callbacks pointing at the moved-from window).
- `RAVL2_MIN_DEPS` disables the Qt, dlib and Display modules even when those libraries are installed.
- CMake no longer reads or writes the user package registry (`~/.cmake/packages`); Eigen's build used to register
  its build directory there.
- `Ravl2Core` links `nlohmann_json::nlohmann_json` publicly (its headers include it; it only worked because a system
  copy was on the default include path).
- GoPro GPS fields use their own SCAL divisors (altitude and speeds were 10^4-10^5 too small), and gyro/accel
  SCAL is read with its 16-bit type (values were about 65536x too small).
- CMake: the Display tests and display examples are only built when the Display stack is enabled; ImGui, ImPlot,
  ImGuizmo and the bgfx ImGui headers are SYSTEM includes.
- ImGui (`docking`), ImPlot (`master`) and gpmf-parser (`main`) are pinned to commits; see
  "Pinned dependencies" in `README_dependencies.md` for how to review and update them.

### Fixed
- `PolyLine::approx()` and `Polygon::approx()` lost bends to one side, and a closed chain kept only its ends:
  `LinePV<RealT,2>::distance()` was signed (now never negative, as for 3D), and the distance was to the endless
  line through a piece's ends, undefined when they're the same point. Distances are now to the segment, so a point
  beyond its ends counts too. Results change: more points are kept. Reported by EnkiVision, where line features
  (`detectLineSegments`) showed false diagonals across doors and windows.
- Display: a crash at exit, about 1 run in 10 with the tiled layout: its state (and the demo plot's) was destroyed
  while the display's thread still drew. It's now never destroyed.
- Video: in a file without timestamps that can't seek (raw H.264), the frames after a failed decoder's lost frames
  came out early by as many frames as were lost; they now keep their own times. (Needs FFmpeg 6 or later;
  before that it is as it was.)
- Video: when a decoder replaced part way through a file had to go back twice to find a frame it could decode
  from, the other streams' frames (audio) came out twice.
- `chiSquareGate()` is safe to call from several threads (it used `std::lgamma`, which writes a global).
- Video: a hardware decoder (NVDEC) that failed part way through a file lost the rest of the stream: each later
  packet failed and was skipped. Now the stream goes on with the software decoder, decoding again from a
  keyframe at or before the last frame delivered (going further back where a file's B-frames or open GOPs need
  it), without losing or repeating a frame. `FfmpegMediaContainer::simulateDecoderFailure()` tests this without a
  GPU, at every place in a GOP.
- `LeastSquares/FitRobust.hh` includes `Geometry/FitProjection.hh`, which its homography fit needs; it compiled
  only after something else had included it.

- RelWithDebInfo builds (the default build type) compile with GCC 13 again: `-O2` warnings, errors under
  `-Werror`, in `EdgeDetector.cc` and five tests (false `-Wmaybe-uninitialized` and `-Wnull-dereference`).
- `Quaternion<double>::fromMatrix()` used float constants, which lost precision and did not compile with
  `-Wdouble-promotion -Werror`.
- `SparseLM` (added in this release, in 8661e95): a term linking a block of one degree of freedom to a larger
  block registered before it (a scalar bias after the poses) put the link in the wrong place when the reduced
  system was dense. The system could become indefinite, and the solve crawled or stopped short. Results from
  that revision with such a layout should be rerun.
- `FfmpegMediaContainer.cc` didn't compile on macOS since the frame index: `<future>` was included only on Linux.
- Precise seeks in open-GOP video (x264's open-gop, x265's default) returned success on a frame 1 to 3 late when
  the target was a frame shown before its GOP's keyframe; `previous()` got stuck on such a frame. The seek now starts
  further back when the first frame decoded is past the target. Found by EnkiAnnotate.
- `FfmpegMediaWriter` couldn't write MPEG-1 or MPEG-2 video (`codec: mpeg2video`): the encoder was given a 1/90000
  time base, which they refuse; they now get the frame period, as MPEG-4 did.
- macOS cameras refused rates below the top of their ranges (`camera://0?fps=15` on a camera offering 15–30 fps):
  FFmpeg's avfoundation input matches only a range's top rate. Through FFmpeg the camera now runs at the top of
  the range holding the rate, and frames are dropped to the rate asked for (`FrameRateLimiter`); the native capture
  sets the rate itself.
- Linux camera reads waited for each frame by retrying every 0.5 ms: about 2000 wake-ups and device calls a second
  whatever the frame rate (7.8% of a core reading 640x480 at 5 fps). They now wait on the device's descriptor
  until a frame is ready, still within the read timeout.
- Video without timestamps (raw Annex B H.264 `.h264`, some capture dumps) came out of the reader scrambled: every
  frame was time 0, and the queue that puts decoded frames in presentation order didn't keep equal times in order
  (frame 5 of a test clip was really frame 62). Frames now keep their decoding order when times are equal, and a
  frame without a time gets the previous frame's time plus its duration (from the stream, else its frame rate), so
  the times count up. Decoders are also given the stream's time base, which `h264_cuvid` needs for its frame
  durations. Earlier frame-by-frame results from such files were misaligned.
- RavlIO opens raw video streams by their own extension (`.h264`, `.264`, `.h265`, `.265`, `.hevc`, `.y4m`); they
  needed renaming or a link to `.mp4` before.
- The general planar `convert()` blurred chroma between subsampled images (it interpolated every pixel and averaged
  back down: 1/8, 3/4, 1/8 where samples didn't move). Each source plane is now resampled straight to the
  destination's samples.
- Float to integer channel values: NaN gave an undefined conversion; it now gives the channel's minimum.
- `convertYCbCrFamily` between video and JPEG-style families (e.g. reading video as `YUV420Image<uint8_t>`) took 60-90 ms
  a 720p frame after the chroma positions change, through the general per-pixel conversion; it moves the samples at
  chroma resolution again (3.7 ms). Luma through a matrix change now uses chroma interpolated at each pixel.
- Display shows images that don't start at (0, 0) in their own coordinates: overlays were off by the image's origin, the
  pixel readout counted from 0 (it now says "row, col" in the image's coordinates), and `int16_t`/`int32_t` images
  were copied from (0, 0), the wrong pixels or outside the image.
- Display polyline overlays are drawn with whole numbers at the pixels' centres. They were half an image pixel up and
  left, which showed when zoomed in. If you added half a pixel to make up for it, stop.
- `DPinholeCamera03DBodyC` (OpenGL) renders what the camera sees: it was half a pixel off, and ignored where the canvas
  region starts.
- `DrawFilledEllipse` compiles (it called functions that don't exist). It and `DrawEllipse` choose the number of points
  to stay within 0.1 pixels of the ellipse; `DrawEllipse` used too few for small or thin ones.
- A unit test with exactly 4 failed checks was reported by CTest as skipped, and so counted as passed.
- `toBoundary(IndexRange<2>)` gave an outline that didn't close, unless the rectangle was square.
- `Range<RealT, N>::operator-=(offset)` (N > 1) added the offset.
- **`meanCovariance(const Boundary &)` returned the mean half a pixel too far in both directions.** It is now the mean
  of the region's pixel indices, consistent with `toPolygon()`. The area and covariance are unchanged. Code that
  subtracted the half pixel itself must stop.
- **RealSense `convertCamera()`/`toCamera()` applied "Inverse Brown Conrady" distortion the wrong way round** (D455
  colour). librealsense uses the coefficients as a forward distortion, despite the name. Cameras converted before
  this were off by up to about 18 px near the image edges: convert again from the intrinsics, and redo anything
  computed with them.
- Arrays on macOS (Apple's libc++): `std::make_shared<T[]>(n)` allocates up to 7 bytes too few when
  `n * sizeof(T)` isn't a multiple of 8, so writing the last pixels of odd-sized RGB8/uint16 images corrupted the
  heap. Array buffers are padded on libc++ (`detail::makeArrayBuffer`).
- Display shaders are rebuilt when `shaderc` is; bgfx's tools (shaderc and its bundled compilers) build without
  warnings, and without sanitizers in sanitizer builds (fcpp overflowed a stack buffer under ASan).
- macOS: the display window comes to the front with the focus (a program started from a terminal opened it
  behind the terminal); `RAVL2_DISPLAY_NO_FOCUS=1` leaves it in the background. Screenshots under Metal had red and
  blue swapped.
- macOS: `camera://` without a `format` asks for `nv12`, the cameras' own format; FFmpeg's default (yuv420p) isn't
  offered by Mac cameras, so every open printed a warning before it fell back.
- `warpSubsample` (`WarpScale.hh`) read one pixel past the end of a source row (on the last row, past the end of
  the image's buffer) when a result pixel ended exactly on the image's edge. The value wasn't used, but the read
  could fault; found by ASan on macOS.
- Builds with Apple clang and warnings as errors (float promotions in `PinholeCamera0`/`Quaternion`, Linux-only
  helpers and members unused on macOS, a GPMF float promotion; FFmpeg's headers are included as system headers, as
  Homebrew's aren't in a system directory), and the OpenCV tests compile against OpenCV 5. The tests of sysfs
  device discovery run on Linux only.
- Display: the Fit button compounded with the current zoom and pan (it multiplied the scale and added the
  translation); the status bar's pixel inspector was a stub ("NOT IMPLEMENTED") and shows the pixel under the
  mouse; ImGui got no keyboard input on the bgfx path (text fields and shortcuts did nothing); on Linux, bgfx was
  always given X11 window handles, even for a Wayland window.
- Display: each image was copied pixel by pixel twice per frame, indexed from (0, 0) (so a view not starting there
  showed the wrong pixels); now one row copy, handed to the GPU node. Planar to packed conversion (e.g. video
  `YCbCr420Image` to RGB) works row by row instead of through a bounds-checked lookup per pixel and plane.
- Images not starting at (0, 0), and empty or thin ones (IMP-1; regression tests in `test/test_offset_origins.cc`):
  - `DrawFilledPolygon` (and filled circles) clipped each row's columns to the image's rows: too little was filled
    in wide images, and narrow ones were written past the end of each row.
  - YUYV/UYVY to planar 4:2:2/4:4:4 conversion wrote from column 0 of each row, outside a view starting elsewhere;
    the 4:2:2 version also aborted debug builds on a wrong assertion.
  - `warpScale(result, img)` threw or reallocated `result` unless both started at (0, 0).
  - `ZigZagIterC` (and so DCT zig-zag packing) scanned transposed for blocks whose corner coordinates sum to an odd
    number.
  - `SummedAreaTable2C::BuildTable` (used by normalised correlation) read invalid memory for 1xN, Nx1 and empty
    images.
  - `Boundary::traceBoundary` left the boundary open (or empty) where the region touches the mask's edge, and
    refused masks under 3x3.
  - The video writer skewed the chroma of 4:2:0 images starting on an odd row or column.
  - Planar conversion through pixels, and `PlaneScale::masterToPlane` for negative coordinates, picked the wrong
    chroma sample (or one outside the image) for images starting on an odd or negative coordinate.
  - `SegmentExtrema` on an empty image read its first pixel.
- `PointSet::pointCentroid()` was garbage for every input: an Eigen vector initialised with `{}` isn't zeroed. The
  same fix in `Quad` (3-D) and the default `NSphere` centre. An empty set's centroid is the origin.
- `SegmentExtrema` histograms are owned by `std::unique_ptr` (they were raw `new[]` buffers freed by hand).
- `ParticleSwarmOptimise` with threads evaluated nothing where `std::thread::hardware_concurrency()` returns 0.
- `toCvMat()` of an `Array` returned a `cv::Mat` viewing the array's pixels with no reference to them, so a Mat
  kept after the array (or a copy or ROI of it) read freed memory. The Mat now holds the array's buffer until the
  last Mat sharing it is released. Views (`ArrayView`, `ArrayAccess`) still don't own their pixels; their owner
  must outlive the Mat, as documented.
- OpenCV image IO (TIFF and other formats the OpenCV handler reads) kept alpha only for BGRA targets: loading
  RGBA read the file without alpha, and BGRA couldn't convert to RGBA. 16-bit colour images load and save
  (`PixelRGB16`, `PixelRGBA16`), and RGBA saves keep alpha.
- JSON cereal files (`.json`) load: no type was registered for them, the format probe parsed only the first 256
  bytes (so any real file failed), and reading stopped before the first object.
- Display (bgfx): a crash at exit in `bx::free` via ImGui's `memFree`, after the ImGui bridge shut down:
  ImGuizmo's static context holds an `ImVector` whose destructor runs at exit, when the bridge had already
  cleared its allocator. ImGui memory freed after shutdown now goes back to a default allocator that is never
  destroyed (patch to the vendored `Display/ThirdParty/bgfx_imgui/ImGUI/imgui.cpp`).
- Capture latency: the iterator read 32 frames ahead even for live devices, so frames arrived about 1.1 s after
  capture at 30 fps, even with `latest=1`. Capture devices now read no frames ahead and decode with low delay.
- A capture device that stopped delivering frames (e.g. after "corrupted data" buffers) stalled the read forever;
  reads are non-blocking on Linux and fail after `timeout`.
- `CaptureDevices.md` said V4L2 timestamps were wall-clock; they are the kernel's `CLOCK_MONOTONIC` (the same
  clock as `std::chrono::steady_clock` on Linux).
- Tests read files with `istreambuf_iterator`, which GCC 13 flags with a false `-Wnull-dereference` (fatal with
  warnings as errors).
- `FfmpegMediaContainer::createIterator()` held its shared lock while the iterator's constructor took it again on
  the same thread (undefined; deadlocks if a writer waits in between).
- `PinholeCamera0::isInView()` and `PinholeCamera3::isInView()` didn't compile for `double` cameras.
- Video stream property structs (`VideoProperties`, `AudioProperties`, `DataProperties`, `CodecInfo`) left members
  uninitialised; copying a partly filled one read an indeterminate `bool` (found by UBSan).
- The FFmpeg writer stored full-range yuvj* (MJPEG) output as limited range, so it read back with reduced contrast.
  swscale no longer warns "deprecated pixel format used" for webcam MJPEG frames.
- `ioSave()` reported failure for formats that write the object directly (no type conversion) at stream position 0.
- `PinholeCamera3::projectJacobian()` ignored the distortion (it was inherited from `PinholeCamera0`), so e.g.
  `Triangulate` refined with the wrong slope. `PinholeCamera0<double>` and `Quaternion<double>::toMatrix()`
  didn't compile from a `Configuration` / with strict warnings.
- Capture: `format=mjpeg` (or any compressed format) was ignored on Linux (it was passed as FFmpeg's raw
  `pixel_format`, not `input_format`); a device that substituted another size was used silently; OpenCV camera
  capture couldn't deliver colour frames ("Don't know how to convert OpenCV image type: 16") and reused one
  buffer, overwriting images already returned; `camera://8?size=...` went to OpenCV, which dropped the options.
- ctest reports Catch2 tests that skip themselves (exit code 4) as skipped, not failed.
- Templates that didn't compile when used: `forEachIndexFirst`, `fft2`, the double FFT (also not instantiated),
  `span(const VectorT&)`, `Sums1d2C` streaming, `ArrayView<T,1>` from a vector, `PixelY8(uint8_t)` and other
  one-channel pixels, `PinholeCameraArray::Triangulate` (its singularity test also rejected perpendicular rays
  rather than parallel ones), `ImagePyramid::findLevel`, OpenCV `toAffine`/`toCvAffine`/`toCvMatx`, the geometry
  `operator>>`s above, and `SegmentExtrema::apply(img, roi)`/`applyMask(img, roi)` (the callback overload captured
  them; non-byte pixel types also failed to compile).
- `SummedAreaTable::buildTable()` returned an empty table for images under 2x2.
- `PlanarImage::range()` and subsampled plane ranges: an even-sized 4:2:0 image reported a range one row and column
  too big (the planes' coverage was unioned and rounded up), and conversions read past the chroma data.
- Pixel channel conversions between integer types overflowed `int` for 16-bit values (undefined behaviour; wrong
  pixels converting `uint16_t` YUV).
- `warpScaleBilinear` could read one column past the image edge (positions accumulated float error, and only the
  row neighbour was clamped). `warpSubsample` and `warpScale` didn't compile for different input and output
  element types.
- Range-for over an input stream with the default end read nothing (`numeric_limits<std::streampos>::max()` is 0).
- RavlIO video reading never ended; it repeated the last frame.
- A corrupt JPEG ended the process (libjpeg's default `exit()`); JPEG and PNG errors are now reported as load or
  save failures.
- PNG: grey+alpha files corrupted the heap, 16-bit grey was byte-swapped, interlaced files failed, palette and
  alpha transforms were chosen from the wrong colour type, and images with a non-zero origin were saved from the
  wrong memory (JPEG too). Planar JPEG decode wrote chroma to the wrong rows.
- 1-D arrays with a non-zero origin iterated the wrong memory; empty ranges hung or read out of bounds;
  `elements()` gave 1 for some empty ranges and overflowed for large volumes; copying into a larger array read past
  the source; N-D iterator distances were wrong; debug bounds checks skipped the last dimension;
  `ScanWindow<T,1>::index()` was inverted; `ThreadedQueue` could pop an empty queue after a spurious wake-up.
- OpenCV sub-array views were read with the wrong row pitch; 4-channel images were read with the wrong stride;
  multi-step save chains could read freed memory.
- Qt conversions dropped the last row when copying and asserted Grayscale8 for every type; Dlib conversions
  ignored the array origin and `toArrayView` didn't compile.
- Display: a crash at exit (bgfx textures destroyed after shutdown), a GUI deadlock when using the Controls panel
  while streaming, ImGui/ImPlot/3D mouse-wheel scrolling cancelling out, percentile normalisation ignored on the
  bgfx path, overlays erased by image updates, wrong colours in the SDL fallback, and on macOS a hang at exit for
  programs that never display anything.
- `MeanVariance` merge/remove omitted the square of the mean difference; `Sums1d2C::operator-=` increased the
  count; an FFT of length 1 hung.
- `Range::mostEmpty()`/`largest()` ignored negative values; `Circle`'s 3-point constructor discarded its fit and
  `Circle::Angle()` was wrong; `intersects(Line2ABC, Range)` used the wrong box edges; `Projection::atInfinity()`
  and `isNearAffine()` were wrong (so `projectedBounds()` returned `largest()` for affine warps); `fitIsometry()`
  applied a scale; `Polygon::contains()` was wrong on rays along edges and `isSelfIntersecting()` reported simple
  concave polygons; `sumOfSqr(scalar)`, `angle(a, b)` for parallel vectors, 3-D `LinePP::ParClosest` and
  `Quaternion::fromAngleAxis` with a non-unit axis were wrong.
- `TriMesh`: flipping, normal normalisation and stream loading had no effect, `operator+` produced garbage indices,
  and copy assignment left faces pointing at the source mesh.
- `PinholeCamera1`: inverse distortion was skipped for barrel distortion and small radii, and the projection
  Jacobian's radial term was wrong.
- Image: `edgeSobel()` used the wrong pixel in its vertical kernel; `SegmentExtrema` overflowed its region map on
  checkerboard-like and 1x1 images; the wide `DrawFrame()` swapped rows and columns (breaking `extendImageFill()`
  and flood-fill padding on non-square images); `warpSubsample()` read past the image edge;
  `warpScaleBilinear()` didn't interpolate rows when the image origin wasn't 0; Warp Clamp/Wrap/Mirror modes left
  out-of-source pixels unwritten (and didn't compile); `SummedAreaTable2C::Sum()` returned the wrong sum and
  `SummedAreaTable::verticalDifference2()` had two signs flipped; segmentation adjacency and boundary lengths
  missed the first column of each row; `ConnectedComponents` asserted on single-row/column images;
  `toPolygon(Boundary)` offset the first vertex twice; the reference DCT was wrong for non-square images and
  non-zero origins.
- FFmpeg writer: a failed packet flush freed packets twice, a failed first frame leaked its encoder and a retry
  added a second audio stream, and `sws_scale` read past unpadded pixel buffers. FFmpeg iterators: a constructor
  that threw left the container's iterator count raised; on macOS every captured frame leaked a buffer reference.
- `BayesianOptimise` with `adaptiveLengthScale` crashed on its second iteration, and adapted length scales
  compounded every iteration.
- `ConfigNode::setValue()` on an empty node recorded the old (void) type.
- OpenGL: `GLWindow` used its window after `glfwTerminate()`; `View3D` rotated about the wrong point, rendered
  without a null check or lock, and wireframe `DTriMesh` drawing used `GL_LINE` (not a primitive).
- `searchMinAbsDifference()` and `searchMinAbsDifferenceCreep()` didn't compile; the first compared the template
  with the whole image rather than each window, and the second discarded its sub-pixel result.
  `matchSumAbsDifference()` accepts any 2-D view as the image.
- Builds against FFmpeg older than 7.1 (`avcodec_get_supported_config()` is used when available).
- Configuring with `RAVL2_ENABLE_DISPLAY_STACK=OFF` failed; fetching bgfx failed with a user-level
  `submodule.recurse=true`; ImGui header warnings broke `-Werror` builds.

### Added
- Display overlays (`Overlays.hh`): points and line segments drawn over a channel's picture or camera view in named
  layers, switched on and off in the Controls panel (with a key of their classes' colours). `overlay2D()` sets a
  fixed layer; `timedOverlay2D()` draws the features of the frame nearest the timeline's time, read on demand on a
  thread of the layer's own (frames kept and read ahead), so long sequences are never all in memory. Positions are
  (row, col) picture pixels and stay on them under zoom and pan; colours per item, per class, or per layer.
- `timedLines()` (`Timed3D.hh`): 3D line segments with a time each, shown near the timeline's time in the 3D view
  and through the camera in camera views; `SetLines3D` takes a time per segment.
- Display timeline: lists of things to look at (`timelineChecks()`, `Timeline.hh`), each item a title, an optional
  note and one or more times or spans, shown in a Checks window below the Controls. Clicking an item goes to its
  first time and again to its next; each time has a button; Previous and Next go through the lists. The item
  picked is highlighted and its times marked on the timeline. Sending a list again under its name replaces it.
- Display tiled layout: pictures and camera views are stacked in a column by their shape (pictures first, then
  camera views, each the same width, so a photo and the view from its camera can be compared by eye), with the
  other windows beside them; with only pictures, a column or a row, whichever shows them larger. The Timeline
  takes the height its rows need (15 % to 42 % of the window) rather than always 42 %.
- Display 3D views: clicking a camera's path (`poseTrack()`) sets the timeline's time to the time there, in
  proportion between poses; hovering says the time. A drag that starts on the path still orbits.
- Display camera views (`CameraView3D.hh`): `cameraView(channel, sceneChannel, track, intrinsics)` shows another
  channel's 3D view as a pose track's camera saw it at the timeline's time, with the camera's own intrinsics
  (OpenCV pixels), in a channel of its own to sit beside the picture. It draws the scene's items without copying
  them, leaving out the track's path and outline and the grid.
- Display 3D views can fit only what's drawn at the timeline's time: a "Fit shown" button (shown when an item has
  a time window) and `FitView3D::shownOnly`, so a mesh or points with times don't start as a speck in the whole.
  While something follows the time, only that and each pose track's camera at the time are fitted, not paths.
  The view's hints and notes ("N of M faces, ...") wrap to its width instead of being cut off, on a dark backing so
  they read over the scene.
- Display textured meshes: a `TexTriMesh<float>` sent to a 3D view (`ioSave("display://map:Name=room", mesh)` or
  `SetMesh3D`) is drawn unlit with its images, with mip levels so a large texture seen from afar doesn't shimmer
  (an 8192 x 6624 image takes about 290 MB and 0.3 s to prepare, on the calling thread). Textures bigger than the
  GPU takes are shown at the first level that fits.
- Display meshes with a time per face (`timedMesh()`, `Timed3D.hh`), textured or not: only the faces seen within a
  window of the timeline's time are drawn (a "+/- time" slider), and the view says how many of how many.
- Display says what it isn't showing. Timeline: a missing value (NaN) breaks the line, is drawn as a grey "missing"
  band and counted in the row's name, and reads "missing"; a gap between spans is a grey "none" band and reads
  "none, 22.2 to 38.2" (it was blank). 3D views: a line under the toolbar names hidden items, says how many points
  are shown near the time of all, and how many were left out when sent (not finite, without a time, or lines
  between positions that aren't there).
- Numbered files read as one stream (`IO/NumberedFiles.hh`): a file name with a `{}` field, such as `pic/{}.jpg`,
  opens pic/0.jpg, pic/1.jpg, ... (or from 1) with `openInputStream`, any type `ioLoad` reads. `StreamInputProxy`
  gains `read(pos)`, to read from any position (a frame of a video or numbered files), and `size()`.
- Display image sequences that follow the timeline (`ImageSequence.hh`): `imageSequence(channel, times, stream)`
  shows the frame of any RavlIO input stream nearest the current time, read on a thread of its own with the next
  frames read ahead; the frames' times count in the timeline's range and steps, and its readout says the frame.
- Display 3D views that follow the timeline (`Timed3D.hh`): a camera's poses against time (`poseTrack()`), drawn
  as its path and its outline at the pose nearest the current time; and points with the time each was seen
  (`timedPoints()`, `SetPointCloud3D::times`), only those within a window of the current time shown (a slider in
  the Controls panel; all by default).
- Display windows tiled into one layout, without title bars: Controls on the left, the Timeline along the bottom,
  the channels in the rest, made again when a window appears. A tick box in the Controls panel turns tiling off (windows
  then stay where they're put) and "Tile now" makes the layout again; the triangle in a window's corner gives back
  its title bar, to pull it out. Images are fitted again when their window changes size, unless zoomed or panned.
  Timeline rows share a left edge, so their cursors line up, and are lower, with their names inside.
- Display timeline (`Timeline.hh`): one current time shared by the display (`setTime()`, `currentTime()`,
  `onTimeChanged()`), and a Timeline window of rows against it: values with limits (outside them drawn orange),
  named spans and events (`timelineValues()`, `timelineSpans()`, `timelineEvents()`). A cursor to drag or click,
  arrow keys stepping one sample, play, zoom, and a readout of each row at the cursor.
- Display 3D views: points bigger than a pixel, the same size on screen at any depth (`SetPointCloud3D::pointSize`,
  1 to 64 pixels; URL `:PointSize=3`; a slider by each point cloud in the Controls panel).
- Display 3D views: items shown and hidden by name (a box by each in the Controls panel; `SetView3D::hide` and
  `show`, URL `:Hide=a,b` and `:Show=`; hidden items aren't fitted), and a choice of which way is up (`UpAxis`: +Y,
  the default, -Y for camera frames, +Z for maps and robots; the panel's Up box, `SetView3D::up`, URL `:Up=+Z`).
- Display 3D views: lines (`SetLines3D.hh`; `ioSave("display://walk:Name=path:Color=#ff0000ff", polyLine3)` draws a
  `PolyLine<float, 3>` as a path, `:Closed=1` closes it; segments for camera outlines); point clouds under names
  (`:Name=`, `:Color=`, several side by side; the default name is still "points"); fits that leave out strays
  (`FitView3D::keep`, `Viewport3DNode::fitKeep` and `bounds(keep)`: the middle fraction of the positions on each
  axis; URL `:Fit=0.98`), or fit a given box (`FitView3D::box`).
- Repeatable and fast numerics (`Numerics.hh`): `setDefaultNumerics()`, and `SparseLM::setNumerics()`. Repeatable,
  the default, is as before (the same bits on every run of a build). Fast factorises a dense reduced system with
  code built for AVX2 and FMA where the processor has them: 2.4 times as fast at 3,588 unknowns (0.99 s to 0.41 s),
  results the same to rounding. `benchmarkCeres --fast`.
- Rotation averaging (`LeastSquares/RotationAveraging.hh`): `averageRotations()` gives one rotation for each view
  from relative turns between pairs of views, some wrong, with each pair's error and the views not connected.
  Robust to 40% random wrong pairs on synthetic graphs; on a real table of 202 views, every view within 0.7
  degrees of the reference.
- `SparseLM::setThreads()`: a dense reduced system (such as bundle adjustment's poses) is formed on several
  threads, with the same bits as on one. The default stays one thread. Separately, the 6 x 6 update of each pair
  of poses is written out, halving the time to form the system: on a bundle adjustment of 202 views and 45,539
  points, 2.6 s an iteration on one thread became 1.4 s, and with 4 threads 0.7 s (the results are unchanged to
  the bit).
- A start from many views (`LeastSquares/ManyViewStart.hh`): `startManyViews()` gives the poses and points of a
  small or distant object, up to scale, from tracks over 4 to 15 or so views with gaps and wrong tracks, with the
  depth-reversed twin's score and whether the two are told apart. Two views can't fix such an object's turn.
- A camera's pose from known 3D points (`LeastSquares/PoseFromPoints.hh`): `poseFromPoints()` with wrong
  matches (P3P in RANSAC, a refit with its covariance and weakness, and a second pose for flat or distant objects,
  with `ambiguous` when it explains nearly as many matches); `solveP3P()` gives every pose of three points. On
  EnkiVision's table problem: every view of 202 within 0.1 degree of the bundle-adjusted poses, faster than
  OpenCV's `solvePnPRansac`.
- CMA-ES (`Optimise/CmaesOptimise.hh`, by name "CmaesOptimise"): for noisy or rough costs with no gradient in 5 to
  a few hundred dimensions, as simulation costs. Within the `Optimise` domain's bounds (samples reflected inside);
  generations evaluated in parallel with the same answer for any number of threads; a noisy mode answering the
  distribution's mean with its cost averaged; restarts with a doubling population (IPOP) for costs with several
  minima; a report of why it stopped. For EnkiKinematics' gait tuning.
- Kalman filters (new module `Estimation`, library `Ravl2Estimation`): `KalmanFilter<StateT, RealT>` on any
  `Manifold` state (vectors, or tuples with quaternions for an error-state filter), fixed size, no allocation,
  float or double; updates in the least-squares conventions with Joseph's form and a chi-square gate
  (`chiSquareGate()`), innovations for data association, re-initialising part of the state, the covariance of a
  part. Constant-velocity and constant-acceleration models (`MotionModels.hh`). For legged robots
  (`ImuModel.hh`, with EnkiKinematics): strapdown IMU prediction (body-to-world attitude, world-frame attitude
  error, gravity a parameter, gaps refused), the direction of gravity, feet relative to the body, a foot
  re-initialised as it lands, body velocity; a walk on the feet is required and a known foot velocity (a ball's
  roll) can be given. See `src/Ravl2/Estimation/ReadMe.md`, with EnkiKinematics' checks on simulated gaits.
- Bounds on unknowns in `SparseLM` (`setBounds()`: lower <= x <= upper on kept blocks of doubles; an element at a
  bound with the cost falling outwards is held for the step, steps stop at bounds; `heldAtBounds()`,
  `isHeldAtBound()`), and Jacobians by numerical differences (`LeastSquares/NumericJacobian.hh`:
  `numericJacobian()`, central or forward, a step per unknown, through the state's `Manifold`, staying inside
  bounds), with `Accumulator::addElements()` to add a residual vector element by element. For fitting models
  known only by simulation, as EnkiKinematics' servos and robots; `examples/exFitServo.cc`.
- Display draws 3D: `ioSave("display://name:Name=surface:Color=#RRGGBBAA", mesh)` with a `TriMesh<float>` shows it
  lit, with depth, under the orbit camera (drag to orbit; right, middle or Shift drag to pan, for trackpads; scroll to zoom by a tenth), beside
  other items by name; `PointSet<float, 3>` points are drawn too, a pixel each (they were only stored). An image
  sent to a channel showing 3D replaces the view; a 2D overlay sent to one is dropped with a warning. The first item fits the
  camera and sizes the grid to it (the Fit button again); vertex normals are computed for meshes without them,
  and both sides of each face are lit. The shaders are compiled into the library for OpenGL, OpenGL ES, Vulkan
  and Metal (no files to find at run time); on Direct3D only the grid shows. The view is Y up (the grid is the
  x-z plane), so scenes in camera coordinates (y down) show upside down. `examples/exVolumeView` shows a
  volume's surface beside its slices.
- Display shows volumes a slice at a time: `ioSave("display://name:Axis=2:Slice=10", volume)` with an
  `Array<float, 3>` or `VoxelVolume<float>` (copied when sent). The Controls panel picks the axis and slice; the
  rows and columns are the other two axes in order, in the volume's own indices, and hovering gives the voxel's
  (i, j, k) and value. Every slice is shown with the whole volume's finite range unless the channel's normalization
  is set, so slices compare. NaN (unobserved) pixels are drawn magenta in every float image, not black, and
  infinities at the ends of the range (+inf white; both were black). A volume of
  the same size sent again keeps the slice. `examples/exVolumeView` shows a volume file or a test sphere.
- `Ravl2/Threads.hh`: `setDefaultThreads()`, a process-wide thread count for Ravl2's loops whose count is 0 (depth
  fusion and view counts; 1 keeps them on the calling thread), for applications that budget threads at
  start-up. The optimisers' `maxThreads` are separate (0 is single-threaded there). CPU quotas (a container's
  `--cpus`) aren't counted: set the count there. `availableCpus()` counts the CPUs the calling thread may use (its affinity on Linux), which is now the
  default there, and the limit `RandomSearchOptimise`, `ParticleSwarmOptimise` and `BayesianOptimise` put on
  their `maxThreads` (`RandomSearchOptimise` and `ParticleSwarmOptimise` in place of `hardware_concurrency()`;
  `BayesianOptimise` had none).
- Depth fusion and view counts share each view's voxels between threads: `DepthFusionOptions::mThreads` (default
  0, `defaultThreads()`), `ViewCounts::addMask(..., threads)`, `doVolume fuse/count --threads`. 17 million voxels: 82 ms
  a view on one thread, 7 ms on all of 32. The result is the same, byte for byte, on any number; volumes under
  about two million voxels stay on the calling thread, and a thread that can't be started leaves its share to
  the calling thread.
- `SparseLM`'s report gives `weakestPivot` when the kept system is factorised sparsely (it was NaN; still NaN
  with CHOLMOD), and the new `SolveReport::weakestEliminatedPivot` for eliminated blocks, with
  `SparseLM::weakestEliminatedBlock()` naming the block: for a point, the smallest eigenvalue of its undamped 3x3
  over the largest, about a quarter of the square of its parallax whichever way it is seen (a block that couldn't
  be factorised counts as 0; `computeCovariance()` leaves it as the solve left it). `weaklyConstrained()` does
  not count it.
- `SparseLM::covariance(a, b)` between any two blocks, eliminated ones included (a point and a pose that sees it,
  two points, two mesh heights); before, both had to be kept.
- `startTwoViews()` (`LeastSquares/TwoViewStart.hh`): the motion between two views of calibrated cameras and the
  first points, for starting a reconstruction from video. Fits both an essential matrix and a homography, and
  takes the homography for scenes that are nearly a plane (ORB-SLAM's score and rule). A homography's motions
  come from `decomposeHomography()` (Faugeras); when two explain the views about equally well the result says
  so and gives the other (motions within 3 degrees of turn and 10 of translation and normal count as one, so a
  camera moving straight at a plane isn't ambiguous with itself). Each plane normal points away from the first
  camera (n . X > 0 on the plane). If no motion of the homography puts the points in front, the essential matrix
  is used. A camera that only turned gives `TooLittleParallax`. Each camera's pose is ignored: rays are taken in
  its own frame. On a box face filling the picture from 10 cm away, the homography's translation
  direction is within 1.4 degrees where the essential matrix's is 30 degrees out.
- `Similarity3` (`Geometry/Similarity3.hh`): x → s R x + t, with composition, inverse, `fitSimilarity()`
  (Umeyama; refuses points on a line) and `poseInFrame()` (a camera's pose after its world is moved). Usable as a
  `SparseLM` unknown (rotation, translation, log scale). Residuals: `similarityPointResidual()` and
  `similarityPoseResidual()` join reconstructions made at their own scale; `distanceResidual()` and
  `centreDistanceResidual()` fix or hold the scale of one made from pictures alone. `rotationLogJacobian()` is
  now public (`Residuals.hh`).
- `triangulate()` (`3D/Triangulate.hh`): a point from its rays in two or more views, from world rays, from
  world-to-camera poses and rays in each camera (as `EssentialMatrix::pose()` gives), or from pixels in
  calibrated cameras (refined to the least pixel error through each camera's own projection, distortion
  included). It reports the parallax (the widest angle between rays), the rms error, and whether the point is in
  front of every view.
- `VoxelRayIter` (`3D/VoxelRayIter.hh`): the voxels a ray or segment passes through, in order, each with where
  the ray enters and leaves it. Exact (Amanatides and Woo; through an edge or corner it steps diagonally), where
  RAVL's `VoxelRayIterC` took equal steps and missed voxels the ray clipped.
- `voxeliseMesh()` (`3D/VoxeliseMesh.hh`): which voxels are inside a closed mesh, by counting crossings along
  lines on the three axes and a vote of two of three (RAVL's `VoxeliseMeshC`, which repairs small holes). A line
  exactly through a shared edge or vertex crosses one face, so meshes whose vertices sit on voxel centres come
  out right.
- `SparseLM::marginalise()`: removes blocks (a pose leaving a sliding window, and the points only it saw) and
  keeps what their terms said about the blocks that stay as a prior, added to every later solve. Priors on blocks
  that leave are folded together; `removeBlock()` of a block a prior is on marginalises it out. `priorCount()`,
  `clearPriors()`. `Manifold` specialisations gain `local(from, to)`, the step from one state to another (the
  inverse of `retract()`), for every type in `Manifold.hh`, the essential matrix and camera intrinsics.
- `PinholeCamera2` as an unknown for calibration (`LeastSquares/CameraIntrinsics.hh`): fx, fy, cx, cy and its k3,
  k5 scaled to the normalised image plane (k3 (fx sx)^2, k5 (fx sx)^4, about 0.1 rather than 1e-7 and 1e-13), so
  their steps and Jacobian columns are of a size with the others; the pixel sizes are held. A constructor
  `PinholeCamera2(PinholeCamera0, sizex, sizey, k3, k5)`.
- `Video::ReadAheadIterator` (`Video/ReadAheadIterator.hh`): reads any stream iterator ahead on a background
  thread, so the next frames are decoded and converted while the caller works; seeks, `previous()` and `reset()`
  go through it. RavlIO load hint `"readAhead": n` (off by default). 4K HEVC with 15 ms of work a frame: 20.9 ->
  15.2 ms a frame. `StreamIterator::setStreamIndex()` (protected) for iterators over several streams.
- The five-point essential matrix (`fitEssentialFivePoint()` in `LeastSquares/EssentialMatrix.hh`, Stewénius,
  Engels and Nistér's method): up to ten matrices that fit five pairs of rays exactly, for points on a plane too;
  and `essentialFromMatrix()`, the pose of a 3 x 3 matrix that puts the points in front of both cameras.
- `ransac()` takes a fit that returns several models per sample (`RansacCandidates<ModelT, N>`), as minimal
  solvers do; each is scored.
- Drawing a triangle mesh into a camera's view (`3D/Rasterise.hh`): `rasterise()` gives, per pixel, the nearest
  face, its camera z and the pixel centre's barycentric coordinates, exact for the ray through the centre, Ravl2
  (row, col). Coverage in fixed point with a fill rule (a closed mesh has no gaps or pixels drawn twice), back faces
  culled or not, faces clipped to the near plane; the output covers only the region drawn, in a `MeshRender` whose
  buffers are reused. Each vertex is moved to the camera and tested against the clip planes once, not once per face
  (byte for byte the same result; 15-20% faster on 12,000 to 28,000 faces, one core), and
  `RasteriseOptions::barycentrics = false` leaves them out for callers that need only faces and depths (about 35%
  faster with both). A `nearZ` of 0 or less throws.
- `examples/benchmarkOpenCV`: Ravl2's undistortion and signed distance transform against OpenCV's on one core,
  with their agreement; results for x86-64 and ARM in `src/Ravl2/Image/ReadMe.md`.
- Resampling through a map, and undistorting images (`Image/Remap.hh`): `remap()` samples a source at each
  output pixel's map point, Ravl2 (row, col) (bilinear, or nearest for depth, a given value outside, as OpenCV's
  `BORDER_CONSTANT`); `RemapTable` prepares a map once for live video; `undistortMap()` gives the map that removes a
  camera's lens distortion keeping its intrinsics, identical to OpenCV's `initUndistortRectifyMap` (no rotation,
  same K, `CV_32FC1`) for a `PinholeCamera4`. One-byte channels (bilinear) and pixels of 1 to 8 bytes (nearest)
  take about as long as `cv::remap` on one core, with the same bytes on every instruction set.
- Distance transforms of images and masks (`Image/DistanceTransform.hh`): exact Euclidean squared, plain and signed
  distances (negative inside, zero on the edge between pixels by default, as `signedDistance` of voxel grids), over
  the image's own range (a clipped view keeps its coordinates), with a predicate or a mask, and into a given array
  with a reusable workspace. They match `cv::distanceTransform`'s exact transform. `SignedDistanceT` and the
  one-dimensional transform moved to `Ravl2/DistanceTransform.hh`, shared with voxel grids (`VoxelGrid.hh`
  includes it, so code using them is unchanged).
- `examples/benchmarkCeres`: `SparseLM` against Ceres on the same synthetic bundle adjustments (built where Ceres
  is installed); its results are in `LeastSquares/ReadMe.md`.
- Edges in colour images: `gaussianGradient` and `detectEdges` take RGB and BGR images (8-bit with or without
  alpha, 16-bit, float), giving the colour change in its steepest direction (Di Zenzo), so edges between colours
  of equal brightness are found; a grey image stored as colour gives its grey gradient. The sign follows the
  change in brightness, falling back to red, green, then blue where colours are about equally bright.
  `ImageGradient` keeps each channel's gradient, and `searchAlongNormal` with `EdgePolarity::Unsigned` measures
  the whole colour change across the line (EnkiVision's outline measure), or the size of a grey one.
- `Array(range, uninitialised)` (1-D and N-D): a new array whose numbers are left uninitialised, for code that
  writes every element; saves the pass that zeroes it. Used by morphology, convolution, Gaussian blur and gradients,
  Sobel, the structure tensor, `warpScale`, image pyramids, `extendImage*` and planar YCbCr to RGB.
- Morphology (`Image/Morphology.hh`): `dilate`, `erode`, `open` and `close` of images and masks (uint8, uint16,
  int16, int32, float, double) by any flat structuring element: `StructuringElement::rectangle`, `ellipse` and
  `cross` with OpenCV's shapes and anchors (so results match `cv::morphologyEx`), `disc`, or `fromMask`. Pixels
  outside the image are left out, as OpenCV's defaults; `iterations` repeats, as OpenCV's does. Checked pixel for
  pixel against `cv::morphologyEx`. Variants write into a given array (reused when its range fits, which may be a
  view into a larger one, or the input itself) and take a `MorphologyWorkspace`, so a real-time loop allocates
  nothing once warm. Rectangle sets (`IndexRangeSet<2>`) dilate, erode, open and close by
  rectangles exactly.
- Calibration charts from regions already found (`Image/ChartDetector.hh`): `detectChart()` takes a chart as data
  (squares, their polarity and hole counts, `ChartModel::grid()`), the caller's regions (MSER outlines, with hole
  counts from `SegmentExtremaER` to code the chart) and the image's gradient. It matches regions to squares,
  reports when the chart's identity is ambiguous (a plain grid's half turn, a part of a repeating chart) instead of
  picking one, refines each square from its edges (`refineSquares()`, also usable on its own, chessboards
  included) and drops squares that disagree with a lens model of the rest (a homography and radial distortion), so
  a partly hidden chart gives the corners it has. Corners come with ids and a standard deviation; on rendered
  charts 0.03 pixel RMS at noise 2 (gradient sigma 1.5), the standard deviations right to within 15%, with 4%
  barrel distortion. The lens model fits how much thinner the squares are than the chart's (`ChartMatch::inset`:
  print, and blur in video, thin black squares; `chartPosition()` gives the chart point each corner found is), and
  drops only squares off by 4 times the median as well as `consistency`, so a real view keeps its squares. Tried on
  a phone's video of a ChArUco board (its black squares as the chart). `fitHomography()`: the normalised DLT.
- Straight lines by the Progressive Probabilistic Hough Transform (`Image/PPHT.hh`, after Matas, Galambos and
  Kittler, 2000): `houghSegments()` on `detectEdges()` chains or edgels. Edgels vote only near their gradient's
  direction, a line is accepted when its count is unlikely from random votes, and segments are fitted to the
  edgels' sub-pixel positions. Unlike `fitSegments()`, lines run across gaps, junctions and occlusions. On
  rendered rectangles under scattered occluders: 86-88% of the sides' length found, every segment on a side, ends
  0.07 pixel from the true line (OpenCV `HoughLinesP` on Canny: 88-91%, 10-17% of segments off the sides,
  0.4 pixel). `examples/exPPHT` draws the lines and, with `--opencv`, OpenCV's.
- Edges with sub-pixel positions (`Image/EdgeDetector.hh`): `gaussianGradient()`; `detectEdges()` (Canny with
  Devernay's sub-pixel step: on clean sharp steps, edgels spread 0.015 pixel about the edge at sigma 1, 0.004 at
  sigma 2);
  `fitSegments()`, straight segments of a chain with their normal and offset; `searchAlongNormal()`, every edge
  crossing a line along a normal, with its signed strength and an uncertainty from the image's noise, for measuring
  an outline against an image.
- RealSense: each frame's metadata in `FrameSet` (`colorMetadata`, `depthMetadata`, `infraredMetadata`: every value
  librealsense reports, such as `actual_exposure` and `gain_level`, by its snake case name; read before alignment;
  `Options::readMetadata`), and `Camera::activeProfiles()`, the streams as the camera is streaming them.
- Signed distance volumes and model building (`3D/VoxelGrid.hh`, `3D/DepthFusion.hh`, `3D/MarchingCubes.hh`):
  - `VoxelFrame` (a grid's origin and voxel size) and `VoxelVolume<T>` (a grid with its frame). Functions on a bare
    `Array` work in voxels; on a `VoxelVolume`, in world units.
  - Exact Euclidean distance transforms (`squaredDistanceToSet`, `signedDistance`: positive outside, measured to the
    voxels' surface, or between centres as scipy's `distance_transform_edt`); `dilate`, `erode`, `close`,
    `fillHoles`, `gaussianFilter` (as scipy's) and `boundByPlane`.
  - `TsdfVolume` fuses depth maps (16 bit or float) into a truncated signed distance with weights and view counts
    (constant, view angle or depth noise weighting; a depth offset; NaN where no view reached), and carries on from
    a saved state.
  - `ViewCounts`: per voxel, the mask views it was in the image of, in the silhouette of, and the depth views that
    saw past it; `hull()` gives the visual hull, tolerating views that didn't see a voxel.
  - `markPoints` rasterises points as cubes (every voxel whose centre a point's cube holds, without gaps or ties);
    `fillCavities` fills the bubbles inside a distance; `largestComponents` keeps a mesh's largest pieces.
  - `marchingCubes` to a closed, outward `TriMesh` (ambiguous cells resolved consistently, no cracks; NaN cells
    skipped; a step for coarser meshes). `projectVoxels`: the one voxel-to-pixel projection they all use.
  - Volumes save as numpy `.npy` with a `.json` frame beside them (`saveVoxels`, `loadVoxels`,
    `loadVoxelsAsFloat`, `readNpy`). `TriMesh::volume()`.
  - Matches scipy and EnkiVision's Python fusion; 27 M voxels × 64 views of 848×480 fuse in 8 s on one thread.
- `doVolume`: the steps above as subcommands (`fuse`, `count`, `hull`, `occupancy`, `threshold`, `distance`,
  `select`, `combine`, `plane`, `smooth`, `mesh`, `slice`, `stats`) on `.npy` volumes, lengths in metres, for
  trying variants without code. Its views file takes K and R as nested rows or 9 numbers in row order (BOP's), and
  refuses a K that isn't a pinhole matrix in row order or an R that isn't a rotation.
- Mesh files (`3D/MeshIO.hh`): `readObj`/`writeObj` (Wavefront OBJ with MTL materials: textures, colours) and
  `readPly`/`writePly` (ASCII, binary little and big endian; BOP's and MeshLab's texture layouts), registered with
  RavlIO, so `ioLoad`/`ioSave` read and write `TriMesh<float>` and `TexTriMesh<float>` as `.obj` and `.ply`
  (`"plyFormat": "ascii"` writes ASCII PLY). Loading a `TexTriMesh` loads its texture images. Static builds call
  `initMeshIO()`. Reads all 136 HOPE and HANDAL BOP models.
- **Non-linear least squares** (`src/Ravl2/LeastSquares`, library `Ravl2LeastSquares`): a Levenberg-Marquardt
  solver for small problems of fixed size, for use in real time. `solveLM()` takes a function that adds each
  residual and Jacobian; unknowns are any type with a `Manifold` (`Isometry3`, `Quaternion`, vectors,
  `UnitVector`, tuples of them); robust kernels (Huber, pseudo-Huber, Cauchy, Tukey, bi-Gaussian) per group of
  terms; measurement noise per term; covariance and conditioning of the result. It allocates nothing and gives
  the same bits on every run. With it: residual functions with Jacobians (`Residuals.hh`), `checkJacobian()`,
  a seeded `ransac()`, `refinePose()` and `fitRobust()` for a homography among wrong matches. See
  `src/Ravl2/LeastSquares/ReadMe.md`.
- **`SparseLM`** (`LeastSquares/SparseLM.hh`): Levenberg-Marquardt for large sparse problems such as bundle
  adjustment. Unknowns are blocks of the caller's objects; points are eliminated by Schur complement; the reduced
  system is factorised densely or sparsely by its size and fill. On a par with Ceres in speed (figures in
  `LeastSquares/ReadMe.md`).
- `SparseLM`: `Eliminate::Sparse`, for many small blocks linked sparsely to each other and densely to the rest
  (the offsets of a mesh's vertices beside the poses that see them). They are eliminated by a sparse
  factorisation, leaving a small dense system. `SparseLMTimings::interior` is the time it takes.
- Examples `exFitPose` (`solveLM`: robust pose fit, several unknowns, an unknown of your own type) and
  `exBundleAdjust` (`SparseLM`).
- `SparseLM::computeCovariance()` and `covariance()`: the marginal covariance of kept blocks (poses, biases)
  after a solve, and between two of them.
- `DampingScale::MeanDiagonal` for `solveLM` and `SparseLM`: every direction damped alike, by the mean of the
  normal matrix's diagonal. For problems where the data may leave some directions open.
- `LeastSquares/FundamentalMatrix.hh`: `FundamentalMatrix` (rank 2 by construction, with a `Manifold`),
  `fitFundamental()` (normalised eight-point), `fitRobust()` for it (RANSAC, then the Sampson distances refined)
  and `sampsonResidual()`.
- `LeastSquares/EssentialMatrix.hh`: `EssentialMatrix` (the rotation and direction of translation between two
  calibrated views, with a `Manifold`), `fitEssential()`, and `fitRobust()` for it from rays or from the image
  points of two cameras.
- Examples `exRobustFit`, `exTwoView`, `exCalibrate` and `exMeshOffsets`.
- `LeastSquares/CameraIntrinsics.hh`: the pinhole cameras (`PinholeCamera0`, `1`, `3`, `4`, `Fisheye`) as
  unknowns of a fit, `intrinsics()`, and a `reprojectionResidual()` with the Jacobian with respect to the camera,
  for calibration.
- `SparseLM`: blocks of run-time size (`addBlock(Eigen::VectorXd &)`); `removeBlock()`, which keeps the other
  handles, for sliding windows; `covariance()` of eliminated blocks (points, mesh offsets).
- `SolveReport::diagonalRatio`, `weakestPivot` and `weaklyConstrained()`: cheap estimates, always filled, of
  whether the terms leave some direction of the unknowns open; `toString()` of a report says so. (The exact
  figure and the direction are still `LMOptions::reportConditioning`.)
- `SparseLM`: `addWithSigmas()` and `addWithInformation()` in its accumulator, for terms whose elements have
  different noise or are correlated (the information matrix may be singular).
- `LeastSquares/Residuals.hh`: `relativePoseResidual()` between two unknown poses (motion priors, loop closure,
  rigs, turntables), `poseAdjoint()` for a pose that is a product of unknowns, and forms of
  `pointToPlaneResidual()` and `pointToPointResidual()` with the Jacobian for the model point; point-to-plane
  also for a bias of the reading (a depth camera that reads long).
- `Image/BilinearInterpolation.hh`: `interpolateBilinearGradient()` and the checked `sampleBilinear()`, which
  return the value with its gradient (d/drow, d/dcol) for photometric and outline terms of a fit.
- CMake option `RAVL2_WITH_CHOLMOD` (off by default): use CHOLMOD from SuiteSparse for `SparseLM`'s sparse
  factorisation. Its supernodal module is GPL; see `LeastSquares/ReadMe.md`.
- `Quaternion::fromRotationVector()` and `rotationVector()`: the exponential and log maps of rotations.

- Exact frame numbers for video files: `FfmpegMediaContainer::FileOptions::frameIndex` (load hint
  `"frameIndex": true`) indexes every frame's time in the background as the file opens (reading it once, without
  decoding). With it, `seekToIndex(n)` (and RavlIO stream positions) go to exactly frame n whatever the frame rate
  or gaps, and `positionIndex()` is the current frame's number. `FfmpegMediaContainer::frameTimes()` gives the times.
- `FfmpegMediaWriter` option `encoderOptions`: FFmpeg options for the video encoder, e.g.
  `{"bf": 3, "x264-params": "open-gop=1"}`.
- `SegmentExtrema`, `SegmentExtremaLinear` and `SegmentExtremaER::applyRegions(image)`: each region `apply()` gives, with the
  measurements made in finding it (`SegmentExtremaCore::ExtremalRegion`: threshold, margin, area, perimeter, Euler number (ER only),
  the grey levels it starts and merges at, touching the edge), which `apply()` drops.
- `SummedAreaTable::build(image)` builds the table in its own memory when it covers the same range and isn't
  shared with another Array (otherwise it takes new memory, so a table still held elsewhere is never overwritten).
  Keeping a table and rebuilding it each frame avoids the page faults of new memory (about 900 for a 720p
  `uint32_t` table).
- **Patch correlation without warping** (`Image/PatchCorrelation.hh`): `warpCorrelationSums(patch, image,
  transform)` gives the sums of a normalised cross-correlation (`CorrelationSums`, with `zncc()`) between a uint8
  patch and a uint8 image sampled bilinearly under a `Projection<float,2>` or `Affine<float,2>`, without making the
  warped patch. The patch is laid out once (`CorrelationPatch`) and pixels are worked on 4 at a time (NEON, SSE,
  AVX). Its ZNCC is within 1e-4 of sampling in double (`warp<WarpWrapMode::Leave>` with a summing operation is
  within ~1.5e-4, as it steps positions in float), and a patch partly
  outside the image sums the pixels inside (as `warp()` with `Leave`; `n` counts them) on a masked path with the
  same arithmetic, so sums change smoothly across the edge; `std::nullopt` only when no pixel is inside. On a Ryzen 7950X with
  `-march=native`, a 19×19 patch under a homography takes about half the cycles of the warp and lambda; with SSE2
  only, about three quarters.
- **Live network streams:** `rtsp://`, `rtsps://`, `srt://`, `udp://`, `rtp://`, `rtmp://` and `rtmps://` URLs open
  through RavlIO as live sources (`NetworkStreamReader`, `FfmpegMediaContainer::openNetworkStream()`), with options
  after `#`: `latest`, `timeout`, `opentimeout`, `reconnect`, `transport`, `listen`. No seeking or end; a drop is
  reconnected (logged) for up to `reconnect` seconds, with ids and times continuing. See "Network streams" in
  `CaptureDevices.md`.
- `Frame::arrivalTime()` and `TimedImage::arrival`: when a network stream's frame arrived (system clock). Frames'
  producers can set them, and restamp id and time, with `setArrivalTime()` and `setTiming()`.
- `FfmpegMediaWriter` option `format` (an FFmpeg muxer name), for writing to network URLs.
- `LatestFrameReader(source, cancel)`: a cancel function, called on destruction to end a blocked read.
- Native macOS camera capture (`AVFoundationCapture`), used by `camera://` on macOS: the camera's own 4:2:0
  frames, any rate inside its ranges (the camera really runs at 15 fps, so it can expose longer), camera and mode
  listing with rate ranges (`listCaptureDevices()`, `listCaptureModes()`, `CaptureMode::frameRateRanges`).
  `RAVL2_MACOS_CAPTURE=ffmpeg` keeps FFmpeg's input. Readers wanting RGB get it from the camera's BGRA
  (converted by macOS); others get its 4:2:0 in the matrix the camera tags (`format=nv12`/`bgra` choose).
  **Breaking** (small): `CaptureMode` has a new member, so brace-initialised `CaptureMode`s need `{}` added.
- `packed422ToRgb()` (`PixelPlane.hh`): packed 4:2:2 (YUYV, UYVY bytes) to packed RGB in any YCbCr family, a row at
  a time with colour interpolated from where the family (or the caller) puts it: about 1.4 ms for 1280x720.
  Raw YUYV and UYVY cameras read as RGB (or BGR, RGBA, BGRA) are converted with it straight from the camera's
  buffer, in its own range and matrix (BT.601 untagged): 1.4 ms a 720p frame where it was about 4.1 ms (swscale's
  range pass, a copy, then a per-pixel conversion). Files read as RGB (`FileOptions::deliverRgb`) use it too.
- MJPEG cameras read as RGB are decoded straight to RGB with libjpeg-turbo (`decodeJpegToRgb()`), when built with
  libjpeg: about 2.5x less CPU than FFmpeg's decoder and the 4:2:2 conversion, with the same results within a few
  levels. `DeviceParameters::preferRgb` asks for it; camera:// sets it from the type read.
- `roundSmall()` (`Math.hh`): rounding as `std::lrint` does, inline, for values under 2^23 (float). `intRound()` and
  pixel conversions to integer types use it instead of a library call per value, with the same results: RGB8 to grey
  is 2.5 times as fast (720p: 2.04 to 0.80 ms; every colour checked against the old formula).
- `DebugDisplay::windowClosed()`: true once the user has closed the display window. Closing it doesn't end the
  program, which had no way to find out; a live program can now check it each frame and finish normally. After the
  close, display commands (`ioSave("display://...")`) are dropped instead of filling the queue.
- SegmentExtrema options to report fewer near-twin sizes of a region (off by default): `setMinAreaRatio()` (how far
  apart in area a region's thresholds must be; 1.15 as before) and `setStableLevelsOnly()` (only levels where the
  margin is a local maximum). See `Image/Segmentation/SegmentExtrema.md`.
- `OptimiseBobyqa` can have a scale for each variable (`variableScale`, also in its configuration), for variables in
  different units such as metres and radians. Without one it works as before.
- `warp` works in `double` (`warp<mode, double>(...)` with `double` transforms), which didn't compile.
- `Configuration::getNumericVector` reads lists of any length (`size` of `std::numeric_limits<size_t>::max()`).
- `floorAndFraction()` (`Math.hh`): a faster `std::floor` for inner loops. Warps with bilinear interpolation are up to
  twice as fast on x86-64 builds without SSE4.1 (the default), with the same results.
- `QuadProjection` (`Geometry/QuadProjection.hh`): the projection from one quad onto each of many others, faster than
  `fit()` as the fixed quad's part is worked out once.
- RealSense sensor options (exposure, gain, laser power, presets, temperatures, ...) and identity as attributes:
  `RealSense::Camera::attributes()`, `Options::settings`, and `openDeviceAttributes()` without streaming
  (`Ravl2/RealSense/SensorAttributes.hh`). On a D4xx they include the advanced mode parameters that presets change
  (`advanced_mode`), so stored settings can undo a preset. `cameraControls --realsense` lists and sets them.
- **Attributes** (`IO/Attributes.hh`), the Ravl2 counterpart of RAVL's `AttributeCtrl`: named, live settings and
  metadata of a stream or device, as json values described by JSON Schema. `StreamInputBase`/`StreamOutputBase`
  and their proxies have `attributes()` (null when there are none); `AttributeSet` builds them or holds settings
  on its own. See "Attributes" in `src/Ravl2/IO/ReadMe.md`.
- **Camera controls** on Linux: a V4L2 camera's controls (focus, exposure, gain, white balance, ...) under their
  v4l2-ctl names, settable in the `camera://` URL or on the open stream, with identity and capture mode
  (`Video/V4L2Controls.hh`; "Device controls" in `CaptureDevices.md`). `examples/cameraControls` lists and sets
  them without streaming.
- The video writer stores metadata: file tags (`metadata`), stream tags (`videoMetadata`, `audioMetadata`),
  Matroska attachments (`attachments`, e.g. a recording's sidecar JSON) and muxer options (`muxerOptions`); MP4 gets
  `movflags=use_metadata_tags` so custom tags survive. `FfmpegMediaContainer::attachments()` reads attachments back,
  and `metadata(key)` ignores the key's case (Matroska upper-cases tag names).
- RealSense: cameras open by either serial (librealsense's, or the ASIC/USB one `camera://serial=` uses);
  `DeviceInfo` has `asicSerial` and `physicalPort`. `convertCamera()` fits "Inverse Brown Conrady" intrinsics
  (D455 colour) with a `PinholeCamera4`, reporting the fit error, so `toCamera()` gives a camera for them.
  `FrameSet` has each stream's frame number, capture time and whether its frame is a repeat; `Options::colorAutoExposurePriority`, and `Options::infraredRight = false` streams the left infrared imager
  only.
- Lossless grey video: `FfmpegMediaWriter::writeVideo(Array<uint16_t, 2>)` (depth) and `(Array<uint8_t, 2>)` (IR),
  written with FFV1 as gray16le / gray by default (in .mkv/.nut/.avi), also through `openOutputStream`. 16-bit grey
  reads back as `Array<uint16_t, 2>`, exactly. A `timeOrigin` writer option sets the time zero, so separate files
  (colour and depth) keep matching timestamps.
- `previous()` on FFmpeg stream iterators (it returned NotImplemented): steps back one frame by decoding forward from
  the keyframe before it; from past the end it goes to the last frame. `getFrameById` searches backwards too.
- RavlIO reads audio: `openInputStream<Video::AudioChunk<float>>(file)` (or `int16_t`, ...) gives the first audio
  stream's chunks, converting sample types. `openInputStream<std::shared_ptr<Video::Frame>>(file)` gives every
  video and audio stream's frames in time order. Audio-only files (wav, mp3, m4a, aac, flac, ogg, opus) open.
- `AudioChunk` has `sampleRate()` and `startTime()`, set when decoding.
- `DebugDisplay::requestScreenshot(path)` saves the display window as a PPM; `RAVL2_DISPLAY_SCREENSHOT=path`
  saves one about 2 s after the display starts.
- `initOptimise()` (`Optimise/Optimise.hh`) makes every optimiser and sample generator available by name in
  static builds, where only referenced files are linked and each registers itself. It existed but wasn't declared
  and covered only Powell and Bobyqa, so a static program creating optimisers from a config file found none.
- YCbCr families (`YCbCrFamily`: `BT601`, `BT709`, `BT601Limited`, `BT709Limited`), with pixel types
  (`PixelYCbCr<C, family>`, e.g. `PixelYCbCr709L_8`) and planar images (`YCbCr420Image<C, family>`, 422, 444) that
  convert to and from RGB and each other with their own matrix and range. `YUV420Image<C>` and the other YUV types
  are the `BT601` (full range) family.
- `leastSquaresQR` and `leastSquaresFixedRank` (`Math/LeastSquares.hh`), returning `std::nullopt` for rank
  deficient systems.
- `fitEllipse(Conic2&, points)`: Halir and Flusser's direct ellipse fit, which always gives an ellipse.
- `Circle(points)` fits a circle (it asserted "not implemented").
- `Plane3ABCD::projection(Line3PV)`: the orthogonal projection of a line onto a plane. `PinholeCamera1` can be
  constructed from a `PinholeCamera0` and `k1`, like `PinholeCamera3` and `PinholeCamera4`.
- The FFT accepts any length: sizes with a prime factor above 2053 used to throw. The forward transform's 1/n
  scaling is documented.
- `Ravl2RealSense` (optional, built when librealsense2 is found, including ROS installs under `/opt/ros/*`, or
  with `-Drealsense2_DIR=...`; `RAVL2_WITH_REALSENSE`): `RealSense::Camera` streams
  synchronised colour, depth (with the device's depth scale) and infrared from a D4xx or a `.bag` recording,
  optionally with depth aligned to colour; `colorIntrinsics()`/`depthIntrinsics()` and `toCamera()` give the
  factory calibration as `PinholeCamera4`, `depthToColor()` the extrinsics; `RealSense::listDevices()`.
- Native V4L2 reading of raw formats FFmpeg doesn't decode (`Video::V4L2RawCapture`): `camera://...?format=z16`
  (RealSense depth, as `Array<uint16_t, 2>`; implied by `role=depth`) and `format=y8i` (left infrared image).
  Discovery gives depth nodes a URL. `LatestFrameReader` accepts any frame source.
- `listMediaDevices()`: physical devices with their parts grouped (colour, depth, infrared and metadata nodes, and
  audio inputs on the same USB device), each openable part with its URL; depth cameras such as the RealSense
  D455 are recognised from their formats. Selector `role=video|depth|infrared` picks one node of a multi-stream
  camera; `name=` also matches the full USB product name (V4L2 truncates names to 31 characters).
- Capture URL option `timeout=` (seconds, default 5): opening, or a read, with no frame in that time fails
  instead of waiting; after one timeout, later reads fail at once.
- Discovery names devices with placeholder serials (`SN0001`, `123456789`, ...) by USB ids and port, and asks for
  `format=gray` on infrared nodes that also offer other formats.
- Capture device identity (`Video/CaptureDevice.hh`): `listCaptureDevices()`, `captureDeviceIdentity(path)` and
  `captureIdentityForUrl(url)` give each camera's name, USB vendor/product, serial, USB port and `/dev/v4l`
  aliases from V4L2 and sysfs, without streaming. URLs can choose a camera by identity, e.g.
  `camera://serial=7FA2D1D5?size=1280x720` or `camera://usb=048e:0880,port=1-3`, failing with a list of the
  attached cameras unless exactly one matches. Opened devices carry their identity as `capture.*` metadata.
- `Video::TimedImage<ImageT>`: read video or cameras through RavlIO with each frame's timestamp and id,
  `openInputStream<Video::TimedImage<Array<PixelRGB8, 2>>>(url)`. Common image types are registered;
  `Video::registerTimedImageType<ImageT>()` adds others.
- Load hint `"hwDecode": "none"` (or `FfmpegMediaContainer::openFile(path, {.hardwareDecode = false})`) turns off
  NVDEC hardware decoding; the default (`"auto"`) still tries it for H.264 and HEVC.
- `PinholeCameraFisheye`: OpenCV's fisheye (Kannala-Brandt) model, D = (k1, k2, k3, k4) as `cv::fisheye::calibrate`
  gives them, for GoPro-type lenses. Matches `cv::fisheye::projectPoints`/`undistortPoints`; handles rays more
  than 90 degrees from the axis up to `maxTheta()`, where the polynomial stops increasing. Skew isn't supported
  (calibrate with `cv::fisheye::CALIB_FIX_SKEW`). Float and double.
- `VectorDocument` (`Geometry/VectorDocument.hh`): a page of vector graphics in millimetres (rectangles, lines,
  polylines, filled polygons, Helvetica text, and two-level images as merged rectangles), written as PDF 1.4 or
  SVG with `ioSave("board.pdf", doc)`; prints at the stated size. For calibration targets and test charts.
- PNG save option `dpi` (or `pixelsPerMetre`) records the resolution in a `pHYs` chunk.
- OpenCV `toCvMat()` of `PixelRGB8`/`PixelRGBA8` arrays and views, and `toArray<PixelRGB8, 2>()` /
  `toArray<PixelRGBA8, 2>()`, swapping to and from OpenCV's BGR(A) (these copy). Grey `cv::Mat`s convert to RGB.
- `PinholeCamera4`: OpenCV's standard distortion model (k1, k2, p1, p2, k3, in OpenCV's order and meaning), so
  `cv::calibrateCamera` results can be used directly; matches `cv::projectPoints`/`cv::undistortPoints`, with
  an analytic Jacobian. Float and double.
- Capture options on the URL: `camera:///dev/video8?size=1280x720&fps=60&format=mjpeg&latest=1` (also
  `camera://8`). `latest=1` delivers only the newest frame via `Video::LatestFrameReader`, which can also be used
  directly. `Video/CaptureDevice.hh` parses capture URLs, lists a V4L2 device's formats, sizes and frame rates
  (`listCaptureModes()`), and checks a request against them. URL forms, timing and buffering are documented in
  `src/Ravl2/Video/CaptureDevices.md`, with design notes for a native V4L2 backend and audio capture.
- FFmpeg reader: any pixel format FFmpeg decodes is readable (ProRes, 10/12/16-bit, `gbrp`, `gray16`, alpha, palette
  …): formats without a direct RAVL2 type are converted with swscale (alpha to RGBA, grey to `PixelI8`, other RGB
  to RGB, high bit depth YUV to `YUV420Image<uint16_t>`, other YUV to `YUV420Image<uint8_t>`). They used to throw
  "Unsupported pixel format". RavlIO video plans cover every delivered type, including grey and 10-bit.
- Install and export of the core libraries: `cmake --install` then `find_package(ravl2 CONFIG)` and link
  `ravl2::Ravl2Core`, `ravl2::Ravl2Image`, etc. (see README_building.md). CPM-downloaded fmt, spdlog, Eigen, cereal
  and nlohmann_json install alongside. Display, OpenGL, Qt and Dlib remain build-tree only.
- `streamPosEnd()` (`IO/StreamPosition.hh`): the "no end / next object" stream position.
- `Display/UrlControls.hh`: tested parser for `display://` URL controls.
- `ChannelRegistry::clearAll()` and `baseContentSlot()` for display scene content.
- `Video/FfmpegResource.hh`: `std::unique_ptr` types for FFmpeg frames, packets, codec contexts, scalers,
  resamplers and audio FIFOs. The writer and the stream iterator now own their FFmpeg objects through them, so
  error and exception paths no longer leak (e.g. an iterator constructor that threw after allocating).
- Tests: array ranges and iteration, OpenCV and Qt interop, Display commands and URL parsing, stream and video EOF,
  PNG variants, corrupt JPEG, TriMesh edits, camera distortion, and the maths and geometry fixes.

### Removed
- `operator-(n, ArrayIter<T,1>)`, which had no sensible meaning; `it - n` now subtracts.
