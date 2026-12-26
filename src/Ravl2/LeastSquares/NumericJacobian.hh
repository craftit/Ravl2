//! @file
//! @brief Jacobians by numerical differences, for residuals that have no analytic derivative (a simulation).
//!
//! For fitting a model whose residuals come from running it: a robot's servo lag and link lengths from a log,
//! by simulating the log's commands and comparing with what was measured. With SparseLM (bounds, covariance):
//!
//! @code
//! Eigen::VectorXd p = start;                        // the unknowns, e.g. lag, delay, offset, friction
//! SparseLM problem;
//! const SparseLM::Block id = problem.addBlock(p);
//! problem.setBounds(id, lower, upper);
//! NumericDifferences how;
//! how.steps = Eigen::VectorXd::Constant(p.size(), 1e-3);   // big enough to see past encoder steps
//! how.lower = lower;                                // differences stay inside the bounds too
//! how.upper = upper;
//! auto simulate = [&](Eigen::VectorXd &r, const Eigen::VectorXd &x) { ... r = predicted - measured ... };
//! Eigen::VectorXd r;
//! Eigen::MatrixXd J;
//! SolveReport report = problem.solve(LMOptions(), [&](auto &acc) {
//!   if(acc.wantsJacobian())
//!     numericJacobian(r, J, simulate, p, how);
//!   else
//!     simulate(r, p);
//!   acc.addElements(0, r, sigma, id, J);
//! });
//! if(report.usable() && problem.computeCovariance(...same terms...))
//!   Eigen::MatrixXd cov = problem.covariance(id);
//! @endcode
//!
//! Cost: one call of the residual for r, and one (forward) or two (central) more for each unknown.

#pragma once

#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <fmt/format.h>
#include "Ravl2/LeastSquares/Manifold.hh"

namespace Ravl2
{
  //! How numericJacobian() takes its differences.
  struct NumericDifferences {
    //! The step for each degree of freedom of the state (each element of its Manifold's step), all above 0.
    //! Large enough for the residual to change smoothly over it (past encoder steps, contacts and the noise
    //! of a simulation), small enough that its curvature doesn't matter. One step for all if it has one element.
    Eigen::VectorXd steps;
    //! Central differences (two calls per unknown, error in proportion to step^2) or forward ones (one call per
    //! unknown, error in proportion to step).
    bool central = true;
    //! Bounds on the state's elements, for states of plain doubles (a double, Vector<double, N>,
    //! Eigen::VectorXd) only; empty for none. The residual is never called outside them: next to a bound the
    //! difference is taken on the inside, one-sided. As given to SparseLM::setBounds().
    Eigen::VectorXd lower;
    Eigen::VectorXd upper;
  };

  namespace detail
  {
    template <typename StateT>
    constexpr bool isDoubleVector()
    {
      if constexpr(std::is_same_v<StateT, double>)
        return true;
      else if constexpr(requires { StateT::RowsAtCompileTime; StateT::ColsAtCompileTime; typename StateT::Scalar; })
        return StateT::ColsAtCompileTime == 1 && std::is_same_v<typename StateT::Scalar, double>;
      else
        return false;
    }

    //! The degrees of freedom of a state.
    template <typename StateT>
    Eigen::Index tangentSizeOf(const StateT &x)
    {
      if constexpr(std::is_same_v<StateT, Eigen::VectorXd>)
        return x.size();
      else
        return Manifold<StateT>::tangentSize;
    }

    //! x moved by 'step' along degree of freedom i.
    template <typename StateT>
    StateT steppedState(const StateT &x, Eigen::Index i, double step)
    {
      StateT moved = x;
      if constexpr(std::is_same_v<StateT, Eigen::VectorXd>) {
        moved[i] += step;
      } else {
        constexpr int n = Manifold<StateT>::tangentSize;
        Vector<double, n> delta = Vector<double, n>::Zero();
        delta[i] = step;
        Manifold<StateT>::retract(moved, delta);
      }
      return moved;
    }

    //! Element i of a state of doubles.
    template <typename StateT>
    double elementOf(const StateT &x, Eigen::Index i)
    {
      if constexpr(std::is_same_v<StateT, double>)
        return x;
      else
        return static_cast<double>(x[i]);
    }
  }// namespace detail

  //! @brief The residuals at a state and their Jacobian, by numerical differences.
  //! The differences are taken by stepping copies of the state through its Manifold, so J is the derivative with
  //! respect to the step the solvers take (Manifold.hh), as an analytic Jacobian must be.
  //! @param r Set to the residuals at x.
  //! @param J Set to their Jacobian: a row for each residual, a column for each degree of freedom of x.
  //! @param residual Called as residual(Eigen::VectorXd &r, const StateT &x); it sets r, the same size each time.
  //! @param x The state: any type with a Manifold, or an Eigen::VectorXd.
  //! @param how Steps and bounds. A degree of freedom whose bounds leave no room for a step gets a column of zeros.
  //! @return False if a residual was not finite (at x, or at a step from it); J is then not to be used.
  //! @throws std::invalid_argument if the steps or bounds are the wrong size, a step isn't above 0, or x is
  //!         outside its bounds (SparseLM moves its state inside them before it asks for a Jacobian);
  //!         std::runtime_error if the residual's size changes from one call to another.
  template <typename StateT, typename ResidualT>
  bool numericJacobian(Eigen::VectorXd &r, Eigen::MatrixXd &J, ResidualT &&residual, const StateT &x, const NumericDifferences &how)
  {
    const Eigen::Index n = detail::tangentSizeOf(x);
    if(how.steps.size() != n && how.steps.size() != 1)
      throw std::invalid_argument(fmt::format("numericJacobian: {} steps for {} degrees of freedom.", how.steps.size(), n));
    if(how.steps.size() == 0 || !(how.steps.minCoeff() > 0))
      throw std::invalid_argument("numericJacobian: each step must be above 0.");
    const bool bounded = how.lower.size() > 0 || how.upper.size() > 0;
    if(bounded) {
      if constexpr(!detail::isDoubleVector<StateT>()) {
        throw std::invalid_argument("numericJacobian: bounds are for states of plain doubles only.");
      }
      if(how.lower.size() != n || how.upper.size() != n)
        throw std::invalid_argument(fmt::format("numericJacobian: bounds of {} and {} elements for {} degrees of freedom.", how.lower.size(), how.upper.size(), n));
      if constexpr(detail::isDoubleVector<StateT>()) {
        for(Eigen::Index i = 0; i < n; i++) {
          const double value = detail::elementOf(x, i);
          if(!(how.lower[i] <= how.upper[i]) || !(value >= how.lower[i] && value <= how.upper[i]))
            throw std::invalid_argument(fmt::format("numericJacobian: element {} is {}, outside its bounds [{}, {}].", i, value, how.lower[i], how.upper[i]));
        }
      }
    }

    residual(r, x);
    const Eigen::Index m = r.size();
    bool finite = r.allFinite();
    J.resize(m, n);
    Eigen::VectorXd plus;
    Eigen::VectorXd minus;
    auto evaluate = [&](Eigen::VectorXd &out, Eigen::Index i, double step) {
      residual(out, detail::steppedState(x, i, step));
      if(out.size() != m)
        throw std::runtime_error(fmt::format("numericJacobian: the residual had {} elements, then {}.", m, out.size()));
      finite = finite && out.allFinite();
    };
    for(Eigen::Index i = 0; i < n; i++) {
      const double h = how.steps.size() == 1 ? how.steps[0] : how.steps[i];
      // How far the state can go each way: h, or less next to a bound.
      double up = h;
      double down = how.central ? h : 0.0;
      if constexpr(detail::isDoubleVector<StateT>()) {
        if(bounded) {
          const double value = detail::elementOf(x, i);
          const double roomUp = std::max(how.upper[i] - value, 0.0);
          const double roomDown = std::max(value - how.lower[i], 0.0);
          if(how.central) {
            if(roomUp < h || roomDown < h) {
              // One-sided, into the side with room for a whole step; else as far as the bounds allow.
              if(roomUp >= h) {
                up = h;
                down = 0;
              } else if(roomDown >= h) {
                up = 0;
                down = h;
              } else {
                up = roomUp;
                down = roomDown;
              }
            }
          } else if(roomUp < h) {
            up = roomDown >= h ? 0.0 : roomUp;
            down = roomDown >= h ? h : roomDown;
          }
        }
      }
      if(!(up + down > 0)) {
        J.col(i).setZero();
        continue;
      }
      if(up > 0)
        evaluate(plus, i, up);
      if(down > 0)
        evaluate(minus, i, -down);
      const Eigen::VectorXd &high = up > 0 ? plus : r;
      const Eigen::VectorXd &low = down > 0 ? minus : r;
      J.col(i) = (high - low) / (up + down);
    }
    return finite && J.allFinite();
  }

}// namespace Ravl2
