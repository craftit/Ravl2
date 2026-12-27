// A start from many views of a small or distant object. See ManyViewStart.hh.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <fmt/format.h>
#include "Ravl2/3D/Triangulate.hh"
#include "Ravl2/LeastSquares/ManyViewStart.hh"
#include "Ravl2/LeastSquares/PoseFromPoints.hh"
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace Ravl2
{
  namespace
  {
    //! The p quantile of chi-square with d degrees of freedom (Wilson and Hilferty's approximation), for z the
    //! normal quantile of p.
    double chiSquareQuantile(double d, double z)
    {
      const double a = 2.0 / (9.0 * d);
      const double b = 1.0 - a + z * std::sqrt(a);
      return d * b * b * b;
    }

    //! A model: each view's pose, each track's point (indexed by the compact numbers).
    struct Model {
      std::vector<std::optional<Isometry3<double>>> poses;
      std::vector<std::optional<Vector<double, 3>>> points;
    };

    //! The problem, in compact numbers.
    struct Problem {
      std::span<const TrackPoint> seen;
      size_t views = 0;
      size_t tracks = 0;
      std::vector<std::vector<size_t>> byTrack;//!< Sightings of each track.
      std::vector<std::vector<size_t>> byView;//!< Sightings in each view.
      std::vector<bool> usable;//!< Each sighting: not a repeat of its track in its view.
      double focal = 1;
      double sigma = 1;//!< Normalised.
      double threshold2 = 1;//!< Normalised.
      int iterations = 50;
    };

    //! The squared error of a sighting under a model, normalised; infinite where the model has no pose or point, or
    //! the point is behind the camera.
    double error2(const Problem &problem, const Model &model, size_t s)
    {
      const TrackPoint &tp = problem.seen[s];
      const auto &pose = model.poses[tp.view];
      const auto &point = model.points[tp.track];
      if(!pose || !point)
        return std::numeric_limits<double>::infinity();
      const Vector<double, 3> x = pose->transform(*point);
      if(!(x[2] > 0))
        return std::numeric_limits<double>::infinity();
      const double dx = x[0] / x[2] - tp.seen[0];
      const double dy = x[1] / x[2] - tp.seen[1];
      return dx * dx + dy * dy;
    }

    //! The robust score over every usable sighting: sum of min(e^2, t^2), normalised.
    double robustScore(const Problem &problem, const Model &model)
    {
      double score = 0;
      for(size_t s = 0; s < problem.seen.size(); s++)
        if(problem.usable[s])
          score += std::min(error2(problem, model, s), problem.threshold2);
      return score;
    }

    //! The sightings within the threshold.
    std::vector<bool> agreeing(const Problem &problem, const Model &model)
    {
      std::vector<bool> in(problem.seen.size(), false);
      for(size_t s = 0; s < problem.seen.size(); s++)
        in[s] = problem.usable[s] && error2(problem, model, s) < problem.threshold2;
      return in;
    }

    //! Drop points with fewer than two agreeing sightings, and their sightings.
    void pruneTracks(const Problem &problem, Model &model, std::vector<bool> &use)
    {
      for(size_t t = 0; t < problem.tracks; t++) {
        size_t count = 0;
        for(size_t s : problem.byTrack[t])
          count += (use[s] && model.poses[problem.seen[s].view]) ? 1u : 0u;
        if(count < 2) {
          model.points[t].reset();
          for(size_t s : problem.byTrack[t])
            use[s] = false;
        }
      }
    }

    //! Bundle adjustment of the poses and points over the sightings in 'use' (Huber kernel at 2 sigma). The first
    //! posed view is held.
    bool bundleAdjust(const Problem &problem, Model &model, const std::vector<bool> &use)
    {
      SparseLM solver;
      std::vector<std::optional<SparseLM::Block>> poseIds(problem.views);
      std::vector<std::optional<SparseLM::Block>> pointIds(problem.tracks);
      // Only the views and tracks with a sighting in use.
      std::vector<bool> viewUsed(problem.views, false);
      std::vector<bool> trackUsed(problem.tracks, false);
      for(size_t s = 0; s < problem.seen.size(); s++) {
        if(!use[s] || !model.poses[problem.seen[s].view] || !model.points[problem.seen[s].track])
          continue;
        viewUsed[problem.seen[s].view] = true;
        trackUsed[problem.seen[s].track] = true;
      }
      bool held = false;
      for(size_t v = 0; v < problem.views; v++) {
        if(!viewUsed[v])
          continue;
        poseIds[v] = solver.addBlock(*model.poses[v]);
        if(!held) {
          solver.setFixed(*poseIds[v], true);
          held = true;
        }
      }
      for(size_t t = 0; t < problem.tracks; t++)
        if(trackUsed[t])
          pointIds[t] = solver.addBlock(*model.points[t], Eliminate::Schur);
      if(!held)
        return false;
      solver.group(0).kernel = RobustKernel::huber(2.0);
      LMOptions options;
      options.maxIterations = problem.iterations;
      const SolveReport report = solver.solve(options, [&](auto &acc) {
        const bool jacobians = acc.wantsJacobian();
        for(size_t s = 0; s < problem.seen.size(); s++) {
          const TrackPoint &tp = problem.seen[s];
          if(!use[s] || !poseIds[tp.view] || !pointIds[tp.track])
            continue;
          const Isometry3<double> &pose = *model.poses[tp.view];
          const Vector<double, 3> &X = *model.points[tp.track];
          const Matrix<double, 3, 3> R = pose.rotation().toMatrix();
          Vector<double, 3> x = R * X + pose.translation();
          // A point behind the camera keeps its term (the same terms each call), with its depth held above 0.
          x[2] = std::max(x[2], 1e-6);
          const double inv = 1.0 / x[2];
          const Vector<double, 2> r(x[0] * inv - tp.seen[0], x[1] * inv - tp.seen[1]);
          Matrix<double, 2, 3> Jx;
          if(jacobians)
            Jx << inv, 0, -x[0] * inv * inv, 0, inv, -x[1] * inv * inv;
          else
            Jx.setZero();
          const Matrix<double, 2, 6> Jpose = Jx * transformedPointJacobian<double>(x);
          const Matrix<double, 2, 3> Jpoint = Jx * R;
          acc.add(0, r, problem.sigma, acc.block(*poseIds[tp.view], Jpose), acc.block(*pointIds[tp.track], Jpoint));
        }
      });
      return report.usable();
    }

    //! A start from a model with its depths along one view's line of sight scaled by k about their centre (negative
    //! reverses them): the bas-relief family, along which a small object's fits are nearly equally good. Every
    //! view is posed again against the changed points (with the sightings the views give); only those in 'only',
    //! if given, the rest left without a pose.
    std::optional<Model> reliefStart(const Problem &problem, const Model &model, size_t reference, double k, std::mt19937_64 &rng,
                                     const std::vector<size_t> *only = nullptr)
    {
      if(!model.poses[reference])
        return std::nullopt;
      const Isometry3<double> &pose = *model.poses[reference];
      const Isometry3<double> back = pose.inverse();
      double centreDepth = 0;
      size_t count = 0;
      for(const auto &p : model.points)
        if(p) {
          centreDepth += pose.transform(*p)[2];
          count++;
        }
      if(count < 6)
        return std::nullopt;
      centreDepth /= double(count);
      Model start;
      start.poses.assign(problem.views, std::nullopt);
      start.points.assign(problem.tracks, std::nullopt);
      for(size_t t = 0; t < problem.tracks; t++)
        if(model.points[t]) {
          Vector<double, 3> x = pose.transform(*model.points[t]);
          x[2] = centreDepth + k * (x[2] - centreDepth);
          start.points[t] = back.transform(x);
        }
      start.poses[reference] = pose;
      for(size_t v = 0; v < problem.views; v++) {
        if(v == reference || (only != nullptr && std::find(only->begin(), only->end(), v) == only->end()))
          continue;
        std::vector<Point<double, 2>> seen;
        std::vector<Point<double, 3>> points;
        for(size_t s : problem.byView[v])
          if(problem.usable[s] && start.points[problem.seen[s].track]) {
            seen.push_back(problem.seen[s].seen);
            points.push_back(*start.points[problem.seen[s].track]);
          }
        if(seen.size() < 6)
          continue;
        PoseFromPointsOptions options;
        // The changed points fit only roughly: a wide threshold.
        options.sigma = 5.0 * problem.sigma * problem.focal;
        options.findAlternative = false;
        const PoseFromPoints found = poseFromPoints(std::span<const Point<double, 2>>(seen), problem.focal, std::span<const Point<double, 3>>(points), options, rng);
        if(found.ok())
          start.poses[v] = found.pose;
      }
      return start;
    }

    //! How many views are posed and tracks placed.
    size_t placed(const Model &model)
    {
      size_t count = 0;
      for(const auto &p : model.poses)
        count += p ? 1u : 0u;
      for(const auto &p : model.points)
        count += p ? 1u : 0u;
      return count;
    }

    //! Refine, choose the agreeing sightings again (over all, so ones left out before can come back), refine.
    void refineAndChoose(const Problem &problem, Model &model, std::vector<bool> use)
    {
      for(int round = 0; round < 2; round++) {
        pruneTracks(problem, model, use);
        if(!bundleAdjust(problem, model, use))
          return;
        use = agreeing(problem, model);
      }
    }

    //! Pose the views without a pose from the points, and place the tracks without a point from the posed views.
    void extend(const Problem &problem, Model &model, std::mt19937_64 &rng)
    {
      for(size_t v = 0; v < problem.views; v++) {
        if(model.poses[v])
          continue;
        std::vector<Point<double, 2>> seen;
        std::vector<Point<double, 3>> points;
        for(size_t s : problem.byView[v]) {
          if(!problem.usable[s] || !model.points[problem.seen[s].track])
            continue;
          seen.push_back(problem.seen[s].seen);
          points.push_back(*model.points[problem.seen[s].track]);
        }
        if(seen.size() < 6)
          continue;
        PoseFromPointsOptions options;
        options.sigma = problem.sigma * problem.focal;
        options.findAlternative = false;
        const PoseFromPoints found = poseFromPoints(std::span<const Point<double, 2>>(seen), problem.focal, std::span<const Point<double, 3>>(points), options, rng);
        if(found.ok())
          model.poses[v] = found.pose;
      }
      for(size_t t = 0; t < problem.tracks; t++) {
        if(model.points[t])
          continue;
        // Triangulate from the posed views; leave out the worst sighting while one is beyond the threshold.
        std::vector<size_t> sightings;
        for(size_t s : problem.byTrack[t])
          if(problem.usable[s] && model.poses[problem.seen[s].view])
            sightings.push_back(s);
        while(sightings.size() >= 2) {
          std::vector<Isometry3<double>> poses;
          std::vector<Vector<double, 3>> rays;
          for(size_t s : sightings) {
            poses.push_back(*model.poses[problem.seen[s].view]);
            rays.emplace_back(problem.seen[s].seen[0], problem.seen[s].seen[1], 1.0);
          }
          const auto point = triangulate(std::span<const Isometry3<double>>(poses), std::span<const Vector<double, 3>>(rays));
          if(!point)
            break;
          model.points[t] = point->point;
          size_t worst = 0;
          double worstError = -1;
          for(size_t k = 0; k < sightings.size(); k++) {
            const double e = error2(problem, model, sightings[k]);
            if(e > worstError) {
              worstError = e;
              worst = k;
            }
          }
          if(worstError < problem.threshold2)
            break;
          model.points[t].reset();
          sightings.erase(sightings.begin() + std::ptrdiff_t(worst));
        }
      }
    }

    //! A core: views and the tracks seen in all of them.
    struct Core {
      std::vector<size_t> views;
      std::vector<size_t> tracks;
      double score = 0;
    };

    //! Candidate cores. From each view, views are added one at a time, each time the one that keeps most tracks
    //! seen in all; each set on the way with at least minCoreViews views and minCoreTracks tracks is scored by
    //! sqrt(views) x tracks, and the best of each start kept. The best 'count' distinct cores, best first.
    std::vector<Core> chooseCores(const Problem &problem, const std::vector<bool> &trackOk, const ManyViewOptions &options, size_t count)
    {
      std::vector<std::vector<bool>> seenIn(problem.tracks, std::vector<bool>(problem.views, false));
      for(size_t s = 0; s < problem.seen.size(); s++)
        if(problem.usable[s])
          seenIn[problem.seen[s].track][problem.seen[s].view] = true;
      std::vector<Core> found;
      for(size_t start = 0; start < problem.views; start++) {
        if(problem.byView[start].empty())
          continue;
        std::vector<size_t> views {start};
        std::vector<size_t> tracks;
        for(size_t t = 0; t < problem.tracks; t++)
          if(trackOk[t] && seenIn[t][start])
            tracks.push_back(t);
        Core best;
        while(tracks.size() >= options.minCoreTracks) {
          if(views.size() >= options.minCoreViews) {
            const double score = std::sqrt(double(views.size())) * double(tracks.size());
            if(score > best.score)
              best = {views, tracks, score};
          }
          size_t add = problem.views;
          size_t keep = 0;
          for(size_t v = 0; v < problem.views; v++) {
            if(std::find(views.begin(), views.end(), v) != views.end())
              continue;
            size_t kept = 0;
            for(size_t t : tracks)
              kept += seenIn[t][v] ? 1u : 0u;
            if(kept > keep) {
              keep = kept;
              add = v;
            }
          }
          if(add == problem.views)
            break;
          views.push_back(add);
          std::vector<size_t> still;
          for(size_t t : tracks)
            if(seenIn[t][add])
              still.push_back(t);
          tracks = std::move(still);
        }
        if(best.score > 0) {
          std::sort(best.views.begin(), best.views.end());
          bool known = false;
          for(const Core &c : found)
            known = known || c.views == best.views;
          if(!known)
            found.push_back(std::move(best));
        }
      }
      std::stable_sort(found.begin(), found.end(), [](const Core &a, const Core &b) { return a.score > b.score; });
      if(found.size() > count)
        found.resize(count);
      return found;
    }

    //! The core's affine model by RANSAC with a least median score: the tracks that agree with it.
    std::vector<size_t> affineInliers(const Problem &problem, const std::vector<size_t> &views, const std::vector<size_t> &tracks, const ManyViewOptions &options,
                                      std::mt19937_64 &rng)
    {
      const auto rows = Eigen::Index(2 * views.size());
      const auto n = tracks.size();
      // W: two rows (x, y) for each view, a column for each track.
      Eigen::MatrixXd W(rows, Eigen::Index(n));
      std::vector<size_t> viewRow(problem.views, 0);
      for(size_t k = 0; k < views.size(); k++)
        viewRow[views[k]] = k;
      for(size_t c = 0; c < n; c++)
        for(size_t s : problem.byTrack[tracks[c]]) {
          if(!problem.usable[s])
            continue;
          const TrackPoint &tp = problem.seen[s];
          if(std::find(views.begin(), views.end(), tp.view) == views.end())
            continue;
          W(Eigen::Index(2 * viewRow[tp.view]), Eigen::Index(c)) = tp.seen[0];
          W(Eigen::Index(2 * viewRow[tp.view] + 1), Eigen::Index(c)) = tp.seen[1];
        }
      const double dof = double(rows - 4);
      std::vector<double> residual(n);
      std::vector<double> sorted(n);
      double bestMedian = std::numeric_limits<double>::infinity();
      std::vector<double> bestResidual;
      std::array<size_t, 4> pick {};
      for(size_t sample = 0; sample < options.samples; sample++) {
        for(size_t k = 0; k < 4; k++) {
          bool repeat = true;
          while(repeat) {
            pick[k] = (rng() - std::mt19937_64::min()) % n;
            repeat = false;
            for(size_t j = 0; j < k; j++)
              repeat = repeat || pick[j] == pick[k];
          }
        }
        Eigen::MatrixXd A(rows, 4);
        for(size_t k = 0; k < 4; k++)
          A.col(Eigen::Index(k)) = W.col(Eigen::Index(pick[k]));
        const Eigen::HouseholderQR<Eigen::MatrixXd> qr(A);
        const Eigen::MatrixXd R = qr.matrixQR().topRows(4).triangularView<Eigen::Upper>();
        const double largest = R.diagonal().cwiseAbs().maxCoeff();
        if(!(R.diagonal().cwiseAbs().minCoeff() > 1e-9 * largest))
          continue;
        const Eigen::MatrixXd Q = qr.householderQ() * Eigen::MatrixXd::Identity(rows, 4);
        for(size_t c = 0; c < n; c++) {
          const Eigen::VectorXd w = W.col(Eigen::Index(c));
          residual[c] = (w - Q * (Q.transpose() * w)).squaredNorm();
        }
        sorted = residual;
        std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(n / 2), sorted.end());
        if(sorted[n / 2] < bestMedian) {
          bestMedian = sorted[n / 2];
          bestResidual = residual;
        }
      }
      std::vector<size_t> inliers;
      if(bestResidual.empty())
        return inliers;
      // The spread from the median (at least the noise), and the 99.9% point of chi-square at it.
      const double variance = std::max(bestMedian / chiSquareQuantile(dof, 0.0), problem.sigma * problem.sigma);
      const double limit = variance * chiSquareQuantile(dof, 3.09);
      for(size_t c = 0; c < n; c++)
        if(bestResidual[c] <= limit)
          inliers.push_back(tracks[c]);
      return inliers;
    }

    //! The affine factorisation of the core, made metric for scaled orthographic cameras: the model and its
    //! depth-reversed twin.
    std::optional<std::array<Model, 2>> factorise(const Problem &problem, const std::vector<size_t> &views, const std::vector<size_t> &tracks)
    {
      const auto m = Eigen::Index(views.size());
      const auto n = Eigen::Index(tracks.size());
      Eigen::MatrixXd W(2 * m, n);
      std::vector<size_t> viewRow(problem.views, 0);
      for(size_t k = 0; k < views.size(); k++)
        viewRow[views[k]] = k;
      for(Eigen::Index c = 0; c < n; c++)
        for(size_t s : problem.byTrack[tracks[size_t(c)]]) {
          const TrackPoint &tp = problem.seen[s];
          if(!problem.usable[s] || std::find(views.begin(), views.end(), tp.view) == views.end())
            continue;
          W(Eigen::Index(2 * viewRow[tp.view]), c) = tp.seen[0];
          W(Eigen::Index(2 * viewRow[tp.view] + 1), c) = tp.seen[1];
        }
      const Eigen::VectorXd centre = W.rowwise().mean();
      W.colwise() -= centre;
      const Eigen::JacobiSVD<Eigen::MatrixXd> svd(W, Eigen::ComputeThinU | Eigen::ComputeThinV);
      const Eigen::Vector3d root = svd.singularValues().head<3>().cwiseSqrt();
      if(!(root[2] > 0))
        return std::nullopt;
      const Eigen::MatrixXd M = svd.matrixU().leftCols<3>() * root.asDiagonal();
      const Eigen::MatrixXd S = root.asDiagonal() * svd.matrixV().leftCols<3>().transpose();
      // The metric upgrade: Q = H H^T with each view's rows of M H of equal length and at right angles, and the
      // first view's of length 1.
      auto g = [](const Eigen::RowVector3d &a, const Eigen::RowVector3d &b) {
        Eigen::Matrix<double, 1, 6> row;
        row << a[0] * b[0], a[0] * b[1] + a[1] * b[0], a[0] * b[2] + a[2] * b[0], a[1] * b[1], a[1] * b[2] + a[2] * b[1], a[2] * b[2];
        return row;
      };
      Eigen::MatrixXd G(2 * m + 1, 6);
      Eigen::VectorXd rhs = Eigen::VectorXd::Zero(2 * m + 1);
      for(Eigen::Index k = 0; k < m; k++) {
        const Eigen::RowVector3d I = M.row(2 * k);
        const Eigen::RowVector3d J = M.row(2 * k + 1);
        G.row(2 * k) = g(I, I) - g(J, J);
        G.row(2 * k + 1) = g(I, J);
      }
      G.row(2 * m) = g(M.row(0), M.row(0)) + g(M.row(1), M.row(1));
      rhs[2 * m] = 2.0;
      const Eigen::Matrix<double, 6, 1> q = G.colPivHouseholderQr().solve(rhs);
      Eigen::Matrix3d Qm;
      Qm << q[0], q[1], q[2], q[1], q[3], q[4], q[2], q[4], q[5];
      const Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> eig(Qm);
      Eigen::Vector3d lambda = eig.eigenvalues();
      if(!(lambda[2] > 0))
        return std::nullopt;
      lambda = lambda.cwiseMax(1e-3 * lambda[2]);
      const Eigen::Matrix3d H = eig.eigenvectors() * lambda.cwiseSqrt().asDiagonal();
      const Eigen::MatrixXd MH = M * H;
      const Eigen::MatrixXd X = H.inverse() * S;

      std::array<Model, 2> twins;
      const Eigen::Matrix3d flip = Eigen::Vector3d(1, 1, -1).asDiagonal();
      for(size_t twin = 0; twin < 2; twin++) {
        Model &model = twins[twin];
        model.poses.assign(problem.views, std::nullopt);
        model.points.assign(problem.tracks, std::nullopt);
        for(Eigen::Index k = 0; k < m; k++) {
          const Eigen::Vector3d i = MH.row(2 * k).transpose();
          const Eigen::Vector3d j = MH.row(2 * k + 1).transpose();
          const double scale = 0.5 * (i.norm() + j.norm());
          if(!(scale > 0))
            return std::nullopt;
          Eigen::Matrix3d a;
          a.row(0) = i.transpose();
          a.row(1) = j.transpose();
          a.row(2) = i.cross(j).transpose() / std::sqrt(i.norm() * j.norm());
          const Eigen::JacobiSVD<Eigen::Matrix3d> rot(a, Eigen::ComputeFullU | Eigen::ComputeFullV);
          Eigen::Matrix3d D = Eigen::Matrix3d::Identity();
          D(2, 2) = (rot.matrixU() * rot.matrixV().transpose()).determinant() < 0 ? -1.0 : 1.0;
          Eigen::Matrix3d R = rot.matrixU() * D * rot.matrixV().transpose();
          if(twin == 1)
            R = flip * R * flip;
          const double depth = 1.0 / scale;
          const Vector<double, 3> t(centre[2 * k] * depth, centre[2 * k + 1] * depth, depth);
          Quaternion<double> turn = Quaternion<double>::fromMatrix(R);
          turn.normalise();
          model.poses[views[size_t(k)]] = Isometry3<double>(turn, t);
        }
        for(Eigen::Index c = 0; c < n; c++) {
          Vector<double, 3> point = X.col(c);
          if(twin == 1)
            point[2] = -point[2];
          model.points[tracks[size_t(c)]] = point;
        }
      }
      return twins;
    }
  }// namespace

  namespace detail
  {
    static ManyViewStart startManyViewsBySightings(std::span<const TrackPoint> normalised, double focal, const ManyViewOptions &options, uint64_t seed)
    {
      ManyViewStart result;
      result.inliers.assign(normalised.size(), false);
      std::mt19937_64 rng(seed);
      Problem problem;
      problem.seen = normalised;
      problem.focal = focal;
      problem.sigma = options.sigma / focal;
      const double thresholdPixels = options.inlierThreshold > 0 ? options.inlierThreshold : std::sqrt(5.991) * options.sigma;
      problem.threshold2 = (thresholdPixels / focal) * (thresholdPixels / focal);
      problem.iterations = options.iterations;
      for(const TrackPoint &tp : normalised) {
        problem.views = std::max(problem.views, tp.view + 1);
        problem.tracks = std::max(problem.tracks, tp.track + 1);
      }
      result.poses.assign(problem.views, std::nullopt);
      result.twinPoses.assign(problem.views, std::nullopt);
      result.points.assign(problem.tracks, std::nullopt);
      problem.byTrack.assign(problem.tracks, {});
      problem.byView.assign(problem.views, {});
      problem.usable.assign(normalised.size(), false);
      {
        // A track seen twice in a view: the second sighting is left out.
        std::vector<std::vector<size_t>> viewsOf(problem.tracks);
        for(size_t s = 0; s < normalised.size(); s++) {
          const TrackPoint &tp = normalised[s];
          if(!tp.seen.allFinite())
            continue;
          auto &list = viewsOf[tp.track];
          if(std::find(list.begin(), list.end(), tp.view) != list.end())
            continue;
          list.push_back(tp.view);
          problem.usable[s] = true;
          problem.byTrack[tp.track].push_back(s);
          problem.byView[tp.view].push_back(s);
        }
      }
      std::vector<bool> trackOk(problem.tracks, false);
      for(size_t t = 0; t < problem.tracks; t++)
        trackOk[t] = problem.byTrack[t].size() >= options.minTrackViews;

      const std::vector<Core> cores = chooseCores(problem, trackOk, options, options.starts);
      if(cores.empty())
        return result;
      result.coreViews = cores.front().views.size();
      result.coreTracks = cores.front().tracks.size();
      result.status = ManyViewStatus::NoModel;

      // Refine a start, extend it outwards while more can be placed (choosing again over every sighting brings back
      // tracks left out before), and score it.
      std::vector<std::pair<double, Model>> solutions;
      auto settle = [&](Model &model, const std::vector<bool> &use) {
        refineAndChoose(problem, model, use);
        for(int round = 0; round < 8; round++) {
          const size_t before = placed(model);
          extend(problem, model, rng);
          refineAndChoose(problem, model, agreeing(problem, model));
          if(placed(model) <= before)
            break;
        }
        solutions.emplace_back(robustScore(problem, model), std::move(model));
      };
      // Each core gives two starts, the twins.
      for(const Core &core : cores) {
        const std::vector<size_t> inlierTracks = affineInliers(problem, core.views, core.tracks, options, rng);
        if(inlierTracks.size() < std::max<size_t>(options.minCoreTracks / 2, 6))
          continue;
        auto twins = factorise(problem, core.views, inlierTracks);
        if(!twins)
          continue;
        for(Model &model : *twins) {
          // The core first: its sightings of the tracks that agreed with the affine model.
          std::vector<bool> use(normalised.size(), false);
          for(size_t t : inlierTracks)
            for(size_t s : problem.byTrack[t])
              use[s] = problem.usable[s] && model.poses[normalised[s].view].has_value();
          if(options.coreRelief) {
            // The refined core with its depths scaled, each posed on the core's views only and continued.
            Model refined = model;
            refineAndChoose(problem, refined, use);
            const size_t reference = core.views[core.views.size() / 2];
            for(double k : options.reliefScales)
              if(auto start = reliefStart(problem, refined, reference, k, rng, &core.views)) {
                std::vector<bool> startUse(normalised.size(), false);
                for(size_t s = 0; s < normalised.size(); s++)
                  startUse[s] = problem.usable[s] && start->poses[normalised[s].view] && start->points[normalised[s].track];
                settle(*start, startUse);
              }
          }
          settle(model, use);
        }
      }
      if(solutions.empty())
        return result;
      // Then the bas-relief family about the best so far: its depths along a few views' lines of sight scaled and
      // reversed, each refined in turn.
      {
        const auto bestAt = size_t(std::min_element(solutions.begin(), solutions.end(), [](const auto &a, const auto &b) { return a.first < b.first; }) - solutions.begin());
        const Model best = solutions[bestAt].second;
        std::vector<size_t> posed;
        for(size_t v = 0; v < problem.views; v++)
          if(best.poses[v])
            posed.push_back(v);
        std::vector<size_t> references;
        if(!posed.empty()) {
          references.push_back(posed.front());
          references.push_back(posed[posed.size() / 2]);
          references.push_back(posed.back());
          references.erase(std::unique(references.begin(), references.end()), references.end());
        }
        for(size_t reference : references)
          for(double k : options.reliefScales)
            if(auto start = reliefStart(problem, best, reference, k, rng)) {
              std::vector<bool> use(normalised.size(), false);
              for(size_t s = 0; s < normalised.size(); s++)
                use[s] = problem.usable[s] && start->poses[normalised[s].view] && start->points[normalised[s].track];
              settle(*start, use);
            }
      }
      // Best first; the same score keeps the order found (the best core's first twin's relief starts first).
      std::stable_sort(solutions.begin(), solutions.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
      const Model &answer = solutions.front().second;
      // The twin: the best solution that differs from the answer (a view turned by more than options.twinAngle
      // relative to the first view both pose; nearer ones are the same minimum's shallow valley). If every start
      // ended at the answer, it is the answer itself.
      auto differs = [&](const Model &a, const Model &b) {
        std::optional<Matrix<double, 3, 3>> baseA, baseB;
        for(size_t v = 0; v < problem.views; v++) {
          if(!a.poses[v] || !b.poses[v])
            continue;
          const Matrix<double, 3, 3> Ra = a.poses[v]->rotation().toMatrix();
          const Matrix<double, 3, 3> Rb = b.poses[v]->rotation().toMatrix();
          if(!baseA) {
            baseA = Ra;
            baseB = Rb;
            continue;
          }
          const Matrix<double, 3, 3> relative = (Ra * baseA->transpose()).transpose() * (Rb * baseB->transpose());
          if(std::acos(std::clamp((relative.trace() - 1.0) / 2.0, -1.0, 1.0)) > options.twinAngle * std::numbers::pi / 180.0)
            return true;
        }
        return false;
      };
      size_t twinAt = 0;
      for(size_t k = 1; k < solutions.size() && twinAt == 0; k++)
        if(differs(answer, solutions[k].second))
          twinAt = k;
      const Model &other = solutions[twinAt].second;
      const double bestScore = solutions.front().first;
      const double twinScore = solutions[twinAt].first;
      result.status = ManyViewStatus::Ok;
      result.score = bestScore * focal * focal;
      result.twinScore = twinScore * focal * focal;
      // No different solution found counts as told apart: the reversed start came back to the answer.
      result.toldApart = twinAt == 0 || (twinScore - bestScore) / (problem.sigma * problem.sigma) > options.twinMargin;
      result.inliers = agreeing(problem, answer);
      double sum = 0;
      size_t count = 0;
      for(size_t s = 0; s < normalised.size(); s++)
        if(result.inliers[s]) {
          sum += error2(problem, answer, s);
          count++;
        }
      result.rmsError = count > 0 ? std::sqrt(sum / double(count)) * focal : 0.0;

      // The world: the first posed view's frame, scaled to put the points' centre at a distance of 1.
      auto express = [&](const Model &model, std::vector<std::optional<Isometry3<double>>> &poses, std::vector<std::optional<Point<double, 3>>> *points) {
        size_t first = problem.views;
        for(size_t v = 0; v < problem.views && first == problem.views; v++)
          if(model.poses[v])
            first = v;
        if(first == problem.views)
          return;
        const Isometry3<double> base = *model.poses[first];
        Vector<double, 3> centre = Vector<double, 3>::Zero();
        size_t placed = 0;
        for(const auto &p : model.points)
          if(p) {
            centre += base.transform(*p);
            placed++;
          }
        const double k = placed > 0 && centre.norm() > 0 ? double(placed) / centre.norm() : 1.0;
        const Isometry3<double> baseInverse = base.inverse();
        for(size_t v = 0; v < problem.views; v++)
          if(model.poses[v]) {
            const Isometry3<double> relative = *model.poses[v] * baseInverse;
            poses[v] = Isometry3<double>(relative.rotation(), relative.translation() * k);
          }
        if(points != nullptr)
          for(size_t t = 0; t < problem.tracks; t++)
            if(model.points[t])
              (*points)[t] = Point<double, 3>(base.transform(*model.points[t]) * k);
      };
      express(answer, result.poses, &result.points);
      express(other, result.twinPoses, nullptr);
      return result;
    }

    void checkCounts(std::span<const TrackPoint> seen, const ManyViewOptions &options)
    {
      for(const TrackPoint &tp : seen) {
        if(options.views != 0 && tp.view >= options.views)
          throw std::invalid_argument(fmt::format("startManyViews: a sighting in view {}, with ManyViewOptions::views {}", tp.view, options.views));
        if(options.tracks != 0 && tp.track >= options.tracks)
          throw std::invalid_argument(fmt::format("startManyViews: a sighting of track {}, with ManyViewOptions::tracks {}", tp.track, options.tracks));
      }
    }

    ManyViewStart startManyViews(std::span<const TrackPoint> normalised, double focal, const ManyViewOptions &options, uint64_t seed)
    {
      checkCounts(normalised, options);
      ManyViewStart result = startManyViewsBySightings(normalised, focal, options, seed);
      // Sized by the caller's counts where given: views and tracks past every sighting have empty entries.
      if(options.views != 0) {
        result.poses.resize(options.views);
        result.twinPoses.resize(options.views);
      }
      if(options.tracks != 0)
        result.points.resize(options.tracks);
      return result;
    }
  }// namespace detail

}// namespace Ravl2
