#include <cmath>
#include <numbers>
#include "Ravl2/LeastSquares/TwoViewStart.hh"

namespace Ravl2
{
  std::vector<HomographyMotion> decomposeHomography(const Matrix<double, 3, 3> &H)
  {
    // Faugeras and Lustman, "Motion and structure from motion in a piecewise planar environment", 1988, as
    // ORB-SLAM writes it: from the SVD H = U diag(d1, d2, d3) V^T, d' = +-d2.
    std::vector<HomographyMotion> motions;
    if(!H.allFinite())
      return motions;
    const Eigen::JacobiSVD<Matrix<double, 3, 3>> svd(H, Eigen::ComputeFullU | Eigen::ComputeFullV);
    const Matrix<double, 3, 3> U = svd.matrixU();
    const Matrix<double, 3, 3> V = svd.matrixV();
    const Vector<double, 3> d = svd.singularValues();
    if(!(d[2] > 0) || d[0] / d[1] < 1.00001 || d[1] / d[2] < 1.00001)
      return motions;
    const double s = U.determinant() * V.determinant();
    const double d1 = d[0];
    const double d2 = d[1];
    const double d3 = d[2];
    const double aux1 = std::sqrt((d1 * d1 - d2 * d2) / (d1 * d1 - d3 * d3));
    const double aux3 = std::sqrt((d2 * d2 - d3 * d3) / (d1 * d1 - d3 * d3));
    const std::array<double, 4> x1 {aux1, aux1, -aux1, -aux1};
    const std::array<double, 4> x3 {aux3, -aux3, aux3, -aux3};
    auto add = [&](const Matrix<double, 3, 3> &Rp, const Vector<double, 3> &tp, const Vector<double, 3> &np) {
      const Matrix<double, 3, 3> R = s * U * Rp * V.transpose();
      Vector<double, 3> t = U * tp;
      const double length = t.norm();
      if(!(length > 0))
        return;
      t /= length;
      Vector<double, 3> n = (V * np).normalized();
      // H = a R + b t n^T, up to the fit's scale and sign: the plane is n . X = a / b. Point n away from the first
      // camera, so that distance is positive.
      Eigen::Matrix<double, 9, 2> A;
      A.col(0) = R.reshaped();
      A.col(1) = (t * n.transpose()).reshaped();
      const Vector<double, 2> ab = A.colPivHouseholderQr().solve(H.reshaped());
      if(ab[0] * ab[1] < 0)
        n = -n;
      Quaternion<double> q = Quaternion<double>::fromMatrix(R);
      q.normalise();
      motions.push_back({Isometry3<double>(q, t), n});
    };
    // d' = d2.
    const double stheta = std::sqrt((d1 * d1 - d2 * d2) * (d2 * d2 - d3 * d3)) / ((d1 + d3) * d2);
    const double ctheta = (d2 * d2 + d1 * d3) / ((d1 + d3) * d2);
    const std::array<double, 4> sthetas {stheta, -stheta, -stheta, stheta};
    for(size_t i = 0; i < 4; i++) {
      Matrix<double, 3, 3> Rp = Matrix<double, 3, 3>::Identity();
      Rp(0, 0) = ctheta;
      Rp(0, 2) = -sthetas[i];
      Rp(2, 0) = sthetas[i];
      Rp(2, 2) = ctheta;
      add(Rp, Vector<double, 3>(x1[i], 0, -x3[i]) * (d1 - d3), Vector<double, 3>(x1[i], 0, x3[i]));
    }
    // d' = -d2.
    const double sphi = std::sqrt((d1 * d1 - d2 * d2) * (d2 * d2 - d3 * d3)) / ((d1 - d3) * d2);
    const double cphi = (d1 * d3 - d2 * d2) / ((d1 - d3) * d2);
    const std::array<double, 4> sphis {sphi, -sphi, -sphi, sphi};
    for(size_t i = 0; i < 4; i++) {
      Matrix<double, 3, 3> Rp = Matrix<double, 3, 3>::Identity();
      Rp(0, 0) = cphi;
      Rp(0, 2) = sphis[i];
      Rp(1, 1) = -1;
      Rp(2, 0) = sphis[i];
      Rp(2, 2) = -cphi;
      add(Rp, Vector<double, 3>(x1[i], 0, x3[i]) * (d1 + d3), Vector<double, 3>(x1[i], 0, x3[i]));
    }
    return motions;
  }

  namespace detail
  {
    namespace
    {
      constexpr double chi2Two = 5.991;//!< 95% of chi-square with two degrees of freedom.
      constexpr double chi2One = 3.841;//!< And with one.

      double scoreTerm(double error2, double bound)
      {
        return error2 < bound ? chi2Two - error2 : 0.0;
      }
    }// namespace

    double homographyScore(const Matrix<double, 3, 3> &H, std::span<const Point<double, 2>> second, std::span<const Point<double, 2>> first, double sigma2,
                           double sigma1)
    {
      const Eigen::FullPivLU<Matrix<double, 3, 3>> lu(H);
      if(!lu.isInvertible())
        return 0;
      const Matrix<double, 3, 3> Hinv = lu.inverse();
      double score = 0;
      for(size_t i = 0; i < first.size(); i++) {
        const Vector<double, 3> to = H * first[i].homogeneous();
        const Vector<double, 3> back = Hinv * second[i].homogeneous();
        if(to[2] == 0 || back[2] == 0)
          continue;
        score += scoreTerm((to.head<2>() / to[2] - second[i]).squaredNorm() / (sigma2 * sigma2), chi2Two);
        score += scoreTerm((back.head<2>() / back[2] - first[i]).squaredNorm() / (sigma1 * sigma1), chi2Two);
      }
      return score;
    }

    double essentialScore(const Matrix<double, 3, 3> &E, std::span<const Point<double, 2>> second, std::span<const Point<double, 2>> first, double sigma2,
                          double sigma1)
    {
      // The distance of each point from its epipolar line, in each image.
      double score = 0;
      for(size_t i = 0; i < first.size(); i++) {
        const Vector<double, 3> x1 = first[i].homogeneous();
        const Vector<double, 3> x2 = second[i].homogeneous();
        const Vector<double, 3> line2 = E * x1;
        const Vector<double, 3> line1 = E.transpose() * x2;
        const double algebraic = x2.dot(line2);
        const double n2 = line2.head<2>().squaredNorm();
        const double n1 = line1.head<2>().squaredNorm();
        if(n2 > 0)
          score += scoreTerm(algebraic * algebraic / n2 / (sigma2 * sigma2), chi2One);
        if(n1 > 0)
          score += scoreTerm(algebraic * algebraic / n1 / (sigma1 * sigma1), chi2One);
      }
      return score;
    }

    size_t triangulateStart(TwoViewStart &start, const Isometry3<double> &pose, std::span<const Point<double, 2>> second,
                            std::span<const Point<double, 2>> first, std::span<const size_t> inliers, double maxError2, double maxError1)
    {
      start.points.clear();
      start.pointMatch.clear();
      start.pointParallax.clear();
      const std::array<Isometry3<double>, 2> poses {Isometry3<double>(), pose};
      for(const size_t i : inliers) {
        const std::array<Vector<double, 3>, 2> rays {first[i].homogeneous(), second[i].homogeneous()};
        const auto found = triangulate(std::span<const Isometry3<double>>(poses), std::span<const Vector<double, 3>>(rays));
        if(!found || !found->inFront)
          continue;
        // The error in each image, normalised coordinates.
        const Vector<double, 3> in1 = found->point;
        const Vector<double, 3> in2 = pose(found->point);
        if((in1.head<2>() / in1[2] - first[i]).norm() > maxError1 || (in2.head<2>() / in2[2] - second[i]).norm() > maxError2)
          continue;
        start.points.push_back(found->point);
        start.pointMatch.push_back(i);
        start.pointParallax.push_back(found->parallax);
      }
      std::vector<double> sorted = start.pointParallax;
      if(!sorted.empty()) {
        std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(sorted.size() / 2), sorted.end());
        start.medianParallax = sorted[sorted.size() / 2];
      } else {
        start.medianParallax = 0;
      }
      return start.points.size();
    }

    bool sameHomographyMotion(const HomographyMotion &a, const HomographyMotion &b)
    {
      constexpr double maxTurn = 3.0 * std::numbers::pi / 180.0;
      const double minCosine = std::cos(10.0 * std::numbers::pi / 180.0);
      return (a.pose.rotation() * b.pose.rotation().inverse()).rotationVector().norm() < maxTurn
             && a.pose.translation().normalized().dot(b.pose.translation().normalized()) > minCosine && a.normal.dot(b.normal) > minCosine;
    }

    void chooseHomographyMotion(TwoViewStart &start, const Matrix<double, 3, 3> &H, std::span<const Point<double, 2>> second,
                                std::span<const Point<double, 2>> first, double maxError2, double maxError1, const TwoViewStartOptions &options)
    {
      const std::vector<HomographyMotion> motions = decomposeHomography(H);
      std::vector<size_t> good(motions.size(), 0);
      TwoViewStart trial;
      std::optional<size_t> best;
      for(size_t m = 0; m < motions.size(); m++) {
        good[m] = triangulateStart(trial, motions[m].pose, second, first, start.inliers, maxError2, maxError1);
        if(good[m] > 0 && (!best || good[m] > good[*best]))
          best = m;
      }
      if(!best) {
        start.status = TwoViewStatus::NoMotion;
        return;
      }
      // The best of the motions that differ from it: a camera moving along the plane's normal gives two copies of
      // one motion, a little apart with noise, which are not an ambiguity.
      std::optional<size_t> runnerUp;
      for(size_t m = 0; m < motions.size(); m++)
        if(m != *best && good[m] > 0 && !sameHomographyMotion(motions[m], motions[*best]) && (!runnerUp || good[m] > good[*runnerUp]))
          runnerUp = m;
      const size_t bestGood = good[*best];
      const size_t secondGood = runnerUp ? good[*runnerUp] : 0;
      start.pose = motions[*best].pose;
      start.planeNormal = motions[*best].normal;
      triangulateStart(start, start.pose, second, first, start.inliers, maxError2, maxError1);
      if(runnerUp && double(secondGood) > options.ambiguity * double(bestGood)) {
        start.ambiguous = true;
        start.alternative = motions[*runnerUp];
      }
    }
  }// namespace detail

}// namespace Ravl2
