
#include <cstddef>
#include <array>
#include <limits>
#include "Ravl2/Math/PrimeFactors.hh"

namespace Ravl2
{

  /*  pfac.c    CCMATH mathematics library source code.
  *
  *  Copyright (C)  2000   Daniel A. Atkinson    All rights reserved.
  *  This code may be redistributed under the terms of the GNU library
  *  public license (LGPL). ( See the lgpl.license file for details.)
  * ------------------------------------------------------------------------
  */

  namespace
  {
    //! Factor n into kk[1..kk[0]] in ascending order (fftgc/fftgr size their work buffer from the last, largest
    //! factor) by trial division, so any prime is found. (A table of the primes up to 2053 used to limit the
    //! FFT to sizes with no larger prime factor.) Returns false if n has more than 31 prime factors.
    template <typename IntT>
    bool factorise(size_t n, IntT *kk)
    {
      size_t j = 0;
      size_t num = n;
      for(size_t p = 2; p * p <= num; p += (p == 2 ? 1 : 2)) {
        while(num % p == 0) {
          if(j == 31)
            return false;
          kk[++j] = IntT(p);
          num /= p;
        }
      }
      if(num > 1) {
        if(j == 31)
          return false;
        kk[++j] = IntT(num);
      }
      kk[0] = IntT(j);
      return true;
    }

    template <typename IntT>
    size_t pfacImpl(size_t n, IntT *kk, int fe)
    {
      size_t dc = 1;
      if(fe == 'e') {
        n -= (n % 2);
        dc = 2;
      }
      // 0 and 1 have no prime factors.
      if(n <= 1) {
        kk[0] = 0;
        return n;
      }
      // Only a number with more than 31 factors (> 2^31) can fail; then take the next smaller one, as before.
      for(; n > 1; n -= dc) {
        if(factorise(n, kk))
          return n;
      }
      kk[0] = 0;
      return 0;
    }
  }// namespace

  size_t pfac(size_t n, size_t *kk, int fe)
  {
    return pfacImpl(n, kk, fe);
  }

  size_t pfac(size_t n, int *kk, int fe)
  {
    if(n > size_t(std::numeric_limits<int>::max())) {
      kk[0] = 0;
      return 0;
    }
    return pfacImpl(n, kk, fe);
  }

}// namespace Ravl2