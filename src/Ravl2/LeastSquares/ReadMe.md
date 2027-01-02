# Non-linear least squares

New code (MIT), written for Ravl2 types. Nothing here is taken from the original RAVL `Math/Optimisation`; see
`ROADMAP.md` for why.

**Status.** Both solvers are implemented (library `Ravl2LeastSquares`): the fixed-size one for real-time use,
and `SparseLM` for bundle adjustment. What `SparseLM` still lacks is listed under "The large solver".

| Header | Holds |
|---|---|
| `Manifold.hh` | `Manifold` trait, `retract()`, `UnitVector`, `skew()` |
| `RobustKernel.hh` | `RobustKernel`, `robustScale()` |
| `LevenbergMarquardt.hh` | `solveLM()`, `LMWorkspace`, `LMOptions`, `SolveReport` |
| `Residuals.hh` | Residual functions with Jacobians, `whitenImplicit()` |
| `CheckJacobian.hh` | `checkJacobian()` for unit tests |
| `NumericJacobian.hh` | `numericJacobian()`: Jacobians by differences, for residuals with no analytic one (a simulation) |
| `Ransac.hh` | `ransac()`, seeded and repeatable |
| `FitRobust.hh` | `refinePose()`, `fitRobust(Projection<RealT,2>&, ...)` |
| `SparseLM.hh` | `SparseLM`: blocks of unknowns, Schur elimination, dense or sparse factorisation |
| `FundamentalMatrix.hh` | `FundamentalMatrix` (always rank 2), `fitFundamental()`, `fitRobust()`, `sampsonResidual()` |
| `EssentialMatrix.hh` | `EssentialMatrix` (a rotation and a direction), `fitEssentialFivePoint()`, `fitEssential()` (eight points), `fitRobust()` from rays or from two cameras' image points |
| `PoseFromPoints.hh` | `poseFromPoints()`: a camera's pose from known 3D points with wrong matches (P3P in RANSAC, refit, a second pose when flat or far); `solveP3P()` |
| `ManyViewStart.hh` | `startManyViews()`: poses and points of a small object from tracks over 4 to 15 views, with gaps and wrong tracks; the depth-reversed twin and whether it is told apart |
| `RotationAveraging.hh` | `averageRotations()`: one rotation for each view from relative turns between pairs, some wrong; each pair's error, and the views not connected |
| `CameraIntrinsics.hh` | Cameras as unknowns (`Manifold`), `intrinsics()`, `reprojectionResidual()` with a camera Jacobian |

**Examples.** Programs that run on synthetic data, need no files, and print what they find:

| Program | Shows |
|---|---|
| `examples/exFitPose.cc` | `solveLM` three ways: a pose from image points with wrong matches (kernel, report, covariance); a pose and a depth bias together (a tuple of unknowns, two term groups); a circle (an unknown of your own type, with its `Manifold`) |
| `examples/exRobustFit.cc` | `ransac()` with a model of your own (a line), and `fitRobust()` for a homography |
| `examples/exTwoView.cc` | `fitRobust()` for a fundamental matrix (epipolar lines, epipole) and for an essential matrix (the relative pose of two calibrated cameras) |
| `examples/exBundleAdjust.cc` | `SparseLM` on cameras and points: blocks, Schur elimination, holding the gauge, kernel, report and timings |
| `examples/exCalibrate.cc` | Camera calibration from chart views with `SparseLM`: the camera as a block, a prior to hold a parameter, each parameter with its standard deviation |
| `examples/exFitServo.cc` | A model known only by simulating it (a servo's delay, lag and offset from a log): `numericJacobian()`, bounds, covariance |
| `examples/exMeshOffsets.cc` | `Eliminate::Sparse`: thousands of heights linked to their neighbours, beside a few scan offsets; covariances of both |

Each header also has a short snippet at its top.

Not yet written: a manifold for camera intrinsics (with the calibration work), and an epipolar residual (with
the fundamental matrix).

Measured on dragon (GCC 13, release, machine under load): refining a pose from 30 image points takes about 9 µs
and from 200 about 50 µs (6 iterations); 12 iterations of point-to-plane on 5,000 points take about 1.8 ms.
A solve allocates nothing.

## What it has to do

Two workloads with one vocabulary:

| | Real time (tracking) | Large (enrolment, model building) |
|---|---|---|
| Unknowns | 6–9, known at compile time | Hundreds of poses, up to 20k points, 8k mesh offsets, calibration |
| Residuals | 4 to 5k | 10⁴ to 10⁶ |
| Budget | 0.1–2 ms a solve, many a frame | 50–100 ms for a sliding window; minutes offline |
| Memory | No allocation in a repeated solve | Workspace kept between solves |

Requirements common to both:

- The set of terms is collected again every iteration (pixels, outline places and visibility change as poses
  move), and its size varies.
- Robust kernels per group of terms, each with its own scale and weight, changeable between solves.
- A covariance per measurement, including implicit terms F(x, z) = 0.
- Blocks on manifolds (rotations, poses, unit-norm vectors); blocks fixed or freed between solves.
- Bit-identical results across runs on one machine and build, and for any number of threads; single-threaded by
  default (`setThreads()`).
- Float data, sums in double.
- Covariance of the result.
- A report: why it stopped, cost before and after, statistics per group.

## The idea: a problem is a function that visits its terms

There is no stored graph of residual objects. Each iteration the solver calls the caller's function with an
*accumulator*; the function adds each residual and its Jacobian. The order of the calls is the order of
summation, which is what makes results reproducible.

```cpp
// Tracking: refine one pose. Everything is fixed size and on the stack.
LMWorkspace<Isometry3<double>> ws;                 // reused between frames
ws.group(0).kernel = RobustKernel::tukey(0.04);    // can change between solves (annealing)

SolveReport report = solveLM(pose, ws, options, [&](auto &acc, const Isometry3<double> &T) {
  for(const auto &m : matches) {
    Vector<float, 2> r;
    Matrix<float, 2, 6> J;
    if(reprojectionResidual(r, acc.wantsJacobian() ? &J : nullptr, camera, T, m.model, m.image))
      acc.add(0, r, J, m.sigma);                   // group, residual, Jacobian, measurement noise
  }
});
auto cov = ws.covariance();                        // optional 6x6: empty if the data leaves a direction free
```

- The function is a template argument: it is inlined, with no virtual call per term.
- `acc.wantsJacobian()` is false when the solver only needs the cost (testing a step).
- The solver owns nothing about the terms, so re-collecting them is simply calling the function again.
- **Within one `solveLM` call the function must visit the same terms each time it is called** (same
  correspondences, same order): a step's cost is compared with the cost it was linearised at. Values may be looked
  up again at the new state (e.g. depth at the new projection).

### Searching for correspondences less often than iterating

When finding the terms is the expensive part (drawing a surface, searching along normals), the caller keeps the
outer loop and calls `solveLM` for a few iterations on each fixed set:

```cpp
for(double cut = 0.040; cut >= 0.010; cut *= 0.7) {
  drawSurface(drawn, pose);                        // expensive: once a round
  ws.group(0).kernel = RobustKernel::tukey(cut);
  options.maxIterations = 2;
  options.finalLinearisation = false;              // skip Jacobians no later step would use
  solveLM(pose, ws, options, [&](auto &acc, const auto &T) { /* terms over 'drawn' */ });
}
```

The workspace carries the damping from one call to the next (`ws.damping()` reads and sets it; `ws.reset()`
starts afresh), so short calls don't waste their first step. Trimmed fits (keep the closest share) are done the
same way, by the caller choosing the terms.

## Pieces

### Manifold

A trait per state type, giving the size of its tangent space and how to apply a step:

```cpp
template <typename StateT> struct Manifold;       // specialise for a new type

template <typename RealT> struct Manifold<Isometry3<RealT>> {
  static constexpr int tangentSize = 6;           // rotation (3), then translation (3)
  static void retract(Isometry3<RealT> &x, const Vector<double, 6> &delta);
};
```

Provided: scalars, `Vector<RealT, N>`, `Quaternion`, `Isometry3`, `Similarity3` (7: rotation, translation, log
scale), `UnitVector<RealT, N>` (a homography's 9
elements: 8 degrees of freedom, no gauge penalty), and `std::tuple` of manifolds (e.g. pose + depth bias +
photometric gain and offset: 9 unknowns). `Quaternion` has `fromRotationVector()` and `rotationVector()` (the
exponential and log maps).

The convention is fixed library-wide and stated in the header: left perturbation, rotation first. For
`Isometry3` with δ = (w, v) the step is decoupled, SO(3) × R³: R ← exp(w)·R, t ← exp(w)·t + v (not the coupled
SE(3) exponential). So for a camera point x = R·X + t, ∂x/∂w = -[x]× and ∂x/∂v = I. `Similarity3` (x → s·R·x + t,
`Geometry/Similarity3.hh`) is stepped the same way, with δ = (w, v, σ): R ← exp(w)·R, s ← e^σ·s,
t ← e^σ·exp(w)·t + v.

Each provided manifold also has `local(from, to)`, the step from one state to another (the inverse of
`retract()`). `SparseLM::marginalise()` needs it; other code may use it to measure how far apart two states are.

### Robust kernel

A value type (kind and scale), not a class hierarchy, so it costs a switch and can be changed at run time:

```cpp
struct RobustKernel {
  enum class Kind { None, Huber, PseudoHuber, Cauchy, Tukey, BiGaussian };
  static RobustKernel tukey(double scale);        // and huber(), cauchy(), ...
  double rho(double squaredError) const;          // robust cost
  double weight(double squaredError) const;       // IRLS weight
};
```

Kernels hold no state about individual terms.

### Term groups

A group is an index with a kernel, a weight and a slot in the report. `LMWorkspace` holds a small fixed array of
them; the sparse solver a vector. A term is counted as an inlier when its whitened error is below its kernel's
scale (Tukey: inside the cut; no kernel: always). `robustScale(residuals)` gives 1.4826 × the median size of
residuals the caller has collected, for setting a kernel's scale from the data between solves. Per-group figures
of the last solve are in the workspace: `ws.groupReport(i)` (final state) and `ws.initialGroupReport(i)`.

A Tukey cut ignores every term beyond it. If that is all of them, nothing pulls on the state: the solve stops
with `StopReason::AllOutliers` and the state untouched. Start wide and tighten.

### Measurement noise

`add(group, r, J)` (unit noise), `add(group, r, J, sigma)`, `addWithSigmas` (one an element) and
`addWithInformation` (a full information matrix). `SparseLM` has the same forms, with the Jacobians given block by
block: `acc.addWithSigmas(group, r, sigmas, acc.block(a, Ja), acc.block(b, Jb))`. An information matrix may be
singular: a direction it says nothing about is left free. A residual is a fixed-size vector or a scalar. Implicit terms are handled
outside the solver by a free function that turns F, ∂F/∂x, ∂F/∂z and the measurement covariance into a whitened
residual and Jacobian:

```cpp
whitenImplicit(r, J, F, Fx, Fz, covZ);            // e.g. Sampson error, 1D offsets along a normal
```

### Residual library

Free functions with analytic Jacobians, on Ravl2 types and (row, col) image points:

- `reprojectionResidual` (any pinhole camera, its distortion included; Jacobians for pose and point)
- `pointToPlaneResidual`, `pointToPointResidual` (Jacobians for pose and point; point-to-plane also for a bias
  of the reading along a given direction, such as a depth camera that reads long)
- `transferResidual` (homography)
- `priorResidual` (a Gaussian prior on a vector or a pose)
- `relativePoseResidual` (the pose of one frame relative to another, both unknowns: motion between keyframes,
  loop closure, a rig or turntable step of known size)
- `poseAdjoint` (for a pose that is a product of two unknowns, such as a rig's pose times a camera's: the second
  factor's Jacobian is the product's times the adjoint of the first)
- `similarityPointResidual`, `similarityPoseResidual` (the same point or camera in two reconstructions made at
  their own scale, joined by an unknown `Similarity3`; Jacobians for the similarity and both sides)
- `distanceResidual`, `centreDistanceResidual` (a known distance between two points or two camera centres: fixes
  the scale of a reconstruction from pictures alone, or, with the current distance, holds it)

A mesh vertex moved along its normal by an unknown offset uses the point Jacobian: `Joffset = Jpoint * normal`.
A term that compares an image with a prediction needs the image's gradient: `sampleBilinear()` in
`Image/BilinearInterpolation.hh` gives the value with (d/drow, d/dcol), refuses points outside the image, and
can refuse cells that touch a hole in a depth image.

Each is checked in the unit tests with `checkJacobian(function, state)`, which compares against central
differences taken on a copy of the state.

### Options and report

```cpp
struct LMOptions {
  int maxIterations = 20;
  double costTolerance, stepTolerance, gradientTolerance;
  DampingScale dampingScale = DampingScale::Diagonal;  // Marquardt; or Identity
  bool reportConditioning = false;
  bool finalLinearisation = true;
  std::optional<std::chrono::nanoseconds> timeBudget;  // stop and return the best state so far
};

struct SolveReport {
  StopReason reason;                              // CostTolerance, StepTolerance, GradientTolerance,
                                                  // MaxIterations, TimeBudget, Singular, NoTerms, AllOutliers, NotFinite
  int iterations, accepted;
  double initialCost, finalCost;
  double smallestEigenvalue;                      // of the undamped normal matrix (if options.reportConditioning)
  double conditionNumber;
  double diagonalRatio;                           // always: smallest over largest diagonal entry
  double weakestPivot;                            // always: smallest Cholesky pivot over its own diagonal entry
  double weakestEliminatedPivot;                  // SparseLM: the same for eliminated blocks (points)
  bool converged() const;
  bool usable() const;
  bool weaklyConstrained(double tolerance = 1e-10) const;
};
```

**Is some direction open?** Two cheap estimates are always in the report, found once at the end of a solve
from numbers the solver already has (a pass over the diagonal and one small Cholesky factorisation: about
80 nanoseconds for a pose, measured). `weakestPivot` finds a combination of unknowns that is hardly fixed; it
does not depend on units, and is the figure to test. `diagonalRatio` finds an unknown the terms do not touch,
but above rounding level it follows the units and the shape of the data, so it is a hint only.
`weaklyConstrained(tolerance)` is true when the pivot is below the tolerance (or the diagonal ratio below
1e-10), and `toString(report)` adds "weakly constrained" when it is true at the default, 1e-10, which is safe
for any unknowns. For a pose use `weaklyConstrained(1e-6)`. Measured by EnkiVision on pose fits to depth:

| | `weakestPivot` | `diagonalRatio` |
|---|---|---|
| Three faces of a cube (healthy) | 7e-3 to 9e-3 | 7e-4 to 1e-3 |
| One flat face, synthetic (open) | 0 | 0, then 1e-12 and below |
| One flat face, 542 real fits (open) | 0 to 1e-13 | 1e-6 to 0.04 |

One flat face leaves a slide in its plane and a turn about its normal open, which are mixtures of the
unknowns: no diagonal entry goes small, and only the pivot shows it. Other healthy fits measured: a homography
in pixels has a pivot of 1e-5, a fundamental matrix 1e-6, calibration 1e-3. No nearly open case (a second
face seen at a grazing angle) has been measured. For the
true smallest eigenvalue and the direction itself, set `reportConditioning`. With `SparseLM` the figures are of
the kept blocks: the pivot is of the system as last factorised with its damping, so it does not fall much below `damping()`.

`SparseLM` gives `weakestPivot` for the kept system whether it is factorised densely or sparsely (not with
CHOLMOD; the two use different orders, so the figure can change either side of the dense limit), and
`weakestEliminatedPivot` for the eliminated blocks, each fixed by its own terms with the kept blocks held;
`weakestEliminatedBlock()` says which. For points (blocks eliminated by the Schur complement) it is the smallest
eigenvalue of the point's undamped 3x3 over the largest, which doesn't depend on the damping or on which way the
point is seen: about a quarter of the square of its parallax in radians, 2.5e-5 for a point seen by two rays
0.01 rad apart whichever way they point, 0.5 for rays at right angles. (A pivot share, as for the kept system,
read 1e-4 for such a point seen across the axes but 0.5 for one seen along an axis.) Blocks eliminated sparsely
give their pivot share. Far points are normal in a reconstruction, so it does not count in
`weaklyConstrained()`: use it to find the points to drop or to watch.

The damping follows the ratio of the actual to the predicted fall in cost (Nielsen's rule). A singular system
is reported, not thrown.

- `ws.covariance()` is the inverse of the **undamped** normal matrix at the final state, with the kernels'
  weights applied; empty if the data leaves some direction free.
- `ws.weakestDirection()` is the eigenvector of the smallest eigenvalue: the direction the data constrains
  least (e.g. sliding over a flat face seen square on). Callers can test the eigenvalue without inverting.

### Constraints

- Soft: ordinary terms (priors on turntable angles, motion, annotation).
- Hard: a fixed block, or a manifold that cannot leave the constraint.
- Bounds: `SparseLM::setBounds()`, lower <= x <= upper element by element, on kept blocks of doubles (a
  double, `Vector<double, N>`, `Eigen::VectorXd`). Projected steps: an element at a bound with the cost falling
  outwards is held there for the step (its row and column cleared from the reduced system, so the others are
  solved as though it were fixed), and a step that would cross a bound stops at it; the step is judged against
  what the model promised for the step taken, not the uncut one. Convergence is judged on the
  gradient of the elements free to move. `heldAtBounds()` and `isHeldAtBound()` say which ended on a bound;
  `covariance()` ignores the bounds. `solveLM()` has none yet.

### Models known only by simulation

When residuals come from running a model (a servo, a robot in MuJoCo), `numericJacobian()` gives the Jacobian
by central or forward differences, stepping copies of the state through its `Manifold`, with a step for each
unknown: large enough to see past encoder steps, contacts and a simulation's own noise. Given the bounds too,
it never calls the residual outside them (next to a bound it takes the difference on the inside).
`SparseLM::Accumulator::addElements()` adds such a residual vector element by element, each with its own
kernel weight. `examples/exFitServo.cc` fits a servo's delay, lag and offset this way: from 600 readings in
0.3 degree encoder steps it finds the delay to 0.1 ms. A delay between samples must keep the simulation
continuous in it (interpolate the logged command): rounding to the nearest sample makes the differences
meaningless, and the fit stops at a wrong answer.

## The large solver

`SparseLM` uses the same accumulator idea, with blocks known at run time. A block is an object of the caller's,
registered by reference and moved in place:

```cpp
SparseLM problem;
for(auto &pose : poses) poseIds.push_back(problem.addBlock(pose));              // any type with a Manifold
for(auto &point : points) pointIds.push_back(problem.addBlock(point, Eliminate::Schur));
problem.setFixed(poseIds[0], true);                // gauge; can change between solves
problem.group(0).kernel = RobustKernel::huber(1.5);

SolveReport report = problem.solve(options, [&](auto &acc) {
  for(const auto &obs : observations) {
    // ... r, Jpose, Jpoint from reprojectionResidual() ...
    acc.add(0, r, sigma, acc.block(poseIds[obs.view], Jpose), acc.block(pointIds[obs.point], Jpoint));
  }
});
```

- No Jacobian is stored: each `add` goes straight into the normal equations, kept in blocks.
- Blocks marked `Eliminate::Schur` (points; up to 3 degrees of freedom) are eliminated first. A term may depend
  on only one of them; this is checked.
- Blocks marked `Eliminate::Sparse` are eliminated by a sparse factorisation: for many small blocks linked
  sparsely to each other and densely to the rest, such as the offsets of a mesh's vertices (see below). A term
  may depend on any number of them, but not on a Schur block as well.
- An eliminated block linked to many rows of a dense reduced system (64 or more), such as a surface sample seen
  by many views, is taken off with others in a batch: their links, scaled by each block's Cholesky factor, are
  gathered into a panel and subtracted by one symmetric rank-k update. A batch grows while that costs at most
  four times taking its blocks off pair by pair. Points linked only to poses (3 and 6 unknowns, as in bundle
  adjustment) are left to the pair-by-pair update, which has a fixed-size path as fast as the batch. The result
  is the same to rounding, and the same bits each run. On EnkiVision's joint adjustment of a surface (2026-12-23,
  one thread: per view a pose and a light, 3,588 grey samples each seen by about 40% of the views, landmarks),
  the whole run went from 61 s to 31 s with 74 views (1,185 kept unknowns) and from 1,003 s to 415 s with 291.
- Everything else (poses, scalars such as biases, calibration) stays in the reduced system, in blocks of any
  size. A term may link any number of them.
- The reduced system is factorised densely when it is small (up to 1,500 unknowns) or mostly full, and
  sparsely otherwise; the solver measures how full it is and chooses (`setDenseLimits()`, `isDense()`,
  `reducedFill()`). The sparse ordering is kept while the pattern of blocks is unchanged.
- `timings()` says where a solve's time went.
- `setThreads(n)` forms a dense reduced system on n threads (0: Ravl2's default, `Threads.hh`; 1, the default:
  the calling thread only). Each thread takes its own columns of the reduced system and goes through the
  eliminated blocks in the same order, so every sum is made in the same order and the result is the same to the
  bit for any count. The term function, factorising and a sparse reduced system stay on the calling thread.

### A table seen from 202 views

EnkiVision's reconstruction of a table from phone video (2026-12-26; 202 views, 45,539 points, 694,474
observations, each point seen by 15 views on average and up to 284), at COLMAP's solution with the poses and
points disturbed, Huber(2), two poses held. The reduced system has 1,200 unknowns and is dense; taking the
points off it means 17 million 6 x 6 updates an iteration. On dragon (Ryzen 9 7950X, 16 cores) while it was busy
with other work (load about 68 on 32 CPUs), so the times vary by 10% or so. Ten iterations, one thread:

| | Forming the reduced system | Whole solve |
|---|---|---|
| Before (Eigen's product into the strided block) | 26.3 s | 33.4 s |
| The 6 x 6 update written out | 13.6 s | 19.2 s |

Five iterations with the update written out, by `setThreads()`:

| Threads | Forming the reduced system | Linearising (the term function) | Factorising | Whole solve |
|---|---|---|---|---|
| 1 | 11.3 s | 3.2 s | 1.0 s | 15.7 s |
| 2 | 5.5 s | 3.3 s | 1.1 s | 10.1 s |
| 4 | 3.4 s | 3.6 s | 1.1 s | 8.3 s |
| 8 | 2.9 s | 3.5 s | 1.1 s | 7.7 s |
| 16 | 2.8 s | 3.7 s | 1.1 s | 7.8 s |

Beyond four threads the busy machine had few cores to spare, and the updates are limited by reaching the 11.5 MB
matrix more than by arithmetic (telling the compiler the pointers don't overlap, `__restrict`, let it vectorise
the update and gained nothing). Calling the term function, on the caller's thread, is then the larger part. The
final cost was the same to the bit in every row.

### Sparse factorisation and CHOLMOD

Eigen's own sparse Cholesky is good for very empty systems (chains, grids) and poor for fuller ones: on a
bundle adjustment of 600 poses, whose reduced system is 36% full, it takes 4.5 s an iteration against 0.76 s
for a dense factorisation (2026-12-23). So without CHOLMOD, systems that are at least 10% full and have up to 6,000 unknowns
are factorised densely.

Building with `-DRAVL2_WITH_CHOLMOD=ON` (off by default) uses CHOLMOD's supernodal factorisation from SuiteSparse
for everything above the always-dense size. Two things to know before turning it on:

- **Licence.** CHOLMOD's supernodal module is GPL (the rest of CHOLMOD is LGPL). A program linked with it has to
  be distributed under the GPL.
- **Repeatability.** The arithmetic is done by the BLAS CHOLMOD was built on. For the same bits on each run,
  keep it to one thread (`OPENBLAS_NUM_THREADS=1`); results can differ between processors.

### Repeatable and fast numerics

`SparseLM` is Repeatable by default: the same bits on every run of a build, whatever its thread count, which is
what benchmarks and checks against earlier results want. `setNumerics(NumericsMode::Fast)`, or
`setDefaultNumerics(NumericsMode::Fast)` (`Numerics.hh`) for every solver whose mode is left at Default, trades
that for speed, for real-time use and quicker test runs. A dense reduced system is factorised in blocks of 512
columns (`DenseCholesky.cc`): each block factorised, the panel under it solved, and the trailing matrix updated in
strips shared among the solver's threads (`setThreads()`; each strip is worked the same way whichever thread
takes it, so the bits don't depend on the count). The steps are Eigen's, built for AVX2 and FMA on x86-64
processors that have them (`DenseCholeskyFast.cc`, chosen at run time; one binary still runs on any x86-64), and
for the baseline elsewhere (`DenseCholeskyKernels.cc`; ARM's NEON). On Apple's systems the panels and updates go
to Accelerate, part of macOS, which uses the chips' matrix units and threads of its own (`VECLIB_MAXIMUM_THREADS`,
not `setThreads()`). Systems under 1,024 unknowns, and any solved on one thread, are factorised in one block (on
one thread that is 10 to 25 % faster than blocks). Sparse factorisations are the same in both modes.

Factorising and solving alone (dragon, 32 CPUs, 2027-01-02, load 4 to 13; fastest of 2 or 3):

| Unknowns | Repeatable | Fast, 1 thread | Fast, 8 threads | Fast, 16 threads |
|---|---|---|---|---|
| 1,500 | 0.041 s | 0.016 s | 0.015 s | 0.015 s |
| 3,588 | 0.56 s | 0.22 s | 0.10 s | 0.10 s |
| 6,000 | 2.6 s | 1.0 s | 0.32 s | 0.30 s |
| 11,172 | 16.4 s | 6.2 s | 1.6 s | 1.4 s |

Past 8 threads little is gained: the diagonal blocks and panels are factorised on one thread.

EnkiVision measured Accelerate in blocks on an M1 Max (2027-01-02, with its own copy of the steps): 11,172
unknowns factorised in 1.1 s against Eigen's 10.1 s, and a whole office-map solve in 112 s against 755 s, camera
places within 1e-10 m of Repeatable's. The table below is the earlier, unblocked, single-threaded Fast.

Factorising alone, one core (dragon, 2026-12-27, loaded; fastest of 5):

| Unknowns | Repeatable | Fast | LAPACK (OpenBLAS), not used |
|---|---|---|---|
| 1,500 | 0.086 s | 0.040 s | 0.025 s |
| 3,588 | 0.99 s | 0.41 s | 0.27 s |
| 6,000 | 4.7 s | 1.8 s | 1.2 s |

Whole solves, `benchmarkCeres` and `benchmarkCeres --fast` (dragon at rest, 2026-12-27, one core,
`OPENBLAS_NUM_THREADS=1`), time per iteration:

| Problem | Repeatable | Fast | Ceres dense Schur | Ceres sparse Schur |
|---|---|---|---|---|
| 15 poses, 300 points (78 unknowns) | 0.68 ms | 0.68 ms | 0.99 ms | 1.03 ms |
| 50 poses, 1,500 points (288) | 5.48 ms | 5.27 ms | 7.26 ms | 7.52 ms |
| 600 poses, 20,000 points (3,588) | 729 ms (36.5 s) | 385 ms (19.3 s) | 777 ms | 335 ms |

The final costs are the same in both modes to every digit shown. Small systems gain nothing: forming them,
not factorising, is the time.

Fast's results agree with Repeatable's to rounding: on a 40-pose bundle adjustment with wrong matches, the same
iterations, points within 1e-14 and the cost within 1e-11 (the test "SparseLM's fast numerics agree with its
repeatable numerics"), and the blocked factorisation agrees with Eigen's to 1e-12, with the same bits for any
thread count ("The blocked dense Cholesky agrees with Eigen's"). LAPACK through OpenBLAS would be faster still on
Linux, but OpenBLAS starts threads of its own unless told not to, for the whole process, and it would bring back
a dependency Ravl2 dropped; not done. The linker keeps one copy of each template, so
the AVX2 file renames Eigen and the test `ravl2.fast_cholesky_symbols` checks that it shares no code with the rest.
`benchmarkCeres --fast` times whole solves in Fast.

### Measured against Ceres

`examples/benchmarkCeres.cc` (built where Ceres is installed) solves the synthetic problem of
`test/SyntheticBundle.hh` with both: the same residual and Jacobians, the same pose update (given to Ceres as a
manifold), Huber(2) in sigmas, the same stopping tolerances, two poses held, one thread. Both reach the same cost,
pose error and point errors (to every digit shown, except the largest, where neither has converged in 50
iterations and Ceres's cost is 0.05% lower). Measured 2026-12-23 at `70eacd4` on dragon (GCC 13, release, one
core; Ceres 2.2 from Ubuntu with SuiteSparse and OpenBLAS, `OPENBLAS_NUM_THREADS=1`); time per iteration, with
the whole solve in brackets:

| Problem | `SparseLM` | with CHOLMOD | Ceres dense Schur | Ceres sparse Schur |
|---|---|---|---|---|
| 15 poses, 300 points (25 iterations) | 0.73 ms (18 ms) | same (dense) | 0.98 ms (25 ms) | 1.02 ms (26 ms) |
| 50 poses, 1,500 points (36; Ceres 34) | 6.1 ms (221 ms) | same (dense) | 7.8 ms (264 ms) | 7.6 ms (258 ms) |
| 600 poses, 20,000 points (50) | 0.76 s (38 s) | 0.47 s (24 s) | 0.80 s (40 s) | 0.36 s (18 s) |

So `SparseLM` is 20 to 30% faster per iteration than Ceres up to some hundreds of poses, where the reduced system
is factorised densely, and with CHOLMOD within 30% of Ceres's sparse Schur at 600 poses (without it, about twice
as slow). The ratios are those of the earlier measurement (before `Eliminate::Sparse`), with fewer iterations.

Run again on 2026-12-26 with the 6 x 6 update written out (one thread), while dragon was busy with other work
(load about 68 on 32 CPUs), so every time is longer than above: 50 poses, 12.4 ms an iteration against Ceres's
24.8 ms (dense Schur) and 23.5 ms (sparse); 600 poses, 1.84 s against 1.30 s and 0.72 s. At 600 poses most of
`SparseLM`'s time is now factorising the dense reduced system of 3,588 unknowns (Eigen's Cholesky, about 1 s an
iteration in that run; forming it went from about 0.8 s to 0.5 s, 0.2 s on 4 threads). Not yet re-measured on a
quiet machine.

### Mesh offsets: `Eliminate::Sparse`

Refining a surface gives one scalar for each vertex (its offset along the normal), linked to its neighbours by
smoothness terms and by sharing triangles, and to about half the poses by the data terms. The offsets alone make
a very sparse system; with the poses they do not. So they are eliminated as a group: their own matrix is
factorised sparsely (Eigen's SimplicialLLT, which is good at exactly this), and their links to the kept blocks
(poses, per-view gains, global scalars) are taken onto a reduced system that is small and dense.

```cpp
for(auto &h : offsets) offsetIds.push_back(problem.addBlock(h, Eliminate::Sparse));
// a data term on a triangle: one pose, three offsets, and whatever else it needs
acc.add(0, r, sigma, acc.block(poseId, Jpose), acc.block(o0, J0), acc.block(o1, J1), acc.block(o2, J2), acc.block(biasId, Jbias));
```

Memory is 16 bytes for each kept unknown times each offset (280 MB for 20,000 offsets and 875 kept unknowns), so
this suits few kept unknowns, up to a few thousand. No CHOLMOD is needed.

Timed on a synthetic problem with EnkiVision's pattern (`test/SyntheticMesh.hh`: 110 views each seeing about
half the mesh, a depth, a position and a photometric term for each triangle seen, a pose and a gain and offset
for each view, one depth bias; 875 kept unknowns), one thread, on dragon while it was busy with other work:

| Vertices | Terms each pass | Each iteration: terms | eliminating | factorising | 
|---|---|---|---|---|
| 1,369 | 0.5 million | 0.05 s | 0.06 s | 0.01 s |
| 5,476 | 2 million | 0.17 s | 0.26 s | 0.01 s |
| 19,881 | 7 million | 0.87 s | 1.1 s | 0.02 s |

### Covariance

After a solve, `computeCovariance(terms)` factorises the reduced system without damping. `covariance(block)`
gives the marginal covariance of any block, kept or eliminated (a point, a mesh offset), in the step of its
manifold, and `covariance(a, b)` that between any two: a point and a pose that sees it, two points, two
heights of a mesh. It is the same whether or not other blocks were eliminated. Between kept blocks it is read
from what `computeCovariance` worked out; with an eliminated block it is worked out when asked for, from the
kept blocks its terms link it to. It returns false when the system is singular, such as when no
pose is held to fix the gauge. Use: the weakest views of a reconstruction are those whose poses have the
largest covariance.

### Blocks of run-time size

`addBlock(Eigen::VectorXd &)` registers a vector of up to 255 numbers whose size is known only at run time
(the coefficients of a model chosen in a configuration file). A term gives its Jacobian for it as a
`Matrix<double, M, Eigen::Dynamic>`. Such blocks cost more to add to than fixed-size ones, so keep fixed sizes
where the size is known. They can be kept or `Eliminate::Sparse`, not `Eliminate::Schur`.

### Problems that change between solves

`removeBlock(block)` forgets one block and frees its handle for the next `addBlock()`; the other handles, the
term groups and the damping are kept. So a window can slide along a track without the caller renumbering
anything. What the removed block's terms said about the others is lost, unless the block leaves by
`marginalise()` instead.

`marginalise(blocks, terms, group)` linearises the terms on `blocks` at the current state, eliminates `blocks`
from them (the Schur complement, with a pseudo-inverse for directions nothing fixes), and keeps the result as a
quadratic prior on the blocks they were linked to: r = r0 + L·δ, δ being how far each of those has moved since
(`Manifold::local()`). Every later solve and `computeCovariance()` adds it, in the term group given (give it one
with the plain kernel). Then `blocks` are removed. Priors on the blocks that leave are folded into the new one,
so a sliding window keeps one prior; `removeBlock()` of a block a prior is on marginalises it out of the prior.
It returns false, changing nothing, if the blocks are linked to a Schur block (a point a leaving pose saw:
marginalise the point too, or drop its term first) or to one whose `Manifold` has no `local()`.

With linear terms it is exact: a window of four points sliding along a track, marginalising the oldest each
time (moved off its optimum first), ends where solving the whole track at once does, to 1e-9. On a loop of
poses, marginalising three at the optimum leaves the others there and their covariances unchanged (1e-6). With
non-linear terms the prior is fixed at the state it was made at, as in any sliding-window filter: solve first.
`priorResidual()` in `Residuals.hh` remains for a prior the caller makes (from `covariance()`).

### Timing at the size of a model-building problem

110 poses, a mesh of 5,476 vertices (valence 6) as offsets along their normals with each view seeing about half
of it, 4,000 landmarks (`Eliminate::Schur`), a gain for each view, a depth bias and one camera's intrinsics.
Each pass has 108,000 reprojection terms, 1,001,000 point-to-plane depth terms on triangles (a pose, three
offsets and the bias each), 55,000 photometric terms and a smoothness term for each vertex. One thread, Eigen's
factorisation (no CHOLMOD), a synthetic problem:

| Offsets registered as | Kept system | Time an iteration | Of which | Peak memory (solver) |
|---|---|---|---|---|
| `Eliminate::Sparse` | 774 unknowns, dense | 1.0 s | terms 0.3 s, landmarks 0.4 s, offsets 0.25 s, factorising 0.01 s | 155 MB |
| `Eliminate::No` | 6,250 unknowns, sparse | 2.5 s | terms 0.5 s, landmarks 0.5 s, factorising 1.6 s | 280 MB |
| `Eliminate::No`, factorised densely | 6,250 unknowns | 3.9 s | factorising 2.9 s | 680 MB |

Both arrangements reach the same answer. `Eliminate::Sparse` is the one to use when views see a large part of
the mesh: the offsets' links to the poses are then nearly full, and keeping the offsets makes a large system
that is not very empty. Covariances of the kept blocks took a further second.

### What is not done

- A prior from `marginalise()` keeps the state it was made at (no first-estimate Jacobians are imposed on the
  terms that remain, so a window that moves a long way can become a little overconfident).
- `Eliminate::Sparse` leaves a dense kept system. Eliminating a connected mesh links every kept block that sees
  it to every other, so this is in the mathematics, not the code. With many poses that each see little of the
  mesh, register the offsets as `Eliminate::No`: the whole system is then stored and factorised sparsely. When
  each view sees much of the mesh that is the slower arrangement; see the timing above.
- The report's `weakestPivot` when CHOLMOD factorises the kept system (NaN; Eigen's factorisation gives it).

Planned work is listed in `ROADMAP.md`.

### Scale from pictures alone

A reconstruction from pictures alone (video without depth) is known only up to a similarity. Holding the first
camera leaves one free direction, the scale. `SparseLM` copes with it: with nothing to fix it, the solve
converges and the scale hardly moves (a 150-point, 15-view bundle started 30% too large: the baseline moved
0.6% with `DampingScale::Identity` and 0.13% with `Diagonal`; `test/test_Similarity.cc`). To set it, add a
`centreDistanceResidual()` or `distanceResidual()` with a measured length; to hold it, the same with the current
length and a small sigma. Pieces solved separately are joined by a `Similarity3` unknown with `similarityPoseResidual()` over cameras they
share and `similarityPointResidual()` over points; `fitSimilarity()` (Umeyama) gives a start.

## Two views and calibration

**Fundamental matrix** (`FundamentalMatrix.hh`). `FundamentalMatrix` holds F as U diag(1, s, 0) Vᵀ, so it has
rank 2 by construction and 7 degrees of freedom; its `Manifold` steps U, V and s. `fitFundamental()` is the
normalised eight-point fit, `fitRobust(F, second, first, options, rng)` is RANSAC over it followed by a
refinement of the Sampson distances on the inliers, and `sampsonResidual()` is the term for your own problems.
Image points are (row, col), and p2ᵀ F p1 = 0.

**Essential matrix** (`EssentialMatrix.hh`). For calibrated cameras: `EssentialMatrix` holds the rotation and
the direction of translation between two views (5 degrees of freedom; the distance cannot be found).
`fitRobust(E, camera2, second, camera1, first, options, rng)` takes image points and thresholds in pixels, and
`E.pose()` is the pose from the first camera's frame to the second's with a translation of length 1. Samples
are of five matches, solved by `fitEssentialFivePoint()` (up to ten matrices each; `ransac()` scores every one,
from a fit that returns `RansacCandidates`), so planar scenes work. Of the four poses a matrix allows, the one
with the points in front of both cameras is taken, and a match that meets behind either camera counts as an
outlier: for points on a plane a second matrix fits as well as the true one, and only that tells them apart. The
eight-point `fitEssential()` is still there; it fails for points on a plane. Views that differ only by a rotation
give no direction.

**Starting from two views** (`TwoViewStart.hh`). `startTwoViews(camera2, second, camera1, first, options, rng)`
gives the motion between two views (the translation of length 1) and the inliers triangulated in the first
camera's frame, with their parallax. It fits both an essential matrix and a homography and scores each over all
matches (ORB-SLAM's scores; the homography is taken when its share is above 0.45). The homography matters for a
plane filling the picture with little parallax: on a box face 2 m away seen from 10 cm apart, over 20 trials,
the essential matrix's translation direction was 30° out on average and the homography's 1.4°; from 30 cm
apart both were within 0.6°. A homography allows two motions that often explain two views of a plane equally
well (Longuet-Higgins); then `ambiguous` is set and `alternative` holds the other, for a third view to decide.
In the short-baseline trials it was set every time, and the motion chosen was the true one every time.
`status` says why a start was refused: too few matches, no model, no motion (a camera that only turned), or too
little parallax (wait for the camera to move further).

**A camera's pose from known points** (`PoseFromPoints.hh`). `poseFromPoints(camera, seen, points, options,
rng)` takes (row, col) image points and the model points they match, some wrong, and gives the pose taking the
model into the camera's frame (x_cam = R X + t, as `startTwoViews()`), the matches that agree, the robust score,
the covariance of the pose and whether it is weakly fixed. Samples of three are solved by `solveP3P()` (every
pose, up to four; written from Persson and Nordberg's Lambda Twist, ECCV 2018: the three distance equations as
quadrics, a cubic to make a combination of two degenerate, which splits into two planes; each solution polished
by Gauss-Newton). RANSAC's pose is refitted with `solveLM()` to its agreeing matches (Huber), which are then
chosen again. Flat or distant objects allow a second pose, the tilt mirrored about the line of sight: other P3P
solutions of samples of the agreeing matches are scored, the two best refitted, and the best distinct one is
given as `alternative`, with `ambiguous` set when it explains more than 0.75 of as many matches. If it scores
better it becomes the answer. Repeatable with a seed; nothing is allocated per sample.

`options.sigma` is the matches' spread, and the threshold is 2.45 sigma: set it to the data's real spread. On
EnkiVision's table problem (a phone round a table, 202 views, 867 to 8,859 matches each, 38 to 95% right,
against the poses of COLMAP's bundle adjustment; 2026-12-26), with sigma 3 px every view came within 0.1
degree (median 0.005, worst 0.072) and the camera centre within 0.03 units, in 3.3 ms a view; OpenCV's
`solvePnPRansac` with its defaults: median 0.009, worst 0.12 degree, 2 views over 0.1, 5.5 ms. With sigma 1 px
(the threshold 2.45 px, on matches whose spread is wider) 14 views were over 0.1 degree, the worst 0.30.
Not yet: a prior pose to try first, an order on the matches (best first), and known gravity (two points then do).

**A start from many views** (`ManyViewStart.hh`). Two views of an object that fills a small part of the picture
can't fix the turn between them (a turn tens of degrees out explains the matches nearly as well), so
`startManyViews(camera, sightings, options, rng)` takes tracks over several views ({view, track, (row, col)}, with
gaps and wrong tracks) and gives each view's pose and each track's point, up to scale (the first posed view is
the world, the points' centre at a distance of 1). The core is a set of views with many tracks seen in all
(scored by tracks times the square root of views); RANSAC with a least median score on its affine subspace (samples of four tracks) leaves out the wrong
tracks; the affine factorisation (Tomasi and Kanade) made metric for scaled orthographic cameras gives the turns
and the depth-reversed twin; each is refined with perspective by `SparseLM`, the other views posed with
`poseFromPoints()` and the other tracks triangulated, outwards. A core over a short arc fixes its depths poorly,
and views posed from a shape with the wrong depths come out turned more the further they are from it; with
`coreRelief` (off by default) each refined core is also continued with its depths scaled by -1.5 to 2.5. Three
cores are tried,
and then starts along the bas-relief family about the best (its depths along a view's line of sight scaled by -1.5 to 2.5, the views posed
again), since a small object's fits lie in a long shallow valley with more than one minimum. The best robust
score wins; `twinPoses` and `twinScore` are the best fit more than 10 degrees from it, and `toldApart` says
whether it is worse by more than 20 sigma^2.

Measured on synthetic held objects (a box 4 to 18 cm across, 0.6 to 0.8 m away, 10 views turning 25 to 150
degrees, 300 points on its faces seen while their face is towards the camera, 10% of sightings missing, 30% of
tracks wrong; 30 scenes for each turn; the turn between the first and last views):

| noise | | within 10 degrees | told apart, and then right | search missed the truth's better minimum | time |
|---|---|---|---|---|---|
| 0.3 px | | 117 of 120, 98% | 113 of 114 | 2 | 0.7 to 0.8 s |
| | `coreRelief` on | 119, 99% | 116 of 117 | 0 | 1.5 to 1.8 s |
| | before (2026-12-26) | 109, 91% | 106 of 116 | 11 | 0.6 to 0.8 s |
| 1 px | | 96 of 120, 80% | 80 of 93 | 6 | 0.7 to 0.8 s |
| | `coreRelief` on | 104, 87% | 78 of 83 | 2 | 1.5 to 1.8 s |
| | before | 88, 73% | 78 of 95 | 10 | 0.6 to 0.8 s |

From the true poses it ends within 10 degrees in 120 and 113 of 120. "Before" chose the core with the most views
(views times the square root of tracks): 9 or 10 views with 12 to 26 tracks seen in all, a third of them wrong,
left too few right tracks to factorise, and views posed from a short arc's shape came out turned (the
Mac's review, LSQ-5). Over 600 scenes like the unit test's (10 views over 50 degrees, 200 points, 0.3 px, 30%
wrong), wrong answers went from 32 (23 of them told apart) to 12 (7) with the scoring, and to 4 (2) with
`coreRelief` too, at about 2.2 times the time. `coreRelief` is off by default because on real tracks (below) it
changed nothing.

With 80 points (about 15 seen in each view) it takes 0.3 s and is within 10 degrees in 87% (0.3 px) and 54%
(1 px). At 1 px, about half the wrong answers fit the data at least as well as the minimum next to the truth: the
data can't fix the turn, and only finding that minimum as the twin would show it. When a turn of 90 degrees or
more leaves the first and last views with few tracks in common, the views far from the core can settle into the
other twin's shape (the error growing along the sequence); building view by view, with `poseFromPoints()` and
`SparseLM`, suits those.

On real tracks (EnkiVision's objects turned in the hand, 146 stretches of 4 to 10 views, 30 to 90 tracks seen in
every view, sigma 2 px; 2026-12-26) it was within 10 degrees in 50 (about 35%, against 21 to 38 degrees off in
the median for a factorisation alone). With the core chosen for tracks, 51 against 53 for the old code run alongside,
at the same speed; with `coreRelief` too, 50 at 2.2 to 3 times the time: there the search had missed no better
minimum to begin with. Refining from the reference poses did little better (62), and wherever
ours was wrong and that was right, the tracks fitted ours at least as well: those tracks don't fix the turn, and
the search is not what limits it. `toldApart` was right in 39 of the 88 where it was set, and no margin made it
reliable (13 of 21 at 200 sigma^2): when the tracks prefer a wrong turn, scores can't show it. Something
systematic of a pixel or two (distortion, rolling shutter, drifting features) outweighs the perspective that
fixes a small object's turn; plain noise of 1 px doesn't (as the synthetic figures show).

**Rotation averaging** (`RotationAveraging.hh`). For rooms and maps: from the relative turns of pairs of views
(two-view geometry, wrong pairs among them), one rotation for each view. Each component of the graph of pairs
is solved alone, its first view holding the frame, and a view in no pair has none.

```cpp
std::vector<RelativeTurn> pairs;          // R_second = turn R_first, world to camera
pairs.push_back({i, j, R_j_from_i, double(agreeingMatches)});
const RotationAveraging result = averageRotations(pairs, views);
// result.rotations[v] (optional), result.errors[p] (radians), result.inliers[p], result.components[v]
```

All from the papers. The start is a spanning tree: first the one of the pairs that close the most consistent
triangles (three turns composing to within 5 degrees of none; a wrong pair seldom closes one, after Enqvist,
Kahl and Olsson, 2011), the heavier first among those closing as many; then 99 more drawn at random favouring
the same pairs, keeping the tree the most pairs agree with (RANSAC over trees, Govindu 2006). From there,
L1 on the pairs' errors and then a Geman-McClure kernel, each by iteratively reweighted least squares on the
rotations' tangent space (Chatterjee and Govindu, 2013 and 2018): each step solves the graph's Laplacian, a
sparse system of one unknown per view, for the three axes at once. The kernel's scale comes from the data (1.5
times the median error after L1). Last, a view that fewer than half its pairs agree with takes the rotation that
most of them agree with, if there is one, and the kernel stage runs again: L1 and the kernel follow the
majority, so a view most of whose pairs are wrong ends up wrong without it. No random choice outside the seeded
trees: the same bits each run.

On synthetic graphs (100 views, about 20 pairs each, turns with 1 degree of noise, some replaced by random
turns; 20 graphs each), every view was within 2 degrees of the truth (the worst within 1.5) with 10%, 30% and
40% wrong; with 50% wrong, 3 of 20. Building it up, by graphs all within 2 degrees with 30% and 40% wrong: the
best-supported tree alone, 16 of 20 with 30% (40% not measured); with the RANSAC trees, 18 and 9; with the
triangles, 18 and 12; with the repair, 20 and 20.

Sparser graphs, about 8 pairs a view (as a room's may be), are harder: some views have no more right pairs than
wrong, and nothing can tell which are right. Of 2,000 views (20 graphs), 12 were more than 2 degrees off with 10%
and with 20% wrong, and 52 with 30% (288 with only the best-supported tree: there the RANSAC trees matter). Most
of those had no more right pairs than wrong, or were just past 2 degrees from noise; a few were far off though
their own pairs were mostly right: a small group of views tied to the rest only by wrong pairs turns as one.
At the large end (600 views, about 20,000 pairs, 30% wrong) every view was within 0.61 degrees in all 20 graphs,
taking about 1.3 s each on one thread on a busy dragon.


On EnkiVision's table (2026-12-26: 202 views, 17,595 pairs from two-view geometry, weighted by agreeing matches,
84% within 5 degrees of the reference): every view within 0.70 degrees of the reference rotations (COLMAP's, from
a bundle adjustment), median 0.16 degrees, in about 0.5 s on one thread. All 14,738 pairs within 5 degrees of the
reference were inliers (3 sigma, 6 degrees), and 3.6% of the inliers were beyond 5 degrees. The best-supported
tree alone was 180 degrees off in places; weighting by matches rather than equally took the worst view from
0.84 to 0.70 degrees; a fixed kernel scale of 1 degree gave 0.61, of 5 degrees 0.90.

**Camera intrinsics** (`CameraIntrinsics.hh`). Including it makes `PinholeCamera0`, `1`, `2`, `3`, `4` (OpenCV's
model) and `PinholeCameraFisheye` usable as unknowns: a step adds to (fx, fy, cx, cy, coefficients...).
`PinholeCamera2`'s k3 and k5 are scaled to the normalised image plane (see the header).
`reprojectionResidual()` gains an overload with the Jacobian with respect to the camera. That Jacobian is
analytic for every camera here (3 to 76 ns; central differences took 25 ns to 43 us, the fisheye's the most), so
intrinsics can be refined live as well as calibrated. A camera type of your own without a `jacobian()` in its
`CameraIntrinsics` gets central differences (`projectIntrinsicsJacobianNumerical()`, also there to check one).
The header shows calibration from chart views with `SparseLM`; `test/test_TwoViewCalibration.cc` runs one. To
hold a parameter, add a prior on it. Not included: finding the chart, and the starting poses (use a pose from
four or more corners).

## Extending it

| To add | Do |
|---|---|
| A new kind of unknown | Specialise `Manifold` |
| A new measurement | Write a residual function and its Jacobian check |
| A new robust kernel | Add a `Kind` |
| A new constraint | A prior term, a fixed block, or a manifold |
| A new linear solver | Implement the solver concept of `SparseLM` |

## Ceres

Ceres is not used. The design does not sit on top of it (Ceres wants stored cost functions), the small solves
are faster natively, and the large ones are on a par (table above).

## Threading

Solvers and workspaces are not thread-safe; use one per thread. Kernels, manifolds and residual functions are
pure and can be called from any thread.
