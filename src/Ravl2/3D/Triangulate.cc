#include <algorithm>
#include "Ravl2/3D/Triangulate.hh"

namespace Ravl2
{
  namespace
  {
    //! Two unit vectors at right angles to d (unit) and to each other, as rows.
    Matrix<double, 2, 3> tangentRows(const Vector<double, 3> &d)
    {
      const Vector<double, 3> helper = std::abs(d[0]) < 0.9 ? Vector<double, 3>::UnitX() : Vector<double, 3>::UnitY();
      const Vector<double, 3> a = d.cross(helper).normalized();
      const Vector<double, 3> b = d.cross(a);
      Matrix<double, 2, 3> rows;
      rows.row(0) = a.transpose();
      rows.row(1) = b.transpose();
      return rows;
    }

    //! The error in each ray's normalised image plane, and its Jacobian; false if the point is not in front of one.
    bool imageError(Eigen::VectorXd &r, Eigen::MatrixXd *J, const Point<double, 3> &x, const std::vector<Point<double, 3>> &centres,
                    const std::vector<Vector<double, 3>> &units, const std::vector<Matrix<double, 2, 3>> &tangents)
    {
      const auto n = Eigen::Index(centres.size());
      r.resize(2 * n);
      if(J != nullptr)
        J->resize(2 * n, 3);
      bool front = true;
      for(Eigen::Index i = 0; i < n; i++) {
        const auto k = size_t(i);
        const Vector<double, 3> v = x - centres[k];
        const double depth = units[k].dot(v);
        if(!(depth > 0)) {
          front = false;
          continue;
        }
        const Vector<double, 2> side = tangents[k] * v;
        r.segment<2>(2 * i) = side / depth;
        if(J != nullptr)
          J->block<2, 3>(2 * i, 0) = (tangents[k] - side * units[k].transpose() / depth) / depth;
      }
      return front;
    }
  }// namespace

  std::optional<TriangulatedPoint> triangulate(std::span<const Point<double, 3>> centres, std::span<const Vector<double, 3>> directions, int iterations)
  {
    RavlAssertMsg(centres.size() == directions.size(), "triangulate: {} centres for {} directions.", centres.size(), directions.size());
    const size_t n = centres.size();
    if(n < 2)
      return std::nullopt;
    std::vector<Point<double, 3>> c(centres.begin(), centres.end());
    std::vector<Vector<double, 3>> units;
    std::vector<Matrix<double, 2, 3>> tangents;
    for(const auto &d : directions) {
      const double length = d.norm();
      if(!(length > 0) || !std::isfinite(length))
        return std::nullopt;
      units.push_back(d / length);
      tangents.push_back(tangentRows(units.back()));
    }
    TriangulatedPoint result;
    // The widest angle between two rays (atan2 keeps it accurate near 0 and pi).
    for(size_t i = 0; i < n; i++)
      for(size_t j = i + 1; j < n; j++)
        result.parallax = std::max(result.parallax, std::atan2(units[i].cross(units[j]).norm(), units[i].dot(units[j])));
    if(!(result.parallax > 1e-12))
      return std::nullopt;
    // The point nearest every ray: sum over rays of (I - d d^T)(x - c) = 0.
    Matrix<double, 3, 3> A = Matrix<double, 3, 3>::Zero();
    Vector<double, 3> b = Vector<double, 3>::Zero();
    for(size_t i = 0; i < n; i++) {
      const Matrix<double, 3, 3> P = Matrix<double, 3, 3>::Identity() - units[i] * units[i].transpose();
      A += P;
      b += P * c[i];
    }
    Point<double, 3> x = A.ldlt().solve(b);
    if(!x.allFinite())
      return std::nullopt;
    // Refine the image error, by Gauss-Newton with step halving; only while the point stays in front.
    Eigen::VectorXd r;
    Eigen::MatrixXd J;
    bool front = imageError(r, &J, x, c, units, tangents);
    double cost = r.squaredNorm();
    for(int iteration = 0; front && iteration < iterations; iteration++) {
      const Vector<double, 3> step = (J.transpose() * J).ldlt().solve(J.transpose() * r);
      if(!step.allFinite())
        break;
      bool improved = false;
      for(double scale = 1.0; scale > 1e-3; scale *= 0.5) {
        const Point<double, 3> trial = x - scale * step;
        Eigen::VectorXd rt;
        if(imageError(rt, nullptr, trial, c, units, tangents) && rt.squaredNorm() < cost) {
          x = trial;
          cost = rt.squaredNorm();
          improved = true;
          break;
        }
      }
      if(!improved || step.norm() <= 1e-12 * (1.0 + x.norm()))
        break;
      front = imageError(r, &J, x, c, units, tangents);
    }
    result.point = x;
    result.inFront = imageError(r, nullptr, x, c, units, tangents);
    if(result.inFront)
      result.rms = std::sqrt(r.squaredNorm() / double(n));
    else {
      // Not in front of every ray: the rms is of the distances from the rays, divided by the depths that are
      // positive, so it still says how well the rays meet.
      double sum = 0;
      for(size_t i = 0; i < n; i++) {
        const Vector<double, 3> v = x - c[i];
        const double depth = std::abs(units[i].dot(v));
        sum += (tangents[i] * v).squaredNorm() / std::max(depth * depth, 1e-300);
      }
      result.rms = std::sqrt(sum / double(n));
    }
    return result;
  }

  std::optional<TriangulatedPoint> triangulate(std::span<const Isometry3<double>> poses, std::span<const Vector<double, 3>> rays, int iterations)
  {
    RavlAssertMsg(poses.size() == rays.size(), "triangulate: {} poses for {} rays.", poses.size(), rays.size());
    std::vector<Point<double, 3>> centres;
    std::vector<Vector<double, 3>> directions;
    for(size_t i = 0; i < poses.size(); i++) {
      const Isometry3<double> toWorld = poses[i].inverse();
      centres.push_back(toWorld(Vector<double, 3>::Zero()));
      directions.push_back(toWorld.rotation().rotate<double>(rays[i]));
    }
    return triangulate(std::span<const Point<double, 3>>(centres), std::span<const Vector<double, 3>>(directions), iterations);
  }

}// namespace Ravl2
