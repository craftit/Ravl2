#include <cmath>
#include <numbers>
#include <stdexcept>
#include <fmt/format.h>
#include "Ravl2/Estimation/KalmanFilter.hh"

namespace Ravl2
{
  namespace
  {
    //! log Gamma(a) for a a whole or half number from 1/2 up, by Gamma(a + 1) = a Gamma(a) from Gamma(1) = 1 or
    //! Gamma(1/2) = sqrt(pi). std::lgamma writes the global signgam, so isn't safe to call from several threads.
    double logGammaHalf(int twiceA)
    {
      double value = twiceA % 2 == 0 ? 0.0 : 0.5 * std::log(std::numbers::pi);
      for(int twice = twiceA % 2 == 0 ? 2 : 1; twice < twiceA; twice += 2)
        value += std::log(0.5 * twice);
      return value;
    }

    //! The regularised lower incomplete gamma function P(a, x), by its series below a + 1 and its continued
    //! fraction above (Lentz's method), to double precision. logGammaA is log Gamma(a).
    double gammaP(double a, double x, double logGammaA)
    {
      if(x <= 0)
        return 0.0;
      const double logPrefix = a * std::log(x) - x - logGammaA;
      if(x < a + 1) {
        double term = 1.0 / a;
        double sum = term;
        for(int n = 1; n < 1000; n++) {
          term *= x / (a + n);
          sum += term;
          if(std::abs(term) < std::abs(sum) * 1e-16)
            break;
        }
        return sum * std::exp(logPrefix);
      }
      constexpr double tiny = 1e-300;
      double b = x + 1 - a;
      double c = 1 / tiny;
      double d = 1 / b;
      double h = d;
      for(int i = 1; i < 1000; i++) {
        const double an = -i * (i - a);
        b += 2;
        d = an * d + b;
        if(std::abs(d) < tiny)
          d = tiny;
        c = b + an / c;
        if(std::abs(c) < tiny)
          c = tiny;
        d = 1 / d;
        const double delta = d * c;
        h *= delta;
        if(std::abs(delta - 1) < 1e-16)
          break;
      }
      return 1.0 - std::exp(logPrefix) * h;
    }
  }// namespace

  double chiSquareGate(double probability, int dof)
  {
    if(!(probability > 0 && probability < 1))
      throw std::invalid_argument(fmt::format("chiSquareGate: the probability must be between 0 and 1, not {}.", probability));
    if(dof < 1 || dof > 1000)
      throw std::invalid_argument(fmt::format("chiSquareGate: {} degrees of freedom; 1 to 1000 are handled.", dof));
    // The chi-square CDF with k degrees of freedom is P(k / 2, x / 2): find x by bisection, then polish.
    const double a = 0.5 * dof;
    const double logGammaA = logGammaHalf(dof);
    double low = 0.0;
    double high = static_cast<double>(dof) + 10.0 * std::sqrt(2.0 * dof) + 50.0;
    while(gammaP(a, 0.5 * high, logGammaA) < probability)
      high *= 2;
    for(int i = 0; i < 200 && high - low > 1e-13 * high; i++) {
      const double mid = 0.5 * (low + high);
      (gammaP(a, 0.5 * mid, logGammaA) < probability ? low : high) = mid;
    }
    return 0.5 * (low + high);
  }

}// namespace Ravl2
