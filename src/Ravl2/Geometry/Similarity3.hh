//! @file
//! @brief A similarity in 3D: rotation, translation and a uniform scale, x -> s R x + t.
//!
//! For joining reconstructions that were each made at their own scale (video without depth): the similarity
//! takes one's world into the other's. poseInFrame() moves a camera's pose with its world.
//!
//! @code
//! // Points of the same scene in two reconstructions: find the similarity from A's frame to B's.
//! Similarity3<double> S;
//! if(fitSimilarity(S, pointsA, pointsB)) {
//!   const Point<double, 3> inB = S(pointInA);
//!   const Isometry3<double> cameraInB = poseInFrame(S, cameraPoseInA);
//! }
//! @endcode

#pragma once

#include <cmath>
#include <ostream>
#include <span>
#include <vector>
#include "Ravl2/Geometry/FitSimilarity.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/Geometry/Quaternion.hh"

namespace Ravl2
{
  //! @brief x -> scale * R x + t. The identity by default. The scale must be positive.
  template <typename RealT>
  class Similarity3
  {
  public:
    using ValueT = RealT;

    Similarity3() = default;

    Similarity3(const Quaternion<RealT> &rotation, const Vector<RealT, 3> &translation, RealT scale)
        : m_rotation(rotation),
          m_translation(translation),
          m_scale(scale)
    {}

    //! A rigid transform, with a scale of one.
    explicit Similarity3(const Isometry3<RealT> &isometry)
        : m_rotation(isometry.rotation()),
          m_translation(isometry.translation())
    {}

    [[nodiscard]] const Quaternion<RealT> &rotation() const
    {
      return m_rotation;
    }

    [[nodiscard]] const Vector<RealT, 3> &translation() const
    {
      return m_translation;
    }

    [[nodiscard]] RealT scale() const
    {
      return m_scale;
    }

    //! Transform a point.
    [[nodiscard]] Vector<RealT, 3> operator()(const Vector<RealT, 3> &point) const
    {
      return m_scale * m_rotation.template rotate<RealT>(point) + m_translation;
    }

    //! The inverse: x -> (1 / s) R^-1 (x - t).
    [[nodiscard]] Similarity3<RealT> inverse() const
    {
      const Quaternion<RealT> inv = m_rotation.inverse();
      return Similarity3<RealT>(inv, -inv.template rotate<RealT>(m_translation) / m_scale, RealT(1) / m_scale);
    }

    //! The rotation and translation, without the scale.
    [[nodiscard]] Isometry3<RealT> isometry() const
    {
      return Isometry3<RealT>(m_rotation, m_translation);
    }

    //! The 4 x 4 matrix [s R, t; 0, 1].
    [[nodiscard]] Matrix<RealT, 4, 4> matrix() const
    {
      Matrix<RealT, 4, 4> m = Matrix<RealT, 4, 4>::Identity();
      m.template block<3, 3>(0, 0) = m_scale * m_rotation.toMatrix();
      m.template block<3, 1>(0, 3) = m_translation;
      return m;
    }

    //! All values finite.
    [[nodiscard]] bool isReal() const
    {
      return m_rotation.asVector().allFinite() && m_translation.allFinite() && std::isfinite(m_scale);
    }

    template <class Archive>
    void serialize(Archive &archive)
    {
      archive(m_rotation, m_translation, m_scale);
    }

  private:
    Quaternion<RealT> m_rotation;
    Vector<RealT, 3> m_translation = Vector<RealT, 3>::Zero();
    RealT m_scale = 1;
  };

  //! Composition: (a * b)(x) = a(b(x)).
  template <typename RealT>
  [[nodiscard]] Similarity3<RealT> operator*(const Similarity3<RealT> &a, const Similarity3<RealT> &b)
  {
    return Similarity3<RealT>(a.rotation() * b.rotation(), a(b.translation()), a.scale() * b.scale());
  }

  //! @brief A camera's pose after its world is moved by S.
  //! @param S Takes world A into world B.
  //! @param pose Takes world A into the camera's frame.
  //! @return The pose taking world B into the camera's frame, the camera's units scaled with the world: its centre
  //!         is S(centre in A), and it looks the same way relative to the scene. A point X seen in A is seen along
  //!         the same ray as S(X) in B.
  template <typename RealT>
  [[nodiscard]] Isometry3<RealT> poseInFrame(const Similarity3<RealT> &S, const Isometry3<RealT> &pose)
  {
    const Quaternion<RealT> rotation = pose.rotation() * S.rotation().inverse();
    const Vector<RealT, 3> centre = S(pose.inverse()(Vector<RealT, 3>::Zero()));
    return Isometry3<RealT>(rotation, -rotation.template rotate<RealT>(centre));
  }

  //! @brief Fit the similarity taking 'from' onto 'to' (Umeyama), least squares in 'to''s units.
  //! @return False for fewer than three points, or points all on a line.
  template <typename RealT>
  bool fitSimilarity(Similarity3<RealT> &S, std::span<const Point<RealT, 3>> from, std::span<const Point<RealT, 3>> to)
  {
    if(from.size() < 3 || from.size() != to.size())
      return false;
    // Points on a line leave the turn about it free.
    Point<RealT, 3> mean = Point<RealT, 3>::Zero();
    for(const auto &p : from)
      mean += p;
    mean /= RealT(from.size());
    Matrix<RealT, 3, 3> spread = Matrix<RealT, 3, 3>::Zero();
    for(const auto &p : from)
      spread += (p - mean) * (p - mean).transpose();
    const Vector<RealT, 3> spreads = Eigen::SelfAdjointEigenSolver<Matrix<RealT, 3, 3>>(spread).eigenvalues();// ascending
    if(!(spreads[1] > RealT(1e-10) * spreads[2]))
      return false;
    Matrix<RealT, 3, 3> R;
    Vector<RealT, 3> t;
    RealT scale = 1;
    // (The general fit takes the target points first.)
    const std::vector<Point<RealT, 3>> fromPoints(from.begin(), from.end());
    const std::vector<Point<RealT, 3>> toPoints(to.begin(), to.end());
    if(!fitSimilarity<RealT, 3>(R, t, scale, toPoints, fromPoints, false))
      return false;
    if(!(scale > 0) || !R.allFinite())
      return false;
    S = Similarity3<RealT>(Quaternion<RealT>::fromMatrix(R), t, scale);
    return true;
  }

  template <typename RealT>
  std::ostream &operator<<(std::ostream &os, const Similarity3<RealT> &S)
  {
    os << "Similarity3(" << S.rotation() << ", " << S.translation().transpose() << ", " << S.scale() << ")";
    return os;
  }

}// namespace Ravl2
