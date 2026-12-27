#include <algorithm>
#include <cmath>
#include <deque>
#include <future>
#include <limits>
#include <numbers>
#include <numeric>
#include <random>
#include <stdexcept>
#include <vector>
#include <fmt/format.h>
#include <spdlog/spdlog.h>
#include "Ravl2/Threads.hh"
#include "Ravl2/Optimise/CmaesOptimise.hh"

namespace Ravl2
{
  std::string_view toString(CmaesStop stop)
  {
    switch(stop) {
      case CmaesStop::MaxEvaluations:
        return "MaxEvaluations";
      case CmaesStop::StepTolerance:
        return "StepTolerance";
      case CmaesStop::CostTolerance:
        return "CostTolerance";
      case CmaesStop::Stalled:
        return "Stalled";
    }
    return "Unknown";
  }

  CmaesOptimise::CmaesOptimise(Configuration &config)
      : Optimise(config),
        mMaxEvaluations(config.getUnsigned("maxEvaluations", "The most calls of the cost function", 2000, 1, 100000000)),
        mPopulationSize(config.getUnsigned("populationSize", "Samples in each generation (0: 4 + 3 ln n)", 0, 0, 100000)),
        mInitialSigma(config.getReal("initialSigma", "The first generation's spread, as a share of each range", 0.3, 1e-9, 10.0)),
        mTolX(config.getReal("tolX", "Stop when the spread is below this share of each range", 1e-6, 0.0, 1.0)),
        mTolFun(config.getReal("tolFun", "Stop when generations' best costs lie within this (0: off, for noisy costs)", 1e-12, 0.0, 1e30)),
        mNoisy(config.getBool("noisy", "Answer the distribution's mean, its cost averaged", false)),
        mFinalRepeats(config.getUnsigned("finalRepeats", "Evaluations of the answer to average when noisy", 5, 1, 100000)),
        mMaxThreads(config.getUnsigned("maxThreads", "Threads to evaluate a generation with (0: the calling thread)", 0, 0, 1024)),
        mSeed(config.getUnsigned("seed", "Random seed", 42, 0, std::numeric_limits<unsigned>::max())),
        mRestarts(config.getUnsigned("restarts", "Restarts after convergence, doubling the population (IPOP)", 0, 0, 20))
  {}

  namespace
  {
    //! Normal deviates from a 64-bit Mersenne Twister's raw output (Box-Muller), the same with any standard
    //! library, unlike std::normal_distribution.
    class NormalSource
    {
    public:
      explicit NormalSource(uint64_t seed)
          : m_rng(seed)
      {}
      double next()
      {
        if(m_haveSpare) {
          m_haveSpare = false;
          return m_spare;
        }
        constexpr double scale = 1.0 / 9007199254740992.0;// 2^-53
        const double u1 = static_cast<double>((m_rng() >> 11) + 1) * scale;// (0, 1]
        const double u2 = static_cast<double>(m_rng() >> 11) * scale;// [0, 1)
        const double r = std::sqrt(-2.0 * std::log(u1));
        const double a = 2.0 * std::numbers::pi * u2;
        m_spare = r * std::sin(a);
        m_haveSpare = true;
        return r * std::cos(a);
      }

    private:
      std::mt19937_64 m_rng;
      double m_spare = 0;
      bool m_haveSpare = false;
    };

    //! Reflect a coordinate into [0, 1].
    double reflect(double y)
    {
      if(y >= 0.0 && y <= 1.0)
        return y;
      double t = std::fmod(y, 2.0);
      if(t < 0)
        t += 2.0;
      return t > 1.0 ? 2.0 - t : t;
    }

    //! Evaluate each point, on up to 'threads' threads; each cost lands in its point's place.
    void evaluateAll(std::vector<double> &costs, const std::vector<VectorT<float>> &points, const std::function<float(const VectorT<float> &)> &func,
                     size_t maxThreads)
    {
      costs.assign(points.size(), 0.0);
      auto one = [&](size_t i) {
        const double c = static_cast<double>(func(points[i]));
        costs[i] = std::isfinite(c) ? c : std::numeric_limits<double>::infinity();
      };
      const size_t threads = std::min({maxThreads, points.size(), static_cast<size_t>(availableCpus())});
      if(threads <= 1) {
        for(size_t i = 0; i < points.size(); i++)
          one(i);
        return;
      }
      std::vector<std::future<void>> futures;
      for(size_t t = 0; t < threads; t++) {
        futures.push_back(std::async(std::launch::async, [&, t]() {
          for(size_t i = t; i < points.size(); i += threads)
            one(i);
        }));
      }
      for(auto &f : futures)
        f.get();// rethrows what the cost function threw
    }
  }// namespace

  std::tuple<VectorT<CmaesOptimise::RealT>, CmaesOptimise::RealT> CmaesOptimise::minimise(const CostDomain<RealT> &domain,
                                                                                          const std::function<RealT(const VectorT<RealT> &)> &func,
                                                                                          const VectorT<RealT> &start) const
  {
    CmaesReport report;
    return minimise(domain, func, start, report);
  }

  std::tuple<VectorT<CmaesOptimise::RealT>, CmaesOptimise::RealT> CmaesOptimise::minimise(const CostDomain<RealT> &domain,
                                                                                          const std::function<RealT(const VectorT<RealT> &)> &func,
                                                                                          const VectorT<RealT> &start, CmaesReport &report) const
  {
    using VectorXd = Eigen::VectorXd;
    using MatrixXd = Eigen::MatrixXd;
    report = CmaesReport();
    const Eigen::Index n = domain.min().size();
    if(n == 0 || domain.max().size() != n)
      throw std::invalid_argument("CmaesOptimise: the domain is empty, or its min and max differ in size.");
    const VectorXd lo = domain.min().cast<double>();
    const VectorXd range = (domain.max().cast<double>() - lo);
    if(!lo.allFinite() || !range.allFinite() || !(range.minCoeff() > 0))
      throw std::invalid_argument("CmaesOptimise: each unknown needs finite bounds, max above min.");
    const auto nd = static_cast<double>(n);
    const size_t firstLambda = mPopulationSize > 0 ? mPopulationSize : 4 + static_cast<size_t>(std::floor(3.0 * std::log(nd)));
    if(firstLambda < 2)
      throw std::invalid_argument("CmaesOptimise: the population must be at least 2.");
    if(mNoisy && mFinalRepeats == 0)
      throw std::invalid_argument("CmaesOptimise: noisy needs at least one final repeat to judge the answer by.");
    if(firstLambda + (mNoisy ? mFinalRepeats : 0) > mMaxEvaluations)
      throw std::invalid_argument(fmt::format("CmaesOptimise: {} evaluations are too few for one generation of {}{}.", mMaxEvaluations, firstLambda,
                                              mNoisy ? fmt::format(" and {} final repeats", mFinalRepeats) : std::string()));

    auto toDomain = [&](const VectorXd &y) {
      VectorT<RealT> x(n);
      for(Eigen::Index i = 0; i < n; i++)
        x[i] = static_cast<RealT>(lo[i] + range[i] * y[i]);
      return x;
    };
    NormalSource normal(mSeed);
    const size_t reserve = mNoisy ? mFinalRepeats : 0;
    std::vector<double> costs;

    // The best answer of all runs: the best sample, or with noise the run's final mean with the lowest average.
    VectorXd answer = VectorXd::Constant(n, 0.5);
    double answerCost = std::numeric_limits<double>::infinity();
    bool answered = false;

    VectorXd startMean = VectorXd::Constant(n, 0.5);
    if(start.size() == n) {
      for(Eigen::Index i = 0; i < n; i++)
        startMean[i] = std::clamp((static_cast<double>(start[i]) - lo[i]) / range[i], 0.0, 1.0);
    }

    for(size_t run = 0; run <= mRestarts; run++) {
      // Settings (Hansen's tutorial, table 1); the population doubles with each restart (IPOP).
      const size_t lambda = firstLambda << run;
      if(report.evaluations + lambda + reserve > mMaxEvaluations)
        break;
      const size_t mu = lambda / 2;
      VectorXd weights(static_cast<Eigen::Index>(mu));
      for(size_t i = 0; i < mu; i++)
        weights[Eigen::Index(i)] = std::log((static_cast<double>(lambda) + 1.0) / 2.0) - std::log(static_cast<double>(i) + 1.0);
      weights /= weights.sum();
      const double muEff = 1.0 / weights.squaredNorm();
      const double cSigma = (muEff + 2.0) / (nd + muEff + 5.0);
      const double dSigma = 1.0 + 2.0 * std::max(0.0, std::sqrt((muEff - 1.0) / (nd + 1.0)) - 1.0) + cSigma;
      const double cc = (4.0 + muEff / nd) / (nd + 4.0 + 2.0 * muEff / nd);
      const double c1 = 2.0 / ((nd + 1.3) * (nd + 1.3) + muEff);
      const double cMu = std::min(1.0 - c1, 2.0 * (muEff - 2.0 + 1.0 / muEff) / ((nd + 2.0) * (nd + 2.0) + muEff));
      const double chiN = std::sqrt(nd) * (1.0 - 1.0 / (4.0 * nd) + 1.0 / (21.0 * nd * nd));
      const size_t window = 10 + static_cast<size_t>(std::ceil(30.0 * nd / static_cast<double>(lambda)));

      // The state, in the domain scaled to [0, 1]. A restart starts somewhere new: uniform in the domain.
      VectorXd mean = startMean;
      if(run > 0) {
        for(Eigen::Index i = 0; i < n; i++)
          mean[i] = 0.5 + 0.5 * std::erf(normal.next() / std::numbers::sqrt2);
      }
      double sigma = mInitialSigma;
      MatrixXd C = MatrixXd::Identity(n, n);
      MatrixXd B = MatrixXd::Identity(n, n);
      VectorXd D = VectorXd::Ones(n);
      MatrixXd invSqrtC = MatrixXd::Identity(n, n);
      VectorXd pc = VectorXd::Zero(n);
      VectorXd pSigma = VectorXd::Zero(n);
      std::vector<VectorXd> ys(lambda, VectorXd(n));
      std::vector<VectorT<RealT>> points(lambda);
      std::vector<size_t> order(lambda);
      std::deque<double> recentBest;
      size_t generation = 0;
      CmaesStop stop = CmaesStop::MaxEvaluations;

      while(report.evaluations + lambda + reserve <= mMaxEvaluations) {
        // Sample, reflect into the domain, and use the reflected step. Measured against two alternatives on a turned
        // ellipsoid (axes 1 to 1e-3, 10 and 20 unknowns) with its minimum on or beyond the bounds, 100 to 300 seeds
        // each: Hansen's clip of a repaired step's Mahalanobis length (2011) changed nothing beyond the seeds' spread
        // (ending within 1e-3 of the best in 218 to 255 of 300 against 219 to 261); updating with the unreflected
        // step (the distribution unbounded, the cost mirrored) did much worse (19 and 35 of 100 against 71 and 90).
        for(size_t k = 0; k < lambda; k++) {
          VectorXd z(n);
          for(Eigen::Index i = 0; i < n; i++)
            z[i] = normal.next();
          VectorXd x = mean + sigma * (B * D.cwiseProduct(z));
          for(Eigen::Index i = 0; i < n; i++)
            x[i] = reflect(x[i]);
          ys[k] = (x - mean) / sigma;
          points[k] = toDomain(x);
        }
        evaluateAll(costs, points, func, mMaxThreads);
        report.evaluations += lambda;
        report.generations++;
        generation++;
        std::iota(order.begin(), order.end(), size_t(0));
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return costs[a] < costs[b] || (costs[a] == costs[b] && a < b); });
        if(!mNoisy && costs[order[0]] < answerCost) {
          answerCost = costs[order[0]];
          answer = mean + sigma * ys[order[0]];
          answered = true;
        }

        // Move the mean, and update the evolution paths, the covariance and the step size.
        VectorXd yw = VectorXd::Zero(n);
        for(size_t i = 0; i < mu; i++)
          yw += weights[Eigen::Index(i)] * ys[order[i]];
        const VectorXd oldMean = mean;
        mean += sigma * yw;
        pSigma = (1.0 - cSigma) * pSigma + std::sqrt(cSigma * (2.0 - cSigma) * muEff) * (invSqrtC * yw);
        const double pSigmaNorm = pSigma.norm();
        const double g = static_cast<double>(generation);
        const bool hSigma = pSigmaNorm / std::sqrt(1.0 - std::pow(1.0 - cSigma, 2.0 * g)) < (1.4 + 2.0 / (nd + 1.0)) * chiN;
        pc = (1.0 - cc) * pc + (hSigma ? std::sqrt(cc * (2.0 - cc) * muEff) : 0.0) * yw;
        MatrixXd rankMu = MatrixXd::Zero(n, n);
        for(size_t i = 0; i < mu; i++)
          rankMu.noalias() += weights[Eigen::Index(i)] * ys[order[i]] * ys[order[i]].transpose();
        const double lost = hSigma ? 0.0 : c1 * cc * (2.0 - cc);
        C = (1.0 - c1 - cMu + lost) * C + c1 * (pc * pc.transpose()) + cMu * rankMu;
        sigma *= std::exp((cSigma / dSigma) * (pSigmaNorm / chiN - 1.0));

        // The covariance's square root and inverse square root.
        C = (0.5 * (C + C.transpose())).eval();
        const Eigen::SelfAdjointEigenSolver<MatrixXd> eig(C);
        B = eig.eigenvectors();
        D = eig.eigenvalues().cwiseMax(1e-300).cwiseSqrt();
        invSqrtC = B * D.cwiseInverse().asDiagonal() * B.transpose();

        if(verbose() && generation % 10 == 0)
          SPDLOG_INFO("CMA-ES run {} generation {}: {} evaluations, generation's best {}, sigma {}", run, generation, report.evaluations, costs[order[0]], sigma);

        // Stopping.
        recentBest.push_back(costs[order[0]]);
        if(recentBest.size() > window)
          recentBest.pop_front();
        if(sigma * std::sqrt(C.diagonal().maxCoeff()) < mTolX && sigma * pc.cwiseAbs().maxCoeff() < mTolX) {
          stop = CmaesStop::StepTolerance;
          break;
        }
        if(mTolFun > 0 && recentBest.size() == window) {
          const auto [lowest, highest] = std::minmax_element(recentBest.begin(), recentBest.end());
          const double spread = std::max(*highest - *lowest, costs[order.back()] - costs[order.front()]);
          if(spread < mTolFun) {
            stop = CmaesStop::CostTolerance;
            break;
          }
        }
        if(D.maxCoeff() > 1e7 * D.minCoeff() || (mean == oldMean && sigma * D.maxCoeff() < 1e-12)) {
          stop = CmaesStop::Stalled;
          break;
        }
      }
      report.stop = stop;
      report.sigma = sigma * D.maxCoeff();
      report.restarts = run;
      if(mNoisy) {
        // The run's answer is its mean, judged by the average of finalRepeats evaluations.
        std::vector<VectorT<RealT>> repeats(mFinalRepeats, toDomain(mean));
        evaluateAll(costs, repeats, func, mMaxThreads);
        report.evaluations += mFinalRepeats;
        const double average = std::accumulate(costs.begin(), costs.end(), 0.0) / static_cast<double>(mFinalRepeats);
        if(!answered || average < answerCost) {
          answer = mean;
          answerCost = average;
          answered = true;
        }
      }
      if(stop == CmaesStop::MaxEvaluations)
        break;
    }
    report.cost = answerCost;
    return {toDomain(answer), static_cast<RealT>(answerCost)};
  }

  void initCmaesOptimise()
  {}

  namespace
  {
    [[maybe_unused]] bool g_register = defaultConfigFactory().registerNamedType<Optimise, CmaesOptimise>("CmaesOptimise");
  }

}// namespace Ravl2
