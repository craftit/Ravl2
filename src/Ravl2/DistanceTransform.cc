
#include "Ravl2/DistanceTransform.hh"
#include <cassert>
#include <cmath>
#include <limits>

namespace Ravl2
{
  void squaredDistance1d(std::span<double> out, std::span<int> nearest, std::span<const double> f, DistanceLineScratch &scratch)
  {
    const size_t n = f.size();
    assert(out.size() == n);
    assert(nearest.empty() || nearest.size() == n);
    constexpr double inf = std::numeric_limits<double>::infinity();
    std::vector<int> &v = scratch.v;
    std::vector<double> &z = scratch.z;
    v.resize(n);
    z.resize(n + 1);
    // The lower envelope of the parabolas rooted at the finite samples.
    size_t k = 0;
    bool any = false;
    for(size_t q = 0; q < n; q++) {
      if(!std::isfinite(f[q]))
        continue;
      if(!any) {
        any = true;
        k = 0;
        v[0] = static_cast<int>(q);
        z[0] = -inf;
        z[1] = inf;
        continue;
      }
      const double dq = static_cast<double>(q);
      double s = 0;
      while(true) {
        const double dv = static_cast<double>(v[k]);
        s = ((f[q] + dq * dq) - (f[static_cast<size_t>(v[k])] + dv * dv)) / (2.0 * dq - 2.0 * dv);
        if(s > z[k] || k == 0)
          break;
        k--;
      }
      k++;
      v[k] = static_cast<int>(q);
      z[k] = s;
      z[k + 1] = inf;
    }
    if(!any) {
      for(size_t q = 0; q < n; q++)
        out[q] = inf;
      for(int &p : nearest)
        p = -1;
      return;
    }
    k = 0;
    for(size_t q = 0; q < n; q++) {
      while(z[k + 1] < static_cast<double>(q))
        k++;
      const double d = static_cast<double>(q) - static_cast<double>(v[k]);
      out[q] = d * d + f[static_cast<size_t>(v[k])];
      if(!nearest.empty())
        nearest[q] = v[k];
    }
  }

}// namespace Ravl2
