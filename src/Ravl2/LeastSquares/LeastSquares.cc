#include <algorithm>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/RobustKernel.hh"

namespace Ravl2
{
  std::string_view toString(RobustKernel::Kind kind)
  {
    switch(kind) {
      case RobustKernel::Kind::None: return "None";
      case RobustKernel::Kind::Huber: return "Huber";
      case RobustKernel::Kind::PseudoHuber: return "PseudoHuber";
      case RobustKernel::Kind::Cauchy: return "Cauchy";
      case RobustKernel::Kind::Tukey: return "Tukey";
      case RobustKernel::Kind::BiGaussian: return "BiGaussian";
    }
    return "Unknown";
  }

  double robustScale(std::span<double> residuals)
  {
    if(residuals.empty())
      return 0.0;
    for(double &r : residuals)
      r = std::abs(r);
    const auto mid = residuals.begin() + static_cast<std::ptrdiff_t>(residuals.size() / 2);
    std::nth_element(residuals.begin(), mid, residuals.end());
    double median = *mid;
    if(residuals.size() % 2 == 0) {
      // Even count: the mean of the two middle values.
      median = 0.5 * (median + *std::max_element(residuals.begin(), mid));
    }
    return 1.4826 * median;
  }

  std::string_view toString(StopReason reason)
  {
    switch(reason) {
      case StopReason::CostTolerance: return "CostTolerance";
      case StopReason::StepTolerance: return "StepTolerance";
      case StopReason::GradientTolerance: return "GradientTolerance";
      case StopReason::MaxIterations: return "MaxIterations";
      case StopReason::TimeBudget: return "TimeBudget";
      case StopReason::Singular: return "Singular";
      case StopReason::NoTerms: return "NoTerms";
      case StopReason::AllOutliers: return "AllOutliers";
      case StopReason::NotFinite: return "NotFinite";
    }
    return "Unknown";
  }

  std::string toString(const SolveReport &report)
  {
    std::string text = fmt::format("{} after {} iterations ({} kept), cost {:.6g} -> {:.6g}",
                                   toString(report.reason), report.iterations, report.accepted, report.initialCost, report.finalCost);
    if(report.weaklyConstrained())
      text += fmt::format("; weakly constrained (diagonal ratio {:.2g}, weakest pivot {:.2g})", report.diagonalRatio, report.weakestPivot);
    return text;
  }

}// namespace Ravl2
