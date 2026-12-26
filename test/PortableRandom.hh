//! @file
//! @brief Uniform and normal deviates that are the same with any standard library.
//! std::uniform_real_distribution and std::normal_distribution are free to differ between implementations (libc++
//! and libstdc++ do), so a test that builds its data with them sees different data on macOS and Linux. These take
//! only the generator's raw output, which the standard fixes (std::mt19937 and std::mt19937_64), and are drop-in
//! replacements: construct with the same parameters and call with the generator.

#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>

namespace Ravl2::Test
{
  //! A double in [0, 1) from 53 bits of the generator's raw output (one draw of a 64-bit generator, two of a
  //! 32-bit one).
  template <typename RngT>
  double portableUniform01(RngT &rng)
  {
    constexpr double scale = 1.0 / 9007199254740992.0;// 2^-53
    if constexpr(RngT::max() - RngT::min() >= 0xFFFFFFFFFFFFFFFFull) {
      return static_cast<double>(static_cast<uint64_t>(rng() - RngT::min()) >> 11) * scale;
    } else {
      static_assert(RngT::max() - RngT::min() == 0xFFFFFFFFull, "A generator with 32 or 64 bits of output");
      const auto a = static_cast<uint64_t>(rng() - RngT::min()) >> 5;// 27 bits
      const auto b = static_cast<uint64_t>(rng() - RngT::min()) >> 6;// 26 bits
      return static_cast<double>((a << 26) | b) * scale;
    }
  }

  //! Like std::uniform_real_distribution: uniform in [a, b).
  template <typename RealT = double>
  class PortableUniform
  {
  public:
    explicit PortableUniform(RealT a = 0, RealT b = 1)
        : mA(a),
          mB(b)
    {}

    template <typename RngT>
    RealT operator()(RngT &rng)
    {
      return static_cast<RealT>(double(mA) + (double(mB) - double(mA)) * portableUniform01(rng));
    }

  private:
    RealT mA;
    RealT mB;
  };

  //! Like std::normal_distribution: normal deviates by Box-Muller, the second of each pair kept for the next call.
  //! std::log, std::sin and std::cos may differ in their last bit between maths libraries, so the deviates are the
  //! same to within rounding, not always to the bit.
  template <typename RealT = double>
  class PortableNormal
  {
  public:
    explicit PortableNormal(RealT mean = 0, RealT sigma = 1)
        : mMean(mean),
          mSigma(sigma)
    {}

    template <typename RngT>
    RealT operator()(RngT &rng)
    {
      double z;
      if(mHaveSpare) {
        mHaveSpare = false;
        z = mSpare;
      } else {
        const double u1 = 1.0 - portableUniform01(rng);// (0, 1]
        const double u2 = portableUniform01(rng);
        const double r = std::sqrt(-2.0 * std::log(u1));
        const double angle = 2.0 * std::numbers::pi * u2;
        mSpare = r * std::sin(angle);
        mHaveSpare = true;
        z = r * std::cos(angle);
      }
      return static_cast<RealT>(double(mMean) + double(mSigma) * z);
    }

  private:
    RealT mMean;
    RealT mSigma;
    double mSpare = 0;
    bool mHaveSpare = false;
  };
}// namespace Ravl2::Test
