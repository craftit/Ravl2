// The blocked dense Cholesky's steps, each single-threaded on column-major storage with leading dimension 'lda'.
// Included in a namespace by DenseCholeskyFast.cc (Eigen renamed, built for AVX2 and FMA) and
// DenseCholeskyKernels.cc (the baseline), so the same source gives each its own code; see DenseCholesky.hh.
// Nothing but Eigen may be included before it.

//! Factorise the kb x kb block at 'a' in place (lower triangle) as L Lᵀ; false if it isn't positive definite.
bool factorBlock(double *a, std::ptrdiff_t lda, std::ptrdiff_t kb)
{
  using StrideT = Eigen::OuterStride<>;
  Eigen::Map<Eigen::MatrixXd, 0, StrideT> block(a, kb, kb, StrideT(lda));
  Eigen::LLT<Eigen::Ref<Eigen::MatrixXd, 0, StrideT>> llt(block);
  return llt.info() == Eigen::Success;
}

//! The panel under a factorised block: 'rows' x kb at 'panel' becomes panel L⁻ᵀ, L the kb x kb factor at 'l'.
void solvePanel(const double *l, double *panel, std::ptrdiff_t lda, std::ptrdiff_t rows, std::ptrdiff_t kb)
{
  using StrideT = Eigen::OuterStride<>;
  const Eigen::Map<const Eigen::MatrixXd, 0, StrideT> factor(l, kb, kb, StrideT(lda));
  Eigen::Map<Eigen::MatrixXd, 0, StrideT> p(panel, rows, kb, StrideT(lda));
  factor.triangularView<Eigen::Lower>().transpose().solveInPlace<Eigen::OnTheRight>(p);
}

//! A strip of the trailing matrix: 'rows' x 'cols' at 'c' less P Qᵀ, P 'rows' x kb at 'p', Q 'cols' x kb at 'q'.
void updateStrip(double *c, const double *p, const double *q, std::ptrdiff_t lda, std::ptrdiff_t rows, std::ptrdiff_t cols,
                 std::ptrdiff_t kb)
{
  using StrideT = Eigen::OuterStride<>;
  Eigen::Map<Eigen::MatrixXd, 0, StrideT> strip(c, rows, cols, StrideT(lda));
  const Eigen::Map<const Eigen::MatrixXd, 0, StrideT> left(p, rows, kb, StrideT(lda));
  const Eigen::Map<const Eigen::MatrixXd, 0, StrideT> right(q, cols, kb, StrideT(lda));
  strip.noalias() -= left * right.transpose();
}

//! x from a x = b, with a's factor L in its lower triangle (n x n, leading dimension n).
void solveFactored(const double *a, std::ptrdiff_t n, const double *b, double *x)
{
  const Eigen::Map<const Eigen::MatrixXd> factor(a, n, n);
  Eigen::Map<Eigen::VectorXd> out(x, n);
  out = Eigen::Map<const Eigen::VectorXd>(b, n);
  factor.triangularView<Eigen::Lower>().solveInPlace(out);
  factor.triangularView<Eigen::Lower>().transpose().solveInPlace(out);
}
