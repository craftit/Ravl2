#include <catch2/catch_test_macros.hpp>
#include "Ravl2/Optimise/CostDomain.hh"
#include "Ravl2/Optimise/BayesianOptimise.hh"
#include "Ravl2/Optimise/ParticleSwarmOptimise.hh"
#include <type_traits>
#include <cmath>
#include <spdlog/spdlog.h>

namespace Ravl2
{
  namespace
  {
    float quadratic(const VectorT<float> &x) {
      double sum = 0.0;
      for(int i = 0; i < x.size(); ++i) {
        sum += std::pow(x[i] - 1.0f, 2);
      }
      return static_cast<float>(sum);
    }
  }

  TEST_CASE("BayesianOptimise finds minimum of quadratic function", "[BayesianOptimise]")
  {
    // Use initializer list constructor for CostDomain
    CostDomain<float> domain({0.0f, 0.0f}, {2.0f, 2.0f});

    BayesianOptimise bo(false);

    SPDLOG_INFO("Testing BayesianOptimise minimise method");

    // Test the minimise method (single-point optimisation)
    auto result = bo.minimise(domain, quadratic);
    float best = std::get<1>(result);
    VectorT<float> bestX = std::get<0>(result);

    SPDLOG_INFO("Best value: {} at [{}, {}]", best, bestX[0], bestX[1]);
    REQUIRE(std::abs(bestX[0] - 1.0f) < 0.2f);
    REQUIRE(std::abs(bestX[1] - 1.0f) < 0.2f);
    REQUIRE(best < 0.1f);

    // Test the minimiseBatch method with start points
    std::vector<VectorT<float>> startPoints;
    VectorT<float> start1(2); start1 << 0.5f, 0.5f;
    VectorT<float> start2(2); start2 << 1.5f, 1.5f;
    startPoints.push_back(start1);
    startPoints.push_back(start2);

    SPDLOG_INFO("Testing minimiseBatch with {} start points", startPoints.size());
    auto results = bo.minimiseBatch(domain, quadratic, startPoints);

    float batchBest = 1e9f;
    VectorT<float> batchBestX(2);
    for(const auto &r : results) {
      if(std::get<1>(r) < batchBest) {
        batchBest = std::get<1>(r);
        batchBestX = std::get<0>(r);
      }
    }
    SPDLOG_INFO("Batch best value: {} at [{}, {}] from {} evaluations",
                 batchBest, batchBestX[0], batchBestX[1], results.size());
    REQUIRE(std::abs(batchBestX[0] - 1.0f) < 0.2f);
    REQUIRE(std::abs(batchBestX[1] - 1.0f) < 0.2f);
    REQUIRE(batchBest < 0.1f);

    // Test with empty start points (should use random initialization)
    SPDLOG_INFO("Testing minimiseBatch with empty start points");
    auto emptyResults = bo.minimiseBatch(domain, quadratic, {});
    REQUIRE(!emptyResults.empty());
    SPDLOG_INFO("Empty start points produced {} evaluations", emptyResults.size());

    // Verify we got some improvement over the worst case
    float worstInResults = 0.0f;
    for(const auto &r : emptyResults) {
      worstInResults = std::max(worstInResults, std::get<1>(r));
    }
    SPDLOG_INFO("Worst result value: {}", worstInResults);
    REQUIRE(worstInResults < 4.0f); // The worst case would be at corners (0,0) or (2,2) = 2
  }

  TEST_CASE("BayesianOptimise Configuration constructor", "[BayesianOptimise]")
  {
    // Test configuration-based constructor with JSON configuration
    std::string configJson = R"({
      "batchSize": 3,
      "maxIters": 10,
      "verbose": false
    })";

    SPDLOG_INFO("Testing Configuration constructor with custom parameters");
    SPDLOG_DEBUG("Configuration JSON: {}", configJson);

    Configuration config = Configuration::fromJSONString(configJson);
    BayesianOptimise bo(config);

    CostDomain<float> domain({-1.0f}, {3.0f});

    // Simple 1D quadratic: (x-1)^2
    auto func1D = [](const VectorT<float> &x) -> float {
      return static_cast<float>(std::pow(x[0] - 1.0f, 2));
    };

    SPDLOG_INFO("Running 1D optimization with configured parameters");
    auto result = bo.minimise(domain, func1D);
    SPDLOG_INFO("1D optimization result: {} at {}", std::get<1>(result), std::get<0>(result)[0]);
    REQUIRE(std::abs(std::get<0>(result)[0] - 1.0f) < 0.3f);
    REQUIRE(std::get<1>(result) < 0.2f);

    // Test batch optimization to verify the configured batch size is used
    SPDLOG_INFO("Testing batch optimization with configured parameters");
    auto batchResults = bo.minimiseBatch(domain, func1D, {});
    REQUIRE(!batchResults.empty());
    SPDLOG_INFO("Batch optimization produced {} evaluations (expected at least {} initial points)",
                 batchResults.size(), 3);
    // With batchSize=3, we should have at least 3 initial evaluations
    // The optimizer may converge early, so we don't expect the full maxIters*batchSize
    REQUIRE(batchResults.size() >= 3);

    // Verify we got a good result despite potential early convergence
    float batchBest = 1e9f;
    for(const auto &r : batchResults) {
      batchBest = std::min(batchBest, std::get<1>(r));
    }
    SPDLOG_INFO("Best batch result: {}", batchBest);
    REQUIRE(batchBest < 0.2f);
  }
}

namespace Ravl2
{
  TEST_CASE("BayesianOptimise works on wide domains, offsets and with adaptive length scale", "[BayesianOptimise]")
  {
    // [-5,5]^2 with the minimum at (1.3,-0.7): with defaults this used to stop at its first sample (cost 2.6),
    // and the result changed when a constant was added to the cost.
    CostDomain<float> domain({-5.0f, -5.0f}, {5.0f, 5.0f});
    VectorT<float> results[2];
    int i = 0;
    for(float offset : {0.0f, 1000.0f}) {
      auto f = [offset](const VectorT<float> &x) { return (x[0] - 1.3f) * (x[0] - 1.3f) + (x[1] + 0.7f) * (x[1] + 0.7f) + offset; };
      BayesianOptimise bo(size_t(30));
      auto [x, v] = bo.minimise(domain, f);
      CHECK(v - offset < 0.5f);
      results[i++] = x;
    }
    CHECK((results[0] - results[1]).norm() < 0.2f);

    // Adaptive length scale used to crash on the second iteration.
    auto f = [](const VectorT<float> &x) { return (x[0] - 1.3f) * (x[0] - 1.3f) + (x[1] + 0.7f) * (x[1] + 0.7f); };
    BayesianOptimise adaptive(20, 1, 0, false, 1.0f, 1e-6f, true, 42, 1e-6f, 5, 0.1f, 0.1f, true);
    auto [ax, av] = adaptive.minimise(domain, f);
    CHECK(av < 0.5f);

    // An explicit start of all zeros is evaluated (it used to be ignored).
    int zeroEvaluations = 0;
    auto counting = [&](const VectorT<float> &x) {
      if(x.isZero(0))
        ++zeroEvaluations;
      return f(x);
    };
    VectorT<float> zero = VectorT<float>::Zero(2);
    (void)BayesianOptimise(size_t(8)).minimise(domain, counting, zero);
    CHECK(zeroEvaluations >= 1);
  }
  // A bool means verbose and an integer means maxIters, without ambiguity.
  static_assert(std::is_constructible_v<BayesianOptimise, bool>);
  static_assert(std::is_constructible_v<BayesianOptimise, int>);
  static_assert(std::is_constructible_v<ParticleSwarmOptimise, bool>);
  static_assert(std::is_constructible_v<ParticleSwarmOptimise, int>);
}
