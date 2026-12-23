# Roadmap

Planned work, in rough order. Bugs and smaller gaps are in `ReviewFindings.md`; finished work goes in
`CHANGELOG.md`. "RAVL" is the original library (`~/src/RAVL/src`); "port" means bringing its design across to
RAVL2's types and conventions, "new" means it has no RAVL code to start from.

Priorities come from EnkiVision (2026-12-20), which is starting to build object models by one robust bundle
adjustment and does much of this today in Python or with OpenCV.

## 1. Mesh IO

- **Done (2026-12-21):** OBJ (with MTL) and PLY (ASCII and binary) read and write for `TriMesh`/`TexTriMesh`,
  registered with `ioLoad`/`ioSave` (`3D/MeshIO.hh`). Faces now hold vertex indices. EnkiVision can replace its
  own ASCII PLY reader (`tools/doSurfaceMesh.cc`) with `readPly`, which also reads binary files.
- Left: vertex colours (BOP's `red green blue`, OBJ's `v x y z r g b`) are skipped: a mesh has no place for them
  yet. Other formats RAVL had (VRML, POV-Ray, its own `.tri`) aren't ported; nothing has asked for them.

## 2. Least squares framework: robust fitting

Decided 2026-12-20: a new framework, not a port. RAVL's `Math/Optimisation` solves dense systems over one flat
state vector with numerical Jacobians and one robust model, and EnkiVision needs real-time pose solves with no
allocation, poses on manifolds, robust kernels per group of terms, terms re-collected every iteration, and
repeatable results. Ceres doesn't suit the small real-time solves either. The design, agreed with EnkiVision, is
in `src/Ravl2/LeastSquares/ReadMe.md`.

- **Stage 1, done:** the fixed-size solver (`solveLM`), manifolds, robust kernels, residual functions with
  Jacobian checks, seeded RANSAC, pose refinement and a robust homography (`fitRobust`).
- **Stage 2, done:** `SparseLM`, the large solver (blocks, Schur elimination of points, dense or sparse
  factorisation), timed against Ceres 2.2 on synthetic bundle adjustments: faster than Ceres at 15 and 50 poses,
  level with its dense solver at 600 and, with the optional CHOLMOD backend (`RAVL2_WITH_CHOLMOD`, GPL), close to
  its sparse one. So the large solver stays native and Ceres is not used.
- **Mesh offsets, done:** `Eliminate::Sparse` eliminates a mesh's vertex offsets by sparse factorisation onto a
  small dense system of poses and global values, the pattern EnkiVision measured on its turntable meshes. About
  2 s an iteration at 20,000 vertices and 110 views, on Eigen alone (no CHOLMOD, no GPL).
- **Stage 3, done:** covariances of kept and eliminated blocks, `removeBlock()` for sliding windows, blocks of
  run-time size. Left: marginalising removed blocks into a prior automatically.
- **Done:** the fundamental matrix (new type, rank 2 by construction; eight-point fit, robust fit, Sampson
  residual) and camera intrinsics as unknowns (calibration from chart views with `SparseLM`). Left for
  calibration: detecting the chart and finding starting poses. The essential matrix is written too (eight-point
  samples; no five-point solver).
- **Done, for EnkiVision's object-model bundle adjustment (2026-12-21):** `relativePoseResidual()` between two
  unknown poses and `poseAdjoint()` for rigs; point-to-plane and point-to-point with Jacobians for the point and
  a depth bias; `addWithSigmas()` and `addWithInformation()` in `SparseLM`; `sampleBilinear()` with the image
  gradient. Timed at its size (110 poses, 5,476 mesh offsets, 4,000 landmarks, a million depth terms): 1.0 s an
  iteration with the offsets as `Eliminate::Sparse`. Charles decided the model building uses `SparseLM`, not
  Ceres.
- **Done:** cheap estimates of an open direction in every report (`weakestPivot`, `diagonalRatio`,
  `weaklyConstrained()`), with the tolerance for poses set from EnkiVision's real fits.

Left, with EnkiVision (its code, our solver):

- Its photometric and outline terms on `SparseLM`, tested on its synthetic scenes
  (`Reconstruction/SyntheticScenes`).
- A homography fitted from 1D edge offsets (its plan): terms for it fit `solveLM` as it is.
- Its edge alignment solver ported to `solveLM` (depth alignment and pose refinement are ported).

Left in the library, none blocking, roughly by use:

- A scale unknown (a similarity, or a scale block) for building from photos without depth. EnkiVision: later.
- A five-point solver for the essential matrix (samples of five, not eight: fewer RANSAC iterations, and it
  copes with points on a plane).
- Calibration: `PinholeCamera2` as an unknown; an analytic Jacobian for the intrinsics (it is numerical, about
  18 projections a term); chart detection and starting poses (see section 4).
- `SparseLM`: marginalising removed blocks into a prior automatically; covariances between an eliminated block
  and another; the report's `weakestPivot` when the kept system is factorised sparsely, and for eliminated
  blocks.
- Measure `weakestPivot` on a nearly open fit (a second face seen at a grazing angle); none has turned up.
- Checked at `70eacd4` (2026-12-23): the Ceres comparison, now kept as `examples/benchmarkCeres.cc` (no change in
  the ratios), and the build and tests with `RAVL2_WITH_CHOLMOD`.

## 3. Volumes and model building

- Done: dense voxel grids (`VoxelVolume`), fusing depth maps into a signed distance volume (TSDF), the voxel
  distance transform, morphology on voxel grids, the visual hull from silhouette and free-space counts, and
  marching cubes to a mesh (`DepthFusion.hh`, `VoxelGrid.hh`,
  `MarchingCubes.hh`, the `doVolume` tool). They match EnkiVision's Python
  (`scripts/vision/turntable_surface_mesh.py`).
- Left: voxel sets and octrees, stepping a ray through voxels, turning a mesh into voxels (port: `3D/Voxels`);
  smoothing that skips NaN voxels; threads for fusion; a 3D view of volumes in Display.

## 4. Later, as needed

- Done (2026-12-22): linked sub-pixel edges, straight segments and the search along a normal
  (`Image/EdgeDetector.hh`), for EnkiVision's outline measurements and to replace its `cv::Canny` and
  `cv::HoughLinesP`; Hough lines (`Image/PPHT.hh`, a rewrite of `Lines/PPHT`). Done (2026-12-23): gradients of
  colour images (Di Zenzo) for edges and segments, and the unsigned colour change along a normal that EnkiVision's
  outline alignment measures.
- Done (2026-12-22): morphology (`Image/Morphology.hh`): dilate, erode, open and close on images and masks with
  OpenCV's element shapes, and on `IndexRangeSet` by rectangles; into a given array with a workspace, allocating
  nothing once warm (2026-12-23). Left: hit-or-miss, thinning, geodesic
  reconstruction, if wanted; distance-transform dilation for very large discs on masks.
- Done (2026-12-22): calibration charts (`Image/ChartDetector.hh`, a rewrite of `Image/Processing/ChartDetector`):
  charts of squares as data, from the caller's regions, corners refined from the squares' edges with their standard
  deviations; intrinsics and distortion from chart views were already in `LeastSquares/CameraIntrinsics.hh`. Left:
  comparing its corners with ChArUco's on real captures (EnkiVision's S20 chart frames, with Charles's OK);
  ChArUco's markers (not planned: `refineSquares()` can refine a board OpenCV has found).
- Done (2026-12-23): distance transforms of images and masks (`Image/DistanceTransform.hh`), exact, unsigned and
  signed, for EnkiVision's outline fields (it builds them from two `cv::distanceTransform` calls today). On one
  core, a signed field of a 400 x 400 region takes about 1.7 ms (OpenCV's two exact transforms 1.5 ms), of a
  1280 x 720 image 16 ms (OpenCV 11 ms). Not built: the index of the nearest set pixel, and seeds at sub-pixel edgel
  positions (EnkiVision: no use yet).
- Done (2026-12-23): undistorting whole images (`Image/Remap.hh`, a rewrite of RAVL's `RemoveDistortion`), for
  EnkiVision's live `Undistorter` (`cv::initUndistortRectifyMap` and `cv::remap` today). The map equals OpenCV's
  float map; nearest sampling of depth equals OpenCV's at every pixel; bilinear differs by at most one grey level
  (OpenCV rounds positions to 1/32 pixel, we to 1/2048). Block-wise loops that vectorise (AVX2 chosen at run time on
  x86-64), in integers, so the same bytes on every instruction set. On one core (dragon, loaded, so rough), against
  cv::remap with fixed-point maps: 1280 x 720 RGB 2.6 to 3.1 ms (OpenCV 2.5 to 3.3), grey 1.7 to 1.9 (1.6 to 1.8),
  16-bit depth 0.65 to 0.7 (0.6); 1920 x 1080 RGB 6.4 to 8.0 (6.2 to 8.3), depth 1.6 to 1.75 (1.35 to 1.4). Without
  AVX2 (SSE2 only), RGB takes 1.3 to 1.8 times OpenCV. Left: checking speed on ARM (the plain code, vectorised by the
  compiler); threads; rotation and new intrinsics (stereo rectification), not wanted yet.
- A triangle-mesh rasteriser with a depth buffer (visibility, depth, texture) (new).
- Mosaics from a moving camera (port: `Image/Processing/Tracking/MosaicBuilder`), if EnkiVision's table-top or
  flat-object enrolment needs it.

## Not planned

EnkiVision rated these low (done with OpenCV, PyTorch or its own code): feature tracking (`PointTracker`), Kalman
filter, optic flow, classifiers and datasets, the region growing stack (GAP-1), signal processing beyond the FFT,
histograms beyond what exists. Not worth porting: RAVL's containers, OS, threads, network, linear algebra, old
video/audio IO, GTK GUI, active appearance models, face recognition, genetic algorithms, logic and planning, and
the SWIG bindings.

## Other pending work

- Video: decoding ahead on a background thread, so frames are ready while the caller is busy (next() no longer
  waits for the read-ahead; see CHANGELOG). Needs the decoder locked around seeks.
- Video: stepping back with `previous()` decodes from the keyframe again for every step, and stepping into the
  previous GOP decodes most of two GOPs (about 470 ms against 190 on EnkiAnnotate's 4K GoPro file). Keeping the
  decoded frames of the current GOP would avoid both, at a cost in memory for 4K (unconverted frames).
