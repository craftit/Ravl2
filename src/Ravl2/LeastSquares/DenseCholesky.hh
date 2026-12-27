//! @file
//! @brief Dense Cholesky solves for SparseLM in the two numerics modes (Numerics.hh); internal.

#pragma once

#include <cstddef>

namespace Ravl2::detail
{
  //! True where the fast dense Cholesky has code of its own for this processor (x86-64 with AVX2 and FMA).
  //! Elsewhere Fast is the same code as Repeatable.
  [[nodiscard]] bool fastCholeskyAvailable();

  //! @brief Factorise the n x n symmetric positive definite matrix 'a' (column-major, leading dimension n; its
  //! lower triangle read) in place as L Lᵀ, L in the lower triangle, and solve for x in a x = b.
  //! @details Built for AVX2 and FMA: call only where fastCholeskyAvailable(). False if a isn't positive definite.
  bool choleskySolveFast(double *a, std::ptrdiff_t n, const double *b, double *x);
}// namespace Ravl2::detail
