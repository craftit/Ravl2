//! @file
//! @brief The five-point essential matrix (Nistér's problem, solved as Stewénius, Engels and Nistér do).

#include "Ravl2/LeastSquares/EssentialMatrix.hh"
#include <complex>

namespace Ravl2
{
  namespace
  {
    //! Polynomials in x, y, z of degree at most 3, by coefficient, in graded reverse lexicographic order:
    //! x^3 x^2y x^2z xy^2 xyz xz^2 y^3 y^2z yz^2 z^3 | x^2 xy xz y^2 yz z^2 x y z 1.
    using Poly = std::array<double, 20>;

    //! The monomials' exponents (of x, y, z), in that order.
    constexpr std::array<std::array<int, 3>, 20> kExponents {{{3, 0, 0}, {2, 1, 0}, {2, 0, 1}, {1, 2, 0}, {1, 1, 1}, {1, 0, 2}, {0, 3, 0},
                                                              {0, 2, 1}, {0, 1, 2}, {0, 0, 3}, {2, 0, 0}, {1, 1, 0}, {1, 0, 1}, {0, 2, 0},
                                                              {0, 1, 1}, {0, 0, 2}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}}};

    //! The index of the monomial with these exponents.
    constexpr size_t monomial(int a, int b, int c)
    {
      for(size_t i = 0; i < kExponents.size(); i++)
        if(kExponents[i][0] == a && kExponents[i][1] == b && kExponents[i][2] == c)
          return i;
      return kExponents.size();
    }

    //! A product whose degree is at most 3.
    Poly multiply(const Poly &p, const Poly &q)
    {
      Poly out {};
      for(size_t i = 0; i < 20; i++) {
        if(p[i] == 0)
          continue;
        for(size_t j = 0; j < 20; j++) {
          if(q[j] == 0)
            continue;
          const size_t k = monomial(kExponents[i][0] + kExponents[j][0], kExponents[i][1] + kExponents[j][1], kExponents[i][2] + kExponents[j][2]);
          RavlAssertMsg(k < 20, "fitEssentialFivePoint: degree over 3");
          out[k] += p[i] * q[j];
        }
      }
      return out;
    }

    Poly add(const Poly &p, const Poly &q, double scale = 1.0)
    {
      Poly out;
      for(size_t i = 0; i < 20; i++)
        out[i] = p[i] + scale * q[i];
      return out;
    }

    using PolyMatrix = std::array<std::array<Poly, 3>, 3>;

    PolyMatrix multiply(const PolyMatrix &a, const PolyMatrix &b)
    {
      PolyMatrix out {};
      for(size_t r = 0; r < 3; r++)
        for(size_t c = 0; c < 3; c++)
          for(size_t k = 0; k < 3; k++)
            out[r][c] = add(out[r][c], multiply(a[r][k], b[k][c]));
      return out;
    }

    PolyMatrix transpose(const PolyMatrix &a)
    {
      PolyMatrix out;
      for(size_t r = 0; r < 3; r++)
        for(size_t c = 0; c < 3; c++)
          out[r][c] = a[c][r];
      return out;
    }
  }// namespace

  size_t fitEssentialFivePoint(std::array<EssentialMatrix<double>, 10> &out, std::span<const Vector<double, 3>> rays2,
                               std::span<const Vector<double, 3>> rays1)
  {
    if(rays1.size() != 5 || rays2.size() != 5)
      return 0;
    // Each pair gives x2^T E x1 = 0, linear in E's elements (row by row): their null space has 4 dimensions.
    Matrix<double, 5, 9> Q;
    for(Eigen::Index i = 0; i < 5; i++)
      for(Eigen::Index r = 0; r < 3; r++)
        for(Eigen::Index c = 0; c < 3; c++)
          Q(i, 3 * r + c) = rays2[size_t(i)][r] * rays1[size_t(i)][c];
    const Eigen::JacobiSVD<Matrix<double, 5, 9>> svd(Q, Eigen::ComputeFullV);
    if(svd.rank() < 5)
      return 0;
    const Matrix<double, 9, 9> &V = svd.matrixV();

    // E = x X + y Y + z Z + W, as a matrix of linear polynomials.
    PolyMatrix E {};
    for(size_t r = 0; r < 3; r++)
      for(size_t c = 0; c < 3; c++) {
        const auto k = Eigen::Index(3 * r + c);
        E[r][c][monomial(1, 0, 0)] = V(k, 5);
        E[r][c][monomial(0, 1, 0)] = V(k, 6);
        E[r][c][monomial(0, 0, 1)] = V(k, 7);
        E[r][c][monomial(0, 0, 0)] = V(k, 8);
      }

    // Ten cubics: det(E) = 0, and 2 E E^T E - trace(E E^T) E = 0.
    Matrix<double, 10, 20> A;
    const Poly det = add(add(multiply(E[0][0], add(multiply(E[1][1], E[2][2]), multiply(E[1][2], E[2][1]), -1.0)),
                             multiply(E[0][1], add(multiply(E[1][0], E[2][2]), multiply(E[1][2], E[2][0]), -1.0)), -1.0),
                         multiply(E[0][2], add(multiply(E[1][0], E[2][1]), multiply(E[1][1], E[2][0]), -1.0)));
    for(size_t k = 0; k < 20; k++)
      A(0, Eigen::Index(k)) = det[k];
    const PolyMatrix EEt = multiply(E, transpose(E));
    const Poly trace = add(add(EEt[0][0], EEt[1][1]), EEt[2][2]);
    const PolyMatrix EEtE = multiply(EEt, E);
    for(size_t r = 0; r < 3; r++)
      for(size_t c = 0; c < 3; c++) {
        const Poly row = add(add(EEtE[r][c], EEtE[r][c]), multiply(trace, E[r][c]), -1.0);
        for(size_t k = 0; k < 20; k++)
          A(Eigen::Index(1 + 3 * r + c), Eigen::Index(k)) = row[k];
      }

    // Eliminate the cubic monomials: each is then minus a combination of the ten others,
    // x^2 xy xz y^2 yz z^2 x y z 1, a basis of what is left.
    const Eigen::FullPivLU<Matrix<double, 10, 10>> lu(A.leftCols<10>());
    if(!lu.isInvertible())
      return 0;
    const Matrix<double, 10, 10> B = lu.solve(A.rightCols<10>());

    // Multiplying the basis by x: the action matrix, whose eigenvectors are the basis at each solution.
    Matrix<double, 10, 10> action = Matrix<double, 10, 10>::Zero();
    for(Eigen::Index i = 0; i < 6; i++)// x * (x^2 xy xz y^2 yz z^2) = x^3 x^2y x^2z xy^2 xyz xz^2: the first six cubics
      action.row(i) = -B.row(i);
    action(6, 0) = 1;// x * x = x^2
    action(7, 1) = 1;// x * y = xy
    action(8, 2) = 1;// x * z = xz
    action(9, 6) = 1;// x * 1 = x
    const Eigen::EigenSolver<Matrix<double, 10, 10>> eigen(action);
    if(eigen.info() != Eigen::Success)
      return 0;

    size_t count = 0;
    for(Eigen::Index i = 0; i < 10; i++) {
      const std::complex<double> value = eigen.eigenvalues()[i];
      if(std::abs(value.imag()) > 1e-8 * std::max(1.0, std::abs(value.real())))
        continue;
      const auto v = eigen.eigenvectors().col(i).real().eval();
      if(std::abs(v[9]) < 1e-12 * v.norm())
        continue;
      const double x = v[6] / v[9], y = v[7] / v[9], z = v[8] / v[9];
      Matrix<double, 3, 3> M;
      for(Eigen::Index r = 0; r < 3; r++)
        for(Eigen::Index c = 0; c < 3; c++) {
          const Eigen::Index k = 3 * r + c;
          M(r, c) = x * V(k, 5) + y * V(k, 6) + z * V(k, 7) + V(k, 8);
        }
      if(auto E5 = essentialFromMatrix(M, rays2, rays1))
        out[count++] = *E5;
    }
    return count;
  }

}// namespace Ravl2
