//! @file
//! @brief Random sample consensus: fit a model to data that contains outliers.

#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <vector>

namespace Ravl2
{
  //! Settings of ransac().
  struct RansacOptions {
    size_t maxIterations = 500;//!< The most samples to try.
    double inlierThreshold = 1.0;//!< An item is an inlier if its error (not squared) is below this.
    double confidence = 0.999;//!< Stop early once a sample free of outliers has been drawn with this probability.
    size_t minInliers = 0;//!< Fail unless the best model has at least this many inliers.
  };

  //! @brief Several models fitted to one sample, as a minimal solver gives (the five-point essential matrix gives up
  //! to ten): ransac() scores each. No allocation.
  template <typename ModelT, size_t MaxN>
  struct RansacCandidates {
    std::array<ModelT, MaxN> models {};
    size_t count = 0;

    //! Add a model; ignored when full.
    void push(const ModelT &model)
    {
      if(count < MaxN)
        models[count++] = model;
    }
  };

  //! What ransac() found.
  template <typename ModelT>
  struct RansacResult {
    ModelT model;//!< The best model, as fitted to its sample (not refined).
    std::vector<size_t> inliers;//!< Indices of the items within the threshold of it, in increasing order.
    double score = 0;//!< Sum over items of min(squared error, squared threshold): lower is better.
    size_t iterations = 0;//!< Samples tried.
  };

  //! @brief Fit a model to data with outliers by random sampling (the MSAC form of RANSAC).
  //!
  //! Samples are drawn with the generator given, and with arithmetic that is the same on every platform: the
  //! same generator, seed and data give the same result everywhere the model fits and errors do.
  //!
  //! @code
  //! std::mt19937 rng(seed);
  //! auto found = ransac<Line2ABC<float>>(points.size(), 2, options, rng,
  //!   [&](std::span<const size_t> sample) -> std::optional<Line2ABC<float>> { ... },   // fit to the sample
  //!   [&](const Line2ABC<float> &line, size_t i) { return sqr(line.distance(points[i])); });
  //! @endcode
  //! @param dataSize The number of items of data.
  //! @param sampleSize How many items one model fit needs.
  //! @param rng A random bit generator, such as std::mt19937. It is advanced.
  //! @param fit Called as fit(std::span<const size_t> sample) with the indices of a sample; returns
  //!        std::optional<ModelT>, empty if the sample is degenerate, or RansacCandidates<ModelT, N> when a sample
  //!        gives several models (each is scored; samples are counted, not models).
  //! @param squaredError Called as squaredError(model, index); returns the squared error of one item.
  //! @return Nothing if there is too little data, no sample could be fitted, or too few inliers were found.
  //! Thread safety: reentrant; the generator must not be shared between threads.
  template <typename ModelT, std::uniform_random_bit_generator RngT, typename FitT, typename ErrorT>
  [[nodiscard]] std::optional<RansacResult<ModelT>> ransac(size_t dataSize,
                                                           size_t sampleSize,
                                                           const RansacOptions &options,
                                                           RngT &rng,
                                                           FitT &&fit,
                                                           ErrorT &&squaredError)
  {
    if(sampleSize == 0 || dataSize < sampleSize)
      return std::nullopt;
    const double threshold2 = options.inlierThreshold * options.inlierThreshold;
    std::vector<size_t> order(dataSize);
    std::iota(order.begin(), order.end(), size_t(0));

    std::optional<ModelT> best;
    double bestScore = std::numeric_limits<double>::infinity();
    size_t needed = options.maxIterations;
    size_t iterations = 0;
    while(iterations < needed) {
      iterations++;
      // A partial shuffle: the first sampleSize entries become a sample without repeats.
      for(size_t i = 0; i < sampleSize; i++) {
        const size_t j = i + (rng() - RngT::min()) % (dataSize - i);
        std::swap(order[i], order[j]);
      }
      auto consider = [&](const ModelT &model) {
        double score = 0;
        size_t inliers = 0;
        for(size_t i = 0; i < dataSize && score < bestScore; i++) {
          const double e2 = squaredError(model, i);
          if(e2 < threshold2) {
            score += e2;
            inliers++;
          } else {
            score += threshold2;
          }
        }
        if(!(score < bestScore))
          return;
        bestScore = score;
        best = model;
        // How many samples until one is all inliers, at the share of inliers just seen.
        const double share = static_cast<double>(inliers) / static_cast<double>(dataSize);
        const double allInliers = std::pow(share, static_cast<double>(sampleSize));
        if(allInliers >= 1.0) {
          needed = iterations;
        } else if(allInliers > 0.0 && options.confidence < 1.0) {
          const double n = std::log(1.0 - options.confidence) / std::log1p(-allInliers);
          if(n < static_cast<double>(options.maxIterations))
            needed = std::max(iterations, static_cast<size_t>(std::ceil(n)));
        }
      };
      const auto fitted = fit(std::span<const size_t>(order.data(), sampleSize));
      if constexpr(requires { fitted.count; }) {
        for(size_t k = 0; k < fitted.count; k++)
          consider(fitted.models[k]);
      } else {
        if(fitted)
          consider(*fitted);
      }
    }
    if(!best)
      return std::nullopt;

    RansacResult<ModelT> result {std::move(*best), {}, bestScore, iterations};
    for(size_t i = 0; i < dataSize; i++) {
      if(squaredError(result.model, i) < threshold2)
        result.inliers.push_back(i);
    }
    if(result.inliers.size() < options.minInliers)
      return std::nullopt;
    return result;
  }

}// namespace Ravl2
