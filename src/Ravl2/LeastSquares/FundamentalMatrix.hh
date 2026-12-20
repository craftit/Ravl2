//! @file
//! @brief The fundamental matrix of two views: the type, its fit from point matches, and the epipolar residual.
//!
//! For a point seen at p1 in the first image and p2 in the second, with image points as (row, col, 1):
//! p2^T * F * p1 = 0. F has rank 2 and no scale: 7 degrees of freedom.
//!
//! @code
//! std::mt19937 rng(1);
//! RobustFitOptions options;
//! options.ransac.inlierThreshold = 1.5;      // pixels from the epipolar line
//! FundamentalMatrix<double> F;
//! if(auto fit = fitRobust(F, std::span<const Point<float, 2>>(second), std::span<const Point<float, 2>>(first), options, rng))
//!   SPDLOG_INFO("{} of {} matches agree, rms {} pixels", fit->inliers.size(), first.size(), fit->rms);
//! @endcode
//!
//! Thread safety: the functions are reentrant; a FundamentalMatrix is a plain value.

#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <random>
#include <span>
#include "Ravl2/LeastSquares/FitRobust.hh"
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/Ransac.hh"

namespace Ravl2
{
  //! @brief A fundamental matrix, held so that it always has rank 2: F = U * diag(1, s, 0) * V^T, with U and V
  //! rotations and 0 < s <= 1.
  template <typename RealT = double>
  class FundamentalMatrix
  {
  public:
    using Matrix3T = Matrix<RealT, 3, 3>;

    //! The matrix of two views that differ by a sideways shift along the columns.
    FundamentalMatrix()
        : m_U(Matrix3T::Identity()),
          m_V(Matrix3T::Identity())
    {}

    //! @brief The nearest rank 2 matrix to F (in the Frobenius norm), scaled so its largest singular value is 1.
    //! @param F Any 3 x 3 matrix of rank at least 1.
    [[nodiscard]] static FundamentalMatrix fromMatrix(const Matrix3T &F)
    {
      const Eigen::JacobiSVD<Matrix3T> svd(F, Eigen::ComputeFullU | Eigen::ComputeFullV);
      FundamentalMatrix result;
      result.m_U = svd.matrixU();
      result.m_V = svd.matrixV();
      // The third columns multiply a zero, so their signs are free: use them to make U and V rotations.
      if(result.m_U.determinant() < 0)
        result.m_U.col(2) = -result.m_U.col(2);
      if(result.m_V.determinant() < 0)
        result.m_V.col(2) = -result.m_V.col(2);
      const auto &values = svd.singularValues();
      result.m_s = values[0] > 0 ? values[1] / values[0] : RealT(1);
      return result;
    }

    //! The 3 x 3 matrix, of rank 2, with largest singular value 1.
    [[nodiscard]] Matrix3T matrix() const
    {
      return m_U.col(0) * m_V.col(0).transpose() + m_s * (m_U.col(1) * m_V.col(1).transpose());
    }

    //! @brief The line in the second image on which the match of a point of the first must lie.
    //! @return (a, b, c) with a * row + b * col + c = 0, scaled so that a^2 + b^2 = 1 (distances are in pixels).
    [[nodiscard]] Vector<RealT, 3> epipolarLine(const Point<RealT, 2> &first) const
    {
      const Vector<RealT, 3> line = matrix() * Vector<RealT, 3>(first[0], first[1], RealT(1));
      return line / std::hypot(line[0], line[1]);
    }

    //! The epipole in the first image, in homogeneous (row, col, w): every epipolar line there passes through it.
    [[nodiscard]] Vector<RealT, 3> epipole1() const
    {
      return m_V.col(2);
    }

    //! The epipole in the second image.
    [[nodiscard]] Vector<RealT, 3> epipole2() const
    {
      return m_U.col(2);
    }

    //! The parts; for the Manifold.
    [[nodiscard]] const Matrix3T &U() const
    {
      return m_U;
    }
    [[nodiscard]] const Matrix3T &V() const
    {
      return m_V;
    }
    [[nodiscard]] RealT ratio() const
    {
      return m_s;
    }

    //! Make from parts: rotations U and V, and the ratio of the singular values.
    FundamentalMatrix(const Matrix3T &U, const Matrix3T &V, RealT ratio)
        : m_U(U),
          m_V(V),
          m_s(ratio)
    {}

  private:
    Matrix3T m_U;
    Matrix3T m_V;
    RealT m_s = RealT(1);
  };

  //! A step is (wu, wv, ds): U <- exp(wu) * U, V <- exp(wv) * V, s <- s + ds.
  //! So dF/dwu = [wu]x * F, dF/dwv = -F * [wv]x, dF/ds = U.col(1) * V.col(1)^T.
  template <typename RealT>
  struct Manifold<FundamentalMatrix<RealT>> {
    static constexpr int tangentSize = 7;
    static void retract(FundamentalMatrix<RealT> &x, const Vector<double, 7> &delta)
    {
      const Vector<RealT, 3> wu = delta.template head<3>().template cast<RealT>();
      const Vector<RealT, 3> wv = delta.template segment<3>(3).template cast<RealT>();
      const Matrix<RealT, 3, 3> U = Quaternion<RealT>::fromRotationVector(wu).toMatrix() * x.U();
      const Matrix<RealT, 3, 3> V = Quaternion<RealT>::fromRotationVector(wv).toMatrix() * x.V();
      // Through fromMatrix, so that the parts stay exact rotations and the ratio stays in (0, 1].
      x = FundamentalMatrix<RealT>::fromMatrix(FundamentalMatrix<RealT>(U, V, x.ratio() + RealT(delta[6])).matrix());
    }
  };

  //! @brief The Sampson distance of a match from a fundamental matrix: to first order, how far the two points
  //! are from the nearest pair that satisfies it exactly. In pixels, signed.
  //! Also the residual for an essential matrix, with points on the normalised image plane (EssentialMatrix.hh).
  //! @tparam N The degrees of freedom of the matrix: 7 for a fundamental matrix.
  //! @param J If not null, the Jacobian with respect to a step of the matrix.
  //! @param F The matrix, as from FundamentalMatrix::matrix().
  //! @param dF The derivative of the matrix for each element of a step; see fundamentalStepDerivatives().
  //!        Not read when J is null.
  //! @param first The point in the first image, (row, col).
  //! @param second Its match in the second image.
  //! @return The residual.
  template <int N>
  [[nodiscard]] double sampsonResidual(Matrix<double, 1, N> *J,
                                       const Matrix<double, 3, 3> &F,
                                       const std::array<Matrix<double, 3, 3>, static_cast<size_t>(N)> &dF,
                                              const Point<double, 2> &first,
                                              const Point<double, 2> &second)
  {
    const Vector<double, 3> x1(first[0], first[1], 1.0);
    const Vector<double, 3> x2(second[0], second[1], 1.0);
    const Vector<double, 3> a = F * x1;
    const Vector<double, 3> b = F.transpose() * x2;
    const double e = x2.dot(a);
    const double d2 = a[0] * a[0] + a[1] * a[1] + b[0] * b[0] + b[1] * b[1];
    const double d = std::sqrt(d2);
    if(J != nullptr) {
      for(size_t k = 0; k < static_cast<size_t>(N); k++) {
        const Vector<double, 3> da = dF[k] * x1;
        const Vector<double, 3> db = dF[k].transpose() * x2;
        const double de = x2.dot(da);
        const double dd2 = 2.0 * (a[0] * da[0] + a[1] * da[1] + b[0] * db[0] + b[1] * db[1]);
        (*J)(0, static_cast<Eigen::Index>(k)) = de / d - 0.5 * e * dd2 / (d2 * d);
      }
    }
    return e / d;
  }

  //! The derivative of a fundamental matrix with respect to each element of its step.
  [[nodiscard]] inline std::array<Matrix<double, 3, 3>, 7> fundamentalStepDerivatives(const FundamentalMatrix<double> &F)
  {
    std::array<Matrix<double, 3, 3>, 7> dF;
    const Matrix<double, 3, 3> M = F.matrix();
    for(int k = 0; k < 3; k++) {
      Vector<double, 3> axis = Vector<double, 3>::Zero();
      axis[k] = 1.0;
      const Matrix<double, 3, 3> cross = skew(axis);
      dF[static_cast<size_t>(k)] = cross * M;
      dF[static_cast<size_t>(k) + 3] = -M * cross;
    }
    dF[6] = F.U().col(1) * F.V().col(1).transpose();
    return dF;
  }

  //! @brief The Sampson distance of a match from a fundamental matrix, in pixels, signed.
  [[nodiscard]] inline double sampsonResidual(const FundamentalMatrix<double> &F, const Point<double, 2> &first, const Point<double, 2> &second)
  {
    return sampsonResidual<7>(nullptr, F.matrix(), {}, first, second);
  }

  //! @brief Fit a fundamental matrix to eight or more matches by the normalised eight-point method.
  //! Every match counts: use fitRobust() when some may be wrong.
  //! @param second Where each point is in the second image, (row, col).
  //! @param first Where it is in the first. The same number, at least 8.
  //! @return Nothing if there are too few matches, or they do not fix a matrix (all on one line, say).
  template <typename RealT>
  [[nodiscard]] std::optional<FundamentalMatrix<double>> fitFundamental(std::span<const Point<RealT, 2>> second, std::span<const Point<RealT, 2>> first)
  {
    const size_t count = first.size();
    if(count < 8 || second.size() != count)
      return std::nullopt;
    // Move each image's points to have their centre at the origin and a mean distance of sqrt(2) from it:
    // without this the fit is dominated by rounding.
    auto normalising = [count](std::span<const Point<RealT, 2>> points, Matrix<double, 3, 3> &T) {
      Vector<double, 2> mean = Vector<double, 2>::Zero();
      for(const auto &p : points)
        mean += p.template cast<double>();
      mean /= static_cast<double>(count);
      double spread = 0;
      for(const auto &p : points)
        spread += (p.template cast<double>() - mean).norm();
      spread /= static_cast<double>(count);
      if(!(spread > 0))
        return false;
      const double scale = std::sqrt(2.0) / spread;
      T << scale, 0, -scale * mean[0], 0, scale, -scale * mean[1], 0, 0, 1;
      return true;
    };
    Matrix<double, 3, 3> T1;
    Matrix<double, 3, 3> T2;
    if(!normalising(first, T1) || !normalising(second, T2))
      return std::nullopt;

    // Each match gives one row of A f = 0, f being F row by row. A^T A is 9 x 9 whatever the number of matches.
    Matrix<double, 9, 9> AtA = Matrix<double, 9, 9>::Zero();
    for(size_t i = 0; i < count; i++) {
      const Vector<double, 3> x1 = T1 * Vector<double, 3>(static_cast<double>(first[i][0]), static_cast<double>(first[i][1]), 1.0);
      const Vector<double, 3> x2 = T2 * Vector<double, 3>(static_cast<double>(second[i][0]), static_cast<double>(second[i][1]), 1.0);
      Vector<double, 9> row;
      row << x2[0] * x1[0], x2[0] * x1[1], x2[0] * x1[2], x2[1] * x1[0], x2[1] * x1[1], x2[1] * x1[2], x2[2] * x1[0], x2[2] * x1[1],
        x2[2] * x1[2];
      AtA.noalias() += row * row.transpose();
    }
    const Eigen::SelfAdjointEigenSolver<Matrix<double, 9, 9>> eigen(AtA);
    if(eigen.info() != Eigen::Success)
      return std::nullopt;
    // The matches must fix f: a second eigenvalue as small as the first means they do not.
    if(!(eigen.eigenvalues()[1] > 1e-12 * eigen.eigenvalues()[8]))
      return std::nullopt;
    const Vector<double, 9> f = eigen.eigenvectors().col(0);
    Matrix<double, 3, 3> Fn;
    Fn << f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8];
    const Matrix<double, 3, 3> F = T2.transpose() * Fn * T1;
    if(!F.allFinite() || !(F.norm() > 0))
      return std::nullopt;
    return FundamentalMatrix<double>::fromMatrix(F);
  }

  //! @brief Refine a fundamental matrix on matches, minimising their Sampson distances by Levenberg-Marquardt.
  //! @param F The starting matrix, then the refined one.
  //! @param workspace Group 0's kernel applies to the matches; its scale is in pixels.
  //! @param indices Which matches to use; empty for all.
  template <typename RealT, size_t GroupsN>
  SolveReport refineFundamental(FundamentalMatrix<double> &F,
                                LMWorkspace<FundamentalMatrix<double>, GroupsN> &workspace,
                                std::span<const Point<RealT, 2>> second,
                                std::span<const Point<RealT, 2>> first,
                                std::span<const size_t> indices = {},
                                const LMOptions &options = LMOptions())
  {
    RavlAssertMsg(second.size() == first.size(), "refineFundamental: point arrays must have the same size.");
    const size_t count = indices.empty() ? first.size() : indices.size();
    return solveLM(F, workspace, options, [&](auto &acc, const FundamentalMatrix<double> &state) {
      const Matrix<double, 3, 3> M = state.matrix();
      std::array<Matrix<double, 3, 3>, 7> dF {};
      if(acc.wantsJacobian())
        dF = fundamentalStepDerivatives(state);
      for(size_t k = 0; k < count; k++) {
        const size_t i = indices.empty() ? k : indices[k];
        Matrix<double, 1, 7> J;
        const double r = sampsonResidual(acc.wantsJacobian() ? &J : nullptr, M, dF, first[i].template cast<double>().eval(),
                                         second[i].template cast<double>().eval());
        acc.add(0, r, J);
      }
    });
  }

  //! @brief Fit a fundamental matrix when some of the matches are wrong.
  //!
  //! Finds the largest consistent set of matches with RANSAC over eight-point fits, then refines the matrix on
  //! that set by Levenberg-Marquardt, minimising the Sampson distances.
  //! @param F The result. Unchanged on failure.
  //! @param second Where each point is in the second image, (row, col).
  //! @param first Where it is in the first. The same number, at least 8.
  //! @param options inlierThreshold and the kernel's scale are in pixels.
  //! @param rng A random bit generator, such as std::mt19937; the result is repeatable for a given seed.
  //! @return Nothing if no matrix agrees with at least eight matches (or options.ransac.minInliers).
  template <typename RealT, std::uniform_random_bit_generator RngT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] std::optional<RobustFit> fitRobust(FundamentalMatrix<double> &F,
                                                   std::span<const Point<RealT, 2>> second,
                                                   std::span<const Point<RealT, 2>> first,
                                                   const RobustFitOptions &options,
                                                   RngT &rng)
  {
    RavlAssertMsg(second.size() == first.size(), "fitRobust(FundamentalMatrix): point arrays must have the same size.");
    RansacOptions ransacOptions = options.ransac;
    ransacOptions.minInliers = std::max<size_t>(ransacOptions.minInliers, 8);
    auto found = ransac<FundamentalMatrix<double>>(
      first.size(), 8, ransacOptions, rng,
      [&](std::span<const size_t> sample) -> std::optional<FundamentalMatrix<double>> {
        std::array<Point<RealT, 2>, 8> from;
        std::array<Point<RealT, 2>, 8> to;
        for(size_t i = 0; i < 8; i++) {
          from[i] = first[sample[i]];
          to[i] = second[sample[i]];
        }
        return fitFundamental<RealT>(to, from);
      },
      [&](const FundamentalMatrix<double> &model, size_t i) {
        const double r = sampsonResidual(model, first[i].template cast<double>().eval(), second[i].template cast<double>().eval());
        return std::isfinite(r) ? r * r : std::numeric_limits<double>::infinity();
      });
    if(!found)
      return std::nullopt;

    // All the inliers together give a better start than the best sample of eight.
    FundamentalMatrix<double> refined = found->model;
    {
      std::vector<Point<RealT, 2>> from;
      std::vector<Point<RealT, 2>> to;
      for(const size_t i : found->inliers) {
        from.push_back(first[i]);
        to.push_back(second[i]);
      }
      if(auto all = fitFundamental<RealT>(to, from))
        refined = *all;
    }
    LMWorkspace<FundamentalMatrix<double>, 1> workspace;
    workspace.group(0).kernel = options.kernel;
    RobustFit result;
    result.report = refineFundamental(refined, workspace, second, first, std::span<const size_t>(found->inliers), options.refine);
    if(!result.report.usable())
      return std::nullopt;
    F = refined;
    result.inliers = std::move(found->inliers);
    result.rms = workspace.groupReport(0).rms();
    return result;
  }

}// namespace Ravl2
