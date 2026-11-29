
#include "Ravl2/Math/LeastSquares.hh"
#include "Ravl2/Geometry/Conic2.hh"
#include "Ravl2/Geometry/Ellipse.hh"

#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{
  //! @brief Fit a conic to a set of points.
  template <typename RealT>
  std::optional<RealT> fit(Conic2<RealT> &conic, const std::vector<Point<RealT, 2>> &points)
  {
    auto samples = points.size();
    ONDEBUG(std::cerr << "FitConic(), Points=" << points.size() << "\n");
    if(samples < 5) {
      return std::nullopt;
    }
    // ---------- Compute parameters ----------------------
    //typename MatrixT<RealT>::shape_type sh = {};
    MatrixT<RealT> A(samples, 6);
    IndexT i = 0;

    auto [mean, scale] = normalise<RealT, 2>(points, [&i, &A](const Point<RealT, 2> &p) {
      A(i, 0) = sqr(p[0]);
      A(i, 1) = p[0] * p[1];
      A(i, 2) = sqr(p[1]);
      A(i, 3) = p[0];
      A(i, 4) = p[1];
      A(i, 5) = 1;
      i++;
    });
    //cerr << "A=" << A.range(0).size() << " " << A.range(1).size() << " Vec=" << c.size() << "\n";
    VectorT<RealT> result;
    if(!LeastSquaresEq0Mag1(A, result))
      return std::nullopt;// degenerate points (e.g. collinear): no unique conic

    //SPDLOG_INFO("Result1={}", result);
    // --------- Undo normalisation ----------------
    // TODO:- Make this more efficient by expanding out manually.
    Conic2<RealT> Cr(result);
    RealT d = scale;
    Matrix<RealT, 3, 3> Hi(
      {{d, 0, -mean[0] * d},
       {0, d, -mean[1] * d},
       {0, 0, 1}});

    // Matrix<RealT,3,3> nC = Hi.TMul(Cr.C()) * Hi;
    Matrix<RealT, 3, 3> nC = Hi.transpose() * Cr.C() * Hi;
    conic = Conic2(nC);
    return 0;
  }

  //! @brief Fit an ellipse to points, as a conic constrained to be an ellipse (4ac - b^2 = 1).
  //! Unlike fit(Conic2&, ...), which can return a hyperbola or parabola for noisy or partial data, this
  //! always gives an ellipse. From 'Numerically Stable Direct Least Squares Fitting of Ellipses' by Radim Halir
  //! and Jan Flusser (1998), on points normalised to their centroid and mean distance.
  //! @param conic Set to the ellipse, as a conic.
  //! @param points At least 5 points.
  //! @return The algebraic residual (the constrained eigenvalue, >= 0 and 0 for an exact fit); std::nullopt
  //! for fewer than 5 points or degenerate (e.g. collinear) points.
  template <typename RealT>
  std::optional<RealT> fitEllipse(Conic2<RealT> &conic, const std::vector<Point<RealT, 2>> &points)
  {
    const auto samples = points.size();
    if(samples < 5)
      return std::nullopt;
    MatrixT<RealT> D1(Eigen::Index(samples), 3);
    MatrixT<RealT> D2(Eigen::Index(samples), 3);
    Eigen::Index i = 0;
    auto [mean, scale] = normalise<RealT, 2>(points, [&D1, &D2, &i](const Point<RealT, 2> &p) {
      D1(i, 0) = sqr(p[0]);
      D1(i, 1) = p[0] * p[1];
      D1(i, 2) = sqr(p[1]);
      D2(i, 0) = p[0];
      D2(i, 1) = p[1];
      D2(i, 2) = 1;
      i++;
    });
    const Matrix<RealT, 3, 3> S1 = D1.transpose() * D1;
    const Matrix<RealT, 3, 3> S2 = D1.transpose() * D2;
    const Matrix<RealT, 3, 3> S3 = D2.transpose() * D2;
    // S3 is singular when the points are collinear.
    Eigen::FullPivLU<Matrix<RealT, 3, 3>> lu(S3);
    if(!lu.isInvertible())
      return std::nullopt;
    const Matrix<RealT, 3, 3> T = -(lu.solve(S2.transpose()));
    const Matrix<RealT, 3, 3> M = S1 + S2 * T;
    // Premultiply by the inverse of the constraint matrix C1 = [[0,0,2],[0,-1,0],[2,0,0]].
    Matrix<RealT, 3, 3> Mc;
    Mc.row(0) = M.row(2) / 2;
    Mc.row(1) = -M.row(1);
    Mc.row(2) = M.row(0) / 2;
    Eigen::EigenSolver<Matrix<RealT, 3, 3>> eigen(Mc);
    if(eigen.info() != Eigen::Success)
      return std::nullopt;
    // The ellipse is the eigenvector with 4ac - b^2 > 0 (there's exactly one for non-degenerate data).
    int best = -1;
    RealT bestCond = 0;
    Vector<RealT, 3> a1;
    for(int k = 0; k < 3; ++k) {
      const Vector<RealT, 3> v = eigen.eigenvectors().col(k).real();
      const RealT cond = 4 * v[0] * v[2] - sqr(v[1]);
      if(cond > bestCond) {
        bestCond = cond;
        best = k;
        a1 = v;
      }
    }
    if(best < 0)
      return std::nullopt;
    const Vector<RealT, 3> a2 = T * a1;
    Vector<RealT, 6> a;
    a << a1, a2;
    // Undo the normalisation.
    Conic2<RealT> Cr(a);
    const Matrix<RealT, 3, 3> Hi({{scale, 0, -mean[0] * scale},
                                  {0, scale, -mean[1] * scale},
                                  {0, 0, 1}});
    conic = Conic2<RealT>(Matrix<RealT, 3, 3>(Hi.transpose() * Cr.C() * Hi));
    return std::max(RealT(0), eigen.eigenvalues()[best].real());
  }
  
  //! @brief Fit ellipse to points.

  template <typename RealT>
  constexpr std::optional<RealT> fit(Ellipse<RealT> &ellipse, const std::vector<Point<RealT, 2>> &points)
  {
    Conic2<RealT> conic;
    auto residual = fit(conic, points);
    if(!residual.has_value())
      return residual;
    auto result = toEllipse<RealT>(conic);
    if(!result.has_value())
      return std::nullopt;
    ellipse = result.value();
    return residual;
  }

}// namespace Ravl2

#undef DODEBUG
#undef ONDEBUG
