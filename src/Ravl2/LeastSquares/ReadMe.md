# Non-linear least squares

New code (MIT), written for Ravl2 types. Nothing here is taken from the original RAVL `Math/Optimisation`; see
`ROADMAP.md` for why.

**Status.** Stage 1, the fixed-size solver for real-time use, is implemented (library `Ravl2LeastSquares`):

| Header | Holds |
|---|---|
| `Manifold.hh` | `Manifold` trait, `retract()`, `UnitVector`, `skew()` |
| `RobustKernel.hh` | `RobustKernel`, `robustScale()` |
| `LevenbergMarquardt.hh` | `solveLM()`, `LMWorkspace`, `LMOptions`, `SolveReport` |
| `Residuals.hh` | Residual functions with Jacobians, `whitenImplicit()` |
| `CheckJacobian.hh` | `checkJacobian()` for unit tests |
| `Ransac.hh` | `ransac()`, seeded and repeatable |
| `FitRobust.hh` | `refinePose()`, `fitRobust(Projection<RealT,2>&, ...)` |

The large sparse solver (`SparseLM`, below) is design only. Also not yet written: a manifold for camera
intrinsics (with the calibration work), an epipolar residual (with the fundamental matrix), and unknowns of
run-time size (with `SparseLM`).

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
- Bit-identical results across runs on one machine and build; single-threaded by default.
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

Provided: scalars, `Vector<RealT, N>`, `Quaternion`, `Isometry3`, `UnitVector<RealT, N>` (a homography's 9
elements: 8 degrees of freedom, no gauge penalty), and `std::tuple` of manifolds (e.g. pose + depth bias +
photometric gain and offset: 9 unknowns). `Quaternion` has `fromRotationVector()` and `rotationVector()` (the
exponential and log maps).

The convention is fixed library-wide and stated in the header: left perturbation, rotation first. For
`Isometry3` with δ = (w, v) the step is decoupled, SO(3) × R³: R ← exp(w)·R, t ← exp(w)·t + v (not the coupled
SE(3) exponential). So for a camera point x = R·X + t, ∂x/∂w = -[x]× and ∂x/∂v = I.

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
`addWithInformation` (a full information matrix). A residual is a fixed-size vector or a scalar. Implicit terms are handled
outside the solver by a free function that turns F, ∂F/∂x, ∂F/∂z and the measurement covariance into a whitened
residual and Jacobian:

```cpp
whitenImplicit(r, J, F, Fx, Fz, covZ);            // e.g. Sampson error, 1D offsets along a normal
```

### Residual library

Free functions with analytic Jacobians, on Ravl2 types and (row, col) image points:

- `reprojectionResidual` (any pinhole camera, its distortion included; Jacobians for pose and point)
- `pointToPlaneResidual`, `pointToPointResidual`
- `transferResidual` (homography)
- `priorResidual` (a Gaussian prior on a vector or a pose)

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
  bool converged() const;
  bool usable() const;
};
```

The damping follows the ratio of the actual to the predicted fall in cost (Nielsen's rule). A singular system
is reported, not thrown.

- `ws.covariance()` is the inverse of the **undamped** normal matrix at the final state, with the kernels'
  weights applied; empty if the data leaves some direction free.
- `ws.weakestDirection()` is the eigenvector of the smallest eigenvalue: the direction the data constrains
  least (e.g. sliding over a flat face seen square on). Callers can test the eigenvalue without inverting.

### Constraints

- Soft: ordinary terms (priors on turntable angles, motion, annotation).
- Hard: a fixed block, or a manifold that cannot leave the constraint.
- Bounds: not in the first version; they fit as projected steps.

## The large solver

Same accumulator idea, with blocks known at run time:

```cpp
SparseLM problem;                                  // keeps its workspace between solves
auto p = problem.addBlock(poses[i]);               // any type with a Manifold
auto x = problem.addBlock(points[j], Eliminate::Schur);
problem.setFixed(p, true);                         // gauge; can change between solves

SolveReport report = problem.solve(options, [&](auto &acc) {
  // ...
  acc.add(group, r, acc.block(p, Jpose), acc.block(x, Jpoint), sigma);
});
auto cov = problem.marginalCovariance(p);
```

- No Jacobian is stored: each `add` goes straight into block-sparse normal equations.
- Blocks marked `Eliminate::Schur` (points) must not share a term with each other; this is checked. They are
  eliminated first.
- Everything else (poses, mesh vertex offsets with their smoothness terms, calibration, per-keyframe gain) stays
  in a sparse reduced system.
- The sparsity analysis is kept while the pattern is unchanged and redone when it changes.
- The linear solver is a replaceable part (`Eigen::SimplicialLDLT` first; dense for small windows).

## Extending it

| To add | Do |
|---|---|
| A new kind of unknown | Specialise `Manifold` |
| A new measurement | Write a residual function and its Jacobian check |
| A new robust kernel | Add a `Kind` |
| A new constraint | A prior term, a fixed block, or a manifold |
| A new linear solver | Implement the solver concept of `SparseLM` |

## Stages

1. **Fixed-size solver (done):** manifolds, kernels, groups, `solveLM`, the residual library, `checkJacobian`, a
   seeded RANSAC, and wrappers (robust homography, pose refinement). The fundamental matrix is to follow.
2. **Checkpoint:** a synthetic bundle adjustment test, timed against Ceres 2.2. If the native sparse solver is
   within about twice Ceres at the sizes above, go on; otherwise model building calls Ceres directly and stage 1
   stands unchanged.
3. **`SparseLM`:** Schur elimination, marginal covariances, sliding window reuse.

This design does not sit on top of Ceres (which wants stored cost functions); Ceres would be an alternative for
one problem, not a backend.

## Threading

Solvers and workspaces are not thread-safe; use one per thread. Kernels, manifolds and residual functions are
pure and can be called from any thread.
