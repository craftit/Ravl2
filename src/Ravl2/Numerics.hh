//! @file
//! @brief Repeatable or fast arithmetic, process-wide, for the routines that offer both.
//!
//! Repeatable (the default) gives the same bits on every run of the same build, whatever the thread count: what
//! benchmarks and checks against earlier results want. Fast may use code chosen for the processor it runs on (AVX2
//! and FMA, say, or Apple's Accelerate), and other orders of arithmetic (blocks), so its last digits change from
//! one machine to another; results agree with Repeatable's to
//! rounding. Routines that offer both take a NumericsMode, where Default means defaultNumerics().
//! @code
//! Ravl2::setDefaultNumerics(Ravl2::NumericsMode::Fast);   // a real-time application, at start-up
//! @endcode
//! Routines that offer both: SparseLM (its dense factorisation).

#pragma once

#include <cstdint>

namespace Ravl2
{
  //! How a routine that offers both does its arithmetic.
  enum class NumericsMode : uint8_t
  {
    Default,   //!< As defaultNumerics() says.
    Repeatable,//!< The same bits on every run of the same build.
    Fast       //!< The fastest code for this processor; the last digits may differ between machines.
  };

  //! @brief Set what Default means: Repeatable (the starting value) or Fast. Default sets it back to Repeatable.
  //! Thread-safe; a mode given to a routine still wins.
  void setDefaultNumerics(NumericsMode mode);

  //! What Default means now: Repeatable or Fast. Thread-safe.
  [[nodiscard]] NumericsMode defaultNumerics();

  //! A requested mode resolved: 'requested' if not Default, else defaultNumerics().
  [[nodiscard]] inline NumericsMode numericsFor(NumericsMode requested)
  {
    return requested != NumericsMode::Default ? requested : defaultNumerics();
  }
}// namespace Ravl2
