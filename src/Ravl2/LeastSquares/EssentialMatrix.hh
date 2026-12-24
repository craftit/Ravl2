//! @file
//! @brief The essential matrix of two calibrated views: the relative pose of two cameras from point matches.
//!
//! With calibrated cameras a match is a pair of rays, and the two views differ by a rotation R and a
//! translation t whose length cannot be found: 5 degrees of freedom. For a point at X1 in the first camera's
//! frame and X2 = R * X1 + t in the second's, the rays satisfy x2^T * E * x1 = 0 with E = [t]x * R.
//!
//! @code
//! std::mt19937 rng(1);
//! RobustFitOptions options;
//! options.ransac.inlierThreshold = 1.5;      // pixels
//! EssentialMatrix<double> E;
//! if(auto fit = fitRobust(E, camera2, std::span<const Point<float, 2>>(second), camera1, std::span<const Point<float, 2>>(first), options, rng)) {
//!   const Isometry3<double> pose = E.pose();   // first camera's frame to the second's; the translation has length 1
//! }
//! @endcode
//!
//! The cameras' own poses must be the default (identity): rays are taken in each camera's frame.
//!
//! Thread safety: the functions are reentrant; an EssentialMatrix is a plain value.

#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <random>
#include <span>
#include <vector>
#include "Ravl2/LeastSquares/FundamentalMatrix.hh"
#include "Ravl2/LeastSquares/Ransac.hh"

namespace Ravl2
{
  //! @brief An essential matrix, held as the rotation and the direction of translation it stands for.
  template <typename RealT = double>
  class EssentialMatrix
  {
  public:
    //! No rotation, and a shift along the first axis.
    EssentialMatrix() = default;

    //! From a rotation and a direction of translation (normalised here; it must not be zero).
    EssentialMatrix(const Quaternion<RealT> &rotation, const Vector<RealT, 3> &direction)
        : m_rotation(rotation),
          m_direction(direction)
    {}

    //! From the pose taking the first camera's frame to the second's. Its translation must not be zero.
    [[nodiscard]] static EssentialMatrix fromPose(const Isometry3<RealT> &pose)
    {
      return EssentialMatrix(pose.rotation(), pose.translation());
    }

    //! The 3 x 3 matrix [t]x * R, with t of length 1.
    [[nodiscard]] Matrix<RealT, 3, 3> matrix() const
    {
      return skew(m_direction.vector()) * m_rotation.toMatrix();
    }

    //! The rotation from the first camera's frame to the second's.
    [[nodiscard]] const Quaternion<RealT> &rotation() const
    {
      return m_rotation;
    }

    //! The direction of the translation, of length 1; its true length cannot be found from two views.
    [[nodiscard]] const UnitVector<RealT, 3> &direction() const
    {
      return m_direction;
    }

    //! The pose taking the first camera's frame to the second's, with a translation of length 1.
    [[nodiscard]] Isometry3<RealT> pose() const
    {
      return Isometry3<RealT>(m_rotation, m_direction.vector());
    }

  private:
    Quaternion<RealT> m_rotation;
    UnitVector<RealT, 3> m_direction;
  };

  //! A step is (w, d): R <- exp(w) * R, and the direction moves by d in its tangent plane (UnitVector).
  template <typename RealT>
  struct Manifold<EssentialMatrix<RealT>> {
    static constexpr int tangentSize = 5;
    static void retract(EssentialMatrix<RealT> &x, const Vector<double, 5> &delta)
    {
      const Vector<RealT, 3> w = delta.template head<3>().template cast<RealT>();
      Quaternion<RealT> q = Quaternion<RealT>::fromRotationVector(w) * x.rotation();
      q.normalise();
      UnitVector<RealT, 3> direction = x.direction();
      Manifold<UnitVector<RealT, 3>>::retract(direction, delta.template tail<2>());
      x = EssentialMatrix<RealT>(q, direction.vector());
    }
    static Vector<double, 5> local(const EssentialMatrix<RealT> &from, const EssentialMatrix<RealT> &to)
    {
      Vector<double, 5> delta;
      delta << Manifold<Quaternion<RealT>>::local(from.rotation(), to.rotation()), Manifold<UnitVector<RealT, 3>>::local(from.direction(), to.direction());
      return delta;
    }
  };

  //! The derivative of an essential matrix with respect to each element of its step.
  [[nodiscard]] inline std::array<Matrix<double, 3, 3>, 5> essentialStepDerivatives(const EssentialMatrix<double> &E)
  {
    std::array<Matrix<double, 3, 3>, 5> dE;
    const Matrix<double, 3, 3> R = E.rotation().toMatrix();
    const Matrix<double, 3, 3> tx = skew(E.direction().vector());
    for(int k = 0; k < 3; k++) {
      Vector<double, 3> axis = Vector<double, 3>::Zero();
      axis[k] = 1.0;
      dE[static_cast<size_t>(k)] = tx * skew(axis) * R;
    }
    const Matrix<double, 3, 2> basis = E.direction().tangentBasis();
    for(int k = 0; k < 2; k++)
      dE[static_cast<size_t>(k) + 3] = skew(basis.col(k).eval()) * R;
    return dE;
  }

  namespace detail
  {
    //! A ray's point on the plane one unit in front of the camera.
    [[nodiscard]] inline Point<double, 2> onNormalisedPlane(const Vector<double, 3> &ray)
    {
      return {ray[0] / ray[2], ray[1] / ray[2]};
    }

    //! Whether a pair of rays meets in front of both cameras for a pose.
    [[nodiscard]] inline bool inFront(const Matrix<double, 3, 3> &R, const Vector<double, 3> &t, const Vector<double, 3> &ray2,
                                      const Vector<double, 3> &ray1)
    {
      // depth1 * R * x1 + t = depth2 * x2, in the least-squares sense.
      Matrix<double, 3, 2> A;
      A.col(0) = R * ray1;
      A.col(1) = -ray2;
      const Vector<double, 2> depths = (A.transpose() * A).ldlt().solve(A.transpose() * (-t));
      return depths[0] > 0 && depths[1] > 0;
    }

    //! How many pairs of rays meet in front of both cameras for a pose.
    [[nodiscard]] inline size_t inFrontCount(const Matrix<double, 3, 3> &R, const Vector<double, 3> &t, std::span<const Vector<double, 3>> rays2,
                                             std::span<const Vector<double, 3>> rays1, std::span<const size_t> indices)
    {
      size_t count = 0;
      const size_t n = indices.empty() ? rays1.size() : indices.size();
      for(size_t k = 0; k < n; k++) {
        const size_t i = indices.empty() ? k : indices[k];
        if(inFront(R, t, rays2[i], rays1[i]))
          count++;
      }
      return count;
    }
  }// namespace detail

  //! @brief The Sampson distance of a pair of rays from an essential matrix, on the normalised image plane
  //! (multiply by the focal length for pixels). Signed.
  [[nodiscard]] inline double sampsonResidual(const EssentialMatrix<double> &E, const Vector<double, 3> &ray1, const Vector<double, 3> &ray2)
  {
    return sampsonResidual<5>(nullptr, E.matrix(), {}, detail::onNormalisedPlane(ray1), detail::onNormalisedPlane(ray2));
  }

  //! @brief The essential matrix for a 3 x 3 matrix (any scale or sign): of the four poses it stands for, the one
  //! that puts the most pairs of rays in front of both cameras.
  //! @param indices Which pairs decide; empty for all.
  //! @return Nothing if the matrix isn't finite or is zero.
  [[nodiscard]] inline std::optional<EssentialMatrix<double>> essentialFromMatrix(const Matrix<double, 3, 3> &M,
                                                                                  std::span<const Vector<double, 3>> rays2,
                                                                                  std::span<const Vector<double, 3>> rays1,
                                                                                  std::span<const size_t> indices = {})
  {
    if(!M.allFinite() || M.norm() == 0)
      return std::nullopt;
    const Eigen::JacobiSVD<Matrix<double, 3, 3>> svd(M, Eigen::ComputeFullU | Eigen::ComputeFullV);
    Matrix<double, 3, 3> U = svd.matrixU();
    Matrix<double, 3, 3> V = svd.matrixV();
    if(U.determinant() < 0)
      U = -U;
    if(V.determinant() < 0)
      V = -V;
    // The nearest essential matrix has singular values (1, 1, 0): U and V with W between them.
    Matrix<double, 3, 3> W;
    W << 0, -1, 0, 1, 0, 0, 0, 0, 1;
    const std::array<Matrix<double, 3, 3>, 2> rotations {Matrix<double, 3, 3>(U * W * V.transpose()),
                                                         Matrix<double, 3, 3>(U * W.transpose() * V.transpose())};
    const Vector<double, 3> t = U.col(2);
    std::optional<EssentialMatrix<double>> best;
    size_t bestCount = 0;
    for(const Matrix<double, 3, 3> &R : rotations) {
      for(const double sign : {1.0, -1.0}) {
        const Vector<double, 3> direction = sign * t;
        const size_t count = detail::inFrontCount(R, direction, rays2, rays1, indices);
        if(!best || count > bestCount) {
          bestCount = count;
          best = EssentialMatrix<double>(Quaternion<double>::fromMatrix(R), direction);
        }
      }
    }
    return best;
  }

  //! @brief The essential matrices that fit five pairs of rays exactly (the five-point method: Nistér's problem,
  //! solved as Stewénius, Engels and Nistér do, by the eigenvectors of a 10 x 10 action matrix).
  //! Up to ten; each with the pose that puts the five points in front of both cameras. Unlike the eight-point
  //! method it copes with points on a plane, and RANSAC needs far fewer samples.
  //! @param out The matrices found, the first of the count returned.
  //! @param rays2 The direction of each point from the second camera, in its frame. Exactly five.
  //! @param rays1 The same from the first camera.
  //! @return How many were found: none for a degenerate sample.
  size_t fitEssentialFivePoint(std::array<EssentialMatrix<double>, 10> &out, std::span<const Vector<double, 3>> rays2,
                               std::span<const Vector<double, 3>> rays1);

  //! @brief Fit an essential matrix to eight or more pairs of rays (the eight-point method), and choose the one
  //! of its four poses that puts the points in front of both cameras.
  //! The points must not all lie on a plane (fitEssentialFivePoint() copes with that).
  //! Every pair counts: use fitRobust() when some may be wrong.
  //! @param rays2 The direction of each point from the second camera, in its frame, pointing forwards.
  //! @param rays1 The same from the first camera. The same number, at least 8.
  //! @param indices Which pairs decide between the four poses; empty for all.
  //! @return Nothing if there are too few pairs or they do not fix a matrix. A pure rotation (no translation)
  //!         gives a matrix whose direction means nothing.
  [[nodiscard]] inline std::optional<EssentialMatrix<double>> fitEssential(std::span<const Vector<double, 3>> rays2,
                                                                           std::span<const Vector<double, 3>> rays1,
                                                                           std::span<const size_t> indices = {})
  {
    if(rays1.size() < 8 || rays2.size() != rays1.size())
      return std::nullopt;
    std::vector<Point<double, 2>> first;
    std::vector<Point<double, 2>> second;
    first.reserve(rays1.size());
    second.reserve(rays1.size());
    for(size_t i = 0; i < rays1.size(); i++) {
      first.push_back(detail::onNormalisedPlane(rays1[i]));
      second.push_back(detail::onNormalisedPlane(rays2[i]));
    }
    const auto F = fitFundamental<double>(second, first);
    if(!F)
      return std::nullopt;
    return essentialFromMatrix(F->matrix(), rays2, rays1, indices);
  }

  //! @brief Refine an essential matrix on pairs of rays, minimising their Sampson distances.
  //! @param workspace Group 0's kernel applies to the pairs; its scale is on the normalised image plane.
  //! @param indices Which pairs to use; empty for all.
  template <size_t GroupsN>
  SolveReport refineEssential(EssentialMatrix<double> &E,
                              LMWorkspace<EssentialMatrix<double>, GroupsN> &workspace,
                              std::span<const Vector<double, 3>> rays2,
                              std::span<const Vector<double, 3>> rays1,
                              std::span<const size_t> indices = {},
                              const LMOptions &options = LMOptions())
  {
    RavlAssertMsg(rays2.size() == rays1.size(), "refineEssential: ray arrays must have the same size.");
    const size_t count = indices.empty() ? rays1.size() : indices.size();
    return solveLM(E, workspace, options, [&](auto &acc, const EssentialMatrix<double> &state) {
      const Matrix<double, 3, 3> M = state.matrix();
      std::array<Matrix<double, 3, 3>, 5> dE {};
      if(acc.wantsJacobian())
        dE = essentialStepDerivatives(state);
      for(size_t k = 0; k < count; k++) {
        const size_t i = indices.empty() ? k : indices[k];
        Matrix<double, 1, 5> J;
        const double r = sampsonResidual<5>(acc.wantsJacobian() ? &J : nullptr, M, dE, detail::onNormalisedPlane(rays1[i]),
                                            detail::onNormalisedPlane(rays2[i]));
        acc.add(0, r, J);
      }
    });
  }

  //! @brief Fit an essential matrix to pairs of rays when some of the pairs are wrong.
  //! RANSAC over five-point fits, then the Sampson distances refined on the pairs that agree (from the better of
  //! the sample's matrix and an eight-point fit to all of them, which fails for points on a plane).
  //! @param options inlierThreshold and the kernel's scale are on the normalised image plane: pixels divided
  //!        by the focal length.
  //! @return Nothing if no matrix agrees with at least six pairs (or options.ransac.minInliers). The rms is
  //!         on the normalised image plane.
  template <std::uniform_random_bit_generator RngT>
  [[nodiscard]] std::optional<RobustFit> fitRobust(EssentialMatrix<double> &E,
                                                   std::span<const Vector<double, 3>> rays2,
                                                   std::span<const Vector<double, 3>> rays1,
                                                   const RobustFitOptions &options,
                                                   RngT &rng)
  {
    RavlAssertMsg(rays2.size() == rays1.size(), "fitRobust(EssentialMatrix): ray arrays must have the same size.");
    RansacOptions ransacOptions = options.ransac;
    ransacOptions.minInliers = std::max<size_t>(ransacOptions.minInliers, 6);
    // A pair's squared Sampson distance, or infinite if it meets behind either camera: for points on a plane,
    // a second matrix fits as well as the true one, and only which side of the cameras the points are on tells
    // them apart.
    auto pairError = [&](const EssentialMatrix<double> &model, size_t i) {
      const double r = sampsonResidual(model, rays1[i], rays2[i]);
      if(!std::isfinite(r) || !detail::inFront(model.rotation().toMatrix(), model.direction().vector(), rays2[i], rays1[i]))
        return std::numeric_limits<double>::infinity();
      return r * r;
    };
    auto found = ransac<EssentialMatrix<double>>(
      rays1.size(), 5, ransacOptions, rng,
      [&](std::span<const size_t> sample) {
        std::array<Vector<double, 3>, 5> from;
        std::array<Vector<double, 3>, 5> to;
        for(size_t i = 0; i < 5; i++) {
          from[i] = rays1[sample[i]];
          to[i] = rays2[sample[i]];
        }
        RansacCandidates<EssentialMatrix<double>, 10> candidates;
        std::array<EssentialMatrix<double>, 10> fits;
        const size_t n = fitEssentialFivePoint(fits, to, from);
        for(size_t k = 0; k < n; k++)
          candidates.push(fits[k]);
        return candidates;
      },
      [&](const EssentialMatrix<double> &model, size_t i) { return pairError(model, i); });
    if(!found)
      return std::nullopt;

    // The pose the sample's matrix stands for, chosen by all the pairs that agree; and an eight-point fit to them,
    // if that agrees better (it fails for points on a plane).
    const std::span<const size_t> inliers(found->inliers);
    EssentialMatrix<double> refined = essentialFromMatrix(found->model.matrix(), rays2, rays1, inliers).value_or(found->model);
    const double threshold2 = ransacOptions.inlierThreshold * ransacOptions.inlierThreshold;
    auto score = [&](const EssentialMatrix<double> &model) {
      double sum = 0;
      for(const size_t i : inliers)
        sum += std::min(pairError(model, i), threshold2);
      return sum;
    };
    if(inliers.size() >= 8) {
      std::vector<Vector<double, 3>> from;
      std::vector<Vector<double, 3>> to;
      for(const size_t i : inliers) {
        from.push_back(rays1[i]);
        to.push_back(rays2[i]);
      }
      if(auto all = fitEssential(to, from); all && score(*all) < score(refined))
        refined = *all;
    }
    LMWorkspace<EssentialMatrix<double>, 1> workspace;
    workspace.group(0).kernel = options.kernel;
    RobustFit result;
    result.report = refineEssential(refined, workspace, rays2, rays1, std::span<const size_t>(found->inliers), options.refine);
    if(!result.report.usable())
      return std::nullopt;
    E = refined;
    result.inliers = std::move(found->inliers);
    result.rms = workspace.groupReport(0).rms();
    return result;
  }

  //! @brief Fit an essential matrix to matched image points of two calibrated cameras when some are wrong.
  //! @param E The result; E.pose() takes the first camera's frame to the second's. Unchanged on failure.
  //! @param camera2 The second camera, at its default pose. Any pinhole camera; its distortion is removed.
  //! @param second Where each point is in the second image, (row, col).
  //! @param camera1 The first camera.
  //! @param first Where each point is in the first image. The same number, at least 6.
  //! @param options inlierThreshold and the kernel's scale are in pixels (of the first camera).
  //! @return Nothing if no matrix agrees with at least six matches. The rms is in pixels.
  template <typename Camera2T, typename Camera1T, typename RealT, std::uniform_random_bit_generator RngT>
    requires std::is_floating_point_v<RealT>
  [[nodiscard]] std::optional<RobustFit> fitRobust(EssentialMatrix<double> &E,
                                                   const Camera2T &camera2,
                                                   std::span<const Point<RealT, 2>> second,
                                                   const Camera1T &camera1,
                                                   std::span<const Point<RealT, 2>> first,
                                                   const RobustFitOptions &options,
                                                   RngT &rng)
  {
    RavlAssertMsg(second.size() == first.size(), "fitRobust(EssentialMatrix): point arrays must have the same size.");
    auto raysOf = [](const auto &camera, std::span<const Point<RealT, 2>> points) {
      using CamRealT = typename std::decay_t<decltype(camera)>::ValueT;
      std::vector<Vector<double, 3>> rays;
      rays.reserve(points.size());
      for(const auto &p : points) {
        Vector<CamRealT, 3> ray;
        camera.projectInverseDirection(ray, p.template cast<CamRealT>().eval());
        rays.push_back(ray.template cast<double>());
      }
      return rays;
    };
    const std::vector<Vector<double, 3>> rays1 = raysOf(camera1, first);
    const std::vector<Vector<double, 3>> rays2 = raysOf(camera2, second);
    const double focal = 0.5 * (static_cast<double>(camera1.fx()) + static_cast<double>(camera1.fy()));
    RobustFitOptions scaled = options;
    scaled.ransac.inlierThreshold = options.ransac.inlierThreshold / focal;
    scaled.kernel.scale = options.kernel.scale / focal;
    auto result = fitRobust(E, std::span<const Vector<double, 3>>(rays2), std::span<const Vector<double, 3>>(rays1), scaled, rng);
    if(result)
      result->rms *= focal;
    return result;
  }

}// namespace Ravl2
