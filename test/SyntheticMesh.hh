//! @file
//! @brief A synthetic surface refinement problem with the structure of EnkiVision's mesh terms: a scalar offset
//! for each vertex of a mesh, a pose and a photometric gain and offset for each view, and one depth bias.
//! For tests and benchmarks of SparseLM. Everything follows from the seed.

#pragma once

#include <array>
#include <cmath>
#include <random>
#include <vector>
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/LeastSquares/Residuals.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace Ravl2::Test
{
  struct MeshTerm {
    uint32_t view = 0;
    std::array<uint32_t, 3> vertex {};
    Vector<double, 3> weights;//!< Barycentric.
    double depth = 0;//!< Measured.
    Vector<double, 2> position;//!< Measured: where the point is across the view.
    double photo = 0;//!< Measured: the texture there, through the view's gain and offset.
  };

  struct MeshState {
    std::vector<double> heights;//!< Offset of each vertex along the normal.
    std::vector<Isometry3<double>> poses;//!< World to camera, a view each.
    std::vector<Vector<double, 2>> gains;//!< Photometric gain and offset, a view each.
    double depthBias = 0;
  };

  struct MeshProblem {
    size_t width = 0;//!< Vertices are a width x width grid.
    std::vector<Vector<double, 3>> rest;//!< Vertex positions with no offset; the normal is +z.
    std::vector<double> laplacian;//!< Of the true heights, so that the smoothness term is exact at the truth.
    std::vector<MeshTerm> terms;//!< Ordered by view.
    MeshState truth;
    MeshState state;//!< The starting guess.
  };

  struct MeshSettings {
    size_t width = 12;
    size_t views = 8;
    double noise = 0.0;//!< Of the depth and photometric measurements, in metres.
    unsigned seed = 1;
  };

  //! A smooth texture over the view, and its gradient.
  inline double meshTexture(const Vector<double, 3> &x, Vector<double, 2> *gradient = nullptr)
  {
    if(gradient != nullptr)
      *gradient = Vector<double, 2>(80.0 * std::cos(80.0 * x[0]), -60.0 * std::sin(60.0 * x[1]));
    return std::sin(80.0 * x[0]) + std::cos(60.0 * x[1]);
  }

  inline double meshUnit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  //! Two and three draws, taken one after the other: within one expression their order would differ between
  //! compilers, and the problem with it.
  inline Vector<double, 2> meshUnit2(std::mt19937 &rng)
  {
    const double a = meshUnit(rng);
    const double b = meshUnit(rng);
    return {a, b};
  }

  inline Vector<double, 3> meshUnit3(std::mt19937 &rng)
  {
    const double a = meshUnit(rng);
    const double b = meshUnit(rng);
    const double c = meshUnit(rng);
    return {a, b, c};
  }

  //! Each view sees the triangles on its side of a line through the middle, so each vertex is seen by about half
  //! the views; each triangle seen gives a depth, a position and a photometric measurement.
  inline MeshProblem makeMeshProblem(const MeshSettings &settings)
  {
    std::mt19937 rng(settings.seed);
    MeshProblem problem;
    const size_t W = settings.width;
    problem.width = W;
    const double spacing = 0.004;
    const double half = 0.5 * static_cast<double>(W - 1);
    for(size_t i = 0; i < W; i++) {
      for(size_t j = 0; j < W; j++) {
        problem.rest.emplace_back((static_cast<double>(i) - half) * spacing, (static_cast<double>(j) - half) * spacing, 0.0);
        problem.truth.heights.push_back(0.004 * std::sin(0.35 * static_cast<double>(i)) * std::cos(0.27 * static_cast<double>(j)));
      }
    }
    problem.laplacian.assign(W * W, 0.0);
    for(size_t i = 1; i + 1 < W; i++) {
      for(size_t j = 1; j + 1 < W; j++) {
        const auto &h = problem.truth.heights;
        const size_t v = i * W + j;
        problem.laplacian[v] = h[v] - 0.25 * (h[v - 1] + h[v + 1] + h[v - W] + h[v + W]);
      }
    }
    const double pi = 3.14159265358979323846;
    for(size_t p = 0; p < settings.views; p++) {
      const double turn = 2.0 * pi * static_cast<double>(p) / static_cast<double>(settings.views);
      const auto tilt = Quaternion<double>::fromRotationVector({0.5 * std::cos(turn), 0.5 * std::sin(turn), 0.3 * std::sin(2.0 * turn)});
      problem.truth.poses.emplace_back(tilt, Vector<double, 3>(0.0, 0.0, 0.5));
      const Vector<double, 2> gainDraw = meshUnit2(rng);
      problem.truth.gains.emplace_back(1.0 + 0.1 * gainDraw[0], 0.02 * gainDraw[1]);
    }
    problem.truth.depthBias = 0.003;

    const Vector<double, 3> normal {0.0, 0.0, 1.0};
    for(size_t p = 0; p < settings.views; p++) {
      const double turn = 2.0 * pi * static_cast<double>(p) / static_cast<double>(settings.views);
      const Isometry3<double> &T = problem.truth.poses[p];
      for(size_t i = 0; i + 1 < W; i++) {
        for(size_t j = 0; j + 1 < W; j++) {
          // On this view's side of the line? (With a margin, so that a little over half are seen.)
          const double side = (static_cast<double>(i) - half) * std::cos(turn) + (static_cast<double>(j) - half) * std::sin(turn);
          if(side < -0.1 * half)
            continue;
          for(int upper = 0; upper < 2; upper++) {
            MeshTerm term;
            term.view = static_cast<uint32_t>(p);
            const auto v00 = static_cast<uint32_t>(i * W + j);
            const auto w = static_cast<uint32_t>(W);
            term.vertex = upper == 0 ? std::array<uint32_t, 3> {v00, v00 + 1, v00 + w} : std::array<uint32_t, 3> {v00 + 1, v00 + w + 1, v00 + w};
            const double a = 0.2 + 0.3 * (0.5 * meshUnit(rng) + 0.5);
            const double b = 0.2 + 0.3 * (0.5 * meshUnit(rng) + 0.5);
            term.weights = Vector<double, 3>(a, b, 1.0 - a - b);
            Vector<double, 3> X = Vector<double, 3>::Zero();
            for(size_t k = 0; k < 3; k++)
              X += term.weights[static_cast<Eigen::Index>(k)] * (problem.rest[term.vertex[k]] + problem.truth.heights[term.vertex[k]] * normal);
            const Vector<double, 3> x = T.transform(X);
            term.depth = x[2] + problem.truth.depthBias + settings.noise * meshUnit(rng);
            const Vector<double, 2> &gain = problem.truth.gains[p];
            term.position = x.head<2>() + settings.noise * meshUnit2(rng);
            term.photo = gain[0] * meshTexture(x) + gain[1] + 10.0 * settings.noise * meshUnit(rng);
            problem.terms.push_back(term);
          }
        }
      }
    }

    problem.state.heights.assign(W * W, 0.0);
    problem.state.poses = problem.truth.poses;
    for(size_t p = 1; p < settings.views; p++) {
      const Vector<double, 3> w = meshUnit3(rng) * 0.01;
      const Vector<double, 3> t = meshUnit3(rng) * 0.002;
      problem.state.poses[p] = Isometry3<double>(Quaternion<double>::fromRotationVector(w) * problem.truth.poses[p].rotation(),
                                                 problem.truth.poses[p].translation() + t);
    }
    problem.state.gains.assign(settings.views, Vector<double, 2>(1.0, 0.0));
    problem.state.depthBias = 0.0;
    return problem;
  }

  //! @brief Register the problem's unknowns with a solver and solve it. The first pose is held.
  //! @param heights How the vertex offsets are treated: Eliminate::Sparse, or Eliminate::No to keep them in the
  //!        reduced system (for checking one against the other).
  //! @param covarianceOk If not null, computeCovariance() is called after the solve and its result put here.
  //! Term groups: 0 depth, 1 position, 2 photometric, 3 smoothness.
  //! Blocks are registered in the order: heights, poses, gains, then the depth bias last.
  inline SolveReport solveMesh(SparseLM &solver, MeshProblem &problem, Eliminate heights, const LMOptions &options, bool *covarianceOk = nullptr)
  {
    MeshState &state = problem.state;
    solver.clearBlocks();
    solver.setGroupCount(4);
    std::vector<SparseLM::Block> heightIds;
    std::vector<SparseLM::Block> poseIds;
    std::vector<SparseLM::Block> gainIds;
    for(auto &h : state.heights)
      heightIds.push_back(solver.addBlock(h, heights));
    for(auto &pose : state.poses)
      poseIds.push_back(solver.addBlock(pose));
    for(auto &gain : state.gains)
      gainIds.push_back(solver.addBlock(gain));
    const SparseLM::Block biasId = solver.addBlock(state.depthBias);
    solver.setFixed(poseIds[0], true);

    const Vector<double, 3> normal {0.0, 0.0, 1.0};
    const size_t W = problem.width;
    auto terms = [&](auto &acc) {
      const bool jac = acc.wantsJacobian();
      const Matrix<double, 1, 1> one = Matrix<double, 1, 1>::Identity();
      for(const MeshTerm &term : problem.terms) {
        const Isometry3<double> &T = state.poses[term.view];
        const Vector<double, 2> &gain = state.gains[term.view];
        Vector<double, 3> X = Vector<double, 3>::Zero();
        for(size_t k = 0; k < 3; k++)
          X += term.weights[static_cast<Eigen::Index>(k)] * (problem.rest[term.vertex[k]] + state.heights[term.vertex[k]] * normal);
        const Vector<double, 3> x = T.transform(X);
        Matrix<double, 3, 6> Jx = Matrix<double, 3, 6>::Zero();
        Vector<double, 3> n = Vector<double, 3>::Zero();
        if(jac) {
          Jx = transformedPointJacobian(x);
          n = T.rotation().rotate(normal);
        }
        // Depth of the surface point, with the sensor's bias.
        {
          const Matrix<double, 1, 6> Jpose = Jx.row(2);
          const Matrix<double, 1, 1> J0 {term.weights[0] * n[2]};
          const Matrix<double, 1, 1> J1 {term.weights[1] * n[2]};
          const Matrix<double, 1, 1> J2 {term.weights[2] * n[2]};
          acc.add(0, x[2] + state.depthBias - term.depth, 0.001, acc.block(poseIds[term.view], Jpose),
                  acc.block(heightIds[term.vertex[0]], J0), acc.block(heightIds[term.vertex[1]], J1),
                  acc.block(heightIds[term.vertex[2]], J2), acc.block(biasId, one));
        }
        // Where it is across the view.
        {
          const Vector<double, 2> r = x.template head<2>() - term.position;
          const Matrix<double, 2, 6> Jpose = Jx.template topRows<2>();
          const Vector<double, 2> across = n.template head<2>();
          const Matrix<double, 2, 1> J0 = term.weights[0] * across;
          const Matrix<double, 2, 1> J1 = term.weights[1] * across;
          const Matrix<double, 2, 1> J2 = term.weights[2] * across;
          acc.add(1, r, 0.001, acc.block(poseIds[term.view], Jpose), acc.block(heightIds[term.vertex[0]], J0),
                  acc.block(heightIds[term.vertex[1]], J1), acc.block(heightIds[term.vertex[2]], J2));
        }
        // The texture there, through the view's gain and offset.
        {
          Vector<double, 2> gradient;
          const double texture = meshTexture(x, &gradient);
          const Matrix<double, 1, 6> Jpose = gain[0] * (gradient.transpose() * Jx.template topRows<2>());
          const double along = gain[0] * gradient.dot(n.template head<2>());
          const Matrix<double, 1, 1> J0 {term.weights[0] * along};
          const Matrix<double, 1, 1> J1 {term.weights[1] * along};
          const Matrix<double, 1, 1> J2 {term.weights[2] * along};
          const Matrix<double, 1, 2> Jgain {texture, 1.0};
          acc.add(2, gain[0] * texture + gain[1] - term.photo, 0.01, acc.block(poseIds[term.view], Jpose),
                  acc.block(heightIds[term.vertex[0]], J0), acc.block(heightIds[term.vertex[1]], J1),
                  acc.block(heightIds[term.vertex[2]], J2), acc.block(gainIds[term.view], Jgain));
        }
      }
      // Smoothness: each vertex against the mean of its four neighbours.
      const Matrix<double, 1, 1> quarter {-0.25};
      for(size_t i = 1; i + 1 < W; i++) {
        for(size_t j = 1; j + 1 < W; j++) {
          const size_t v = i * W + j;
          const auto &h = state.heights;
          const double r = h[v] - 0.25 * (h[v - 1] + h[v + 1] + h[v - W] + h[v + W]) - problem.laplacian[v];
          acc.add(3, r, 0.002, acc.block(heightIds[v], one), acc.block(heightIds[v - 1], quarter), acc.block(heightIds[v + 1], quarter),
                  acc.block(heightIds[v - W], quarter), acc.block(heightIds[v + W], quarter));
        }
      }
    };
    const SolveReport report = solver.solve(options, terms);
    if(covarianceOk != nullptr)
      *covarianceOk = solver.computeCovariance(terms);
    return report;
  }

  //! The largest error of a state against the truth: heights, poses (radians plus metres), gains, bias.
  inline double meshError(const MeshProblem &problem)
  {
    const MeshState &a = problem.state;
    const MeshState &b = problem.truth;
    double worst = std::abs(a.depthBias - b.depthBias);
    for(size_t i = 0; i < a.heights.size(); i++)
      worst = std::max(worst, std::abs(a.heights[i] - b.heights[i]));
    for(size_t p = 0; p < a.poses.size(); p++) {
      worst = std::max(worst, (a.poses[p].rotation() * b.poses[p].rotation().inverse()).rotationVector().norm()
                                + (a.poses[p].translation() - b.poses[p].translation()).norm());
      worst = std::max(worst, (a.gains[p] - b.gains[p]).norm());
    }
    return worst;
  }

}// namespace Ravl2::Test
