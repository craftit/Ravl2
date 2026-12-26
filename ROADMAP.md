# Roadmap

Planned work, in rough order. Bugs and smaller gaps are in `ReviewFindings.md`; finished work goes in
`CHANGELOG.md`. "RAVL" is the original library (`~/src/RAVL/src`); "port" means bringing its design across to
RAVL2's types and conventions, "new" means it has no RAVL code to start from.

Priorities come from EnkiVision (2026-12-20), which is starting to build object models by one robust bundle
adjustment and does much of this today in Python or with OpenCV.

## 0. Fixes from the review of 2026-12-25

A review of the work of 2026-12-24/25 (a5381e7 to ce78aa4), worked through in this order. Each fix comes with a
test that would have caught it.

**Display (bbb0725, ce78aa4)**
- [x] An image or overlay sent to a channel showing 3D is lost and empties the view: 2D commands set `viewMode`
  back to 2D; a 3D view made anywhere drops the channel's volume. Test: mesh, then image.
- [x] 3D view ids (bgfx views 10-249) are never given back: after ~240 new views only the grid is drawn, under a
  wrong "no shaders" message. Free list; the message says why.
- [x] Found by Charles on the Mac: dragging in a 3D view did nothing on any platform (a click on a window's
  background makes ImGui's window move the active item, which blocked the view's input). The view now takes the
  mouse with an invisible button; right, middle or Shift drag pans (trackpads have no middle button). Test: the
  real channel windows under a bare ImGui context and bgfx's Noop renderer, with simulated drags and scrolling.
- [x] Non-finite vertices or a scene of one point break the camera (NaN target, UB in the grid size): bounds skip
  them, the fit has a relative floor.
- [x] Points may not show on Vulkan/Metal (no point size written): bgfx can't write one for SPIR-V or Metal and
  relies on drivers drawing a pixel; checked on screen with Vulkan, OpenGL and Metal (one-pixel dots, hidden
  behind meshes).
- [x] Smaller: a mesh with no faces left draws as a triangle soup; alpha below 255 makes holes (draw the view
  opaque); any change re-uploads every item; inf now shows white/black (CHANGELOG); URL tests check only that
  `ioSave` succeeds.

**SparseLM (5c05de0, bbe83f4)**
- [x] The weakest eliminated pivot misses weak points seen along an axis (it reads 0.5 for a point as weak as one
  at 1e-4 seen diagonally): use the undamped block's smallest over largest eigenvalue. A block that fails to
  factorise is recorded; `computeCovariance()` doesn't overwrite the solve's figure, or says so. Test: rays along z.
- [x] Smaller: dense and sparse kept pivots disagree on an unknown no term depends on; docs on damping and order.

**Video decoder fallback (4f75c0b)**
- [x] The recovery seek can land after frames not yet delivered (B-frames, open GOP; the test clip has one
  keyframe): back off like `seek()` until the first frame decoded again is at or before the last delivered.
  Frame times without timestamps are rewound too. Test: a short-GOP clip with B-frames, failing across a GOP.
- [ ] Smaller: the failed decoder keeps its GPU session until `close()`; a failure while draining at the end isn't
  recovered; comments promise no loss without conditions.

**Two-view start (a5381e7)**
- [x] A camera moving straight at a plane is always "ambiguous" with itself as the alternative: merge candidates
  that are the same motion. A camera that only turned gives TooLittleParallax, not NoMotion (docs), and NoMotion
  doesn't fall back to the essential matrix. Tests: forward motion, rotation only (exact status), a short
  baseline at a plane, the normal's sign.
- [x] Smaller: cameras with a pose give wrong rays unchecked; the comment on backward rays. Also found: the
  plane normal's sign rule (n[2] > 0) was wrong for a wall seen steeply; it now points away from the camera.
- [ ] No minimum share of inliers for the chosen motion (ORB-SLAM asks for 90% in front): needs a case that shows
  it matters before adding an option.

**Threads and voxels (04362ae, 5bc51d8, 6a6c52e)**
- [x] A thread that fails to start leaves a view half fused (finish on the calling thread); `fn` must not throw
  (say so); `setDefaultThreads()` doesn't cover the optimisers (fix CLAUDE.md and CHANGELOG, or make it);
  container CPU quotas aren't counted (say so); "a million" is two million; `doVolume --threads` help.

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
- **Stage 3, done:** covariances of kept and eliminated blocks and between any two (2026-12-25),
  `removeBlock()` for sliding windows, blocks of run-time size, and `marginalise()`, which keeps what removed
  blocks' terms said as a prior (2026-12-24).
- **Done:** the fundamental matrix (new type, rank 2 by construction; eight-point fit, robust fit, Sampson
  residual) and camera intrinsics as unknowns (calibration from chart views with `SparseLM`; `PinholeCamera2`
  too, 2026-12-24). Left for calibration: detecting the chart and finding starting poses. The essential matrix is written too, with
  the five-point solver (2026-12-24).
- **Done, for EnkiVision's object-model bundle adjustment (2026-12-21):** `relativePoseResidual()` between two
  unknown poses and `poseAdjoint()` for rigs; point-to-plane and point-to-point with Jacobians for the point and
  a depth bias; `addWithSigmas()` and `addWithInformation()` in `SparseLM`; `sampleBilinear()` with the image
  gradient. Timed at its size (110 poses, 5,476 mesh offsets, 4,000 landmarks, a million depth terms): 1.0 s an
  iteration with the offsets as `Eliminate::Sparse`. Charles decided the model building uses `SparseLM`, not
  Ceres.
- **Done:** cheap estimates of an open direction in every report (`weakestPivot`, `diagonalRatio`,
  `weaklyConstrained()`), with the tolerance for poses set from EnkiVision's real fits; then for sparse kept
  systems and eliminated blocks (`weakestEliminatedPivot`, 2026-12-25).

Left, with EnkiVision (its code, our solver):

- Its photometric and outline terms on `SparseLM`, tested on its synthetic scenes
  (`Reconstruction/SyntheticScenes`).
- A homography fitted from 1D edge offsets (its plan): terms for it fit `solveLM` as it is.
- Its edge alignment solver ported to `solveLM` (depth alignment and pose refinement are ported).

Left in the library, none blocking, roughly by use:

- A scale unknown for building from video without depth (EnkiVision: the S25, after their descriptor work): a
  similarity (rotation, translation, log scale) with residuals between groups of poses and of points, a known
  length term, and bundle adjustment with the scale free or held: done, with triangulation (2026-12-24), and
  two-view starts that choose a homography for near-planar scenes (`startTwoViews()`, 2026-12-25).
- Reconstruction from colour video, asked by EnkiVision (2026-12-26; Charles: "Let's get what we need into
  Ravl2"), in this order:
  1. A camera's pose from known 3D points: done (2026-12-26, `poseFromPoints()`, P3P in RANSAC with a second
     pose for flat or far objects). Later: a prior pose to try first, an order on the matches, known gravity.
  2. A start from many views (4 to 15, tracks with gaps, 30% wrong) for a small or distant object, where two
     views can't tell the pose: done on synthetic objects (2026-12-26, `startManyViews()`): affine RANSAC,
     factorisation, both twins refined, starts along the bas-relief family. Left: the twin flag at 1 px (82% right when set). On EnkiVision's real tracks (2026-12-26) the tracks
     themselves don't fix the turn (refining from the references fares little better) and `toldApart` isn't
     reliable: waiting on what biases the tracks.
  3. Rotation averaging for rooms and maps: done (2026-12-26, `averageRotations()`): trees from consistent
     triangles and RANSAC, L1 then a redescending kernel, a repair of views most of whose pairs are wrong. On
     their table every view within 0.7 degrees. Not handled: wrong pairs that agree with each other (repeated
     structure, the depth-reversed twin), and graphs with half or more of their pairs wrong.
  4. `SparseLM`'s time per iteration on their real table problem (202 views, 45,539 points, 694,474
     observations), to see whether growing a map view by view is affordable: forming the reduced system went from
     2.6 s an iteration to 1.4 s on one thread and 0.7 s on 4 (2026-12-26, `setThreads()`, same bits). Left:
     the term function's 0.3 to 0.7 s an iteration on the caller's thread, sorting the points so their
     updates stay near each other in memory (changes the bits), and the dense factorisation of larger reduced
     systems (about 1 s an iteration at 3,588 unknowns, where Ceres's dense Schur was faster on a busy machine).
  Their test problems come from real footage: they are checked on the development machine and not committed
  (unit tests use synthetic scenes).
- Calibration: chart detection and starting poses (see section 4). (An analytic Jacobian for the intrinsics:
  done, 2026-12-24.)
- Measure `weakestPivot` on a nearly open fit (a second face seen at a grazing angle); none has turned up.
- Checked at `70eacd4` (2026-12-23): the Ceres comparison, now kept as `examples/benchmarkCeres.cc` (no change in
  the ratios), and the build and tests with `RAVL2_WITH_CHOLMOD`.

## 3. Volumes and model building

- Done: dense voxel grids (`VoxelVolume`), fusing depth maps into a signed distance volume (TSDF), the voxel
  distance transform, morphology on voxel grids, the visual hull from silhouette and free-space counts, and
  marching cubes to a mesh (`DepthFusion.hh`, `VoxelGrid.hh`,
  `MarchingCubes.hh`, the `doVolume` tool). They match EnkiVision's Python
  (`scripts/vision/turntable_surface_mesh.py`). Stepping a ray through voxels (`VoxelRayIter.hh`, exact) and
  turning a closed mesh into voxels (`VoxeliseMesh.hh`), ported from `3D/Voxels` (2026-12-24).
- Smoothing that skips NaN voxels: done (2026-12-25).
- Threads for fusion and view counts (`DepthFusionOptions::mThreads`, `doVolume --threads`): done (2026-12-25).
- Volumes in Display, a slice at a time (`display://`, `SetVolume3D.hh`, `examples/exVolumeView`): done (2026-12-25).
- Meshes and points in Display's 3D view (`display://` with a `TriMesh<float>`, `SetMesh3D.hh`), e.g. marching
  cubes surfaces: done (2026-12-25). What's left of Display's 3D is in Phase 6 of
  `src/Ravl2/Display/IMPLEMENTATION_CHECKLIST.md`.
- Left: voxel sets and octrees (sparse storage; `3D/Voxels`). RAVL's voxel skeleton and surface code is not planned.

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
  signed, for EnkiVision's outline fields (it built them from two `cv::distanceTransform` calls). On one core, a
  signed field takes about 1.2 times OpenCV's two exact transforms (400 x 400: 1.7 ms against 1.4). Not built: the
  index of the nearest set pixel, and seeds at sub-pixel edgel positions (EnkiVision: no use yet).
- Done (2026-12-23): undistorting whole images (`Image/Remap.hh`, a rewrite of RAVL's `RemoveDistortion`), for
  EnkiVision's live `Undistorter`. The map equals OpenCV's; nearest depth equals OpenCV's at every pixel; bilinear
  differs by at most one grey level (OpenCV samples at 1/32 pixel, we at 1/2048). The same bytes on every
  instruction set. On one core, level with `cv::remap` on x86 (1280 x 720 RGB 2.5 ms); on an M1 Max colour in about
  0.57 of its time, grey 1.3 and depth 3 times. Measurements and `examples/benchmarkOpenCV.cc`:
  `src/Ravl2/Image/ReadMe.md`. Left: an Orin and phones, if EnkiVision finds them short of time; threads; rotation
  and new intrinsics (stereo rectification), not wanted yet.
- Done (2026-12-24): a triangle-mesh rasteriser with a depth buffer (`3D/Rasterise.hh`, new), to go under
  EnkiVision's `renderSurface()`: per pixel the nearest face (32-bit index), its camera z and the pixel centre's
  barycentrics, exact for the ray through the centre; fixed-point coverage with a fill rule (shared edges drawn
  once); back faces culled or not; clipped to the near plane; only the region drawn, buffers reused. About 1 to 1.4
  ms for 14,000 triangles 450 pixels across at 1280 x 720 on one core (dragon, loaded). Left: textured colour from
  a `TexTriMesh`, per-face visibility helpers, triangles following lens distortion (EnkiVision: none needed yet).
- Mosaics from a moving camera (port: `Image/Processing/Tracking/MosaicBuilder`), if EnkiVision's table-top or
  flat-object enrolment needs it.

## 5. Estimation and control, for EnkiKinematics (to look at)

EnkiKinematics (quadruped control, C++23; 2026-12-25) is moving from open-loop gaits to balance feedback: first a
small Luwu XGO (position servos and an IMU over serial), later DogBot, possibly with torque control. In the order it
would use them; 1 and 2 soon, nothing blocked yet. Already there: rotation vectors (`Quaternion::fromRotationVector()`,
`rotationVector()`, the `Manifold` retract and local maps), and least squares with manifolds, robust kernels and
covariance (`solveLM`, `SparseLM`). Out of scope: robot dynamics (MuJoCo has them) and reinforcement learning.

1. Done (2026-12-25): least squares for fitting a robot from its logs (servo lag, link lengths, joint offsets;
   camera calibration could use it too): bounds on `SparseLM`'s unknowns (`setBounds()`), and Jacobians by
   numerical differences (`NumericJacobian.hh`), shown in `examples/exFitServo.cc`. Left: bounds in `solveLM()`,
   if a fixed-size fit wants them. Requirements as given (EnkiKinematics' estimates, no robot logs yet): small
   and dense, 3-5 unknowns per joint or 40-70 for a whole robot, unknown count known at run time; 1e3-1e5 residuals. Box
   bounds on some unknowns (>= 0; within a few percent of nominal). Numeric Jacobians are the main need (residuals
   from simulation rollouts), with a step size per unknown (contacts and 0.24-0.6 degree encoder steps defeat tiny
   steps). Offline: speed and allocation don't matter; covariance wanted. Test on synthetic data with known values.
2. Done (2026-12-25), but for late measurements and pose tracking (see `src/Ravl2/Estimation/ReadMe.md`, "Not
   done"): Kalman filters, for robot state and for visual tracking: an error-state filter with a quaternion attitude
   (IMU prediction, generic measurement updates; leg odometry and foot contact stay in EnkiKinematics), and linear
   and extended filters for tracking. New: RAVL's `PatternRec/KalmanFilter` (virtual models on run-time vectors)
   was not ported; fixed sizes and caller-supplied models replace it. EnkiKinematics needs: 15 error states (attitude, velocity, position,
   gyro and accelerometer biases), extendable at compile time (+12 for feet); fixed size, no allocation per step,
   float as well as double; variable time steps (IMU from under 100 Hz to 1 kHz); any number of measurements per
   step, each with its own noise; Mahalanobis gating; late measurements (serial link delay); gravity a vector
   parameter; unobservable position and yaw drifting without upsetting the filter. Body to world quaternions.
   Not urgent: their trot works with simpler filtering.
3. Done (2026-12-26): CMA-ES behind `Optimise` (`Optimise/CmaesOptimise.hh`), for noisy simulation costs with more
   settings than the Bayesian search handles well (EnkiKinematics tunes 5 now). New. Bounds by reflection,
   parallel generations with the same answer for any thread count, a noisy mode (the mean, its cost averaged),
   IPOP restarts.
4. Waiting (2026-12-26): a dense QP solver and LQR, for torque control. No one needs them yet: EnkiKinematics' XGO
   has position servos, DogBot (which could use torque control) is paused, and model-based control is their
   fallback if a learned walk disappoints. Start when DogBot or model-based control comes back.
   - Their needs (design estimates for a 12-joint quadruped, not measured): (a) foot force distribution, 12
     unknowns, 16 friction pyramid rows, bounds on 4 normal forces, body force and torque targets in the cost: the
     first use; (b) whole-body control, 30 unknowns, 6 floating-base equalities plus up to 12 for planted feet,
     about 32 inequality rows; both at 250 to 500 Hz, under 0.5 ms typical and 1 ms worst. (c) Condensed MPC, 10
     steps of 12 forces = 120 unknowns, about 200 rows, at 30 to 50 Hz under 10 ms. On the robot (DogBot: likely a
     Jetson Orin Nano, ARM Cortex-A78AE).
   - Requirements: dense, no allocation per solve, fixed maximum sizes at compile time; a bounded worst case (an
     iteration limit, with a status saying it was hit); box bounds separate from two-sided rows (l <= A x <= u);
     equal lower and upper bounds (a swinging foot's force pinned to zero) and redundant equalities must work;
     warm starts that survive a change of active set; infeasible problems reported, never answered plausibly
     (soft constraints with a slack cost welcome).
   - Plan: our own dense dual active-set solver (Goldfarb-Idnani, 1983; MIT) for (a) and (b); wrap ProxQP for (c)
     if it's wanted. Checked 2026-12-26: ProxQP (ProxSuite v0.8.4) is BSD-2, header-only on Eigen, but its build
     uses jrl-cmakemodules (downloaded at configure time if not installed). eiquadprog is LGPL-3.0 and derives in
     part from GPL v2 and LGPL v3 code, so not for Ravl2's MIT code. A 2025 review (arXiv 2510.21773) found
     eiquadprog the fastest dense C++ solver on condensed MPC.
   - LQR: discrete, infinite horizon (one gain from the Riccati equation), 12 or 13 states and 12 inputs; a
     finite-horizon time-varying form would also give unconstrained MPC. Behind (a) in their order.

## Not planned

EnkiVision rated these low (done with OpenCV, PyTorch or its own code): feature tracking (`PointTracker`), optic
flow, classifiers and datasets, the region growing stack (GAP-1), signal processing beyond the FFT,
histograms beyond what exists. Not worth porting: RAVL's containers, OS, threads, network, linear algebra, old
video/audio IO, GTK GUI, active appearance models, face recognition, genetic algorithms, logic and planning, and
the SWIG bindings.

## Other pending work

- Done (2026-12-24): decoding ahead on a background thread, as a separate wrapper (`Video/ReadAheadIterator.hh`,
  RavlIO load hint `"readAhead"`), so the iterator itself stays single-threaded and needs no lock. 4K HEVC with
  15 ms of work a frame: 20.9 -> 15.2 ms a frame.
- Done (2026-12-24): `previous()` keeps the frames it decodes (`FileOptions::stepBackFrames`), so a step back
  within a GOP takes a kept frame (4K HEVC: 260 -> 5 ms), and a step into the previous GOP no longer searches
  from the same keyframe several times (1.9 -> 0.4 s).
