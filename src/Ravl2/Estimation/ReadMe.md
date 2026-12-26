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

### Feet that move while planted

Checked by EnkiKinematics on simulated DogBot gaits (a trot and a learned walk, 0.5 m/s, 250 Hz, 200 landings,
20 noise seeds; 2026-12-26). With feet truly fixed the filter is consistent: NEES per degree of freedom near 1
(tilt 0.9, all 15 states 1.1 to 1.5), NIS 1.0, the 0.997 gate passing 99.7%, tilt to 0.4 degrees, velocity to
0.01 m/s; feet coming and going through `resetFootPosition()` gave no trouble, and float matched double. About
20 us a step for a prediction and four feet's updates in double, 12 us in float (27 states, a desktop CPU).

Real feet roll and slip. The centre of a ball foot of 28 mm radius moves 7 to 15 mm in each stance. With no walk on the
feet the filter was badly overconfident (tilt off by 3.5 to 6.7 degrees, tilt NEES 100 to 570) while its NIS
stayed under 2, so the NIS alone hardly shows it. So:

- `imuPredict()` requires a walk for the extras (`extraWalk`) whenever there are any. 0.03 m per root Hz made
  tilt consistent; velocity was then off by 0.04 to 0.06 m/s and position drifted 15%.
- `extraVelocity` puts in what is known of a foot's motion: a ball's roll, (w_shin x r_up) in the world frame.
  That brought velocity to 0.02 to 0.04 m/s and drift to 11 to 15%; the rest is probably slip, not separated.
- `updateBodyVelocityFromFoot()` has no walk to absorb a roll it doesn't know: give it far more noise than the
  sensors suggest (0.06 m/s was too little there).
- Contact must be known on time: a foot used 20 ms after it lifted cost little in the trot and a great deal in the
  learned walk (0.22 m/s, 33% drift), and the gate refused under 1% of such readings.

**Heading: a known fault.** Nothing measures the heading of the body and its feet together, yet the filter gains
information about it. EnkiKinematics saw the heading overconfident even with fixed feet (NEES 2 to 4 per degree of
freedom). Standing still with feet that may slip it is far worse (review, 2026-12-26, in simulation: 200 Hz, four
feet, a foot walk of 0.01 m per root Hz): after 120 s the heading was off by 0.2 to 0.8 rad against a sigma of
0.02, and the gyro's z bias settled 2 to 7 mrad/s from the truth (0) against a sigma of 0.2 to 0.3 mrad/s, even
from a near perfect start. The Jacobians match differences; it is the extended filter's failing, linearised at
changing estimates (Huang, Mourikis and Roumeliotis on EKF SLAM consistency; Bloesch et al. 2012 for legged
robots). The cures are observability-constrained Jacobians or an invariant filter (Hartley et al. 2018): not
done yet. Until then, don't trust the heading's variance or the gyro's z bias; with feet held hard (a small walk)
it matters less. `test/test_KalmanFilter.cc` keeps the case, marked to fail.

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
- re-initialising a foot gives the covariance and correlations expected; a known foot velocity moves the foot
  without changing F; a state with feet won't compile without a foot walk;
- the heading of a robot standing still within its covariance: fails (the known fault above), marked
  `[!shouldfail]`;
- what is refused: a walk, reading or time step that isn't finite, a step back in time, variance limits not above 0.

## Not done

- Late measurements. Two ways: a delayed horizon (PX4's EKF2: the filter runs behind, IMU samples wait in a ring
  buffer, a cheap predictor gives the state now), or rewind and replay. EnkiKinematics: leave both until there is
  a log; on the XGO the IMU and the servos share a serial link, so they may be equally late. EnkiVision carries
  late detections itself.
- Tracking a pose (EnkiVision): a constant-velocity model for `std::tuple<Quaternion, centre, angular velocity,
  velocity>` and an update from a whole pose with its full 6 x 6 covariance (depth and tilt are less certain and
  correlated). Not urgent; EnkiVision would compare it with its fixed sigmas on recorded clips first.
- Interacting multiple models: not wanted (EnkiVision).
