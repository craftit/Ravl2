#include "Ravl2/LeastSquares/DenseCholesky.hh"

namespace Ravl2::detail
{
#ifdef RAVL2_FAST_CHOLESKY_AVX2
  bool fastCholeskyAvailable()
  {
    static const bool available = [] {
      __builtin_cpu_init();
      return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    }();
    return available;
  }
#else
  bool fastCholeskyAvailable()
  {
    return false;
  }

  bool choleskySolveFast(double *, std::ptrdiff_t, const double *, double *)
  {
    return false;// Never called: fastCholeskyAvailable() is false.
  }
#endif
}// namespace Ravl2::detail
