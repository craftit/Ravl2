//! @file
//! @brief The fast dense Cholesky's steps (DenseCholeskyKernels.inc) for the baseline processor: Apple's and other
//! ARM chips, and x86-64 without AVX2.

#include <cstddef>
#include "Ravl2/Types.hh"// Eigen, with its warnings quietened
#include "Ravl2/LeastSquares/DenseCholesky.hh"

namespace Ravl2::detail::baseline
{
#include "Ravl2/LeastSquares/DenseCholeskyKernels.inc"
}// namespace Ravl2::detail::baseline
