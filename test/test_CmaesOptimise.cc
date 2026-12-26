// CmaesOptimise (Optimise/CmaesOptimise.hh).

#include <atomic>
#include <cmath>
#include <random>
#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Configuration.hh"
#include "Ravl2/Optimise/CmaesOptimise.hh"
#include "PortableRandom.hh"

namespace
{
  using namespace Ravl2;

  //! Rosenbrock's valley in n dimensions: minimum 0 at (1, ..., 1).
  float rosenbrock(const VectorT<float> &x)
  {
    double sum = 0;
    for(Eigen::Index i = 0; i + 1 < x.size(); i++) {
      const double xi = double(x[i]);
      const double a = 1.0 - xi;
      const double b = double(x[i + 1]) - xi * xi;
      sum += a * a + 100.0 * b * b;
    }
    return float(sum);
  }

  //! An ellipsoid turned in the plane of each pair of axes, with axis lengths 1 to 1e-3: badly scaled and
  //! correlated, which the covariance must learn. Minimum 0 at 0.2 in every unknown.
  float rotatedEllipsoid(const VectorT<float> &x)
  {
    const Eigen::Index n = x.size();
    Eigen::VectorXd d = x.cast<double>().array() - 0.2;
    for(Eigen::Index i = 0; i + 1 < n; i++) {
      const double a = d[i];
      const double b = d[i + 1];
      d[i] = 0.8 * a + 0.6 * b;
      d[i + 1] = -0.6 * a + 0.8 * b;
    }
    double sum = 0;
    for(Eigen::Index i = 0; i < n; i++)
      sum += std::pow(1e6, double(i) / double(n - 1)) * d[i] * d[i];
    return float(sum);
  }
}// namespace

TEST_CASE("CmaesOptimise finds the minimum of Rosenbrock's valley and of a badly scaled, turned ellipsoid")
{
  CmaesOptimise cmaes;
  cmaes.setMaxEvaluations(20000);
  CmaesReport report;
  {
    const CostDomain<float> domain(VectorT<float>::Constant(5, -2.0f), VectorT<float>::Constant(5, 2.0f));
    const auto [x, cost] = cmaes.minimise(domain, rosenbrock, VectorT<float>(), report);
    CAPTURE(x.transpose(), cost, toString(report.stop), report.evaluations);
    CHECK(cost < 1e-6f);
    CHECK((x.array() - 1.0f).abs().maxCoeff() < 1e-3f);
    CHECK(report.stop != CmaesStop::MaxEvaluations);
    CHECK(report.evaluations < 10000);
  }
  {
    const CostDomain<float> domain(VectorT<float>::Constant(8, -1.0f), VectorT<float>::Constant(8, 1.0f));
    const auto [x, cost] = cmaes.minimise(domain, rotatedEllipsoid, VectorT<float>::Constant(8, -0.7f), report);
    CAPTURE(x.transpose(), cost, toString(report.stop), report.evaluations);
    CHECK(cost < 1e-6f);
    CHECK((x.array() - 0.2f).abs().maxCoeff() < 2e-3f);
  }
}

TEST_CASE("CmaesOptimise's restarts leave the false minimum of Rosenbrock's valley in 10 dimensions")
{
  const CostDomain<float> domain(VectorT<float>::Constant(10, -2.0f), VectorT<float>::Constant(10, 2.0f));
  // The false minimum, near (-1, 1, ..., 1) at a cost of about 4. A run started there with a small spread stays
  // there, whatever the seed and however the arithmetic rounds (checked with seeds 1 to 8, with and without
  // fused multiply-adds).
  VectorT<float> start = VectorT<float>::Constant(10, 1.0f);
  start[0] = -1.0f;
  CmaesOptimise cmaes;
  cmaes.setMaxEvaluations(100000);
  cmaes.setInitialSigma(0.02);
  CmaesReport report;
  const auto [once, onceCost] = cmaes.minimise(domain, rosenbrock, start, report);
  CAPTURE(once.transpose(), onceCost);
  CHECK(onceCost > 3.0f);
  CHECK(report.restarts == 0);
  cmaes.setRestarts(4);
  const auto [x, cost] = cmaes.minimise(domain, rosenbrock, start, report);
  CAPTURE(x.transpose(), cost, report.restarts, report.evaluations);
  CHECK(cost < 1e-6f);
  CHECK(report.restarts >= 1);
  CHECK(report.evaluations <= 100000);
}

TEST_CASE("CmaesOptimise's restarts start somewhere new")
{
  // Two wells: a poor one (cost 1) where the search starts, and the true one (cost 0) across the domain. With a
  // spread of 0.01 a run never leaves the well it starts in.
  auto wells = [](const VectorT<float> &x) {
    const float a = (x.array() - 0.1f).square().sum();
    const float b = (x.array() - 0.9f).square().sum();
    return std::min(1.0f + 50.0f * a, 50.0f * b);
  };
  const CostDomain<float> domain({0.0f, 0.0f}, {1.0f, 1.0f});
  CmaesOptimise cmaes;
  cmaes.setInitialSigma(0.01);
  cmaes.setMaxEvaluations(20000);
  const auto [once, onceCost] = cmaes.minimise(domain, wells, VectorT<float>::Constant(2, 0.1f));
  CHECK(onceCost > 0.99f);
  cmaes.setRestarts(4);
  const auto [x, cost] = cmaes.minimise(domain, wells, VectorT<float>::Constant(2, 0.1f));
  CAPTURE(x.transpose());
  CHECK(cost < 1e-6f);
}

TEST_CASE("CmaesOptimise stops at the domain's bound when the minimum lies beyond it")
{
  // Minimum at (1.5, 0.3); the domain stops x at 1.
  auto cost = [](const VectorT<float> &x) { return (x[0] - 1.5f) * (x[0] - 1.5f) + (x[1] - 0.3f) * (x[1] - 0.3f); };
  const CostDomain<float> domain({0.0f, 0.0f}, {1.0f, 1.0f});
  CmaesOptimise cmaes;
  // The second spread is 5 domain widths: samples land many widths outside, and must all be reflected in.
  for(double sigma : {0.3, 5.0}) {
    cmaes.setInitialSigma(sigma);
    int outside = 0;
    const auto [x, c] = cmaes.minimise(domain, [&](const VectorT<float> &p) {
      outside += !domain.isInDomain(p);
      return cost(p);
    });
    CAPTURE(sigma);
    CHECK(outside == 0);
    CHECK(x[0] > 0.999f);
    CHECK(std::abs(x[1] - 0.3f) < 1e-3f);
    CHECK(std::abs(c - 0.25f) < 1e-5f);
  }
}

TEST_CASE("CmaesOptimise gives the same answer each run and with any number of threads")
{
  const CostDomain<float> domain(VectorT<float>::Constant(4, -2.0f), VectorT<float>::Constant(4, 2.0f));
  CmaesOptimise cmaes;
  cmaes.setMaxEvaluations(600);// stop part way, where differences would show
  const auto [a, ca] = cmaes.minimise(domain, rosenbrock);
  const auto [b, cb] = cmaes.minimise(domain, rosenbrock);
  cmaes.setMaxThreads(4);
  std::atomic<int> calls = 0;
  const auto [c, cc] = cmaes.minimise(domain, [&](const VectorT<float> &x) {
    calls++;
    return rosenbrock(x);
  });
  CHECK(a == b);
  CHECK(a == c);
  CHECK(ca == cc);
  CHECK(calls <= 600);
  cmaes.setSeed(7);
  const auto [d, cd] = cmaes.minimise(domain, rosenbrock);
  CHECK(!(a == d));
}

TEST_CASE("CmaesOptimise with noisy costs answers the distribution's mean, near the true minimum")
{
  // A sphere with noise ten times the cost's change over the last tenth of the domain.
  std::mt19937 rng(1);
  Ravl2::Test::PortableNormal<float> noise(0.0f, 0.05f);
  auto noisy = [&](const VectorT<float> &x) { return (x.array() - 0.3f).square().sum() + noise(rng); };
  const CostDomain<float> domain(VectorT<float>::Constant(6, -1.0f), VectorT<float>::Constant(6, 1.0f));
  CmaesOptimise cmaes;
  cmaes.setMaxEvaluations(4000);
  cmaes.setCostTolerance(0);
  cmaes.setPopulationSize(20);
  cmaes.setNoisy(true);
  cmaes.setFinalRepeats(10);
  CmaesReport report;
  int atAnswer = 0;
  VectorT<float> last;
  const auto [x, cost] = cmaes.minimise(domain, [&](const VectorT<float> &p) {
    atAnswer = (last.size() == p.size() && p == last) ? atAnswer + 1 : 1;
    last = p;
    return noisy(p);
  }, VectorT<float>(), report);
  CAPTURE(x.transpose(), cost, toString(report.stop));
  CHECK(x == last);
  CHECK(atAnswer == 10);// the answer is the point evaluated finalRepeats times
  // The worst unknown's error over 20 noise seeds and 2 search seeds: median 0.058, largest 0.135.
  CHECK((x.array() - 0.3f).abs().maxCoeff() < 0.2f);
  CHECK(report.evaluations <= 4000);
  CHECK(std::abs(cost) < 0.05f);// the average of 10 noisy costs near 0

  // The best sample instead: luckier than the truth, so its cost is below what it really is.
  cmaes.setNoisy(false);
  const auto [bx, bcost] = cmaes.minimise(domain, noisy);
  const float trueCost = (bx.array() - 0.3f).square().sum();
  CHECK(bcost < trueCost - 0.05f);

  // Noisy with restarts on 4 threads: every call counted, and the budget kept to the last evaluation.
  cmaes.setNoisy(true);
  cmaes.setRestarts(5);
  cmaes.setStepTolerance(1e-3);// so runs end and restart within the budget
  cmaes.setMaxThreads(4);
  cmaes.setMaxEvaluations(3000);
  std::atomic<size_t> calls = 0;
  const auto [rx, rcost] = cmaes.minimise(domain, [&](const VectorT<float> &p) {
    calls++;
    return (p.array() - 0.3f).square().sum();// noiseless: the noise source isn't safe across threads
  }, VectorT<float>(), report);
  CHECK(calls == report.evaluations);
  CHECK(report.evaluations <= 3000);
  CHECK(report.restarts >= 1);
  CHECK((rx.array() - 0.3f).abs().maxCoeff() < 0.01f);
}

TEST_CASE("CmaesOptimise is made by name from a configuration, and refuses domains it can't search")
{
  auto config = Configuration::fromJSONString(R"({"optimiser": {"_type": "CmaesOptimise", "maxEvaluations": 3000, "noisy": false}})");
  std::shared_ptr<Optimise> optimiser;
  config.useComponent("optimiser", "optimiser", optimiser);
  REQUIRE(optimiser);
  const CostDomain<float> domain({-2.0f, -2.0f}, {2.0f, 2.0f});
  const auto [x, cost] = optimiser->minimise(domain, rosenbrock);
  CHECK(cost < 1e-6f);

  CmaesOptimise cmaes;
  CHECK_THROWS_AS(cmaes.minimise(CostDomain<float>({0.0f}, {0.0f}), rosenbrock), std::invalid_argument);
  CHECK_THROWS_AS(cmaes.minimise(CostDomain<float>({0.0f}, {std::numeric_limits<float>::infinity()}), rosenbrock), std::invalid_argument);
  cmaes.setPopulationSize(1);
  CHECK_THROWS_AS(cmaes.minimise(domain, rosenbrock), std::invalid_argument);
  // Too few evaluations for one generation (6 for 2 unknowns), with or without the noisy final repeats; and noisy
  // with no repeats to judge by.
  cmaes.setPopulationSize(0);
  cmaes.setMaxEvaluations(5);
  CHECK_THROWS_AS(cmaes.minimise(domain, rosenbrock), std::invalid_argument);
  cmaes.setMaxEvaluations(6);
  CHECK_NOTHROW(cmaes.minimise(domain, rosenbrock));
  cmaes.setNoisy(true);
  CHECK_THROWS_AS(cmaes.minimise(domain, rosenbrock), std::invalid_argument);
  cmaes.setMaxEvaluations(11);
  CHECK_NOTHROW(cmaes.minimise(domain, rosenbrock));
  cmaes.setFinalRepeats(0);
  CHECK_THROWS_AS(cmaes.minimise(domain, rosenbrock), std::invalid_argument);
}
