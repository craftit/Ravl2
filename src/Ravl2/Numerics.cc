#include <atomic>
#include "Ravl2/Numerics.hh"

namespace Ravl2
{
  namespace
  {
    std::atomic<NumericsMode> gDefaultNumerics {NumericsMode::Repeatable};
  }

  void setDefaultNumerics(NumericsMode mode)
  {
    gDefaultNumerics.store(mode == NumericsMode::Default ? NumericsMode::Repeatable : mode, std::memory_order_relaxed);
  }

  NumericsMode defaultNumerics()
  {
    return gDefaultNumerics.load(std::memory_order_relaxed);
  }
}// namespace Ravl2
