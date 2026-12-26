#include "Ravl2/LeastSquares/RotationAveraging.hh"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <random>
// Eigen's sparse headers, with the warnings this build treats as errors off for them (as in SparseLM.hh).
#pragma GCC diagnostic push
#if !defined(__clang__)
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wduplicated-branches"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wnull-dereference"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#include <Eigen/SparseCholesky>
#include <Eigen/SparseCore>
#pragma GCC diagnostic pop
#include "Ravl2/Geometry/Quaternion.hh"

namespace Ravl2
{
  namespace
  {
    using Matrix3T = Matrix<double, 3, 3>;
    using Vector3T = Vector<double, 3>;

    //! The log map: the rotation vector of a rotation matrix.
    Vector3T logOf(const Matrix3T &rotation)
    {
      Quaternion<double> q = Quaternion<double>::fromMatrix(rotation);
      q.normalise();
      return q.rotationVector();
    }

    //! A rotation matrix made exactly orthonormal (through its quaternion).
    Matrix3T cleaned(const Matrix3T &rotation)
    {
      Quaternion<double> q = Quaternion<double>::fromMatrix(rotation);
      q.normalise();
      return q.toMatrix();
    }

    //! Union-find over views.
    struct Sets {
      std::vector<size_t> parent;
      explicit Sets(size_t n)
          : parent(n)
      {
        std::iota(parent.begin(), parent.end(), size_t(0));
      }
      size_t find(size_t v)
      {
        while(parent[v] != v) {
          parent[v] = parent[parent[v]];
          v = parent[v];
        }
        return v;
      }
      //! Join two sets; false if they were one already.
      bool join(size_t a, size_t b)
      {
        a = find(a);
        b = find(b);
        if(a == b)
          return false;
        if(b < a)
          std::swap(a, b);
        parent[b] = a;// the lower view stays the root
        return true;
      }
    };

    struct Pair {
      size_t a = 0;//!< First view, within the component.
      size_t b = 0;//!< Second view, within the component.
      Matrix3T turn;
      double weight = 1;
      size_t index = 0;//!< In the caller's list.
    };

    //! One component of the graph of pairs.
    class Component
    {
    public:
      Component(std::vector<Pair> pairs, size_t views)
          : mPairs(std::move(pairs)),
            mRotations(views, Matrix3T::Identity()),
            mErrors(mPairs.size(), 0.0)
      {}

      //! Rotations from spanning trees: the one of the best-supported pairs, then 'trees' - 1 drawn at random
      //! (each pair's chance of coming early growing with its weight). The tree the most pairs agree with, to
      //! within 'threshold' (radians), is kept.
      void start(size_t trees, double threshold, double triangleThreshold, uint64_t seed)
      {
        // Each pair's support: its weight, scaled up by the triangles it closes with other pairs.
        const std::vector<size_t> triangles = consistentTriangles(triangleThreshold);
        std::vector<double> support(mPairs.size());
        for(size_t p = 0; p < mPairs.size(); p++) {
          const double closes = 1.0 + static_cast<double>(triangles[p]);
          support[p] = mPairs[p].weight * closes * closes;
        }
        // The first tree: the pairs closing the most triangles, the best-supported among those closing as many.
        double heaviest = 0;
        for(const Pair &pair : mPairs)
          heaviest = std::max(heaviest, pair.weight);
        std::vector<double> keys(mPairs.size());
        for(size_t p = 0; p < mPairs.size(); p++)
          keys[p] = -(static_cast<double>(triangles[p]) + 0.5 * mPairs[p].weight / heaviest);
        std::mt19937_64 rng(seed);
        std::vector<Matrix3T> best = mRotations;
        size_t bestCount = 0;
        for(size_t t = 0; t < std::max<size_t>(trees, 1); t++) {
          if(t > 0) {
            // An exponential race: a pair's time is -log(U) / weight, so heavier pairs tend to come first.
            for(size_t p = 0; p < mPairs.size(); p++)
              keys[p] = -std::log(std::max(std::generate_canonical<double, 53>(rng), 1e-300)) / support[p];
          }
          tree(keys);
          size_t count = 0;
          const double limit = std::cos(threshold);// compare traces: cos(angle) = (trace - 1) / 2
          for(const Pair &pair : mPairs)
            count += ((pair.turn * mRotations[pair.a] * mRotations[pair.b].transpose()).trace() - 1.0) / 2.0 > limit ? 1u : 0u;
          if(t == 0 || count > bestCount) {
            bestCount = count;
            best = mRotations;
          }
        }
        mRotations = best;
      }

      //! For each pair, the triangles of pairs it is in whose turns compose to within 'threshold' (radians) of
      //! the identity. A wrong pair seldom closes one. (Several pairs between the same two views: each counts.)
      [[nodiscard]] std::vector<size_t> consistentTriangles(double threshold) const
      {
        // For each view, its neighbours (sorted) with the turn from it to each.
        struct Link {
          size_t other;
          size_t pair;
        };
        std::vector<std::vector<Link>> links(mRotations.size());
        for(size_t p = 0; p < mPairs.size(); p++) {
          links[mPairs[p].a].push_back({mPairs[p].b, p});
          links[mPairs[p].b].push_back({mPairs[p].a, p});
        }
        for(auto &list : links)
          std::stable_sort(list.begin(), list.end(), [](const Link &x, const Link &y) { return x.other < y.other; });
        // The turn from view 'from' along pair p.
        auto turnFrom = [this](size_t p, size_t from) -> Matrix3T {
          return mPairs[p].a == from ? mPairs[p].turn : Matrix3T(mPairs[p].turn.transpose());
        };
        std::vector<size_t> count(mPairs.size(), 0);
        const double limit = std::cos(threshold);// compare traces: cos(angle) = (trace - 1) / 2
        for(size_t p = 0; p < mPairs.size(); p++) {
          const size_t a = mPairs[p].a;
          const size_t b = mPairs[p].b;
          const Matrix3T ab = mPairs[p].turn;
          // Neighbours of both, by merging their sorted lists.
          const auto &la = links[a];
          const auto &lb = links[b];
          size_t i = 0;
          size_t j = 0;
          while(i < la.size() && j < lb.size()) {
            if(la[i].other < lb[j].other) {
              i++;
            } else if(lb[j].other < la[i].other) {
              j++;
            } else {
              const size_t c = la[i].other;
              if(c != a && c != b) {
                // a -> b -> c -> a.
                const Matrix3T loop = turnFrom(la[i].pair, c) * turnFrom(lb[j].pair, b) * ab;
                if((loop.trace() - 1.0) / 2.0 > limit)
                  count[p]++;
              }
              i++;
              j++;
            }
          }
        }
        return count;
      }

      //! Rotations from the spanning tree that takes pairs in the order of their keys (smallest first), from view 0.
      void tree(const std::vector<double> &keys)
      {
        std::vector<size_t> order(mPairs.size());
        std::iota(order.begin(), order.end(), size_t(0));
        std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return keys[x] < keys[y]; });
        Sets sets(mRotations.size());
        std::vector<std::vector<size_t>> tree(mRotations.size());
        for(const size_t p : order) {
          if(sets.join(mPairs[p].a, mPairs[p].b)) {
            tree[mPairs[p].a].push_back(p);
            tree[mPairs[p].b].push_back(p);
          }
        }
        std::vector<bool> placed(mRotations.size(), false);
        std::vector<size_t> queue {0};
        placed[0] = true;
        for(size_t at = 0; at < queue.size(); at++) {
          const size_t v = queue[at];
          for(const size_t p : tree[v]) {
            const Pair &pair = mPairs[p];
            const size_t other = pair.a == v ? pair.b : pair.a;
            if(placed[other])
              continue;
            mRotations[other] = pair.a == v ? cleaned(pair.turn * mRotations[v]) : cleaned(pair.turn.transpose() * mRotations[v]);
            placed[other] = true;
            queue.push_back(other);
          }
        }
      }

      //! Steps of iteratively reweighted least squares, the weight of a pair from its error by 'weightOf'.
      //! @return Steps taken.
      template <typename WeightT>
      size_t refine(const WeightT &weightOf, size_t most, double tolerance)
      {
        const auto unknowns = static_cast<Eigen::Index>(mRotations.size() - 1);// view 0 is held
        std::vector<Eigen::Triplet<double>> entries;
        Eigen::SparseMatrix<double> normal(unknowns, unknowns);
        Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver;
        bool analysed = false;
        Eigen::MatrixXd rhs(unknowns, 3);
        std::vector<Vector3T> residuals(mPairs.size());
        size_t steps = 0;
        while(steps < most) {
          entries.clear();
          rhs.setZero();
          for(size_t p = 0; p < mPairs.size(); p++) {
            const Pair &pair = mPairs[p];
            // The error as a turn of the second camera, then in the world frame: with R_v <- R_v exp(x_v), it
            // changes by x_a - x_b to first order.
            const Vector3T r = mRotations[pair.b].transpose() * logOf(pair.turn * mRotations[pair.a] * mRotations[pair.b].transpose());
            residuals[p] = r;
            const double w = pair.weight * weightOf(r.norm());
            const auto ia = static_cast<Eigen::Index>(pair.a) - 1;
            const auto ib = static_cast<Eigen::Index>(pair.b) - 1;
            if(ia >= 0) {
              entries.emplace_back(ia, ia, w);
              rhs.row(ia) -= w * r.transpose();
            }
            if(ib >= 0) {
              entries.emplace_back(ib, ib, w);
              rhs.row(ib) += w * r.transpose();
            }
            if(ia >= 0 && ib >= 0) {
              entries.emplace_back(ia, ib, -w);
              entries.emplace_back(ib, ia, -w);
            }
          }
          normal.setFromTriplets(entries.begin(), entries.end());
          if(!analysed) {
            solver.analyzePattern(normal);
            analysed = true;
          }
          solver.factorize(normal);
          if(solver.info() != Eigen::Success)
            break;
          const Eigen::MatrixXd step = solver.solve(rhs);
          if(!step.allFinite())
            break;
          steps++;
          double largest = 0;
          for(Eigen::Index k = 0; k < unknowns; k++) {
            const Vector3T x = step.row(k).transpose();
            largest = std::max(largest, x.norm());
            const auto v = static_cast<size_t>(k + 1);
            mRotations[v] = cleaned(mRotations[v] * Quaternion<double>::fromRotationVector(x).toMatrix());
          }
          if(largest < tolerance)
            break;
        }
        return steps;
      }

      //! For each view that fewer than half its pairs agree with, to within 'threshold' (radians): the rotations
      //! its pairs give it from their other views; if one agrees with more of its pairs, it takes that one.
      //! This repairs a view most of whose pairs are wrong: the right ones agree with each other, random wrong
      //! ones don't.
      //! @return How many views changed.
      size_t repairViews(double threshold)
      {
        std::vector<std::vector<size_t>> pairsOf(mRotations.size());
        for(size_t p = 0; p < mPairs.size(); p++) {
          pairsOf[mPairs[p].a].push_back(p);
          pairsOf[mPairs[p].b].push_back(p);
        }
        // The rotation of view v that pair p gives, from its other view.
        auto through = [this](size_t p, size_t v) -> Matrix3T {
          const Pair &pair = mPairs[p];
          return pair.b == v ? Matrix3T(pair.turn * mRotations[pair.a]) : Matrix3T(pair.turn.transpose() * mRotations[pair.b]);
        };
        const double limit = std::cos(threshold);
        auto agreeing = [&](size_t v, const Matrix3T &rotation) {
          size_t count = 0;
          for(const size_t p : pairsOf[v])
            count += ((through(p, v) * rotation.transpose()).trace() - 1.0) / 2.0 > limit ? 1u : 0u;
          return count;
        };
        size_t changed = 0;
        for(size_t v = 0; v < mRotations.size(); v++) {
          size_t best = agreeing(v, mRotations[v]);
          if(2 * best >= pairsOf[v].size())
            continue;
          std::optional<Matrix3T> better;
          for(const size_t p : pairsOf[v]) {
            const Matrix3T candidate = through(p, v);
            const size_t count = agreeing(v, candidate);
            if(count > best) {
              best = count;
              better = candidate;
            }
          }
          if(better) {
            mRotations[v] = cleaned(*better);
            changed++;
          }
        }
        return changed;
      }

      //! Turn every view so that view 0 has no turn.
      void holdFirst()
      {
        const Matrix3T back = mRotations[0].transpose();
        for(auto &rotation : mRotations)
          rotation = cleaned(rotation * back);
      }

      //! Each pair's error now (radians).
      const std::vector<double> &errors()
      {
        for(size_t p = 0; p < mPairs.size(); p++) {
          const Pair &pair = mPairs[p];
          mErrors[p] = logOf(pair.turn * mRotations[pair.a] * mRotations[pair.b].transpose()).norm();
        }
        return mErrors;
      }

      [[nodiscard]] const std::vector<Pair> &pairs() const
      {
        return mPairs;
      }
      [[nodiscard]] const std::vector<Matrix3T> &rotations() const
      {
        return mRotations;
      }

    private:
      std::vector<Pair> mPairs;
      std::vector<Matrix3T> mRotations;
      std::vector<double> mErrors;
    };

    //! Is this a rotation, to within 1e-3?
    bool isRotation(const Matrix3T &m)
    {
      return m.allFinite() && (m.transpose() * m - Matrix3T::Identity()).cwiseAbs().maxCoeff() < 1e-3 && m.determinant() > 0;
    }

    double median(std::vector<double> values)
    {
      if(values.empty())
        return 0;
      const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
      std::nth_element(values.begin(), middle, values.end());
      return *middle;
    }
  }// namespace

  RotationAveraging averageRotations(std::span<const RelativeTurn> pairs, size_t views, const RotationAveragingOptions &options)
  {
    RotationAveraging result;
    result.rotations.resize(views);
    result.errors.assign(pairs.size(), std::numeric_limits<double>::quiet_NaN());
    result.inliers.assign(pairs.size(), false);
    result.components.assign(views, std::numeric_limits<size_t>::max());

    // The pairs that can be used, and the components they make.
    Sets sets(views);
    std::vector<bool> usable(pairs.size(), false);
    std::vector<bool> paired(views, false);
    for(size_t p = 0; p < pairs.size(); p++) {
      const RelativeTurn &pair = pairs[p];
      if(pair.first >= views || pair.second >= views || pair.first == pair.second || !(pair.weight > 0) || !std::isfinite(pair.weight)
         || !isRotation(pair.turn))
        continue;
      usable[p] = true;
      paired[pair.first] = true;
      paired[pair.second] = true;
      sets.join(pair.first, pair.second);
    }
    // Components by size (most views first), then by first view.
    std::vector<std::vector<size_t>> members(views);
    for(size_t v = 0; v < views; v++)
      if(paired[v])
        members[sets.find(v)].push_back(v);
    std::vector<size_t> roots;
    for(size_t v = 0; v < views; v++)
      if(!members[v].empty())
        roots.push_back(v);
    std::stable_sort(roots.begin(), roots.end(), [&](size_t x, size_t y) { return members[x].size() > members[y].size(); });
    std::vector<size_t> local(views, 0);
    for(size_t c = 0; c < roots.size(); c++) {
      const std::vector<size_t> &list = members[roots[c]];
      for(size_t k = 0; k < list.size(); k++) {
        result.components[list[k]] = c;
        local[list[k]] = k;
      }
    }
    if(!roots.empty())
      result.largest = members[roots[0]].size();
    std::vector<std::vector<Pair>> byComponent(roots.size());
    for(size_t p = 0; p < pairs.size(); p++) {
      if(!usable[p])
        continue;
      const RelativeTurn &pair = pairs[p];
      byComponent[result.components[pair.first]].push_back({local[pair.first], local[pair.second], cleaned(pair.turn), pair.weight, p});
    }

    // Each component alone, the largest first: it sets the kernel's scale when that comes from the data.
    double sigma = options.sigma;
    for(size_t c = 0; c < roots.size(); c++) {
      Component component(std::move(byComponent[c]), members[roots[c]].size());
      component.start(options.startTrees, options.startThreshold, options.triangleThreshold, options.seed);
      // L1 on each pair's error, as weighted least squares with weights 1 / error.
      result.iterations += component.refine([](double error) { return 1.0 / std::max(error, 1e-6); }, options.l1Iterations, options.tolerance);
      if(!(sigma > 0)) {
        const std::vector<double> &errors = component.errors();
        sigma = std::max(1.5 * median(errors), 0.1 * std::numbers::pi / 180.0);
      }
      const double s2 = sigma * sigma;
      auto kernel = [s2](double error) {
        const double share = s2 / (s2 + error * error);
        return share * share;// Geman-McClure
      };
      result.iterations += component.refine(kernel, options.iterations, options.tolerance);
      // Views most of whose pairs are wrong, put right by their pairs that agree, then refined again.
      for(size_t round = 0; round < options.repairRounds; round++) {
        if(component.repairViews(3.0 * sigma) == 0)
          break;
        component.holdFirst();
        result.iterations += component.refine(kernel, options.iterations, options.tolerance);
      }
      const std::vector<double> &errors = component.errors();
      for(size_t p = 0; p < errors.size(); p++)
        result.errors[component.pairs()[p].index] = errors[p];
      const std::vector<size_t> &list = members[roots[c]];
      for(size_t k = 0; k < list.size(); k++)
        result.rotations[list[k]] = component.rotations()[k];
    }
    result.sigma = sigma;
    const double threshold = options.inlierThreshold > 0 ? options.inlierThreshold : 3.0 * sigma;
    for(size_t p = 0; p < pairs.size(); p++)
      result.inliers[p] = usable[p] && result.errors[p] < threshold;
    return result;
  }
}// namespace Ravl2
