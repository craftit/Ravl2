#include "Ravl2/LeastSquares/DenseCholesky.hh"

#include <algorithm>
#include <system_error>
#include <thread>
#include <vector>

#if defined(__APPLE__) && defined(RAVL2_WITH_ACCELERATE)
#define ACCELERATE_NEW_LAPACK
#include <Accelerate/Accelerate.h>
#endif

namespace Ravl2::detail
{
  namespace
  {
    constexpr std::ptrdiff_t kBlock = 512;      //!< Columns factorised at a time.
    //! Columns of the trailing matrix a thread updates at a time (not used with Accelerate).
    [[maybe_unused]] constexpr std::ptrdiff_t kStrip = 512;

    //! One build's steps.
    struct Steps {
      bool (*factorBlock)(double *, std::ptrdiff_t, std::ptrdiff_t);
      void (*solvePanel)(const double *, double *, std::ptrdiff_t, std::ptrdiff_t, std::ptrdiff_t);
      void (*updateStrip)(double *, const double *, const double *, std::ptrdiff_t, std::ptrdiff_t, std::ptrdiff_t, std::ptrdiff_t);
      void (*solveFactored)(const double *, std::ptrdiff_t, const double *, double *);
    };

    Steps steps()
    {
#ifdef RAVL2_FAST_CHOLESKY_AVX2
      if(avx2Available())
        return {avx2::factorBlock, avx2::solvePanel, avx2::updateStrip, avx2::solveFactored};
#endif
      return {baseline::factorBlock, baseline::solvePanel, baseline::updateStrip, baseline::solveFactored};
    }

    //! Run work(i) for i in [0, count) on up to 'threads' threads, each taking every threads'th i (the same work
    //! whichever thread does it). Out of threads: the rest done here.
    template <typename WorkT>
    void share(std::ptrdiff_t count, unsigned threads, const WorkT &work)
    {
      const auto parts = static_cast<std::ptrdiff_t>(std::clamp<std::ptrdiff_t>(threads, 1, std::max<std::ptrdiff_t>(1, count)));
      const auto run = [&](std::ptrdiff_t part) {
        for(std::ptrdiff_t i = part; i < count; i += parts)
          work(i);
      };
      if(parts <= 1) {
        run(0);
        return;
      }
      std::vector<std::jthread> workers;
      for(std::ptrdiff_t part = 1; part < parts; part++) {
        try {
          workers.emplace_back(run, part);
        } catch(const std::system_error &) {
          run(part);
        }
      }
      run(0);
    }// The workers join here.

    bool blocked(const Steps &s, double *a, std::ptrdiff_t n, unsigned threads, std::ptrdiff_t block, std::ptrdiff_t stripWidth)
    {
      for(std::ptrdiff_t k = 0; k < n; k += block) {
        const std::ptrdiff_t kb = std::min(block, n - k);
        double *diag = a + k + k * n;
        if(!s.factorBlock(diag, n, kb))
          return false;
        const std::ptrdiff_t rest = n - k - kb;
        if(rest == 0)
          break;
        double *panel = diag + kb;
        // The panel in row strips; then the trailing matrix's lower part in column strips, each from its
        // diagonal down.
        const std::ptrdiff_t strips = (rest + stripWidth - 1) / stripWidth;
        share(strips, threads, [&](std::ptrdiff_t i) {
          const std::ptrdiff_t r0 = i * stripWidth;
          s.solvePanel(diag, panel + r0, n, std::min(stripWidth, rest - r0), kb);
        });
        double *trailing = panel + kb * n;
        share(strips, threads, [&](std::ptrdiff_t i) {
          const std::ptrdiff_t j0 = i * stripWidth;
          s.updateStrip(trailing + j0 + j0 * n, panel + j0, panel + j0, n, rest - j0, std::min(stripWidth, rest - j0), kb);
        });
      }
      return true;
    }

#if defined(__APPLE__) && defined(RAVL2_WITH_ACCELERATE)
    //! Blocked, with the panels and trailing updates in Accelerate (its own threads); the diagonal blocks ours.
    bool accelerate(const Steps &s, double *a, std::ptrdiff_t n)
    {
      constexpr std::ptrdiff_t strip = 1024;
      const auto i = [](std::ptrdiff_t v) { return static_cast<__LAPACK_int>(v); };
      for(std::ptrdiff_t k = 0; k < n; k += kBlock) {
        const std::ptrdiff_t kb = std::min(kBlock, n - k);
        double *diag = a + k + k * n;
        if(!s.factorBlock(diag, n, kb))
          return false;
        const std::ptrdiff_t rest = n - k - kb;
        if(rest == 0)
          break;
        double *panel = diag + kb;
        cblas_dtrsm(CblasColMajor, CblasRight, CblasLower, CblasTrans, CblasNonUnit, i(rest), i(kb), 1.0, diag, i(n), panel, i(n));
        double *trailing = panel + kb * n;
        for(std::ptrdiff_t j0 = 0; j0 < rest; j0 += strip)
          cblas_dgemm(CblasColMajor, CblasNoTrans, CblasTrans, i(rest - j0), i(std::min(strip, rest - j0)), i(kb), -1.0, panel + j0, i(n),
                      panel + j0, i(n), 1.0, trailing + j0 + j0 * n, i(n));
      }
      return true;
    }
#endif
  }// namespace

  bool fastCholeskyAvailable()
  {
    return true;
  }

  bool avx2Available()
  {
#ifdef RAVL2_FAST_CHOLESKY_AVX2
    static const bool available = [] {
      __builtin_cpu_init();
      return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    }();
    return available;
#else
    return false;
#endif
  }

  bool choleskySolveBlocked(double *a, std::ptrdiff_t n, const double *b, double *x, unsigned threads, std::ptrdiff_t block)
  {
    const Steps s = steps();
    if(!blocked(s, a, n, threads, std::max<std::ptrdiff_t>(1, block), std::max<std::ptrdiff_t>(1, block)))
      return false;
    s.solveFactored(a, n, b, x);
    return true;
  }

  bool choleskySolveFast(double *a, std::ptrdiff_t n, const double *b, double *x, unsigned threads)
  {
    const Steps s = steps();
#if defined(__APPLE__) && defined(RAVL2_WITH_ACCELERATE)
    // Accelerate has threads of its own: blocked whatever the count.
    (void)threads;
    const bool oneBlock = n < 2 * kBlock;
#else
    // Small, or one thread: one block, as Eigen's LLT does it (on one thread that's 10 to 25 % faster than blocks).
    const bool oneBlock = n < 2 * kBlock || threads <= 1;
#endif
    if(oneBlock) {
      if(!s.factorBlock(a, n, n))
        return false;
    } else {
#if defined(__APPLE__) && defined(RAVL2_WITH_ACCELERATE)
      if(!accelerate(s, a, n))
        return false;
#else
      if(!blocked(s, a, n, threads, kBlock, kStrip))
        return false;
#endif
    }
    s.solveFactored(a, n, b, x);
    return true;
  }
}// namespace Ravl2::detail
