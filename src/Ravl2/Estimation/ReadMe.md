# State estimation: Kalman filters

New code (MIT), library `Ravl2Estimation`. ROADMAP.md section 5, item 2. Reviewed in design by EnkiKinematics
(a legged robot's state) and EnkiVision (tracking), 2026-12-25.

| Header | Holds |
|---|---|
| `KalmanFilter.hh` | `KalmanFilter<StateT, RealT>`: predict, update with a gate, innovation, re-initialising a part, variance limits; `chiSquareGate()` |
| `MotionModels.hh` | Constant velocity and constant acceleration in D dimensions, noise as densities |
| `ImuModel.hh` | `ImuState<Extras...>`, `imuPredict()` (strapdown), measurements of up, feet, body velocity; `resetFootPosition()` |

## Who it is for

| | EnkiKinematics: a legged robot's state | Visual tracking (EnkiVision) |
|---|---|---|
| State | attitude, velocity, position, gyro and accelerometer biases (15), feet (+3 each) | an object's pose and its velocities (12) |
| Prediction | an IMU, 50 Hz to 1 kHz, variable time steps | constant velocity, per frame, frames dropped |
| Measurements | feet relative to the body (from servo angles), the direction of gravity, body velocity (DogBot) | a whole pose with its 6 x 6 covariance from the solver |
| Processors | Pi 4 class (XGO), Jetson Orin Nano (DogBot): double is fine, float a nice-to-have | desktop |

## The filter: `KalmanFilter<StateT, RealT = double>`

- `StateT` is any type with a `Manifold` (`LeastSquares/Manifold.hh`): a `Vector<double, N>` for an ordinary or
  extended filter, or a `std::tuple` of parts (a `Quaternion`, vectors) for an error-state one. The covariance P
  is of the state's steps, fixed size. Nothing is allocated. A default filter starts at zero and identity
  rotations with a unit covariance.
- `RealT` is the type of P and its arithmetic (float or double). Steps go through the `Manifold` in double.
- `predict(F, Q)` after the caller's model has moved `state()`: P = F P F^T + Q. `predict(Q)` for a random walk.
- `update(r, H, R, gate)`: the least-squares conventions (r predicted minus measured, H with respect to the step).
  Step -K r through the `Manifold`; Joseph's form for P. Returns whether it was used and r^T S^-1 r (NIS). A
  measurement that isn't finite, or whose S isn't positive, changes nothing. Several measurements in a step: one
  update each.
- `chiSquareGate(probability, size)` gives the gate (work it out once).
- `innovation(r, H, R)`: r, S and NIS without updating, for deciding which detection belongs to a track.
- `reinitialise<Offset, K>(G, noise)`: start part of the state afresh from the rest (a foot that has landed); its
  covariance becomes G P G^T + noise and its correlations G P.
- `covarianceOf<Offset, K>()`, `partCovariance<I>()`: the covariance of part of the state, to log or to judge
  whether it has settled.
- `setVarianceLimit()`: an optional cap on variances that nothing measures, keeping correlations.
- After an update moves an attitude by dθ, P is strictly of steps from the old attitude; the correction is of
  order dθ^2 and is left out, as in most error-state filters.
- A measurement made with the filter's help (a solve held near its prediction by a prior from it) is not
  independent of it: updating with it counts the prediction twice. Update only with measurements made without it.

## The IMU model

`ImuState<Extras...>` is `std::tuple<Quaternion<double>, velocity, position, gyro bias, accelerometer bias,
extras...>` (vectors of 3, feet as world positions). Conventions, agreed with EnkiKinematics:

- the quaternion turns body to world (as MuJoCo's framequat); world z is up; gravity is a parameter
  (`ImuSettings::gravity`, default (0, 0, -9.81)), so a slope can be tested by tilting it;
- the attitude's step is a turn in the world frame (q <- exp(dθ) q, as `Manifold<Quaternion>` steps it), so the
  heading, which legs and gravity don't measure, stays apart from tilt (Solà 2017, "global error", section 7);
- noise as densities and bias random walks, so any time step adds the right noise. `imuPredict()` refuses a step
  that isn't in (0, maxStep] or a reading that isn't finite, changing nothing: after a gap, start again.

Measurements: `updateUpDirection()` (gravity's direction in the body frame: from the accelerometer while still,
or from an IMU's own roll and pitch; its yaw never enters), `updateFootPosition<I>()` (foot I relative to the
body, from the leg's angles), `resetFootPosition<I>()` (a foot that has just landed), `updateBodyVelocity()` and
`updateBodyVelocityFromFoot()` (-(J qdot + w x foot), which measures the gyro's bias too).

Noise, two cautions. A reading rounded to steps of d (a servo's encoder, 0.24 to 0.6 degrees on the XGO) has
an error of variance at least d^2 / 12, and while the robot stands still that error repeats reading after
reading, which the filter takes as new evidence each time: be generous. An IMU's own attitude comes from the
same accelerometer as its raw readings: use one, or give both a generous noise.

## Tests

`test/test_KalmanFilter.cc`:

- a linear filter on a track at irregular times ends where a batch least-squares fit of the same data does
  (`SparseLM`), state and covariance to 1e-8; in float to 1e-4;
- consistency over 300 simulated tracks (mean NEES 4 for 4 states, mean NIS 2);
- the gate refuses an outlier and changes nothing; `chiSquareGate()` against scipy;
- a quaternion state: tilt from an accelerometer, heading left free and its variance growing;
- the IMU model's F and each measurement's H against numerical differences through the state's `Manifold`;
- a robot standing on four feet: tilt to 0.3 degrees and the gyro's bias to 2e-3 rad/s from feet and gravity;
- a body turning and accelerating with position fixes: tilt within 0.25 degrees, the heading within what the
  covariance says, biases found, the final error's NEES below the 99.9% point;
- re-initialising a foot gives the covariance and correlations expected.

## Not done

- Late measurements. Two ways: a delayed horizon (PX4's EKF2: the filter runs behind, IMU samples wait in a ring
  buffer, a cheap predictor gives the state now), or rewind and replay. EnkiKinematics: leave both until there is
  a log; on the XGO the IMU and the servos share a serial link, so they may be equally late. EnkiVision carries
  late detections itself.
- Tracking a pose (EnkiVision): a constant-velocity model for `std::tuple<Quaternion, centre, angular velocity,
  velocity>` and an update from a whole pose with its full 6 x 6 covariance (depth and tilt are less certain and
  correlated). Not urgent; EnkiVision would compare it with its fixed sigmas on recorded clips first.
- Interacting multiple models: not wanted (EnkiVision).
