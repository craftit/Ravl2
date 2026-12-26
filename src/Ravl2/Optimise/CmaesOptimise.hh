//! @file
//! @brief CMA-ES: the covariance matrix adaptation evolution strategy, for costs that are noisy, rough or have no
//! gradient, in up to a few hundred dimensions.

#pragma once

#include <cstdint>
#include <functional>
#include <string_view>
#include <tuple>
#include "Ravl2/Optimise/Optimise.hh"

namespace Ravl2
{
  //! Why a CMA-ES run stopped.
  enum class CmaesStop : uint8_t
  {
    MaxEvaluations,//!< The budget of evaluations was spent.
    StepTolerance,//!< The search distribution shrank below tolX: converged.
    CostTolerance,//!< The best cost of each generation stopped changing (tolFun): converged.
    //! Numerically stuck: the distribution stopped moving (its steps no longer change the mean), or its shape
    //! became too narrow in one direction to go on (axis lengths over 1e7 to 1).
    Stalled
  };

  //! The name of a stop reason.
  [[nodiscard]] std::string_view toString(CmaesStop stop);

  //! What a run of CmaesOptimise did.
  struct CmaesReport {
    CmaesStop stop = CmaesStop::MaxEvaluations;
    size_t evaluations = 0;//!< Calls of the cost function, the answer's included.
    size_t generations = 0;//!< Over all runs.
    size_t restarts = 0;//!< Restarts made (setRestarts()).
    double sigma = 0;//!< The last run's final step size, as a share of the domain's ranges.
    //! The answer's cost: the best sample's, or with noisy(), the average of finalRepeats evaluations at the mean.
    double cost = 0;
  };

  //! @brief CMA-ES (Hansen): a population is sampled from a normal distribution, the best half pulls the mean
  //! towards it, and the distribution's covariance and step size adapt to the shape of the cost.
  //!
  //! For costs from simulations and experiments: noisy, discontinuous, with no gradient, and with more unknowns
  //! than a Bayesian search handles well (5 to a few hundred). It needs many evaluations (hundreds to thousands,
  //! about 10 n^2 to converge on a smooth cost of n unknowns), but each generation's are independent, so they run
  //! in parallel (maxThreads).
  //!
  //! @code
  //! CmaesOptimise cmaes;
  //! cmaes.setMaxEvaluations(2000);
  //! cmaes.setMaxThreads(8);                       // the cost function must then be safe to call from threads
  //! cmaes.setNoisy(true);                         // answer the distribution's mean, not the luckiest sample
  //! CostDomain<float> domain({0.0f, 0.0f, -1.0f}, {1.0f, 2.0f, 1.0f});
  //! CmaesReport report;
  //! auto [best, cost] = cmaes.minimise(domain, [&](const VectorT<float> &x) { return simulate(x); }, start, report);
  //! @endcode
  //!
  //! Several minima: setRestarts() runs again from random points with a doubled population each time (IPOP).
  //!
  //! Method: the (mu/mu_w, lambda)-CMA-ES with cumulative step size adaptation and rank-one and rank-mu updates of
  //! the covariance, with the settings of Hansen's tutorial ("The CMA Evolution Strategy: A Tutorial", 2016). It
  //! works in the domain scaled to [0, 1] in each dimension, so the domain's ranges set the units. A sample
  //! outside the domain is reflected back into it, and the reflected point is used in the update.
  //!
  //! Noise: by default the answer is the best sample seen. With noise that is the luckiest sample, not the best
  //! setting: setNoisy(true) answers the distribution's mean instead, its cost the average of finalRepeats
  //! evaluations. A larger population (setPopulationSize()) averages more noise in each generation; turn the cost
  //! tolerance off (0) when costs are noisy, or it may stop on a lucky lull.
  //!
  //! Repeatable: with a fixed seed (the default) a run gives the same answer each time and whatever maxThreads is:
  //! the samples are drawn before they are evaluated, and ranked by cost, then by their place in the population.
  //! Across platforms and builds it is close but not the same to the bit: the normal deviates are made here from
  //! the generator's raw output (std::normal_distribution differs between standard libraries), but through the
  //! platform's log, sin and cos, and the covariance's eigenvectors depend on the instructions Eigen uses.
  //!
  //! Thread safety: minimise() may be called from several threads on one CmaesOptimise. The cost function is
  //! called from up to maxThreads threads at once.
  class CmaesOptimise : public Optimise
  {
  public:
    using RealT = Optimise::RealT;

    CmaesOptimise() = default;

    //! Constructor from configuration: maxEvaluations, populationSize, initialSigma, tolX, tolFun, noisy,
    //! finalRepeats, restarts, maxThreads, seed, verbose.
    explicit CmaesOptimise(Configuration &config);

    //! @brief Find the minimum.
    //! @param domain The bounds of each unknown: finite, max above min.
    //! @param func The cost. A cost that isn't finite counts as worse than any other.
    //! @param start Where to centre the first generation; the domain's centre if empty.
    //! @return The answer and its cost.
    //! @throws std::invalid_argument if the domain isn't finite with max above min, the population is under 2,
    //!         noisy with finalRepeats 0, or maxEvaluations is too few for one generation (with finalRepeats
    //!         when noisy).
    [[nodiscard]] std::tuple<VectorT<RealT>, RealT> minimise(const CostDomain<RealT> &domain, const std::function<RealT(const VectorT<RealT> &)> &func,
                                                             const VectorT<RealT> &start = VectorT<RealT>()) const override;

    //! As minimise() above, saying what the run did.
    [[nodiscard]] std::tuple<VectorT<RealT>, RealT> minimise(const CostDomain<RealT> &domain, const std::function<RealT(const VectorT<RealT> &)> &func,
                                                             const VectorT<RealT> &start, CmaesReport &report) const;

    //! The most calls of the cost function (default 2000).
    void setMaxEvaluations(size_t count)
    {
      mMaxEvaluations = count;
    }
    //! Samples in each generation; 0 (the default) for 4 + 3 ln(n). Larger averages more noise and explores more.
    void setPopulationSize(size_t count)
    {
      mPopulationSize = count;
    }
    //! The first generation's spread, as a share of each unknown's range (default 0.3).
    void setInitialSigma(double sigma)
    {
      mInitialSigma = sigma;
    }
    //! Stop when the distribution's spread in every direction, and its recent movement (the evolution path), are
    //! below this share of the ranges (default 1e-6).
    void setStepTolerance(double tolerance)
    {
      mTolX = tolerance;
    }
    //! Stop when the best cost of each of the last 10 + 30 n / lambda generations, and all the costs of the
    //! latest, lie within this of each other (default 1e-12; 0 turns it off, as it should be for noisy costs).
    void setCostTolerance(double tolerance)
    {
      mTolFun = tolerance;
    }
    //! Answer the distribution's mean, with its cost averaged over finalRepeats evaluations (default false).
    void setNoisy(bool noisy)
    {
      mNoisy = noisy;
    }
    //! How many evaluations of the answer to average when noisy (default 5).
    void setFinalRepeats(size_t repeats)
    {
      mFinalRepeats = repeats;
    }
    //! Threads to evaluate a generation with; 0 or 1 for the calling thread only (default 0). At most one for
    //! each CPU this process may use.
    void setMaxThreads(size_t threads)
    {
      mMaxThreads = threads;
    }
    //! @brief Restart up to this many times after a run converges, each with twice the population, from a random
    //! point in the domain (IPOP-CMA-ES; default 0). For costs with several minima: Rosenbrock's valley in 10
    //! dimensions has a false one that a single run can settle in. The answer is the best of all runs.
    void setRestarts(size_t restarts)
    {
      mRestarts = restarts;
    }
    //! The random seed (default 42). From a configuration, up to 2^32 - 1.
    void setSeed(uint64_t seed)
    {
      mSeed = seed;
    }

  private:
    size_t mMaxEvaluations = 2000;
    size_t mPopulationSize = 0;
    double mInitialSigma = 0.3;
    double mTolX = 1e-6;
    double mTolFun = 1e-12;
    bool mNoisy = false;
    size_t mFinalRepeats = 5;
    size_t mMaxThreads = 0;
    uint64_t mSeed = 42;
    size_t mRestarts = 0;
  };

  void initCmaesOptimise();

}// namespace Ravl2
