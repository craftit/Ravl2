//! @file
//! @brief How a least-squares solver steps each kind of unknown.
//!
//! An unknown need not be a plain vector: a rotation has 3 degrees of freedom but is stored as a quaternion, and
//! a homography has 8 but is stored as 9 numbers. A Manifold says how many degrees of freedom a type has (its
//! tangent size) and how to move it by a small step in them (retract).
//!
//! Conventions, the same throughout Ravl2:
//! - Steps are applied on the left: for a rotation R and a step w, R <- exp(w) * R.
//! - For Isometry3 the step is (w, v), rotation first, and is decoupled (SO(3) x R^3, not the SE(3) exponential):
//!   R <- exp(w) * R, t <- exp(w) * t + v. So for x = R * X + t: dx/dw = -[x]x (see skew()), dx/dv = I.
//!
//! To use a new type as an unknown, specialise Manifold for it:
//!
//! @code
//! struct Circle { Point<double, 2> centre; double radius; };
//! template <>
//! struct Ravl2::Manifold<Circle> {
//!   static constexpr int tangentSize = 3;
//!   static void retract(Circle &x, const Vector<double, 3> &delta)
//!   {
//!     x.centre += delta.head<2>();
//!     x.radius += delta[2];
//!   }
//! };
//! @endcode
//!
//! Jacobians given to a solver are with respect to that step. Several unknowns together are a std::tuple of
//! them, whose step is their steps in order. examples/exFitPose.cc uses both.

#pragma once

#include <array>
#include <cmath>
#include <tuple>
#include <type_traits>
#include <utility>
#include "Ravl2/Types.hh"
#include "Ravl2/Geometry/Quaternion.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/Geometry/Similarity3.hh"

namespace Ravl2
{
  //! @brief Describes how a type is used as an unknown in a least-squares problem.
  //! A specialisation provides:
  //! - `static constexpr int tangentSize`: the degrees of freedom.
  //! - `static void retract(StateT &x, const Vector<double, tangentSize> &delta)`: move x by a step.
  //! - Optionally `static Vector<double, tangentSize> local(const StateT &from, const StateT &to)`: the step that
  //!   takes 'from' to 'to', so retract(from, local(from, to)) gives 'to'. SparseLM::marginalise() needs it,
  //!   for a prior to see how far its blocks have moved.
  template <typename StateT, typename EnableT = void>
  struct Manifold;

  //! A type that can be used as a fixed-size unknown.
  template <typename StateT>
  concept FixedManifold = requires(StateT &x, const Vector<double, Manifold<StateT>::tangentSize> &delta) {
    requires Manifold<StateT>::tangentSize > 0;
    Manifold<StateT>::retract(x, delta);
  };

  //! A fixed-size unknown whose Manifold also gives local(), the step from one state to another.
  template <typename StateT>
  concept LocalManifold = FixedManifold<StateT> && requires(const StateT &from, const StateT &to) {
    { Manifold<StateT>::local(from, to) } -> std::convertible_to<Vector<double, Manifold<StateT>::tangentSize>>;
  };

  //! The matrix [v]x, for which [v]x * a == v.cross(a).
  template <typename RealT>
  [[nodiscard]] Matrix<RealT, 3, 3> skew(const Vector<RealT, 3> &v)
  {
    Matrix<RealT, 3, 3> m;
    m << RealT(0), -v[2], v[1],
      v[2], RealT(0), -v[0],
      -v[1], v[0], RealT(0);
    return m;
  }

  //! A number.
  template <typename RealT>
  struct Manifold<RealT, std::enable_if_t<std::is_floating_point_v<RealT>>> {
    static constexpr int tangentSize = 1;
    static void retract(RealT &x, const Vector<double, 1> &delta)
    {
      x += static_cast<RealT>(delta[0]);
    }
    static Vector<double, 1> local(const RealT &from, const RealT &to)
    {
      return Vector<double, 1>(static_cast<double>(to) - static_cast<double>(from));
    }
  };

  //! A fixed-size vector or point.
  template <typename RealT, int N>
  struct Manifold<Eigen::Matrix<RealT, N, 1>, std::enable_if_t<(N > 0)>> {
    static constexpr int tangentSize = N;
    static void retract(Eigen::Matrix<RealT, N, 1> &x, const Vector<double, N> &delta)
    {
      x += delta.template cast<RealT>();
    }
    static Vector<double, N> local(const Eigen::Matrix<RealT, N, 1> &from, const Eigen::Matrix<RealT, N, 1> &to)
    {
      return to.template cast<double>() - from.template cast<double>();
    }
  };

  //! A rotation: q <- exp(w) * q.
  template <typename RealT>
  struct Manifold<Quaternion<RealT>> {
    static constexpr int tangentSize = 3;
    static void retract(Quaternion<RealT> &x, const Vector<double, 3> &delta)
    {
      const Vector<RealT, 3> w = delta.template cast<RealT>();
      x = Quaternion<RealT>::fromRotationVector(w) * x;
      x.normalise();
    }
    //! log(to * from^-1).
    static Vector<double, 3> local(const Quaternion<RealT> &from, const Quaternion<RealT> &to)
    {
      Quaternion<RealT> d = to * from.inverse();
      d.normalise();
      return d.rotationVector().template cast<double>();
    }
  };

  //! A rigid transform: R <- exp(w) * R, t <- exp(w) * t + v, with the step (w, v).
  template <typename RealT>
  struct Manifold<Isometry3<RealT>> {
    static constexpr int tangentSize = 6;
    static void retract(Isometry3<RealT> &x, const Vector<double, 6> &delta)
    {
      const Vector<RealT, 3> w = delta.template head<3>().template cast<RealT>();
      const Vector<RealT, 3> v = delta.template tail<3>().template cast<RealT>();
      const Quaternion<RealT> dq = Quaternion<RealT>::fromRotationVector(w);
      Quaternion<RealT> q = dq * x.rotation();
      q.normalise();
      const Vector<RealT, 3> t = dq.template rotate<RealT>(x.translation()) + v;
      x = Isometry3<RealT>(q, t);
    }
    //! w = log(R_to R_from^-1), v = t_to - exp(w) t_from.
    static Vector<double, 6> local(const Isometry3<RealT> &from, const Isometry3<RealT> &to)
    {
      const Vector<double, 3> w = Manifold<Quaternion<RealT>>::local(from.rotation(), to.rotation());
      const Quaternion<RealT> dq = Quaternion<RealT>::fromRotationVector(w.template cast<RealT>());
      Vector<double, 6> delta;
      delta << w, (to.translation() - dq.template rotate<RealT>(from.translation())).template cast<double>();
      return delta;
    }
  };

  //! @brief A similarity, stepped on the left as Isometry3 is, with its scale by a factor: the step (w, v, sigma)
  //! is a small similarity applied after S: R <- exp(w) R, s <- exp(sigma) s, t <- exp(sigma) exp(w) t + v.
  //! sigma is the change in log scale, so the scale stays positive.
  template <typename RealT>
  struct Manifold<Similarity3<RealT>> {
    static constexpr int tangentSize = 7;
    static void retract(Similarity3<RealT> &x, const Vector<double, 7> &delta)
    {
      const Vector<RealT, 3> w = delta.template head<3>().template cast<RealT>();
      const Vector<RealT, 3> v = delta.template segment<3>(3).template cast<RealT>();
      const RealT factor = RealT(std::exp(delta[6]));
      const Quaternion<RealT> dq = Quaternion<RealT>::fromRotationVector(w);
      Quaternion<RealT> q = dq * x.rotation();
      q.normalise();
      x = Similarity3<RealT>(q, factor * dq.template rotate<RealT>(x.translation()) + v, factor * x.scale());
    }
    static Vector<double, 7> local(const Similarity3<RealT> &from, const Similarity3<RealT> &to)
    {
      const Vector<double, 3> w = Manifold<Quaternion<RealT>>::local(from.rotation(), to.rotation());
      const double sigma = std::log(double(to.scale()) / double(from.scale()));
      const Quaternion<RealT> dq = Quaternion<RealT>::fromRotationVector(w.template cast<RealT>());
      const Vector<double, 3> moved = std::exp(sigma) * dq.template rotate<RealT>(from.translation()).template cast<double>();
      Vector<double, 7> delta;
      delta << w, to.translation().template cast<double>() - moved, sigma;
      return delta;
    }
  };

  //! @brief A vector of N numbers of which only the direction matters, kept at unit length.
  //! It has N-1 degrees of freedom. Use it for homogeneous quantities, such as the 9 elements of a homography.
  //! A Jacobian with respect to the N elements is turned into one with respect to the step by multiplying by
  //! tangentBasis(): `Jstep = Jelements * x.tangentBasis()`.
  template <typename RealT, int N>
  class UnitVector
  {
  public:
    //! The first axis.
    UnitVector()
    {
      m_vec = Vector<RealT, N>::Zero();
      m_vec[0] = RealT(1);
    }

    //! Construct from a vector, which is normalised. It must not be zero.
    explicit UnitVector(const Vector<RealT, N> &vec)
        : m_vec(vec.normalized())
    {}

    //! The unit vector.
    [[nodiscard]] const Vector<RealT, N> &vector() const
    {
      return m_vec;
    }

    //! @brief N-1 unit vectors at right angles to this one and to each other, as columns.
    //! A step delta moves the vector to normalised(vector() + tangentBasis() * delta).
    [[nodiscard]] Matrix<RealT, N, N - 1> tangentBasis() const
    {
      // Householder reflection taking this vector onto the first axis: its other columns span the tangent.
      Vector<RealT, N> u = m_vec;
      u[0] += (m_vec[0] < 0) ? RealT(-1) : RealT(1);
      const RealT scale = RealT(2) / u.squaredNorm();
      Matrix<RealT, N, N - 1> basis;
      for(int c = 1; c < N; c++) {
        Vector<RealT, N> col = -scale * u[c] * u;
        col[c] += RealT(1);
        basis.col(c - 1) = col;
      }
      return basis;
    }

  private:
    Vector<RealT, N> m_vec;
  };

  template <typename RealT, int N>
  struct Manifold<UnitVector<RealT, N>> {
    static constexpr int tangentSize = N - 1;
    static void retract(UnitVector<RealT, N> &x, const Vector<double, N - 1> &delta)
    {
      const Vector<RealT, N - 1> d = delta.template cast<RealT>();
      x = UnitVector<RealT, N>((x.vector() + x.tangentBasis() * d).eval());
    }
    //! The step along from's tangent basis to the point where to's line meets the plane touching 'from'. 'to'
    //! must be within 90 degrees of 'from'.
    static Vector<double, N - 1> local(const UnitVector<RealT, N> &from, const UnitVector<RealT, N> &to)
    {
      const Vector<double, N> a = from.vector().template cast<double>();
      const Vector<double, N> b = to.vector().template cast<double>();
      return from.tangentBasis().template cast<double>().transpose() * (b / a.dot(b));
    }
  };

  //! Several unknowns together: their steps follow one another, in order.
  //! For example std::tuple<Isometry3<double>, double> is a pose and a depth bias, with 7 degrees of freedom.
  template <typename... StateTs>
    requires(sizeof...(StateTs) > 0)
  struct Manifold<std::tuple<StateTs...>> {
    static constexpr int tangentSize = (Manifold<StateTs>::tangentSize + ...);
    static void retract(std::tuple<StateTs...> &x, const Vector<double, tangentSize> &delta)
    {
      int at = 0;
      std::apply([&](auto &...part) { (retractPart(part, delta, at), ...); }, x);
    }
    //! Each part's local(), in order (each part must have one).
    static Vector<double, tangentSize> local(const std::tuple<StateTs...> &from, const std::tuple<StateTs...> &to)
    {
      Vector<double, tangentSize> delta;
      localParts(delta, from, to, std::index_sequence_for<StateTs...> {});
      return delta;
    }

    //! Where in the step the i'th unknown starts.
    template <size_t I>
    static constexpr int offset()
    {
      constexpr std::array<int, sizeof...(StateTs)> sizes {Manifold<StateTs>::tangentSize...};
      int sum = 0;
      for(size_t i = 0; i < I; i++)
        sum += sizes[i];
      return sum;
    }

  private:
    template <size_t... Is>
    static void localParts(Vector<double, tangentSize> &delta, const std::tuple<StateTs...> &from, const std::tuple<StateTs...> &to,
                           std::index_sequence<Is...>)
    {
      ((delta.template segment<Manifold<std::tuple_element_t<Is, std::tuple<StateTs...>>>::tangentSize>(offset<Is>()) =
          Manifold<std::tuple_element_t<Is, std::tuple<StateTs...>>>::local(std::get<Is>(from), std::get<Is>(to))),
       ...);
    }

    template <typename PartT>
    static void retractPart(PartT &part, const Vector<double, tangentSize> &delta, int &at)
    {
      constexpr int n = Manifold<PartT>::tangentSize;
      const Vector<double, n> d = delta.template segment<n>(at);
      Manifold<PartT>::retract(part, d);
      at += n;
    }
  };

  //! Move x by a step in its degrees of freedom.
  template <FixedManifold StateT>
  void retract(StateT &x, const Vector<double, Manifold<StateT>::tangentSize> &delta)
  {
    Manifold<StateT>::retract(x, delta);
  }

}// namespace Ravl2
