//! @file
//! @brief Robust kernels: how much a term with a large error counts in a least-squares fit.
//!
//! A kernel belongs to a group of terms of a solver, and can be changed between solves:
//!
//! @code
//! ws.group(0).kernel = RobustKernel::huber(2.0);    // errors beyond 2 count linearly, not squared
//! ws.group(1).kernel = RobustKernel::tukey(4.0);    // errors beyond 4 are ignored altogether
//! @endcode
//!
//! The scale is in the units of the error the kernel sees: standard deviations if a sigma is given with each
//! term (the residual is divided by it), else the residual's own units. When the noise isn't known,
//! robustScale() estimates it from the residuals of a first fit.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

namespace Ravl2
{
  //! @brief A robust kernel, applied to the squared error of a term.
  //!
  //! The error of a term is measured after dividing by its measurement noise, so the scale is in standard
  //! deviations when a noise is given to the solver, and in the residual's own units when it is not.
  //! A fit minimises half the sum of rho(e^2) over its terms; every kernel has rho(e^2) = e^2 for small errors.
  //!
  //! This is a plain value: it holds nothing about individual terms, and can be changed between solves (for
  //! example to tighten a cut as a fit closes in).
  struct RobustKernel {
    enum class Kind : uint8_t
    {
      None,//!< Plain least squares.
      Huber,//!< Quadratic up to the scale, linear beyond it.
      PseudoHuber,//!< A smooth form of Huber.
      Cauchy,//!< Grows as the log of the error: tolerates heavy tails.
      Tukey,//!< Terms beyond the scale are ignored altogether.
      BiGaussian//!< Beyond the scale, terms count as if their variance were 'spread' times larger.
    };

    Kind kind = Kind::None;
    double scale = 1.0;//!< The size of error at which the kernel starts to act.
    double spread = 1.0;//!< BiGaussian only: the variance of outliers over that of inliers (> 1).

    [[nodiscard]] static constexpr RobustKernel none()
    {
      return {};
    }
    [[nodiscard]] static constexpr RobustKernel huber(double scale)
    {
      return {Kind::Huber, scale, 1.0};
    }
    [[nodiscard]] static constexpr RobustKernel pseudoHuber(double scale)
    {
      return {Kind::PseudoHuber, scale, 1.0};
    }
    [[nodiscard]] static constexpr RobustKernel cauchy(double scale)
    {
      return {Kind::Cauchy, scale, 1.0};
    }
    [[nodiscard]] static constexpr RobustKernel tukey(double scale)
    {
      return {Kind::Tukey, scale, 1.0};
    }
    [[nodiscard]] static constexpr RobustKernel biGaussian(double scale, double spread)
    {
      return {Kind::BiGaussian, scale, spread};
    }

    //! The robust cost of a term with the given squared error.
    [[nodiscard]] double rho(double squaredError) const
    {
      const double k2 = scale * scale;
      switch(kind) {
        case Kind::None: break;
        case Kind::Huber:
          return squaredError <= k2 ? squaredError : 2.0 * scale * std::sqrt(squaredError) - k2;
        case Kind::PseudoHuber:
          return 2.0 * k2 * (std::sqrt(1.0 + squaredError / k2) - 1.0);
        case Kind::Cauchy:
          return k2 * std::log1p(squaredError / k2);
        case Kind::Tukey: {
          if(squaredError >= k2)
            return k2 / 3.0;
          const double u = 1.0 - squaredError / k2;
          return (k2 / 3.0) * (1.0 - u * u * u);
        }
        case Kind::BiGaussian:
          return squaredError <= k2 ? squaredError : squaredError / spread + (1.0 - 1.0 / spread) * k2;
      }
      return squaredError;
    }

    //! The weight of a term with the given squared error: the slope of rho(). 1 for small errors.
    [[nodiscard]] double weight(double squaredError) const
    {
      const double k2 = scale * scale;
      switch(kind) {
        case Kind::None: break;
        case Kind::Huber:
          return squaredError <= k2 ? 1.0 : scale / std::sqrt(squaredError);
        case Kind::PseudoHuber:
          return 1.0 / std::sqrt(1.0 + squaredError / k2);
        case Kind::Cauchy:
          return 1.0 / (1.0 + squaredError / k2);
        case Kind::Tukey: {
          if(squaredError >= k2)
            return 0.0;
          const double u = 1.0 - squaredError / k2;
          return u * u;
        }
        case Kind::BiGaussian:
          return squaredError <= k2 ? 1.0 : 1.0 / spread;
      }
      return 1.0;
    }

    //! Is a term with this squared error an inlier: is its error below the scale? Always true with no kernel.
    [[nodiscard]] bool isInlier(double squaredError) const
    {
      return kind == Kind::None || squaredError < scale * scale;
    }
  };

  //! The name of a kind of kernel.
  [[nodiscard]] std::string_view toString(RobustKernel::Kind kind);

  //! @brief A robust estimate of the standard deviation of residuals: 1.4826 times their median size.
  //! Use it to set a kernel's scale from the data between solves.
  //! @param residuals The residuals, signed or not. They are reordered. Empty gives 0.
  [[nodiscard]] double robustScale(std::span<double> residuals);

}// namespace Ravl2
