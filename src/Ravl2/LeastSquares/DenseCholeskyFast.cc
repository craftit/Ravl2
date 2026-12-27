//! @file
//! @brief The fast dense Cholesky: Eigen's, built for AVX2 and FMA (this file only; see CMakeLists.txt).
//!
//! The linker keeps one copy of each inline function and template, whichever file it came from. Eigen is renamed
//! here, so none of its code built for AVX2 can stand in for the same code built for the baseline elsewhere (that
//! would break Repeatable's bits, or run AVX2 on a processor without it). Nothing else is included that could
//! leave such a copy: the build checks it (CheckFastSymbols.cmake). Callers check fastCholeskyAvailable() first.

#define Eigen Ravl2EigenAvx2
#include <Eigen/Cholesky>
#include "Ravl2/LeastSquares/DenseCholesky.hh"

namespace Ravl2::detail
{
  bool choleskySolveFast(double *a, std::ptrdiff_t n, const double *b, double *x)
  {
    Eigen::Map<Eigen::MatrixXd> matrix(a, n, n);
    const Eigen::LLT<Eigen::Ref<Eigen::MatrixXd>> llt(matrix);
    if(llt.info() != Eigen::Success)
      return false;
    Eigen::Map<Eigen::VectorXd>(x, n) = llt.solve(Eigen::Map<const Eigen::VectorXd>(b, n));
    return true;
  }
}// namespace Ravl2::detail
