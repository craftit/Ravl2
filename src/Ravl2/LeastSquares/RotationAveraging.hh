//! @file
//! @brief Rotation averaging: one turn for each view from relative turns between pairs of views, some wrong.
//!
//! For rooms and maps: pairs from two-view geometry (essential matrices, homographies), with wrong ones among
//! them. Each view gets the rotation that best agrees with the pairs, robustly: a start from a spanning tree of
//! the best-supported pairs or, if more pairs agree with one, a tree drawn at random (Govindu, "Robustness in
//! motion averaging", ACCV 2006), L1 on the turns' errors, then a redescending kernel (Geman-McClure), each by
//! iteratively reweighted least squares on the tangent space of the rotations (Chatterjee and Govindu,
//! "Robust Relative Rotation Averaging", TPAMI 2018; Hartley, Trumpf, Dai and Li, "Rotation Averaging",
//! IJCV 2013). Each pair's error is returned, so wrong pairs can be thrown out, and views no pair reaches are
//! said.
//!
//! Rotations are world to camera, as Isometry3's (x_cam = R x_world + t), and a pair (i, j) gives the turn
//! from view i's camera to view j's: R_j = R_ij R_i.
//! @code
//! std::vector<RelativeTurn> pairs;
//! pairs.push_back({i, j, R_j_from_i, double(matches)});
//! const RotationAveraging result = averageRotations(pairs, views);
//! for(size_t v = 0; v < views; v++)
//!   if(result.rotations[v]) use(*result.rotations[v]);   // in its component's frame
//! @endcode
//! A view in no pair, or in a component other than the largest, has its own frame: each component of the graph
//! of pairs is solved alone, with its first view (lowest index) as the identity. Bad pairs (indices out of
//! range, a view paired with itself, not finite) are left out, with a NaN error.
//!
//! The result is deterministic: trees are drawn from options.seed; the same bits on each run of a build. Not thread-safe to
//! share the input while it is changed; the function itself has no state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include "Ravl2/Types.hh"

namespace Ravl2
{
  //! A relative turn between two views: R_second = turn R_first (world to camera rotations).
  struct RelativeTurn {
    size_t first = 0;
    size_t second = 0;
    Matrix<double, 3, 3> turn = Matrix<double, 3, 3>::Identity();//!< Second's camera from first's.
    double weight = 1.0;//!< How well it is supported, such as its count of agreeing matches. Above zero.
  };

  struct RotationAveragingOptions {
    //! The scale of the redescending kernel, in radians: about the error of a right pair. Pairs well beyond
    //! it have little say. 0: from the data (1.5 times the median error of the L1 solution, at least 0.1
    //! degrees).
    double sigma = 0.0;
    //! A pair whose error is below this (radians) is an inlier. 0: 3 sigma.
    double inlierThreshold = 0.0;
    //! Spanning trees tried for the start: the best-supported one, then others drawn at random favouring
    //! heavier pairs. The one with the most pairs within startThreshold of it is kept.
    size_t startTrees = 100;
    double startThreshold = 0.17;//!< Radians (about 10 degrees): wide, as errors add up along a tree.
    //! A triangle of pairs whose turns compose to within this (radians, about 5 degrees) of no turn supports
    //! its pairs: the trees favour pairs that close many such triangles, as a wrong pair seldom closes one.
    //! 0: no triangles counted.
    double triangleThreshold = 0.087;
    uint64_t seed = 1;//!< For drawing the trees: the same seed, the same result.
    size_t l1Iterations = 20;//!< Most steps of the L1 stage: a start for the kernel stage, it need not converge.
    size_t iterations = 50;//!< Most steps of the kernel stage.
    //! Rounds of repairing views most of whose pairs are wrong: a view that fewer than half its pairs agree with,
    //! within 3 sigma, takes the rotation one of its pairs gives it that the most of them agree with, if that is
    //! more. Each round is followed by the kernel stage.
    size_t repairRounds = 3;
    double tolerance = 1e-9;//!< Stop a stage when no view turns by more than this (radians) in a step.
  };

  struct RotationAveraging {
    //! Each view's rotation (world to camera), in the frame of its component; empty for a view in no pair.
    std::vector<std::optional<Matrix<double, 3, 3>>> rotations;
    //! For each pair, in the order given: the angle of R_second R_first^T against its turn (radians). NaN for
    //! a pair left out.
    std::vector<double> errors;
    std::vector<bool> inliers;//!< For each pair: its error is below the inlier threshold.
    //! For each view, its component: 0 for the largest (most views; the lowest first view breaks a tie),
    //! 1 for the next, and so on. SIZE_MAX for a view in no pair.
    std::vector<size_t> components;
    size_t largest = 0;//!< Views in the largest component.
    double sigma = 0;//!< The kernel's scale used (radians).
    size_t iterations = 0;//!< Steps taken, both stages, over all components.
  };

  //! @brief A turn for each of 'views' views from relative turns between pairs of them.
  //! @param pairs The relative turns; several between the same two views are allowed.
  //! @param views The number of views; pairs refer to views 0 to views - 1.
  [[nodiscard]] RotationAveraging averageRotations(std::span<const RelativeTurn> pairs, size_t views,
                                                   const RotationAveragingOptions &options = {});
}// namespace Ravl2
