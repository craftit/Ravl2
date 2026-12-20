# Roadmap

Planned work, in rough order. Bugs and smaller gaps are in `ReviewFindings.md`; finished work goes in
`CHANGELOG.md`. "RAVL" is the original library (`~/src/RAVL/src`); "port" means bringing its design across to
RAVL2's types and conventions, "new" means it has no RAVL code to start from.

Priorities come from EnkiVision (2026-12-20), which is starting to build object models by one robust bundle
adjustment and does much of this today in Python or with OpenCV.

## 1. Mesh IO

- OBJ read and write for `TriMesh`/`TexTriMesh` (port: `3D/MeshIO/MeshIOObj`).
- PLY read and write, ASCII and binary (new: RAVL has none). EnkiVision reads BOP `.ply` files and has its own ASCII
  PLY reader (`tools/doSurfaceMesh.cc`, `doImportBop.cc`).
- Registered with `ioLoad`/`ioSave`. Small.

## 2. Least squares framework: robust fitting

- **Open decision: port RAVL's framework or write a new one.** RAVL's is `Math/Optimisation`:
  `LevenbergMarquardt`, `ObservationManager` and observation/state-vector classes, robust observations
  (`ObsVectorBiGaussian`), `Ransac`, `EvaluateNumInliers`/`EvaluateLikelihood`, and homography, affine, line and
  quadratic fits built on them. EnkiVision's bundle adjustment needs more than RAVL has: pose blocks on the SE(3)
  manifold, a sparse solve with a Schur complement on points, robust kernels per group of terms, and deterministic
  results.
- Robust 2D homography on it. RAVL2 already fits a homography by normalised DLT (`Geometry/FitProjection.hh`,
  `fitProjection`) but not robustly. EnkiVision uses `cv::findHomography` today, and plans a homography fitted from
  1D edge offsets.
- Fundamental matrix fitting (port: `Math/Geometry/Projective/2D/FundamentalMatrix2d`), with projective points,
  lines and planes as needed. EnkiVision uses `cv::findFundamentalMat`/`findEssentialMat` today.
- SE(3)/SO(3) helpers (exp, log, local updates) (new).

## 3. Volumes and model building

- Voxel grid, voxel sets and octree, stepping a ray through voxels, turning a mesh into voxels (port: `3D/Voxels`).
- Silhouette carving (visual hull), voxel distance transform (port: `3D/VisualHull`).
- Fusing depth maps into a signed distance volume (TSDF), and marching cubes to a mesh (new: RAVL has neither).
  EnkiVision does these in Python today (`scripts/vision/turntable_surface_mesh.py`, `turntable_bop.py`).
- The largest item: about 7k lines of RAVL plus the new parts.

## 4. Later, as needed

- Linked, sub-pixel edges (port: `Image/Processing/Edges`: `EdgeLink`, `EdgeDeriche`, non-maximum suppression), and
  perhaps progressive probabilistic Hough lines (`Lines/PPHT`). For EnkiVision's outline measurements; it uses
  `cv::Canny` and `cv::HoughLinesP` today.
- Morphology (dilate, erode, open, close) on RAVL2 images and `IndexRangeSet` masks. EnkiVision uses OpenCV's.
- Calibration: chart detection and localisation (port: `Image/Processing/ChartDetector`, about 950 lines, for
  RAVL's own chart, not ChArUco) only if it proves more precise than ChArUco corners; estimating intrinsics and
  distortion from chart views would be new.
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
