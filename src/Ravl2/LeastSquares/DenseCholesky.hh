//! @file
//! @brief Dense Cholesky solves for SparseLM in the two numerics modes (Numerics.hh); internal.
//!
//! Repeatable is Eigen's LLT, single-threaded. Fast is blocked: each block of columns factorised, the panel under
//! it solved, and the trailing matrix updated in strips shared among threads. Its steps come from
//! DenseCholeskyKernels.inc, built for AVX2 and FMA where the processor has them, else for the baseline; on Apple
//! chips the panels and updates go to Accelerate (its own threads: VECLIB_MAXIMUM_THREADS). Each strip is worked the
//! same way whichever thread takes it, so a build gives the same bits for any thread count (Accelerate aside).

#pragma once

#include <cstddef>

namespace Ravl2::detail
{
  //! True: the fast dense Cholesky is blocked and threaded everywhere (it was once only on x86-64 with AVX2).
  [[nodiscard]] bool fastCholeskyAvailable();

  //! @brief Factorise the n x n symmetric positive definite matrix 'a' (column-major, leading dimension n; its
  //! lower triangle read) in place as L Lᵀ, L in the lower triangle, and solve for x in a x = b. Blocked, with
  //! the trailing updates shared among up to 'threads' threads (0 or 1: the calling thread only). Systems smaller
  //! than two blocks, and any on one thread (Eigen's LLT is faster there), are factorised in one block. The strict upper triangle is left with values of no use.
  //! @return False if a isn't positive definite.
  bool choleskySolveFast(double *a, std::ptrdiff_t n, const double *b, double *x, unsigned threads = 1);

  //! The same, with the block size given, and the trailing strips as wide (for tests: small blocks on small
  //! matrices, several strips to share), and no Accelerate.
  bool choleskySolveBlocked(double *a, std::ptrdiff_t n, const double *b, double *x, unsigned threads, std::ptrdiff_t block);

  //! True if the processor runs the AVX2 and FMA build of the steps.
  [[nodiscard]] bool avx2Available();

  // The steps, built twice (DenseCholeskyKernels.inc): for AVX2 and FMA, and for the baseline.
#define RAVL2_DENSE_CHOLESKY_STEPS                                                                                                \
  bool factorBlock(double *a, std::ptrdiff_t lda, std::ptrdiff_t kb);                                                          \
  void solvePanel(const double *l, double *panel, std::ptrdiff_t lda, std::ptrdiff_t rows, std::ptrdiff_t kb);                  \
  void updateStrip(double *c, const double *p, const double *q, std::ptrdiff_t lda, std::ptrdiff_t rows, std::ptrdiff_t cols,  \
                   std::ptrdiff_t kb);                                                                                          \
  void solveFactored(const double *a, std::ptrdiff_t n, const double *b, double *x);
  namespace avx2
  {
    RAVL2_DENSE_CHOLESKY_STEPS
  }
  namespace baseline
  {
    RAVL2_DENSE_CHOLESKY_STEPS
  }
#undef RAVL2_DENSE_CHOLESKY_STEPS
}// namespace Ravl2::detail
