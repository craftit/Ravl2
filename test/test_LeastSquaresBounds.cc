// Bounds on SparseLM's unknowns, and Jacobians by numerical differences.

#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/LeastSquares/NumericJacobian.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;
  constexpr double inf = std::numeric_limits<double>::infinity();

  //! A decay a exp(-b t) + c, sampled.
  struct Decay {
    std::vector<double> t;
    std::vector<double> y;

    Decay()
    {
      std::mt19937 rng(7);
      std::normal_distribution<double> noise(0.0, 0.01);
      for(int i = 0; i < 40; i++) {
        t.push_back(0.1 * i);
        y.push_back(2.0 * std::exp(-0.7 * t.back()) + 0.1 + noise(rng));
      }
    }
    //! The residuals of (a, b, c), with their Jacobian if J isn't null.
    void residuals(Eigen::VectorXd &r, Eigen::MatrixXd *J, double a, double b, double c) const
    {
      const auto m = static_cast<Eigen::Index>(t.size());
      r.resize(m);
      if(J != nullptr)
        J->resize(m, 3);
      for(Eigen::Index i = 0; i < m; i++) {
        const double e = std::exp(-b * t[size_t(i)]);
        r[i] = a * e + c - y[size_t(i)];
        if(J != nullptr)
          J->row(i) << e, -a * t[size_t(i)] * e, 1.0;
      }
    }
  };
}// namespace

TEST_CASE("SparseLM holds an unknown at its bound and solves for the rest, as though that one were fixed")
{
  const Decay data;
  const double sigma = 0.01;
  // The fit puts c near 0.1; bounded at 0.3 from below, it stops there.
  Eigen::VectorXd p(3);
  p << 1.0, 0.3, -1.0;// c starts outside its bounds, and is moved inside first
  SparseLM bounded;
  const auto id = bounded.addBlock(p);
  bounded.setBounds(id, Eigen::Vector3d(-inf, 0.0, 0.3), Eigen::Vector3d(inf, inf, inf));
  NumericDifferences how;
  how.steps = Eigen::VectorXd::Constant(3, 1e-5);
  how.lower = Eigen::Vector3d(-inf, 0.0, 0.3);
  how.upper = Eigen::Vector3d::Constant(inf);
  int outside = 0;
  auto simulate = [&](Eigen::VectorXd &r, const Eigen::VectorXd &x) {
    outside += x[1] < 0.0 || x[2] < 0.3;
    data.residuals(r, nullptr, x[0], x[1], x[2]);
  };
  Eigen::VectorXd r;
  Eigen::MatrixXd J;
  auto terms = [&](auto &acc) {
    if(acc.wantsJacobian())
      numericJacobian(r, J, simulate, p, how);
    else
      simulate(r, p);
    acc.addElements(0, r, sigma, id, J);
  };
  LMOptions options;
  options.maxIterations = 100;
  const SolveReport report = bounded.solve(options, terms);
  CAPTURE(toString(report));
  CHECK(report.converged());
  CHECK(outside == 0);
  CHECK(p[2] == 0.3);
  CHECK(bounded.heldAtBounds() == 1);
  CHECK(bounded.isHeldAtBound(id, 2));
  CHECK(!bounded.isHeldAtBound(id, 1));

  // The same with c a separate block held at 0.3, and analytic Jacobians.
  Eigen::VectorXd q(2);
  q << 1.0, 0.3;
  double c = 0.3;
  SparseLM fixed;
  const auto qid = fixed.addBlock(q);
  const auto cid = fixed.addBlock(c);
  fixed.setFixed(cid, true);
  const SolveReport reference = fixed.solve(options, [&](auto &acc) {
    Eigen::VectorXd rr;
    Eigen::MatrixXd JJ;
    data.residuals(rr, acc.wantsJacobian() ? &JJ : nullptr, q[0], q[1], c);
    const Eigen::MatrixXd J2 = acc.wantsJacobian() ? Eigen::MatrixXd(JJ.leftCols(2)) : Eigen::MatrixXd();
    acc.addElements(0, rr, sigma, qid, J2);
  });
  REQUIRE(reference.converged());
  CHECK(std::abs(p[0] - q[0]) < 1e-6);
  CHECK(std::abs(p[1] - q[1]) < 1e-6);
  CHECK(std::abs(report.finalCost - reference.finalCost) < 1e-6 * reference.finalCost);

  // With the bound out of the way the fit is the free one: c near 0.1, nothing held.
  bounded.setBounds(id, Eigen::Vector3d(-inf, 0.0, -1.0), Eigen::Vector3d(inf, inf, inf));
  how.lower[2] = -1.0;
  const SolveReport free = bounded.solve(options, terms);
  CHECK(free.converged());
  CHECK(std::abs(p[2] - 0.1) < 0.02);
  CHECK(bounded.heldAtBounds() == 0);
  CHECK(free.finalCost < report.finalCost);
}

TEST_CASE("SparseLM's bounds hold kept blocks linked through eliminated ones, factorised densely or sparsely, or with points eliminated sparsely")
{
  // Six scales s_k, each seeing points p_j (eliminated) as s_k p_j; a prior on each point fixes the scale.
  const std::vector<double> truth {1.0, 1.2, 0.9, 1.1, 1.05, 0.95};
  std::mt19937 rng(3);
  std::uniform_real_distribution<double> uniform(-1.0, 1.0);
  std::vector<Vector<double, 2>> measured;
  for(int j = 0; j < 60; j++)
    measured.emplace_back(uniform(rng), uniform(rng));
  struct Seen {
    size_t scale;
    size_t point;
    Vector<double, 2> image;
  };
  std::vector<Seen> seen;
  for(size_t j = 0; j < measured.size(); j++) {
    for(size_t k : {j % 6, (j + 1) % 6, (j + 3) % 6})
      seen.push_back({k, j, truth[k] * measured[j]});
  }

  // 0: dense; 1: kept blocks factorised sparsely; 2: points eliminated by a sparse factorisation (interior).
  for(const int mode : {0, 1, 2}) {
    CAPTURE(mode);
    const bool sparse = mode == 1;
    // Bounded: s1 <= 1.1 and s2 >= 1.0 are in the way; 1.0 <= s4 <= 1.1 isn't.
    auto solve = [&](std::vector<double> &s, std::vector<Vector<double, 2>> &points, bool bounds, const std::vector<size_t> &hold) {
      SparseLM lm;
      if(sparse)
        lm.setDenseLimits(0, 2.0, 0);
      std::vector<SparseLM::Block> sIds;
      std::vector<SparseLM::Block> pIds;
      for(auto &v : s)
        sIds.push_back(lm.addBlock(v));
      for(auto &pt : points)
        pIds.push_back(lm.addBlock(pt, mode == 2 ? Eliminate::Sparse : Eliminate::Schur));
      if(bounds) {
        lm.setBounds(sIds[1], -inf, 1.1);
        lm.setBounds(sIds[2], 1.0, inf);
        lm.setBounds(sIds[4], 1.0, 1.1);
      }
      for(size_t k : hold)
        lm.setFixed(sIds[k], true);
      LMOptions options;
      options.maxIterations = 100;
      const SolveReport report = lm.solve(options, [&](auto &acc) {
        for(size_t j = 0; j < points.size(); j++)
          acc.add(0, (points[j] - measured[j]).eval(), 0.05, acc.block(pIds[j], Matrix<double, 2, 2>::Identity().eval()));
        for(const Seen &o : seen) {
          const Vector<double, 2> r = s[o.scale] * points[o.point] - o.image;
          const Matrix<double, 2, 1> Js = points[o.point];
          const Matrix<double, 2, 2> Jp = s[o.scale] * Matrix<double, 2, 2>::Identity();
          acc.add(0, r, 0.01, acc.block(sIds[o.scale], Js), acc.block(pIds[o.point], Jp));
        }
      });
      CHECK(lm.isDense() == !sparse);
      return std::pair {report, lm.heldAtBounds()};
    };
    std::vector<double> s(6, 1.0);
    std::vector<Vector<double, 2>> points = measured;
    const auto [report, held] = solve(s, points, true, {});
    CHECK(report.converged());
    CHECK(held == 2);
    CHECK(s[1] == 1.1);
    CHECK(s[2] == 1.0);
    CHECK(s[4] >= 1.0);
    CHECK(s[4] <= 1.1);

    // The same with s1 and s2 held at those values.
    std::vector<double> sRef(6, 1.0);
    sRef[1] = 1.1;
    sRef[2] = 1.0;
    std::vector<Vector<double, 2>> pointsRef = measured;
    const auto [reference, none] = solve(sRef, pointsRef, false, {1, 2});
    REQUIRE(reference.converged());
    CHECK(none == 0);
    for(size_t k = 0; k < 6; k++)
      CHECK(std::abs(s[k] - sRef[k]) < 1e-7);
    for(size_t j = 0; j < points.size(); j++)
      CHECK((points[j] - pointsRef[j]).norm() < 1e-7);
  }
}

TEST_CASE("SparseLM's equal bounds pin an element, a free element at its bound may leave it, and clearing one block's bounds keeps the others' holds")
{
  // x, y with x >= 0 and the cost 100 (x - y)^2 + (y + 1)^2: the minimum is x = 0, y = -1/101. At x = 0 the
  // gradient points inwards for x (nothing holds it) while the coupled step first pushes x out: it must stay 0.
  for(const double y0 : {0.1, 1.0, 10.0}) {
    CAPTURE(y0);
    Eigen::VectorXd p(2);
    p << 0.0, y0;
    SparseLM lm;
    const auto id = lm.addBlock(p);
    lm.setBounds(id, Eigen::Vector2d(0, -inf), Eigen::Vector2d(inf, inf));
    LMOptions options;
    options.maxIterations = 200;
    const SolveReport report = lm.solve(options, [&](auto &acc) {
      acc.add(0, Vector<double, 1>(10 * (p[0] - p[1])), 1.0, acc.block(id, Matrix<double, 1, 2>(10, -10)));
      acc.add(0, Vector<double, 1>(p[1] + 1), 1.0, acc.block(id, Matrix<double, 1, 2>(0, 1)));
    });
    CHECK(report.converged());
    CHECK(p[0] == 0.0);
    CHECK(std::abs(p[1] + 1.0 / 101.0) < 1e-7);
    CHECK(lm.heldAtBounds() == 1);
  }

  // Equal bounds pin an element (moved there from its start) and count as held.
  Eigen::VectorXd p(2);
  p << 3.0, 2.0;
  double z = 4.0;
  SparseLM lm;
  const auto id = lm.addBlock(p);
  const auto zid = lm.addBlock(z);
  lm.setBounds(id, Eigen::Vector2d(1, -inf), Eigen::Vector2d(1, inf));
  lm.setBounds(zid, 0.0, 1.0);
  auto terms = [&](auto &acc) {
    acc.add(0, Vector<double, 2>(p[0] - 5, p[1] - 5), 1.0, acc.block(id, Matrix<double, 2, 2>::Identity().eval()));
    acc.add(0, Vector<double, 1>(z - 3), 1.0, acc.block(zid, Matrix<double, 1, 1>(1)));
  };
  LMOptions options;
  const SolveReport report = lm.solve(options, terms);
  CHECK(report.converged());
  CHECK(p[0] == 1.0);
  CHECK(std::abs(p[1] - 5.0) < 1e-9);
  CHECK(z == 1.0);
  CHECK(lm.heldAtBounds() == 2);
  CHECK(lm.isHeldAtBound(id, 0));
  CHECK(lm.isHeldAtBound(zid, 0));

  // Clearing p's bounds leaves z's hold as the solve found it.
  lm.clearBounds(id);
  CHECK(lm.heldAtBounds() == 1);
  CHECK(!lm.isHeldAtBound(id, 0));
  CHECK(lm.isHeldAtBound(zid, 0));

  // Without a final linearisation the holds describe the state before the last step: z reaching its bound on
  // the only step isn't seen.
  double w = 1.0;
  SparseLM single;
  const auto wid = single.addBlock(w);
  single.setBounds(wid, 0.5, inf);
  LMOptions once;
  once.maxIterations = 1;
  once.finalLinearisation = false;
  (void)single.solve(once, [&](auto &acc) { acc.add(0, Vector<double, 1>(w), 1.0, acc.block(wid, Matrix<double, 1, 1>(1))); });
  CHECK(w == 0.5);
  CHECK(single.heldAtBounds() == 0);
  once.finalLinearisation = true;
  w = 1.0;
  (void)single.solve(once, [&](auto &acc) { acc.add(0, Vector<double, 1>(w), 1.0, acc.block(wid, Matrix<double, 1, 1>(1))); });
  CHECK(w == 0.5);
  CHECK(single.heldAtBounds() == 1);
}

TEST_CASE("A SparseLM step cut short by a bound is judged by what the model promised for the cut step")
{
  // Linear residuals in a box: the model is exact, so a step that bounds cut short gains what it promised
  // (gain 1) and the damping falls by 3. Judged against the uncut step's promise, it rose instead.
  Matrix<double, 3, 3> A;
  A << 2, 1, 0, 1, 3, 1, 0, 1, 2;
  const Vector<double, 3> b(5, -4, 1);
  for(const bool oneBlock : {true, false}) {
    for(const bool dense : {true, false}) {
      CAPTURE(oneBlock, dense);
      Eigen::VectorXd p = Eigen::VectorXd::Constant(3, 0.5);
      std::array<double, 3> s {0.5, 0.5, 0.5};
      SparseLM lm;
      if(!dense)
        lm.setDenseLimits(0, 2.0);
      std::vector<SparseLM::Block> ids;
      if(oneBlock) {
        ids.push_back(lm.addBlock(p));
        lm.setBounds(ids[0], Eigen::Vector3d::Zero(), Eigen::Vector3d::Ones());
      } else {
        for(double &v : s) {
          ids.push_back(lm.addBlock(v));
          lm.setBounds(ids.back(), 0.0, 1.0);
        }
      }
      LMOptions options;
      options.maxIterations = 1;
      const SolveReport report = lm.solve(options, [&](auto &acc) {
        if(oneBlock) {
          acc.add(0, (A * Vector<double, 3>(p) - b).eval(), 1.0, acc.block(ids[0], A));
          return;
        }
        const Vector<double, 3> x(s[0], s[1], s[2]);
        acc.add(0, (A * x - b).eval(), 1.0, acc.block(ids[0], A.col(0).eval()), acc.block(ids[1], A.col(1).eval()), acc.block(ids[2], A.col(2).eval()));
      });
      REQUIRE(report.accepted == 1);
      const Vector<double, 3> x = oneBlock ? Vector<double, 3>(p) : Vector<double, 3>(s[0], s[1], s[2]);
      CHECK(x[0] == 1.0);// the first step crossed two bounds
      CHECK(x[1] == 0.0);
      CHECK(lm.isDense() == dense);
      CHECK(std::abs(lm.damping() - options.initialDamping / 3) < 1e-12);
    }
  }
}

TEST_CASE("SparseLM's bounds are checked when they are set")
{
  SparseLM lm;
  Eigen::VectorXd v(2);
  v.setZero();
  Vector<float, 2> f = Vector<float, 2>::Zero();
  Isometry3<double> pose;
  Vector<double, 3> point = Vector<double, 3>::Zero();
  const auto vid = lm.addBlock(v);
  const auto fid = lm.addBlock(f);
  const auto poseId = lm.addBlock(pose);
  const auto pointId = lm.addBlock(point, Eliminate::Schur);
  CHECK_NOTHROW(lm.setBounds(vid, Eigen::Vector2d(0, 0), Eigen::Vector2d(1, 0)));
  CHECK_THROWS_AS(lm.setBounds(vid, Eigen::Vector2d(0, 1), Eigen::Vector2d(1, 0)), std::invalid_argument);
  CHECK_THROWS_AS(lm.setBounds(vid, 0.0, 1.0), std::invalid_argument);
  CHECK_THROWS_AS(lm.setBounds(fid, Eigen::Vector2d(0, 0), Eigen::Vector2d(1, 1)), std::invalid_argument);
  CHECK_THROWS_AS(lm.setBounds(poseId, Eigen::VectorXd::Zero(6), Eigen::VectorXd::Ones(6)), std::invalid_argument);
  CHECK_THROWS_AS(lm.setBounds(pointId, Eigen::VectorXd::Zero(3), Eigen::VectorXd::Ones(3)), std::invalid_argument);
}

TEST_CASE("numericJacobian matches the analytic Jacobian through a Manifold, and stays inside bounds")
{
  // A pose's action on a few points: the step is the Manifold's, so this tests the convention as well.
  const Isometry3<double> pose(Quaternion<double>::fromAngleAxis(0.4, Vector<double, 3>(0.3, -1.0, 0.2).normalized()), Vector<double, 3>(0.1, 0.2, -0.3));
  const std::vector<Vector<double, 3>> points {{0.5, -0.2, 1.0}, {-0.3, 0.4, 2.0}, {0.1, 0.1, -0.5}};
  auto transform = [&](Eigen::VectorXd &r, const Isometry3<double> &T) {
    r.resize(9);
    for(size_t i = 0; i < points.size(); i++)
      r.segment<3>(Eigen::Index(3 * i)) = T(points[i]);
  };
  Eigen::VectorXd r;
  Eigen::MatrixXd central;
  Eigen::MatrixXd forward;
  NumericDifferences how;
  how.steps = Eigen::VectorXd::Constant(1, 1e-5);
  REQUIRE(numericJacobian(r, central, transform, pose, how));
  how.central = false;
  REQUIRE(numericJacobian(r, forward, transform, pose, how));
  // Central, forward and coarser central differences agree as their errors say they should.
  how.central = true;
  how.steps = Eigen::VectorXd::Constant(6, 1e-3);
  Eigen::MatrixXd coarse;
  REQUIRE(numericJacobian(r, coarse, transform, pose, how));
  REQUIRE(central.rows() == 9);
  REQUIRE(central.cols() == 6);
  CHECK((central - forward).cwiseAbs().maxCoeff() < 1e-4);
  CHECK((central - coarse).cwiseAbs().maxCoeff() < 1e-5);// central differences err by step^2

  // A quadratic in a bounded vector: never called outside the bounds, and exact one-sided at a bound for the
  // linear part.
  auto quadratic = [&](Eigen::VectorXd &out, const Eigen::VectorXd &x) {
    CHECK(x[0] >= 0.0);
    CHECK(x[1] <= 2.0);
    out.resize(2);
    out << 3 * x[0] + x[1], x[1] * x[1];
  };
  Eigen::VectorXd x(2);
  x << 0.0, 2.0;// both at a bound
  NumericDifferences bounded;
  bounded.steps = Eigen::Vector2d(1e-3, 1e-6);
  bounded.lower = Eigen::Vector2d(0.0, -inf);
  bounded.upper = Eigen::Vector2d(inf, 2.0);
  Eigen::MatrixXd Jq;
  REQUIRE(numericJacobian(r, Jq, quadratic, x, bounded));
  CHECK(std::abs(Jq(0, 0) - 3.0) < 1e-9);
  CHECK(std::abs(Jq(0, 1) - 1.0) < 1e-9);
  CHECK(Jq(1, 0) == 0.0);
  CHECK(std::abs(Jq(1, 1) - 4.0) < 1e-5);
  // A box narrower than the step: the difference spans the box.
  bounded.lower = Eigen::Vector2d(0.0, 1.9999995);
  bounded.steps = Eigen::Vector2d(1e-3, 1e-3);
  x[1] = 1.9999998;
  REQUIRE(numericJacobian(r, Jq, quadratic, x, bounded));
  CHECK(std::abs(Jq(1, 1) - 4.0) < 1e-5);
  // A state outside its bounds, or bounds the wrong way round, are refused before the residual is called.
  x[1] = 2.5;
  CHECK_THROWS_AS(numericJacobian(r, Jq, quadratic, x, bounded), std::invalid_argument);
  x[1] = 1.9999998;
  bounded.lower[0] = 1.0;
  bounded.upper[0] = 0.0;
  CHECK_THROWS_AS(numericJacobian(r, Jq, quadratic, x, bounded), std::invalid_argument);

  // Errors: steps of the wrong size, a step of 0, a residual that changes size, bounds on a pose.
  how.steps = Eigen::VectorXd::Constant(5, 1e-3);
  CHECK_THROWS_AS(numericJacobian(r, central, transform, pose, how), std::invalid_argument);
  how.steps = Eigen::VectorXd::Zero(6);
  CHECK_THROWS_AS(numericJacobian(r, central, transform, pose, how), std::invalid_argument);
  how.steps = Eigen::VectorXd::Constant(6, 1e-3);
  int calls = 0;
  auto changing = [&](Eigen::VectorXd &out, const Isometry3<double> &) { out.resize(++calls); out.setZero(); };
  CHECK_THROWS_AS(numericJacobian(r, central, changing, pose, how), std::runtime_error);
  how.lower = Eigen::VectorXd::Zero(6);
  how.upper = Eigen::VectorXd::Ones(6);
  CHECK_THROWS_AS(numericJacobian(r, central, transform, pose, how), std::invalid_argument);
  // Not finite: false.
  auto nan = [&](Eigen::VectorXd &out, const Eigen::VectorXd &v) { out = Eigen::VectorXd::Constant(1, v[0] > 0.5 ? std::nan("") : 1.0); };
  NumericDifferences plain;
  plain.steps = Eigen::VectorXd::Constant(1, 1.0);
  CHECK(!numericJacobian(r, Jq, nan, Eigen::VectorXd::Zero(1).eval(), plain));
}
