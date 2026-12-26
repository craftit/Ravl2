// KalmanFilter (Estimation/KalmanFilter.hh) and its motion models.

#include <cmath>
#include <random>
#include <tuple>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Estimation/KalmanFilter.hh"
#include "Ravl2/Estimation/MotionModels.hh"
#include "Ravl2/Geometry/Quaternion.hh"
#include "Ravl2/LeastSquares/NumericJacobian.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;

  //! A point moving in one dimension, its positions measured at irregular times.
  struct Track1 {
    std::vector<double> dt;// before each measurement after the first
    std::vector<double> z;
    double sigma = 0.3;
    double q = 0.8;// acceleration density

    Track1()
    {
      std::mt19937 rng(5);
      std::normal_distribution<double> noise(0.0, 1.0);
      std::uniform_real_distribution<double> step(0.02, 0.3);
      double x = 1.0;
      double v = 2.0;
      z.push_back(x + sigma * noise(rng));
      for(int i = 0; i < 30; i++) {
        const double h = step(rng);
        dt.push_back(h);
        v += q * std::sqrt(h) * noise(rng);
        x += v * h;
        z.push_back(x + sigma * noise(rng));
      }
    }
  };

  //! The filter's answer for Track1, in RealT.
  template <typename RealT>
  KalmanFilter<Vector<double, 2>, RealT> filterTrack(const Track1 &track, const Vector<double, 2> &start, const Matrix<double, 2, 2> &P0)
  {
    KalmanFilter<Vector<double, 2>, RealT> filter(start, P0.cast<RealT>());
    const Matrix<double, 1, 2> H {{1.0, 0.0}};
    const Matrix<double, 1, 1> R {{track.sigma * track.sigma}};
    auto measure = [&](double z) {
      const Vector<double, 1> r {filter.state()[0] - z};
      REQUIRE(filter.update(r, H, R).accepted);
    };
    measure(track.z[0]);
    for(size_t i = 0; i < track.dt.size(); i++) {
      predictConstantVelocity<1>(filter, track.dt[i], track.q);
      measure(track.z[i + 1]);
    }
    return filter;
  }
}// namespace

TEST_CASE("chiSquareGate gives the chi-square distribution's quantiles")
{
  // From scipy.stats.chi2.ppf.
  CHECK(std::abs(chiSquareGate(0.95, 1) - 3.84145882) < 1e-7);
  CHECK(std::abs(chiSquareGate(0.95, 2) - 5.99146455) < 1e-7);
  CHECK(std::abs(chiSquareGate(0.997, 3) - 13.93142267) < 1e-7);
  CHECK(std::abs(chiSquareGate(0.99, 6) - 16.81189383) < 1e-7);
  CHECK(std::abs(chiSquareGate(0.5, 15) - 14.33885951) < 1e-7);
  CHECK_THROWS_AS(chiSquareGate(1.0, 2), std::invalid_argument);
  CHECK_THROWS_AS(chiSquareGate(0.9, 0), std::invalid_argument);
}

TEST_CASE("KalmanFilter ends where a batch least-squares fit of the same track does, state and covariance")
{
  const Track1 track;
  const Vector<double, 2> start(0.0, 0.0);
  const Matrix<double, 2, 2> P0 = Vector<double, 2>(25.0, 25.0).asDiagonal();
  const auto filter = filterTrack<double>(track, start, P0);

  // The batch: every state an unknown, linked by the motion model's terms with the information Q^-1.
  std::vector<Vector<double, 2>> states(track.z.size(), Vector<double, 2>::Zero());
  SparseLM batch;
  std::vector<SparseLM::Block> ids;
  for(auto &s : states)
    ids.push_back(batch.addBlock(s));
  auto terms = [&](auto &acc) {
    acc.addWithInformation(0, (states[0] - start).eval(), P0.inverse().eval(), acc.block(ids[0], Matrix<double, 2, 2>::Identity().eval()));
    for(size_t i = 0; i < track.z.size(); i++)
      acc.add(0, states[i][0] - track.z[i], track.sigma, acc.block(ids[i], Matrix<double, 1, 2> {{1.0, 0.0}}));
    for(size_t i = 0; i < track.dt.size(); i++) {
      const double h = track.dt[i];
      const double q = track.q * track.q;
      const Matrix<double, 2, 2> F {{1.0, h}, {0.0, 1.0}};
      const Matrix<double, 2, 2> Q {{q * h * h * h / 3, q * h * h / 2}, {q * h * h / 2, q * h}};
      acc.addWithInformation(0, (states[i + 1] - F * states[i]).eval(), Q.inverse().eval(), acc.block(ids[i + 1], Matrix<double, 2, 2>::Identity().eval()),
                             acc.block(ids[i], (-F).eval()));
    }
  };
  LMOptions options;
  options.costTolerance = 1e-15;
  REQUIRE(batch.solve(options, terms).usable());
  REQUIRE(batch.computeCovariance(terms));
  const Matrix<double, 2, 2> P = batch.covariance(ids.back());
  CHECK((filter.state() - states.back()).norm() < 1e-8);
  CHECK((filter.covariance() - P).norm() < 1e-8 * P.norm());

  // In float, the same to float's precision.
  const auto single = filterTrack<float>(track, start, P0);
  CHECK((single.state() - filter.state()).norm() < 1e-4 * filter.state().norm());
  CHECK((single.covariance().cast<double>() - filter.covariance()).norm() < 1e-4 * filter.covariance().norm());
}

TEST_CASE("KalmanFilter's gate refuses an outlier and leaves the filter as it was")
{
  KalmanFilter<Vector<double, 4>> track(Vector<double, 4>(10.0, 20.0, 1.0, -1.0), Matrix<double, 4, 4>::Identity());
  predictConstantVelocity<2>(track, 0.1, 2.0);
  Matrix<double, 2, 4> H = Matrix<double, 2, 4>::Zero();
  H.leftCols<2>().setIdentity();
  const Matrix<double, 2, 2> R = Matrix<double, 2, 2>::Identity() * 0.25;
  const double gate = chiSquareGate(0.997, 2);
  const auto before = track;

  const Vector<double, 2> far(30.0, 20.0);
  const Vector<double, 2> rFar = track.state().head<2>() - far;
  const auto innovation = track.innovation(rFar, H, R);
  const KalmanUpdate refused = track.update(rFar, H, R, gate);
  CHECK(!refused.accepted);
  CHECK(std::abs(refused.nis - innovation.nis) < 1e-12 * innovation.nis);
  CHECK(refused.nis > gate);
  CHECK(track.state() == before.state());
  CHECK(track.covariance() == before.covariance());

  const Vector<double, 2> near(10.3, 19.8);
  const KalmanUpdate used = track.update((track.state().head<2>() - near).eval(), H, R, gate);
  CHECK(used.accepted);
  CHECK(used.nis < gate);
  CHECK((track.state().head<2>() - near).norm() < (before.state().head<2>() - near).norm());
  CHECK(track.covariance().trace() < before.covariance().trace());

  // Not finite: not used.
  const KalmanUpdate nan = track.update(Vector<double, 2>(std::nan(""), 0.0), H, R);
  CHECK(!nan.accepted);
}

TEST_CASE("KalmanFilter is consistent: its errors match its covariance over many runs")
{
  // Constant velocity in two dimensions; the normalised estimation error squared should average 4.
  std::mt19937 rng(9);
  std::normal_distribution<double> noise(0.0, 1.0);
  const double q = 1.5;
  const double sigma = 0.5;
  const int runs = 300;
  double sumNees = 0;
  double sumNis = 0;
  int updates = 0;
  for(int run = 0; run < runs; run++) {
    Vector<double, 4> truth(noise(rng), noise(rng), noise(rng), noise(rng));
    KalmanFilter<Vector<double, 4>> filter(Vector<double, 4>::Zero(), Matrix<double, 4, 4>::Identity());
    Matrix<double, 2, 4> H = Matrix<double, 2, 4>::Zero();
    H.leftCols<2>().setIdentity();
    const Matrix<double, 2, 2> R = Matrix<double, 2, 2>::Identity() * sigma * sigma;
    for(int k = 0; k < 20; k++) {
      const double dt = 0.05 + 0.01 * (k % 5);
      // The truth moves by the model's own noise: exact for a white acceleration of density q.
      const double a1 = noise(rng);
      const double a2 = noise(rng);
      for(int i = 0; i < 2; i++) {
        // Correlated position and velocity noise from the 2x2 Q, by its Cholesky factor.
        const Matrix<double, 2, 2> Q {{q * q * dt * dt * dt / 3, q * q * dt * dt / 2}, {q * q * dt * dt / 2, q * q * dt}};
        const Matrix<double, 2, 2> L = Q.llt().matrixL();
        const Vector<double, 2> w = L * Vector<double, 2>(i == 0 ? a1 : noise(rng), i == 0 ? noise(rng) : a2);
        truth[i] += truth[2 + i] * dt + w[0];
        truth[2 + i] += w[1];
      }
      predictConstantVelocity<2>(filter, dt, q);
      const Vector<double, 2> z = truth.head<2>() + sigma * Vector<double, 2>(noise(rng), noise(rng));
      const KalmanUpdate u = filter.update((filter.state().head<2>() - z).eval(), H, R);
      sumNis += u.nis;
      updates++;
    }
    const Vector<double, 4> e = filter.state() - truth;
    sumNees += e.dot(filter.covariance().inverse() * e);
  }
  const double nees = sumNees / runs;
  const double nis = sumNis / updates;
  CAPTURE(nees, nis);
  // Means of chi-square variables: 4 +- 3 sqrt(8 / 300), and 2 +- 3 sqrt(4 / 6000).
  CHECK(std::abs(nees - 4.0) < 0.5);
  CHECK(std::abs(nis - 2.0) < 0.08);
}

TEST_CASE("KalmanFilter on a rotation: tilt from an accelerometer, heading left to drift")
{
  // The state is a body-to-world rotation; the accelerometer at rest measures 'up' in the body frame. The
  // step is in the world frame (q <- exp(w) q), so up in the body is R^T u, and its Jacobian R^T [u]x.
  using StateT = Quaternion<double>;
  const Vector<double, 3> up(0, 0, 1);
  const StateT truth = Quaternion<double>::fromAngleAxis(0.5, Vector<double, 3>(0.4, -0.7, 0.3).normalized());
  KalmanFilter<StateT> filter;
  CHECK(filter.state().asVector() == Quaternion<double>::identity().asVector());
  filter.reset(Quaternion<double>::identity(), Matrix<double, 3, 3>::Identity() * 0.5);

  auto upInBody = [&](Eigen::VectorXd &out, const StateT &q) { out = q.inverse().rotate(up); };
  auto jacobian = [&](const StateT &q) {
    const Matrix<double, 3, 3> Rt = q.toMatrix().transpose();
    return (Rt * skew(up)).eval();
  };
  {
    // The analytic Jacobian matches differences through the Manifold.
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    NumericDifferences how;
    how.steps = Eigen::VectorXd::Constant(1, 1e-6);
    REQUIRE(numericJacobian(r, J, upInBody, truth, how));
    CHECK((J - jacobian(truth)).cwiseAbs().maxCoeff() < 1e-8);
  }

  std::mt19937 rng(2);
  std::normal_distribution<double> noise(0.0, 0.02);
  const Matrix<double, 3, 3> R = Matrix<double, 3, 3>::Identity() * 0.02 * 0.02;
  const Matrix<double, 3, 3> Q = Matrix<double, 3, 3>::Identity() * 1e-6;
  for(int k = 0; k < 200; k++) {
    filter.predict(Q);
    const Vector<double, 3> measured = truth.inverse().rotate(up) + Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    Eigen::VectorXd predicted;
    upInBody(predicted, filter.state());
    const Vector<double, 3> r = Vector<double, 3>(predicted) - measured;
    filter.update(r, jacobian(filter.state()), R);
  }
  // Up in the body is right; the heading (a turn about world up) is not measured, and its variance grew.
  const Vector<double, 3> found = filter.state().inverse().rotate(up);
  CHECK((found - truth.inverse().rotate(up)).norm() < 0.01);
  const Matrix<double, 3, 3> &P = filter.covariance();
  CHECK(P(2, 2) > 0.5);
  CHECK(P(0, 0) < 1e-3);
  CHECK(P(1, 1) < 1e-3);
}

TEST_CASE("KalmanFilter's variance limit holds an unmeasured direction without losing its correlations")
{
  KalmanFilter<Vector<double, 2>, float> filter(Vector<double, 2>::Zero(), Matrix<float, 2, 2> {{1.0f, 0.5f}, {0.5f, 1.0f}});
  filter.setVarianceLimit(Vector<float, 2>(100.0f, std::numeric_limits<float>::infinity()));
  for(int i = 0; i < 1000; i++)
    filter.predict(Matrix<double, 2, 2> {{1.0, 0.0}, {0.0, 0.0}});
  const auto &P = filter.covariance();
  CHECK(P(0, 0) <= 100.0f * (1 + 1e-6f));
  CHECK(P(0, 0) > 99.0f);
  CHECK(P(1, 1) == 1.0f);
  CHECK(std::abs(P(0, 1) - P(1, 0)) == 0.0f);
  CHECK(P(0, 1) > 0.0f);
  CHECK(P.llt().info() == Eigen::Success);

  // One step over the limit: that variance becomes the limit, its covariances scale by the same factor's root.
  KalmanFilter<Vector<double, 2>> once(Vector<double, 2>::Zero(), Matrix<double, 2, 2> {{1.0, 0.5}, {0.5, 1.0}});
  once.setVarianceLimit(Vector<double, 2>(100.0, 1e9));
  once.predict(Matrix<double, 2, 2> {{399.0, 0.0}, {0.0, 0.0}});
  CHECK(std::abs(once.covariance()(0, 0) - 100.0) < 1e-12);
  CHECK(std::abs(once.covariance()(0, 1) - 0.25) < 1e-15);
  CHECK(once.covariance()(1, 1) == 1.0);
  // A limit of 0, below it, or NaN would make the covariance singular or NaN: refused.
  CHECK_THROWS_AS(once.setVarianceLimit(Vector<double, 2>(0.0, 1.0)), std::invalid_argument);
  CHECK_THROWS_AS(once.setVarianceLimit(Vector<double, 2>(1.0, -1.0)), std::invalid_argument);
  CHECK_THROWS_AS(once.setVarianceLimit(Vector<double, 2>(std::nan(""), 1.0)), std::invalid_argument);
  // A time step back, or not finite, is refused by the motion models; 0 is allowed.
  CHECK_THROWS_AS(predictConstantVelocity<1>(once, -0.1, 1.0), std::invalid_argument);
  CHECK_THROWS_AS(predictConstantVelocity<1>(once, std::nan(""), 1.0), std::invalid_argument);
  KalmanFilter<Vector<double, 3>> accelerating(Vector<double, 3>::Zero(), Matrix<double, 3, 3>::Identity());
  CHECK_THROWS_AS(predictConstantAcceleration<1>(accelerating, -0.1, 1.0), std::invalid_argument);
  CHECK_NOTHROW(predictConstantAcceleration<1>(accelerating, 0.0, 1.0));

  // A tuple state starts at zero and the identity.
  KalmanFilter<std::tuple<Quaternion<double>, Vector<double, 3>>> pose;
  CHECK(std::get<0>(pose.state()).asVector() == Quaternion<double>::identity().asVector());
  CHECK(std::get<1>(pose.state()) == Vector<double, 3>::Zero());
  CHECK(pose.N == 6);
}

#include "Ravl2/Estimation/ImuModel.hh"

namespace
{
  using Robot1 = ImuState<Vector<double, 3>>;
  using Robot4 = ImuState<Vector<double, 3>, Vector<double, 3>, Vector<double, 3>, Vector<double, 3>>;

  Robot1 sampleRobot()
  {
    Robot1 x;
    std::get<0>(x) = Quaternion<double>::fromAngleAxis(0.6, Vector<double, 3>(0.2, 0.5, 1.0).normalized());
    std::get<1>(x) = Vector<double, 3>(0.4, -0.3, 0.1);
    std::get<2>(x) = Vector<double, 3>(1.0, 2.0, 0.3);
    std::get<3>(x) = Vector<double, 3>(0.01, -0.02, 0.03);
    std::get<4>(x) = Vector<double, 3>(0.1, 0.05, -0.2);
    std::get<5>(x) = Vector<double, 3>(1.2, 1.8, 0.0);
    return x;
  }

  //! Can imuPredict() be called on this filter without a walk for the extras?
  template <typename FilterT>
  constexpr bool predictsWithoutWalk = requires(FilterT &f, const Vector<double, 3> &v, const ImuSettings &s) { imuPredict(f, v, v, 0.01, s); };

  //! A Jacobian (with respect to the step) by differences, for a residual of the state.
  template <typename FnT>
  Eigen::MatrixXd differences(const Robot1 &x, FnT &&fn)
  {
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    NumericDifferences how;
    how.steps = Eigen::VectorXd::Constant(1, 1e-6);
    REQUIRE(numericJacobian(r, J, fn, x, how));
    return J;
  }
}// namespace

TEST_CASE("imuStep's Jacobian and the IMU measurements' Jacobians match differences through the state's Manifold")
{
  const Robot1 x0 = sampleRobot();
  const Vector<double, 3> gyro(0.7, -0.4, 1.1);
  const Vector<double, 3> accel(0.5, 1.0, 9.6);
  const double dt = 0.005;
  ImuSettings settings;
  constexpr int N = 18;
  const Vector<double, 3> walk = Vector<double, 3>::Constant(0.01);
  const Vector<double, 3> roll(0.05, -0.02, 0.0);// the foot's known velocity
  Robot1 moved = x0;
  Matrix<double, N, N> F;
  Matrix<double, N, N> Q;
  REQUIRE(imuStep(moved, F, Q, gyro, accel, dt, settings, walk, roll));
  CHECK((std::get<5>(moved) - (std::get<5>(x0) + roll * dt)).norm() < 1e-15);
  // A known foot velocity moves the foot and leaves F and Q as they were.
  {
    Robot1 still = x0;
    Matrix<double, N, N> F0;
    Matrix<double, N, N> Q0;
    REQUIRE(imuStep(still, F0, Q0, gyro, accel, dt, settings, walk, Vector<double, 3>::Zero().eval()));
    CHECK(F0 == F);
    CHECK(Q0 == Q);
  }
  // A state with feet must be given a walk for them: the call without one doesn't compile.
  static_assert(!predictsWithoutWalk<KalmanFilter<Robot1>>);
  static_assert(predictsWithoutWalk<KalmanFilter<ImuState<>>>);
  // A walk that isn't finite is refused, changing nothing.
  {
    Robot1 untouched = x0;
    CHECK(!imuStep(untouched, F, Q, gyro, accel, dt, settings, Vector<double, 3>(0.01, std::nan(""), 0.01), roll));
    CHECK(std::get<0>(untouched).toMatrix() == std::get<0>(x0).toMatrix());
    CHECK(std::get<1>(untouched) == std::get<1>(x0));
    CHECK(std::get<2>(untouched) == std::get<2>(x0));
    CHECK(std::get<5>(untouched) == std::get<5>(x0));
    REQUIRE(imuStep(untouched, F, Q, gyro, accel, dt, settings, walk, roll));
  }
  // F: how a step at the start carries to a step at the end.
  const Eigen::MatrixXd Fn = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) {
    Robot1 y = x;
    Matrix<double, N, N> Fi;
    Matrix<double, N, N> Qi;
    REQUIRE(imuStep(y, Fi, Qi, gyro, accel, dt, settings, walk, roll));
    out = Manifold<Robot1>::local(moved, y);
  });
  // Block by block, against each block's own size: the smallest (position against the accelerometer bias) is
  // dt^2 / 2 = 1.25e-5. First order in dt: the attitude's dependence on the gyro bias is off by about
  // dt |w| / 2 = 0.3% of itself.
  for(int i = 0; i < N; i += 3) {
    for(int j = 0; j < N; j += 3) {
      CAPTURE(i, j);
      const double size = F.block<3, 3>(i, j).cwiseAbs().maxCoeff();
      CHECK((Fn.block(i, j, 3, 3) - F.block<3, 3>(i, j)).cwiseAbs().maxCoeff() <= 1e-2 * size + 1e-8);
    }
  }
  // Q: white noise in continuous time through the step (gyro into attitude; accelerometer into velocity and
  // position, correlated), random walks on the biases and on the foot.
  Matrix<double, N, N> Qexpected = Matrix<double, N, N>::Zero();
  const double sa = settings.accelDensity * settings.accelDensity;
  for(int k = 0; k < 3; k++) {
    Qexpected(k, k) = settings.gyroDensity * settings.gyroDensity * dt;
    Qexpected(3 + k, 3 + k) = sa * dt;
    Qexpected(6 + k, 6 + k) = sa * dt * dt * dt / 3;
    Qexpected(3 + k, 6 + k) = Qexpected(6 + k, 3 + k) = sa * dt * dt / 2;
    Qexpected(9 + k, 9 + k) = settings.gyroBiasWalk * settings.gyroBiasWalk * dt;
    Qexpected(12 + k, 12 + k) = settings.accelBiasWalk * settings.accelBiasWalk * dt;
    Qexpected(15 + k, 15 + k) = walk[k] * walk[k] * dt;
  }
  CHECK((Q - Qexpected).cwiseAbs().maxCoeff() <= 1e-12 * Qexpected.cwiseAbs().maxCoeff());

  // The measurements' residuals, and their H, through a filter at x0.
  KalmanFilter<Robot1> filter(x0, Matrix<double, N, N>::Identity());
  const Vector<double, 3> up = -settings.gravity.normalized();
  auto rotationOf = [](const Robot1 &x) { return std::get<0>(x).toMatrix(); };
  const Eigen::MatrixXd Hup = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) { out = rotationOf(x).transpose() * up; });
  const Eigen::MatrixXd Hfoot = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) {
    out = rotationOf(x).transpose() * (std::get<5>(x) - std::get<2>(x));
  });
  const Eigen::MatrixXd Hvel = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) { out = rotationOf(x).transpose() * std::get<1>(x); });
  const Vector<double, 3> footInBody(0.2, -0.1, -0.25);
  const Eigen::MatrixXd HvelFoot = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) {
    out = rotationOf(x).transpose() * std::get<1>(x) + (gyro - std::get<3>(x)).cross(footInBody);
  });
  // Each update's H, read back by giving the filter a measurement equal to the prediction (r = 0) and a huge
  // noise, through innovation(): S - R = H P H^T with P = I, so compare H H^T.
  auto check = [&](const Eigen::MatrixXd &Hn, auto &&updateFn) {
    KalmanFilter<Robot1> f = filter;
    const Matrix<double, N, N> P0 = f.covariance();
    updateFn(f);
    // With P = I and R = s I: P' = I - H^T (H H^T + s I)^-1 H; with s large, (I - P') s -> H^T H.
    const Eigen::MatrixXd HtH = (P0 - f.covariance()) * 1e8;
    CHECK((HtH - Hn.transpose() * Hn).cwiseAbs().maxCoeff() < 1e-5);
  };
  const Matrix<double, 3, 3> huge = Matrix<double, 3, 3>::Identity() * 1e8;
  check(Hup, [&](auto &f) { updateUpDirection(f, (rotationOf(x0).transpose() * up).eval(), 1e4, settings); });
  check(Hfoot, [&](auto &f) { updateFootPosition<0>(f, (rotationOf(x0).transpose() * (std::get<5>(x0) - std::get<2>(x0))).eval(), huge); });
  check(Hvel, [&](auto &f) { updateBodyVelocity(f, (rotationOf(x0).transpose() * std::get<1>(x0)).eval(), huge); });
  // The leg's velocity that makes the residual zero, so the state doesn't move.
  const Vector<double, 3> legVelocity = -(rotationOf(x0).transpose() * std::get<1>(x0) + (gyro - std::get<3>(x0)).cross(footInBody));
  check(HvelFoot, [&](auto &f) { updateBodyVelocityFromFoot(f, legVelocity, gyro, footInBody, huge); });

  // A gap, or no time, is refused and changes nothing.
  KalmanFilter<Robot1> f = filter;
  CHECK(!imuPredict(f, gyro, accel, 0.0, settings, walk));
  CHECK(!imuPredict(f, gyro, accel, 0.5, settings, walk));
  CHECK(!imuPredict(f, Vector<double, 3>(std::nan(""), 0, 0), accel, dt, settings, walk));
  CHECK(!imuPredict(f, gyro, accel, dt, settings, walk, Vector<double, 3>(std::nan(""), 0, 0)));
  CHECK(f.covariance() == filter.covariance());
  CHECK(std::get<2>(f.state()) == std::get<2>(filter.state()));
  CHECK(imuPredict(f, gyro, accel, dt, settings, walk, roll));
  CHECK((std::get<5>(f.state()) - (std::get<5>(filter.state()) + roll * dt)).norm() < 1e-15);
  // A body with no feet needs no walk.
  KalmanFilter<ImuState<>> bare;
  CHECK(imuPredict(bare, gyro, accel, dt, settings));
  CHECK(bare.N == 15);
}

TEST_CASE("resetFootPosition starts a foot from the body, with its covariance and correlations")
{
  const Robot1 x0 = sampleRobot();
  Matrix<double, 18, 18> P0 = Matrix<double, 18, 18>::Identity() * 0.01;
  P0.block<3, 3>(0, 6) = P0.block<3, 3>(6, 0) = Matrix<double, 3, 3>::Identity() * 0.002;// attitude with position
  KalmanFilter<Robot1> filter(x0, P0);
  const Vector<double, 3> footInBody(0.2, -0.1, -0.25);
  const Matrix<double, 3, 3> footCov = Matrix<double, 3, 3>::Identity() * 1e-4;
  resetFootPosition<0>(filter, footInBody, footCov);
  const Matrix<double, 3, 3> R = std::get<0>(x0).toMatrix();
  CHECK((std::get<5>(filter.state()) - (std::get<2>(x0) + R * footInBody)).norm() < 1e-12);
  Matrix<double, 3, 18> G = Matrix<double, 3, 18>::Zero();
  G.block<3, 3>(0, 0) = -skew((R * footInBody).eval());
  G.block<3, 3>(0, 6).setIdentity();
  const Matrix<double, 3, 3> expected = G * P0 * G.transpose() + R * footCov * R.transpose();
  CHECK((filter.partCovariance<5>() - expected).norm() < 1e-12);
  CHECK((filter.covariance().block<3, 18>(15, 0).leftCols<15>() - (G * P0).leftCols<15>()).norm() < 1e-12);
  CHECK((filter.covariance() - filter.covariance().transpose()).norm() == 0.0);
  CHECK(filter.covariance().llt().info() == Eigen::Success);
  // Nothing else changed.
  CHECK((filter.covariance().topLeftCorner<15, 15>() - P0.topLeftCorner<15, 15>()).norm() == 0.0);

  // What the part was before doesn't matter: G's columns for the part itself are ignored.
  KalmanFilter<Robot1> a(x0, P0);
  KalmanFilter<Robot1> b(x0, P0);
  a.reinitialise<15, 3>(G, footCov);
  Matrix<double, 3, 18> Gown = G;
  Gown.block<3, 3>(0, 15) = Matrix<double, 3, 3>::Constant(0.7);
  b.reinitialise<15, 3>(Gown, footCov);
  CHECK((a.covariance() - b.covariance()).norm() == 0.0);
}

TEST_CASE("An IMU filter on a robot standing on four feet finds its tilt and its gyro's bias")
{
  std::mt19937 rng(4);
  std::normal_distribution<double> noise(0.0, 1.0);
  ImuSettings settings;
  settings.gyroDensity = 2e-3;
  settings.accelDensity = 2e-2;
  const double rate = 200.0;
  const double dt = 1.0 / rate;
  const Quaternion<double> tilt = Quaternion<double>::fromAngleAxis(0.05, Vector<double, 3>(1.0, 0.4, 0.0).normalized());
  const Matrix<double, 3, 3> Rtrue = tilt.toMatrix();
  const Vector<double, 3> body(0.0, 0.0, 0.3);
  const Vector<double, 3> gyroBias(0.01, -0.02, 0.015);
  const Vector<double, 3> accelBias(0.0, 0.0, 0.05);
  const std::array<Vector<double, 3>, 4> feet {Vector<double, 3>(0.2, 0.15, 0.0), Vector<double, 3>(0.2, -0.15, 0.0), Vector<double, 3>(-0.2, 0.15, 0.0),
                                               Vector<double, 3>(-0.2, -0.15, 0.0)};
  const double footSigma = 0.002;
  const Matrix<double, 3, 3> footCov = Matrix<double, 3, 3>::Identity() * footSigma * footSigma;
  auto footReading = [&](size_t k) {
    return (Rtrue.transpose() * (feet[k] - body) + footSigma * Vector<double, 3>(noise(rng), noise(rng), noise(rng))).eval();
  };

  // Start level, at the right height, biases unknown.
  Robot4 start;
  std::get<0>(start) = Quaternion<double>::identity();
  std::get<1>(start).setZero();
  std::get<2>(start) = body;
  std::get<3>(start).setZero();
  std::get<4>(start).setZero();
  Matrix<double, 27, 27> P0 = Matrix<double, 27, 27>::Zero();
  P0.diagonal().segment<3>(0).setConstant(0.1 * 0.1);
  P0.diagonal().segment<3>(3).setConstant(0.01);
  P0.diagonal().segment<3>(6).setConstant(1e-4);
  P0.diagonal().segment<3>(9).setConstant(0.05 * 0.05);
  P0.diagonal().segment<3>(12).setConstant(0.2 * 0.2);
  P0.diagonal().tail<12>().setConstant(1.0);
  KalmanFilter<Robot4> filter(start, P0);
  resetFootPosition<0>(filter, footReading(0), footCov);
  resetFootPosition<1>(filter, footReading(1), footCov);
  resetFootPosition<2>(filter, footReading(2), footCov);
  resetFootPosition<3>(filter, footReading(3), footCov);

  const Vector<double, 3> specific = Rtrue.transpose() * (-settings.gravity);
  for(int k = 0; k < int(30 * rate); k++) {
    const Vector<double, 3> gyro = gyroBias + settings.gyroDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    const Vector<double, 3> accel = specific + accelBias + settings.accelDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    REQUIRE(imuPredict(filter, gyro, accel, dt, settings, Vector<double, 12>::Constant(1e-4).eval()));
    if(k % 4 == 0) {
      updateFootPosition<0>(filter, footReading(0), footCov);
      updateFootPosition<1>(filter, footReading(1), footCov);
      updateFootPosition<2>(filter, footReading(2), footCov);
      updateFootPosition<3>(filter, footReading(3), footCov);
      updateUpDirection(filter, accel.normalized(), 0.05, settings);
    }
  }
  const auto &x = filter.state();
  const Matrix<double, 3, 3> Rfound = std::get<0>(x).toMatrix();
  const double upError = std::acos(std::clamp((Rfound.transpose() * Vector<double, 3>::UnitZ()).dot(Rtrue.transpose() * Vector<double, 3>::UnitZ()), -1.0, 1.0));
  CAPTURE(upError, std::get<3>(x).transpose(), std::get<4>(x).transpose());
  CHECK(upError < 0.005);
  CHECK((std::get<3>(x) - gyroBias).norm() < 2e-3);
  CHECK(std::abs(std::get<4>(x)[2] - accelBias[2]) < 0.01);
  // Still: the velocity is near zero, within what its covariance says (99.9% of chi-square, 3 degrees of freedom).
  const Vector<double, 3> velocity = std::get<1>(x);
  CHECK(velocity.norm() < 0.03);
  CHECK(velocity.dot(filter.partCovariance<1>().inverse() * velocity) < 16.3);
  // The attitude's variance has settled about the horizontal axes; the heading's is larger (only the feet hold it).
  const Matrix<double, 3, 3> Patt = filter.partCovariance<0>();
  CHECK(std::sqrt(Patt(0, 0)) < 0.01);
  CHECK(std::sqrt(Patt(1, 1)) < 0.01);
}

// A robot standing still with feet that may slip (a walk of 0.01 m per root Hz): nothing measures the heading of
// body and feet together. Before the covariance was carried with each update (2026-12-26), its variance shrank and
// the gyro's z bias settled wrong: seed 1 ended -0.83 rad off against a sigma of 0.018 after 120 s.
TEST_CASE("An IMU filter on a robot standing still keeps its heading within its covariance")
{
  std::mt19937 rng(1);
  std::normal_distribution<double> noise(0.0, 1.0);
  const ImuSettings settings;
  const double rate = 200.0;
  const double dt = 1.0 / rate;
  const std::array<Vector<double, 3>, 4> feet {Vector<double, 3>(0.2, 0.15, 0.0), Vector<double, 3>(0.2, -0.15, 0.0), Vector<double, 3>(-0.2, 0.15, 0.0),
                                               Vector<double, 3>(-0.2, -0.15, 0.0)};
  const Vector<double, 3> body(0.0, 0.0, 0.3);
  const double footSigma = 0.002;
  const Matrix<double, 3, 3> footCov = Matrix<double, 3, 3>::Identity() * footSigma * footSigma;
  auto footReading = [&](size_t k) { return (feet[k] - body + footSigma * Vector<double, 3>(noise(rng), noise(rng), noise(rng))).eval(); };
  Robot4 start;
  std::get<0>(start) = Quaternion<double>::identity();
  std::get<1>(start).setZero();
  std::get<2>(start) = body;
  std::get<3>(start).setZero();
  std::get<4>(start).setZero();
  Matrix<double, 27, 27> P0 = Matrix<double, 27, 27>::Identity() * 1e-4;
  P0.diagonal().segment<3>(0).setConstant(1e-2);
  P0.diagonal().segment<3>(9).setConstant(1e-2);
  KalmanFilter<Robot4> filter(start, P0);
  resetFootPosition<0>(filter, footReading(0), footCov);
  resetFootPosition<1>(filter, footReading(1), footCov);
  resetFootPosition<2>(filter, footReading(2), footCov);
  resetFootPosition<3>(filter, footReading(3), footCov);
  const Vector<double, 12> footWalk = Vector<double, 12>::Constant(0.01);
  for(int k = 0; k < int(120 * rate); k++) {
    const Vector<double, 3> gyro = settings.gyroDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    const Vector<double, 3> accel = -settings.gravity + settings.accelDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    REQUIRE(imuPredict(filter, gyro, accel, dt, settings, footWalk));
    if(k % 2 == 0) {
      updateFootPosition<0>(filter, footReading(0), footCov);
      updateFootPosition<1>(filter, footReading(1), footCov);
      updateFootPosition<2>(filter, footReading(2), footCov);
      updateFootPosition<3>(filter, footReading(3), footCov);
    }
  }
  // The truth: level, heading 0, no bias. Each within 99.9% of chi-square for 1 degree of freedom (3.29 sigma).
  const double heading = std::get<0>(filter.state()).rotationVector()[2];
  const double headingSigma = std::sqrt(filter.covariance()(2, 2));
  const double biasZ = std::get<3>(filter.state())[2];
  const double biasSigma = std::sqrt(filter.covariance()(11, 11));
  CAPTURE(heading, headingSigma, biasZ, biasSigma);
  CHECK(std::abs(heading) < 3.29 * headingSigma);
  CHECK(std::abs(biasZ) < 3.29 * biasSigma);
}

// The cure for the case above: after each update, the covariance is carried to the new estimate, so it is the
// invariant filter's (right-invariant errors xi; steps = T(x) xi, with T an identity holding -[v]x, -[p]x and
// -[foot]x in the attitude column). Worked out here separately: P = T(x0) P_xi T(x0)^T before; the invariant
// update with H_xi = H T(x0) (H by differences); T(x1) P_xi' T(x1)^T after, at the new estimate x1.
TEST_CASE("Each IMU measurement leaves the covariance the invariant filter's at the new estimate")
{
  constexpr int N = 18;
  const Robot1 x0 = sampleRobot();
  auto transform = [](const Robot1 &x) {
    Matrix<double, N, N> T = Matrix<double, N, N>::Identity();
    T.block<3, 3>(ImuStep::velocity, ImuStep::attitude) = -skew(std::get<1>(x));
    T.block<3, 3>(ImuStep::position, ImuStep::attitude) = -skew(std::get<2>(x));
    T.block<3, 3>(ImuStep::extras, ImuStep::attitude) = -skew(std::get<5>(x));
    return T;
  };
  Matrix<double, N, N> A;
  std::mt19937 rng(4);
  std::normal_distribution<double> noise(0.0, 1.0);
  for(int i = 0; i < N; i++)
    for(int j = 0; j < N; j++)
      A(i, j) = 0.1 * noise(rng);
  const Matrix<double, N, N> Pxi = A * A.transpose() + 0.01 * Matrix<double, N, N>::Identity();
  ImuSettings settings;
  const Vector<double, 3> up = -settings.gravity.normalized();
  const Vector<double, 3> gyro(0.7, -0.4, 1.1);
  const Vector<double, 3> footInBody(0.2, -0.1, -0.25);
  auto rotationOf = [](const Robot1 &x) { return std::get<0>(x).toMatrix(); };
  const Matrix<double, 3, 3> R = Matrix<double, 3, 3>::Identity() * 0.01;

  // Each measurement: its prediction as a function of the state, and the update with a measured value off it.
  auto check = [&](const char *name, auto &&predicted, auto &&updateFn, const Matrix<double, 3, 3> &noiseOf) {
    CAPTURE(name);
    KalmanFilter<Robot1> filter(x0, (transform(x0) * Pxi * transform(x0).transpose()).eval());
    updateFn(filter);
    const Robot1 &x1 = filter.state();
    REQUIRE((std::get<1>(x1) - std::get<1>(x0)).norm() + (std::get<2>(x1) - std::get<2>(x0)).norm() > 1e-3);// it moved
    const Eigen::MatrixXd H = differences(x0, [&](Eigen::VectorXd &out, const Robot1 &x) { out = predicted(x); });
    const Eigen::MatrixXd Hxi = H * transform(x0);
    const Eigen::MatrixXd S = Hxi * Pxi * Hxi.transpose() + Eigen::MatrixXd(noiseOf);
    const Eigen::MatrixXd PxiAfter = Pxi - Pxi * Hxi.transpose() * S.inverse() * Hxi * Pxi;
    const Eigen::MatrixXd expected = transform(x1) * PxiAfter * transform(x1).transpose();
    CHECK((filter.covariance() - expected).cwiseAbs().maxCoeff() < 1e-6 * expected.cwiseAbs().maxCoeff());
  };
  const Vector<double, 3> off(0.3, -0.2, 0.25);
  check(
    "up", [&](const Robot1 &x) { return Vector<double, 3>(rotationOf(x).transpose() * up); },
    [&](auto &f) { updateUpDirection(f, (rotationOf(x0).transpose() * up + 0.3 * off).normalized().eval(), 0.1, settings); },
    R);
  check(
    "foot", [&](const Robot1 &x) { return Vector<double, 3>(rotationOf(x).transpose() * (std::get<5>(x) - std::get<2>(x))); },
    [&](auto &f) { updateFootPosition<0>(f, (rotationOf(x0).transpose() * (std::get<5>(x0) - std::get<2>(x0)) + off).eval(), R); }, R);
  check(
    "velocity", [&](const Robot1 &x) { return Vector<double, 3>(rotationOf(x).transpose() * std::get<1>(x)); },
    [&](auto &f) { updateBodyVelocity(f, (rotationOf(x0).transpose() * std::get<1>(x0) + off).eval(), R); }, R);
  check(
    "velocity from a foot",
    [&](const Robot1 &x) { return Vector<double, 3>(rotationOf(x).transpose() * std::get<1>(x) + (gyro - std::get<3>(x)).cross(footInBody)); },
    [&](auto &f) { updateBodyVelocityFromFoot(f, off, gyro, footInBody, R); }, R);
}

TEST_CASE("An IMU filter follows a body turning and accelerating, with position fixes, within its covariance")
{
  // The truth: body rates and a world acceleration that vary smoothly, integrated finely.
  auto bodyRate = [](double t) { return Vector<double, 3>(0.3 * std::sin(t), 0.2 * std::cos(1.3 * t), 0.5); };
  auto worldAccel = [](double t) { return Vector<double, 3>(std::sin(0.7 * t), std::cos(0.5 * t), 0.2 * std::sin(t)); };
  ImuSettings settings;
  settings.gyroDensity = 1e-3;
  settings.accelDensity = 1e-2;
  const double rate = 200.0;
  const double dt = 1.0 / rate;
  const int sub = 20;
  std::mt19937 rng(8);
  std::normal_distribution<double> noise(0.0, 1.0);
  const Vector<double, 3> gyroBias(0.005, -0.01, 0.008);
  const Vector<double, 3> accelBias(0.05, -0.03, 0.04);
  Quaternion<double> q = Quaternion<double>::fromAngleAxis(0.3, Vector<double, 3>(0.0, 1.0, 0.0));
  Vector<double, 3> v(0.5, 0.0, 0.0);
  Vector<double, 3> p(0.0, 0.0, 1.0);

  Robot1 start;
  std::get<0>(start) = Quaternion<double>::fromAngleAxis(0.05, Vector<double, 3>(0.0, 0.0, 1.0)) * q;
  std::get<1>(start) = v + Vector<double, 3>(0.05, 0.0, 0.0);
  std::get<2>(start) = p;
  std::get<3>(start).setZero();
  std::get<4>(start).setZero();
  std::get<5>(start).setZero();
  Matrix<double, 18, 18> P0 = Matrix<double, 18, 18>::Zero();
  P0.diagonal().segment<3>(0).setConstant(0.1 * 0.1);
  P0.diagonal().segment<3>(3).setConstant(0.1 * 0.1);
  P0.diagonal().segment<3>(6).setConstant(0.01 * 0.01);
  P0.diagonal().segment<3>(9).setConstant(0.02 * 0.02);
  P0.diagonal().segment<3>(12).setConstant(0.1 * 0.1);
  P0.diagonal().tail<3>().setConstant(1.0);
  KalmanFilter<Robot1> filter(start, P0);
  const double fixSigma = 0.01;

  double t = 0;
  double worstAngle = 0;
  double worstAttitudeNees = 0;
  Vector<double, 3> worstSigma = Vector<double, 3>::Zero();
  Vector<double, 3> worstE = Vector<double, 3>::Zero();
  for(int k = 0; k < int(40 * rate); k++) {
    // The IMU's readings at the start of the step, held over it, as imuPredict() assumes.
    const Vector<double, 3> gyro = bodyRate(t) + gyroBias + settings.gyroDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    const Vector<double, 3> accel = q.toMatrix().transpose() * (worldAccel(t) - settings.gravity) + accelBias
                                    + settings.accelDensity * std::sqrt(rate) * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
    for(int s = 0; s < sub; s++) {
      const double h = dt / sub;
      const double tm = t + (s + 0.5) * h;
      const Vector<double, 3> a = worldAccel(tm);
      p += v * h + 0.5 * h * h * a;
      v += a * h;
      q = q * Quaternion<double>::fromRotationVector((bodyRate(tm) * h).eval());
      q.normalise();
    }
    t += dt;
    REQUIRE(imuPredict(filter, gyro, accel, dt, settings, Vector<double, 3>::Zero().eval()));// the foot is unused
    if(k % 10 == 0) {
      const Vector<double, 3> fix = p + fixSigma * Vector<double, 3>(noise(rng), noise(rng), noise(rng));
      Matrix<double, 3, 18> H = Matrix<double, 3, 18>::Zero();
      H.block<3, 3>(0, ImuStep::position).setIdentity();
      filter.update((std::get<2>(filter.state()) - fix).eval(), H, (Matrix<double, 3, 3>::Identity() * fixSigma * fixSigma).eval());
    }
    if(t > 20) {// once the heading, which only acceleration shows, has settled
      const Quaternion<double> d = q * std::get<0>(filter.state()).inverse();
      const Vector<double, 3> ea = d.rotationVector();
      if(ea.norm() > worstAngle) {
        worstAngle = ea.norm();
        worstAttitudeNees = ea.dot(filter.partCovariance<0>().inverse() * ea);
        worstSigma = filter.partCovariance<0>().diagonal().cwiseSqrt();
        worstE = ea;
      }
    }
  }
  const auto &x = filter.state();
  // The attitude's error in the world frame, the step convention's.
  const Vector<double, 3> attitudeError = (q * std::get<0>(x).inverse()).rotationVector();
  Vector<double, 9> e;
  e << attitudeError, v - std::get<1>(x), p - std::get<2>(x);
  const Matrix<double, 9, 9> P = filter.covarianceOf<0, 9>();
  const double nees = e.dot(P.inverse() * e);
  CAPTURE(attitudeError.transpose(), (v - std::get<1>(x)).transpose(), (p - std::get<2>(x)).transpose(), worstAngle, worstAttitudeNees, worstSigma.transpose(), worstE.transpose(), nees,
          std::get<3>(x).transpose(), std::get<4>(x).transpose());
  // The heading is known only from the acceleration (about 0.4 degrees, 1 sigma, here); tilt far better. The
  // worst error after it settled is within what the covariance said at the time.
  CHECK(worstAngle < 0.02);
  CHECK(std::hypot(worstE[0], worstE[1]) < 0.004);
  CHECK(worstAttitudeNees < 16.3);
  CHECK((v - std::get<1>(x)).norm() < 0.03);
  CHECK((p - std::get<2>(x)).norm() < 0.02);
  CHECK((std::get<3>(x) - gyroBias).norm() < 2e-3);
  CHECK((std::get<4>(x) - accelBias).norm() < 0.02);
  // One run's NEES for 9 states: below the 99.9% point of chi-square with 9 degrees of freedom.
  CHECK(nees < 27.9);
}
