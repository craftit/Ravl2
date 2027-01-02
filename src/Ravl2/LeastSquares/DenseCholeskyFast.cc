//! @file
//! @brief The fast dense Cholesky's steps (DenseCholeskyKernels.inc), built for AVX2 and FMA (this file only; see
//! CMakeLists.txt).
//!
//! The linker keeps one copy of each inline function and template, whichever file it came from. Eigen is renamed
//! here, so none of its code built for AVX2 can stand in for the same code built for the baseline elsewhere (that
//! would break Repeatable's bits, or run AVX2 on a processor without it). Nothing else is included that could
//! leave such a copy: the build checks it (CheckFastSymbols.cmake). Callers check avx2Available() first.

#define Eigen Ravl2EigenAvx2
#include <cstddef>
#include <Eigen/Cholesky>
#include "Ravl2/LeastSquares/DenseCholesky.hh"

namespace Ravl2::detail::avx2
{
#include "Ravl2/LeastSquares/DenseCholeskyKernels.inc"
}// namespace Ravl2::detail::avx2
