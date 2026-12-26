// A camera's pose from known 3D points: the minimal three-point solver, the refit and the search for a second pose.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"
#include "Ravl2/LeastSquares/PoseFromPoints.hh"
#include "Ravl2/LeastSquares/Residuals.hh"

namespace Ravl2
{
  namespace
  {
    //! The real roots of c3 g^3 + c2 g^2 + c1 g + c0, each polished by Newton's method. Returns how many.
    size_t cubicRoots(std::array<double, 3> &roots, double c3, double c2, double c1, double c0)
    {
      const double scale = std::max({std::abs(c3), std::abs(c2), std::abs(c1), std::abs(c0)});
      if(!(scale > 0) || !std::isfinite(scale))
        return 0;
      c3 /= scale;
      c2 /= scale;
      c1 /= scale;
      c0 /= scale;
      size_t count = 0;
      if(std::abs(c3) < 1e-12) {
        // Quadratic (or linear).
        if(std::abs(c2) < 1e-12) {
          if(std::abs(c1) < 1e-12)
            return 0;
          roots[count++] = -c0 / c1;
        } else {
          const double disc = c1 * c1 - 4 * c2 * c0;
          if(disc < 0)
            return 0;
          const double q = -0.5 * (c1 + std::copysign(std::sqrt(disc), c1));
          roots[count++] = q / c2;
          if(q != 0)
            roots[count++] = c0 / q;
        }
      } else {
        // Depressed cubic t^3 + p t + q with g = t - b / 3.
        const double b = c2 / c3;
        const double c = c1 / c3;
        const double d = c0 / c3;
        const double p = c - b * b / 3;
        const double q = 2 * b * b * b / 27 - b * c / 3 + d;
        const double shift = -b / 3;
        const double disc = q * q / 4 + p * p * p / 27;
        if(disc > 0) {
          const double s = std::sqrt(disc);
          roots[count++] = std::cbrt(-q / 2 + s) + std::cbrt(-q / 2 - s) + shift;
        } else if(p < 0) {
          // Three real roots.
          const double m = 2 * std::sqrt(-p / 3);
          const double arg = std::clamp(3 * q / (p * m), -1.0, 1.0);
          const double theta = std::acos(arg) / 3;
          for(int k = 0; k < 3; k++)
            roots[count++] = m * std::cos(theta - 2 * std::numbers::pi * double(k) / 3) + shift;
        } else {
          roots[count++] = shift;// p = q = 0: a triple root
        }
      }
      for(size_t k = 0; k < count; k++) {
        double g = roots[k];
        for(int it = 0; it < 3; it++) {
          const double f = ((c3 * g + c2) * g + c1) * g + c0;
          const double df = (3 * c3 * g + 2 * c2) * g + c1;
          if(df == 0)
            break;
          const double next = g - f / df;
          if(!std::isfinite(next))
            break;
          g = next;
        }
        roots[k] = g;
      }
      return count;
    }

    Matrix<double, 3, 3> adjugate(const Matrix<double, 3, 3> &m)
    {
      Matrix<double, 3, 3> a;
      a(0, 0) = m(1, 1) * m(2, 2) - m(1, 2) * m(2, 1);
      a(0, 1) = m(0, 2) * m(2, 1) - m(0, 1) * m(2, 2);
      a(0, 2) = m(0, 1) * m(1, 2) - m(0, 2) * m(1, 1);
      a(1, 0) = m(1, 2) * m(2, 0) - m(1, 0) * m(2, 2);
      a(1, 1) = m(0, 0) * m(2, 2) - m(0, 2) * m(2, 0);
      a(1, 2) = m(0, 2) * m(1, 0) - m(0, 0) * m(1, 2);
      a(2, 0) = m(1, 0) * m(2, 1) - m(1, 1) * m(2, 0);
      a(2, 1) = m(0, 1) * m(2, 0) - m(0, 0) * m(2, 1);
      a(2, 2) = m(0, 0) * m(1, 1) - m(0, 1) * m(1, 0);
      return a;
    }

    //! The three distance equations' residuals |l_i y_i - l_j y_j|^2 - a_ij, for (12, 13, 23).
    Vector<double, 3> distanceResiduals(const Vector<double, 3> &l, double c12, double c13, double c23, double a12, double a13, double a23)
    {
      return {l[0] * l[0] + l[1] * l[1] - 2 * c12 * l[0] * l[1] - a12, l[0] * l[0] + l[2] * l[2] - 2 * c13 * l[0] * l[2] - a13,
              l[1] * l[1] + l[2] * l[2] - 2 * c23 * l[1] * l[2] - a23};
    }
  }// namespace

  RansacCandidates<CameraPose, 4> solveP3P(const std::array<Vector<double, 3>, 3> &rays, const std::array<Vector<double, 3>, 3> &points)
  {
    RansacCandidates<CameraPose, 4> out;
    std::array<Vector<double, 3>, 3> y;
    for(size_t i = 0; i < 3; i++) {
      const double norm = rays[i].norm();
      if(!(norm > 0) || !std::isfinite(norm))
        return out;
      y[i] = rays[i] / norm;
    }
    const Vector<double, 3> d12 = points[0] - points[1];
    const Vector<double, 3> d13 = points[0] - points[2];
    const Vector<double, 3> d23 = points[1] - points[2];
    const double a12 = d12.squaredNorm();
    const double a13 = d13.squaredNorm();
    const double a23 = d23.squaredNorm();
    // Three points in a line (or two the same) leave the turn about the line free.
    if(!(d12.cross(d13).squaredNorm() > 1e-12 * a12 * a13))
      return out;
    const double c12 = y[0].dot(y[1]);
    const double c13 = y[0].dot(y[2]);
    const double c23 = y[1].dot(y[2]);
    if(std::max({std::abs(c12), std::abs(c13), std::abs(c23)}) > 1 - 1e-12)
      return out;// two rays the same

    // The distances L = (l1, l2, l3) to the points satisfy L^T Q_ij L = a_ij, Q_ij the quadratic form of
    // |l_i y_i - l_j y_j|^2. So L^T D1 L = 0 and L^T D2 L = 0 with D1 = a23 Q12 - a12 Q23 and
    // D2 = a23 Q13 - a13 Q23, and L^T (D1 + g D2) L = 0 for every g.
    Matrix<double, 3, 3> Q12 = Matrix<double, 3, 3>::Zero();
    Q12(0, 0) = Q12(1, 1) = 1;
    Q12(0, 1) = Q12(1, 0) = -c12;
    Matrix<double, 3, 3> Q13 = Matrix<double, 3, 3>::Zero();
    Q13(0, 0) = Q13(2, 2) = 1;
    Q13(0, 2) = Q13(2, 0) = -c13;
    Matrix<double, 3, 3> Q23 = Matrix<double, 3, 3>::Zero();
    Q23(1, 1) = Q23(2, 2) = 1;
    Q23(1, 2) = Q23(2, 1) = -c23;
    const Matrix<double, 3, 3> D1 = a23 * Q12 - a12 * Q23;
    const Matrix<double, 3, 3> D2 = a23 * Q13 - a13 * Q23;

    // A g that makes D0 = D1 + g D2 singular: det(A + g B) = det A + g tr(adj(A) B) + g^2 tr(A adj(B)) + g^3 det B.
    // D0 is then of rank 2 and, for a g that serves, indefinite: L^T D0 L = 0 splits into two planes through 0
    // (Persson and Nordberg, "Lambda Twist", ECCV 2018, whose way this follows).
    std::array<double, 3> roots {};
    const size_t rootCount = cubicRoots(roots, D2.determinant(), (D1 * adjugate(D2)).trace(), (adjugate(D1) * D2).trace(), D1.determinant());
    double bestQuality = 0;
    Vector<double, 3> eA = Vector<double, 3>::Zero();
    Vector<double, 3> eB = Vector<double, 3>::Zero();
    double sA = 0;
    double sB = 0;
    for(size_t k = 0; k < rootCount; k++) {
      const Matrix<double, 3, 3> D0 = D1 + roots[k] * D2;
      const Eigen::SelfAdjointEigenSolver<Matrix<double, 3, 3>> eig(D0);
      if(eig.info() != Eigen::Success)
        continue;
      const Vector<double, 3> &values = eig.eigenvalues();
      int zero = 0;
      for(int i = 1; i < 3; i++)
        if(std::abs(values[i]) < std::abs(values[zero]))
          zero = i;
      const int i = zero == 0 ? 1 : 0;
      const int j = zero == 2 ? 1 : 2;
      const double big = values.cwiseAbs().maxCoeff();
      if(!(values[i] * values[j] < 0) || !(big > 0))
        continue;
      // The planes are well apart when the two non-zero eigenvalues are both large beside the zero one.
      const double quality = std::min(std::abs(values[i]), std::abs(values[j])) / big;
      if(quality > bestQuality) {
        bestQuality = quality;
        const bool iPositive = values[i] > 0;
        eA = eig.eigenvectors().col(iPositive ? i : j);
        eB = eig.eigenvectors().col(iPositive ? j : i);
        sA = std::sqrt(std::abs(values[iPositive ? i : j]));
        sB = std::sqrt(std::abs(values[iPositive ? j : i]));
      }
    }
    if(!(bestQuality > 1e-12))
      return out;

    // L^T D0 L = (sA eA.L)^2 - (sB eB.L)^2 = (n+ . L)(n- . L) with n+- = sA eA +- sB eB.
    std::array<Vector<double, 3>, 4> found;
    size_t foundCount = 0;
    for(const double sign : {1.0, -1.0}) {
      const Vector<double, 3> n = (sA * eA + sign * sB * eB).normalized();
      // Two directions spanning the plane n . L = 0.
      Vector<double, 3> axis = Vector<double, 3>::Zero();
      int least = 0;
      n.cwiseAbs().minCoeff(&least);
      axis[least] = 1;
      const Vector<double, 3> u = n.cross(axis).normalized();
      const Vector<double, 3> v = n.cross(u);
      // In the plane, L = alpha u + beta v must also satisfy L^T D L = 0 for D1 (or D2, whichever is the
      // better conditioned there): a quadratic in alpha / beta.
      auto restricted = [&](const Matrix<double, 3, 3> &D) {
        return Vector<double, 3>(u.dot(D * u), u.dot(D * v), v.dot(D * v));
      };
      Vector<double, 3> m = restricted(D1);
      const Vector<double, 3> m2 = restricted(D2);
      if(m2.cwiseAbs().maxCoeff() > m.cwiseAbs().maxCoeff())
        m = m2;
      const double disc = m[1] * m[1] - m[0] * m[2];
      if(disc < -1e-12 * m.squaredNorm())
        continue;
      const double root = std::sqrt(std::max(disc, 0.0));
      std::array<Vector<double, 3>, 2> directions;
      if(std::abs(m[0]) >= std::abs(m[2])) {
        if(!(std::abs(m[0]) > 0))
          continue;
        directions[0] = ((-m[1] + root) / m[0]) * u + v;
        directions[1] = ((-m[1] - root) / m[0]) * u + v;
      } else {
        directions[0] = u + ((-m[1] + root) / m[2]) * v;
        directions[1] = u + ((-m[1] - root) / m[2]) * v;
      }
      for(const Vector<double, 3> &direction : directions) {
        // Scale so that the third equation holds: Q23 is positive definite for distinct rays.
        const double q23 = direction.dot(Q23 * direction);
        if(!(q23 > 0))
          continue;
        Vector<double, 3> l = direction * std::sqrt(a23 / q23);
        if(l.sum() < 0)
          l = -l;
        if(!(l.minCoeff() > 0))
          continue;
        // Polish the distances on all three equations (Gauss-Newton).
        Vector<double, 3> r = distanceResiduals(l, c12, c13, c23, a12, a13, a23);
        for(int it = 0; it < 5 && r.cwiseAbs().maxCoeff() > 0; it++) {
          Matrix<double, 3, 3> J;
          J << 2 * (l[0] - c12 * l[1]), 2 * (l[1] - c12 * l[0]), 0, 2 * (l[0] - c13 * l[2]), 0, 2 * (l[2] - c13 * l[0]), 0, 2 * (l[1] - c23 * l[2]),
            2 * (l[2] - c23 * l[1]);
          const Vector<double, 3> next = l - J.partialPivLu().solve(r);
          const Vector<double, 3> rNext = distanceResiduals(next, c12, c13, c23, a12, a13, a23);
          if(!next.allFinite() || !(rNext.cwiseAbs().maxCoeff() < r.cwiseAbs().maxCoeff()))
            break;
          l = next;
          r = rNext;
        }
        // A root that isn't a solution of the three equations (the planes contain other points of the cones).
        if(!(l.minCoeff() > 0) || !(std::abs(r[0]) < 1e-6 * a12 && std::abs(r[1]) < 1e-6 * a13 && std::abs(r[2]) < 1e-6 * a23))
          continue;
        bool repeat = false;
        for(size_t f = 0; f < foundCount; f++)
          repeat = repeat || (found[f] - l).norm() <= 1e-9 * l.norm();
        if(!repeat && foundCount < found.size())
          found[foundCount++] = l;
      }
    }

    // Each set of distances puts the points at l_i y_i in the camera's frame: the pose that carries the model
    // points there (Kabsch: the rotation that best aligns the two triangles about their centres).
    const Vector<double, 3> modelCentre = (points[0] + points[1] + points[2]) / 3;
    for(size_t f = 0; f < foundCount; f++) {
      std::array<Vector<double, 3>, 3> P;
      for(size_t i = 0; i < 3; i++)
        P[i] = found[f][Eigen::Index(i)] * y[i];
      const Vector<double, 3> cameraCentre = (P[0] + P[1] + P[2]) / 3;
      Matrix<double, 3, 3> H = Matrix<double, 3, 3>::Zero();
      for(size_t i = 0; i < 3; i++)
        H += (points[i] - modelCentre) * (P[i] - cameraCentre).transpose();
      const Eigen::JacobiSVD<Matrix<double, 3, 3>> svd(H, Eigen::ComputeFullU | Eigen::ComputeFullV);
      Matrix<double, 3, 3> S = Matrix<double, 3, 3>::Identity();
      S(2, 2) = (svd.matrixV() * svd.matrixU().transpose()).determinant() < 0 ? -1.0 : 1.0;
      CameraPose pose;
      pose.R = svd.matrixV() * S * svd.matrixU().transpose();
      pose.t = cameraCentre - pose.R * modelCentre;
      if(pose.R.allFinite() && pose.t.allFinite())
        out.push(pose);
    }
    return out;
  }

  namespace detail
  {
    std::pair<double, size_t> scorePose(const CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, double threshold2)
    {
      double score = 0;
      size_t inliers = 0;
      for(size_t i = 0; i < seen.size(); i++) {
        const double e2 = poseError2(pose, seen[i], points[i]);
        if(e2 < threshold2) {
          score += e2;
          inliers++;
        } else {
          score += threshold2;
        }
      }
      return {score, inliers};
    }

    std::vector<size_t> poseInliers(const CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, double threshold2)
    {
      std::vector<size_t> inliers;
      for(size_t i = 0; i < seen.size(); i++)
        if(poseError2(pose, seen[i], points[i]) < threshold2)
          inliers.push_back(i);
      return inliers;
    }

    void refitPose(CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, std::span<const size_t> use, double sigma,
                    PoseFromPoints *result)
    {
      LMWorkspace<Isometry3<double>, 1> workspace;
      workspace.group(0).kernel = RobustKernel::huber(2.0);
      LMOptions options;
      options.maxIterations = 30;
      Isometry3<double> T = pose.isometry();
      const SolveReport report = solveLM(T, workspace, options, [&](auto &acc, const Isometry3<double> &x) {
        const Matrix<double, 3, 3> R = x.rotation().toMatrix();
        for(const size_t i : use) {
          const Vector<double, 3> p = R * points[i] + x.translation();
          if(!(p[2] > 0))
            continue;
          const double inv = 1.0 / p[2];
          const Vector<double, 2> r(p[0] * inv - seen[i][0], p[1] * inv - seen[i][1]);
          if(acc.wantsJacobian()) {
            Matrix<double, 2, 3> Jp;
            Jp << inv, 0, -p[0] * inv * inv, 0, inv, -p[1] * inv * inv;
            const Matrix<double, 2, 6> J = Jp * transformedPointJacobian<double>(p);
            acc.add(0, r, J, sigma);
          } else {
            acc.add(0, r, Matrix<double, 2, 6>::Zero().eval(), sigma);
          }
        }
      });
      if(!report.usable() || !T.translation().allFinite())
        return;
      pose = CameraPose::from(T);
      if(result != nullptr) {
        result->covariance = workspace.covariance();
        result->weaklyConstrained = report.weaklyConstrained(1e-6);
      }
    }

    bool samePose(const CameraPose &a, const CameraPose &b, const Vector<double, 3> &modelCentre)
    {
      const double cosine = std::clamp(((a.R.transpose() * b.R).trace() - 1.0) / 2.0, -1.0, 1.0);
      if(std::acos(cosine) > 2.0 * std::numbers::pi / 180.0)
        return false;
      const Vector<double, 3> ca = -a.R.transpose() * a.t;
      const Vector<double, 3> cb = -b.R.transpose() * b.t;
      return (ca - cb).norm() <= 0.02 * (ca - modelCentre).norm();
    }

    namespace
    {
      //! Refit to the agreeing matches until they stop changing (at most three times). Returns them.
      //! @param maxTerms Refit to at most this many of them, evenly spaced; 0 for all.
      std::vector<size_t> settle(CameraPose &pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, double sigma,
                                 double threshold2, PoseFromPoints *result, size_t maxTerms = 0)
      {
        std::vector<size_t> inliers = poseInliers(pose, seen, points, threshold2);
        std::vector<size_t> some;
        for(int round = 0; round < 3 && inliers.size() >= 3; round++) {
          if(maxTerms > 0 && inliers.size() > maxTerms) {
            some.clear();
            for(size_t k = 0; k < maxTerms; k++)
              some.push_back(inliers[k * inliers.size() / maxTerms]);
            refitPose(pose, seen, points, some, sigma, result);
          } else {
            refitPose(pose, seen, points, inliers, sigma, result);
          }
          std::vector<size_t> again = poseInliers(pose, seen, points, threshold2);
          const bool same = again == inliers;
          inliers = std::move(again);
          if(same)
            break;
        }
        return inliers;
      }
    }// namespace

    void finishPose(PoseFromPoints &result, CameraPose pose, std::span<const Point<double, 2>> seen, std::span<const Point<double, 3>> points, double sigma,
                    double threshold2)
    {
      result.inliers = settle(pose, seen, points, sigma, threshold2, &result);
      result.pose = pose.isometry();
      result.score = scorePose(pose, seen, points, threshold2).first;
      double sum = 0;
      for(const size_t i : result.inliers)
        sum += poseError2(pose, seen[i], points[i]);
      result.rmsError = result.inliers.empty() ? 0.0 : std::sqrt(sum / double(result.inliers.size()));
    }

    void chooseAlternative(PoseFromPoints &result, std::span<const CameraPose> candidates, std::span<const Point<double, 2>> seen,
                           std::span<const Point<double, 3>> points, double sigma, double threshold2, const PoseFromPointsOptions &options)
    {
      const CameraPose first = CameraPose::from(result.pose);
      Vector<double, 3> centre = Vector<double, 3>::Zero();
      for(const size_t i : result.inliers)
        centre += points[i];
      centre /= double(result.inliers.size());
      // Only the two that score best as drawn are refitted: the rest are far off (a refit costs as much as the
      // whole RANSAC on a well fixed pose).
      std::array<std::pair<double, size_t>, 8> order {};
      const size_t count = std::min(candidates.size(), order.size());
      for(size_t c = 0; c < count; c++)
        order[c] = {scorePose(candidates[c], seen, points, threshold2).first, c};
      std::sort(order.begin(), order.begin() + std::ptrdiff_t(count));
      std::optional<AlternativePose> best;
      for(size_t k = 0; k < std::min<size_t>(count, 2); k++) {
        CameraPose pose = candidates[order[k].second];
        // Located from at most 300 of its matches, then scored over all.
        const std::vector<size_t> inliers = settle(pose, seen, points, sigma, threshold2, nullptr, 300);
        if(inliers.size() < 3 || samePose(pose, first, centre))
          continue;
        const auto [score, agreeing] = scorePose(pose, seen, points, threshold2);
        if(!best || score < best->score)
          best = AlternativePose {pose.isometry(), agreeing, score};
      }
      if(best && best->score < result.score) {
        // The second pose explains the matches better than RANSAC's: it becomes the answer, and the first the
        // alternative.
        const AlternativePose previous {result.pose, result.inliers.size(), result.score};
        finishPose(result, CameraPose::from(best->pose), seen, points, sigma, threshold2);
        best = previous;
      }
      result.alternative = best;
      result.ambiguous = best && double(best->inliers) > options.ambiguity * double(result.inliers.size());
    }
  }// namespace detail

}// namespace Ravl2
