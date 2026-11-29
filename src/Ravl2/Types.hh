//
// Created by charles on 05/08/24.
//

#pragma once

#include <cctype>
#include <istream>
#include <string_view>
#include <optional>

#ifndef CEREAL_THREAD_SAFE
#define CEREAL_THREAD_SAFE 1
#endif

#include <span>
#include <any>
#include <fmt/ostream.h>
#if RAVL2_LINUX_NATIVE_EIGEN
#include <eigen3/Eigen/Dense>
#include <eigen3/Eigen/Geometry>
#else
#pragma GCC diagnostic push
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wduplicated-branches"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wnull-dereference"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#include <Eigen/Dense>
#include <Eigen/Geometry>
#pragma GCC diagnostic pop
#endif
#include <cereal/cereal.hpp>
#include <cereal/types/array.hpp>

#include "Ravl2/Index.hh"
#include "Ravl2/Math.hh"

namespace Ravl2
{
  //! @brief Define allowed copy modes for converting between Arrays
  //! If auto is selected, data will be copied / converted if the format is
  //! not compatible with the target type
  enum class CopyModeT : uint8_t
  {
    Never,
    Auto,
    Always
  };

  //! Is the inside of a boundary on the left or right side of the boundary?
  //! This is used for pixel boundaries and polygons.
  enum class BoundaryOrientationT : uint8_t
  {
    INSIDE_LEFT,
    INSIDE_RIGHT
  };

  inline BoundaryOrientationT reverse(BoundaryOrientationT orient)
  {
    return (orient == BoundaryOrientationT::INSIDE_LEFT) ? BoundaryOrientationT::INSIDE_RIGHT : BoundaryOrientationT::INSIDE_LEFT;
  }

  template <typename DataT>
  using VectorT = Eigen::Matrix<DataT, Eigen::Dynamic, 1>;

  //template <typename DataT> using TensorT = Eigen::Tensor<DataT>;

  template <typename DataT>
  using MatrixT = Eigen::Matrix<DataT, Eigen::Dynamic, Eigen::Dynamic>;

  using IndexSizeT = Eigen::Index;
  using IndexT = Eigen::Index;

  using EmbeddingMatrixT = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic>;
  using VectorViewT = std::span<float>;
  using ConstVectorViewT = std::span<const float>;

  template< typename RealT>
  std::span<RealT> span(VectorT<RealT> &data)
  {
    return std::span<RealT>(data.data(), static_cast<std::size_t>(data.size()));
  }

  template< typename RealT>
  std::span<const RealT> span(const VectorT<RealT> &data)
  {
    return std::span<const RealT>(data.data(), static_cast<std::size_t>(data.size()));
  }

  template <typename DataT, IndexSizeT N>
  using Point = Eigen::Matrix<DataT, N, 1>;

  template <typename DataT, IndexSizeT N>
  using Vector = Eigen::Matrix<DataT, N, 1>;

  template <typename DataT, IndexSizeT N, IndexSizeT M>
  using Matrix = Eigen::Matrix<DataT, N, M>;

  //template <typename DataT, unsigned N> using Tensor = xt::xtensor<DataT, N>;

  using Vector4f = Vector<float, 4>;
  using Vector3f = Vector<float, 3>;
  using Vector3d = Vector<double, 3>;
  using Vector2f = Vector<float, 2>;
  using Vector2d = Vector<double, 2>;
  using Point2f = Point<float, 2>;
  using Point2d = Point<double, 2>;
  using AngleAxisf = Vector4f;

  using Matrix2f = Matrix<float, 2, 2>;
  using Matrix3f = Matrix<float, 3, 3>;
  using Matrix3d = Matrix<double, 3, 3>;

  //! Convert to a string
  [[nodiscard]] std::string toString(Vector3f v);
  [[nodiscard]] std::string toString(Vector3d v);
  [[nodiscard]] std::string toString(Vector2f v);
  [[nodiscard]] std::string toString(Vector2d v);
  //std::string toString(const VectorT &v);

  template <typename DataT>
  [[nodiscard]] bool is16ByteAligned(const DataT *data)
  {
    return (reinterpret_cast<uintptr_t>(data) & static_cast<uintptr_t>(0xf)) == 0;
  }

  //! Check there are no nan's or infinities in an eigen matrix
  template <typename DataT, int N, int M>
  [[nodiscard]] bool isFinite(const Eigen::Matrix<DataT, N, M> &mat)
  {
    return mat.array().isFinite().all();
  }

  //! This is a hack to prevent the compiler optimizing away benchmark code
  void doNothing();

  //! Get a human-readable name for a type.
  [[nodiscard]] std::string typeName(const std::type_info &type);

  //! Get a human-readable name for a type.
  [[nodiscard]] std::string typeName(const std::type_index &type);

  //! Get a human-readable name for a type.
  template<typename DataT>
  [[nodiscard]] std::string typeName(const DataT &obj)
  {
    return typeName(typeid(const_cast<DataT &>(obj))); // We want to keep the 'const' out of the type.
  }

  //! Get a human-readable name for a type.
  template<typename DataT>
  [[nodiscard]] std::string typeName()
  {
    return typeName(typeid(DataT));
  }

  //! Demangle a C++ symbol name
  [[nodiscard]] std::string demangle(const char *name);

  //! Get value from any container with boolean return value indicating success
  template <typename OutT>
  bool anyGet(const std::any &x, OutT &value)
  {
    try {
      value = std::any_cast<OutT>(x);
    } catch(std::bad_any_cast &) {
      return false;
    }
    return true;
  }

  //! Create an object from a string.
  template <typename DataT>
  DataT fromString(const std::string &text)
  {
    DataT val;
    std::istringstream is(text);
    is >> val;
    return val;
  }

  //! Parse a bool from a string.
  //! The primary template's `istringstream >> bool` parses numerically (1/0) and
  //! FAILS on the words "true"/"false" (no std::boolalpha), silently yielding false.
  //! JSON booleans stringify as "true"/"false" (nlohmann::to_string), so the generic
  //! path made Configuration::get<bool> always return its default for a JSON bool —
  //! a landmine that only stays hidden where the default already matches. Accept both
  //! the word and numeric forms (case-insensitively) so get<bool> reads config files.
  template <>
  inline bool fromString<bool>(const std::string &text)
  {
    std::string lower = text;
    for(auto &c : lower)
      c = char(std::tolower(static_cast<unsigned char>(c)));
    if(lower == "true" || lower == "1") { return true; }
    if(lower == "false" || lower == "0") { return false; }
    // Fall back to a boolalpha stream parse for anything unexpected.
    bool val = false;
    std::istringstream is(text);
    is >> std::boolalpha >> val;
    return val;
  }

  //! Register an alternative name for a type.
  bool registerTypeName(const std::type_info &type, const std::string &name);

  //! Default formatting for converting Eigen matrices to strings
  [[nodiscard]] const Eigen::IOFormat &defaultEigenFormat();

  //! Skip whitespace, then consume 'text' exactly (its own spaces match any whitespace); sets failbit otherwise.
  //! For reading back the labels written by operator<< implementations, e.g. expectText(is, "Affine(SR=").
  inline std::istream &expectText(std::istream &is, std::string_view text)
  {
    for(char want : text) {
      if(std::isspace(static_cast<unsigned char>(want))) {
        is >> std::ws;
        continue;
      }
      is >> std::ws;
      if(is.peek() != std::char_traits<char>::to_int_type(want)) {
        is.setstate(std::ios::failbit);
        return is;
      }
      is.get();
    }
    return is;
  }

  //! Read a fixed-size Eigen matrix or vector written with defaultEigenFormat() ("([1 2][3 4])"; a column vector
  //! is "([1][2])"), or as plain whitespace-separated values in row-major order (Eigen's default output).
  template <typename Derived>
  std::istream &readEigen(std::istream &is, Eigen::MatrixBase<Derived> &mat)
  {
    is >> std::ws;
    const bool formatted = is.peek() == '(';
    if(formatted)
      is.get();
    for(Eigen::Index r = 0; r < mat.rows() && is; ++r) {
      if(formatted)
        expectText(is, "[");
      for(Eigen::Index c = 0; c < mat.cols() && is; ++c)
        is >> mat(r, c);
      if(formatted)
        expectText(is, "]");
    }
    if(formatted)
      expectText(is, ")");
    return is;
  }

  template<typename T>
  struct is_eigen_type {
    static constexpr bool value = std::is_base_of_v<Eigen::MatrixBase<typename T::PlainObject>, T>;
  };


  //! Set a value to zero in for either an eigen matrix or a vector, or double
  template <typename T>
  void setZero(T &val)
  {
    if constexpr(is_eigen_type<T>::value) {
      val = T::Zero();
    } else if constexpr(std::is_arithmetic_v<T>) {
      val = T(0);
    } else {
      static_assert(is_eigen_type<T>::value || std::is_arithmetic_v<T>, "Unsupported type for setZero");
    }
  }

  //! Time units as used in std::chrono
  enum class TimeUnitT
  {
    Hours, //!< h
    Minutes, //!< min
    Seconds, //!< s
    Milliseconds, //!< ms
    Microseconds, //!< us
    Nanoseconds //!< ns
  };

  //! Convert a time unit to a string
  //! @return a string based on the std::chrono literals for those units
  [[nodiscard]]
  std::string_view toString(TimeUnitT unit);

  //! Convert a string to a time unit
  //! @return optional containing unit
  [[nodiscard]]
  std::optional<TimeUnitT> fromString(std::string_view unit);

  //! Convert a string to a std::chrono::duration
  //! @tparam Rep The representation type of the duration (e.g., int, float)
  //! @tparam Period The period type of the duration (e.g., std::ratio<1>)
  //! @param str The string to convert
  //! @return The duration value
  template <typename Rep, typename Period>
  [[nodiscard]]
  std::optional<std::chrono::duration<Rep, Period> > fromStringToDuration(const std::string& str);

  template <typename DurationT,typename RepT = DurationT::rep, typename PeriodT = DurationT::period>
  requires std::is_same_v<DurationT, std::chrono::duration<RepT, PeriodT>>
  [[nodiscard]]
  std::optional<DurationT> fromStringToDuration(const std::string& str)
  {
    return fromStringToDuration<RepT,PeriodT>(str);
  }

}// namespace Ravl2

template <typename T>
struct fmt::formatter<Eigen::WithFormat<T>> : ostream_formatter {};

#if 0
template <typename T>
requires std::is_base_of_v<Eigen::DenseBase<T>, T>
struct fmt::formatter<T> : ostream_formatter {};
#else
template <class _Scalar, int _Rows, int _Cols, int _Options, int _MaxRows, int _MaxCols>
struct fmt::formatter<Eigen::Matrix<_Scalar, _Rows, _Cols, _Options, _MaxRows, _MaxCols>>
{
  template<typename ParseContext>
  constexpr auto parse(ParseContext& ctx) {
    return ctx.begin();
  }

  template<typename FormatContext>
  auto format(Eigen::Matrix<_Scalar, _Rows, _Cols, _Options, _MaxRows, _MaxCols> const& mat, FormatContext& ctx) const
  {
    if constexpr(_Rows == 1 && _Cols == 1)
      return fmt::format_to(ctx.out(), "{}", mat(0,0));
    else
      return fmt::format_to(ctx.out(), "{}", Eigen::WithFormat(mat, Ravl2::defaultEigenFormat()));
  }

};

#endif
