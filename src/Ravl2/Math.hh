
#pragma once

#include <cstdint>
#include <cmath>
#include <limits>
#include <numbers>
#include <type_traits>

namespace Ravl2
{

  //! Get the sign of number
  //! returns -1,0 or 1
  template <typename T>
  constexpr T sign(T val)
  {
    return T(T(0) < val) - (val < T(0));
  }

  //! Returns the value 'a' with a sign of 'b'.
  template <typename RealT>
  constexpr RealT sign(RealT a, RealT b)
  { return (b >= 0) ? std::abs(a) : - std::abs(a); }

  namespace detail
  {
    //! 2^(mantissa bits): adding it to a smaller value rounds that value to a whole number.
    template <typename RealT>
    inline constexpr RealT roundingMagic = RealT(1ULL << (std::numeric_limits<RealT>::digits - 1));
  }

  //! @brief x rounded to the nearest whole number, for |x| < 2^23 (float) or 2^52 (double); exactly as std::lrint.
  //! Adding and taking away 2^23 (with x's sign) rounds in the current rounding mode (to nearest, ties to even, by
  //! default), as lrint does, but inline, so loops vectorise. Use intRound() when x may be larger or NaN.
  template <typename RealT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] constexpr RealT roundSmall(RealT x) noexcept
  {
#if defined(__FAST_MATH__)
    return std::nearbyint(x);// (x + m) - m may be folded to x
#else
    const RealT m = std::copysign(detail::roundingMagic<RealT>, x);
    return (x + m) - m;
#endif
  }

  //! Returns the value x rounded to the nearest integer, exactly as std::lrint (ties to even by default).
  //! Values in range are rounded inline (roundSmall()); larger ones, already whole numbers, and NaN go to lrint.
  template <typename RealT, typename IntT = int>
   requires std::is_floating_point<RealT>::value
  constexpr IntT intRound(RealT x)
  {
    if(std::abs(x) < detail::roundingMagic<RealT>)
      return IntT(roundSmall(x));
    return IntT(std::lrint(x));
  }

  //! Returns the greatest integral  value  less  than  or equal  to  'x'.
  template <typename RealT, typename IntT = int>
    requires std::is_floating_point<RealT>::value
  constexpr IntT intFloor(RealT x)
  {
    return static_cast<IntT>(std::floor(x));
  }

  //! Returns the greatest integral  value  less  than  or equal  to  'x'.
  template <typename RealT, typename IntT = int>
    requires std::is_integral_v<RealT>
  constexpr IntT intFloor(RealT x)
  {
    return static_cast<IntT>(x);
  }

  //! A number as a whole number and what is left over: x = whole + fraction, with 0 <= fraction <= 1.
  template <typename RealT>
  struct FloorAndFraction {
    int whole;
    RealT fraction;
  };

  //! @brief Split x into the greatest whole number not above it, and the rest.
  //! Same values as std::floor(x) and x - std::floor(x), for x in the range of an int.
  //! For inner loops: std::floor() is slow on x86-64 unless the compiler may use SSE4.1, which it can't by default.
  template <typename RealT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] constexpr FloorAndFraction<RealT> floorAndFraction(RealT x)
  {
#if defined(__SSE4_1__) || defined(__aarch64__)
    const RealT whole = std::floor(x);
    return {int(whole), x - whole};
#else
    int whole = int(x);// Towards zero
    RealT fraction = x - RealT(whole);
    if(fraction < 0) [[unlikely]] {
      --whole;
      fraction = x - RealT(whole);
    }
    return {whole, fraction};
#endif
  }

  //! A whole number has nothing left over.
  template <typename IntT>
    requires std::is_integral_v<IntT>
  [[nodiscard]] constexpr FloorAndFraction<double> floorAndFraction(IntT x)
  {
    return {int(x), 0.0};
  }

  //! Returns the value x rounded to the nearest integer.
  template <typename RealT, typename IntT = int>
    requires std::is_integral_v<RealT>
  constexpr IntT intRound(RealT x)
  {
    return static_cast<IntT>(x);
  }

  //! Returns the smallest integral  value  greater  than  or equal  to  'x'.
  template <typename RealT, typename IntT = int>
    requires std::is_floating_point<RealT>::value
  constexpr IntT intCeil(RealT x)
  {
    return static_cast<IntT>(std::ceil(x));
  }

  //! Returns the smallest integral  value  greater  than  or equal  to  'x'.
  template <typename RealT, typename IntT = int>
    requires std::is_integral_v<RealT>
  constexpr IntT intCeil(RealT x)
  {
    return x;
  }

  //! @brief Is integer power of 2 ?
  //! @return true if 'i' is a power of 2.

  template <typename IntT>
    requires std::is_integral<IntT>::value
  [[nodiscard]] constexpr bool isPow2(IntT i)
  {
    IntT j = 1;
    while(j < i)
      j *= 2;
    return i == j;
  }

  //! @brief Is x near zero ?
  //! By default this will check if the x is within the machine epsilon.
  //! The smallest number that can be added to 1.0 to get a result different from 1.0.
  //! @param x value to check
  //! @param tol tolerance, default is machine epsilon.
  //! @return true if 'x' is near zero.
  template <class RealT>
   requires std::is_floating_point<RealT>::value
  constexpr bool isNearZero(RealT x, RealT tol = std::numeric_limits<RealT>::epsilon())
  {
    return std::abs(x) < tol;
  }

  //! @brief Returns the square of 'x'.
  template <typename DataT>
  constexpr DataT sqr(const DataT &x)
  {
    return x * x;
  }

  //! @brief Convert degrees to radians
  //! @note Only accepts floating-point types. Use 180.0f not 180 to avoid
  //! silent truncation to zero with integer arguments.
  template <typename RealT>
  requires std::floating_point<RealT>
  constexpr RealT deg2rad(RealT x)
  {
    return x * static_cast<RealT>(std::numbers::pi / 180.0);
  }

  template <typename IntT>
  requires std::is_integral_v<IntT>
  [[nodiscard]] double deg2rad(IntT x)
  {
    return static_cast<double>(x) * M_PI / 180.0;
  }

  //! @brief Convert radians to degrees
  //! @note Only accepts floating-point types.
  template <typename RealT>
  requires std::floating_point<RealT>
  constexpr RealT rad2deg(RealT x)
  {
    return x * static_cast<RealT>(180.0 / std::numbers::pi);
  }

}// namespace Ravl2