// This file is part of RAVL2, Recognition And Vision Library 2

//! @file
//! @brief Finding a calibration chart of squares from regions already found, and placing its corners to sub-pixel
//! accuracy from the squares' edges.
//! @details
//! A chart is described as data (ChartModel): squares, each with its four corners in chart units, whether it is
//! darker or lighter than its surround, and optionally its number of holes, which codes it. The caller passes the
//! regions it has already found (MSER, thresholding, ...) as outlines (ChartRegion), with their polarity and,
//! if known, hole counts, and the image's gradient (gaussianGradient(), at whatever level it already has).
//!
//! detectChart():
//! 1. Each region whose outline is close to a quadrilateral, and clear of the image's edge, becomes a candidate
//!    square, with four rough corners.
//! 2. Each candidate, matched to each chart square of the same kind in each of its four turns, gives a homography
//!    (chart to image). It's scored by how many chart squares it puts on candidates of their kind, with corners
//!    agreeing. The best few distinct matches are refitted to all the squares they explain and scored again.
//! 3. If another, different match explains as many squares, the chart's identity is ambiguous (a plain grid seen in
//!    part, or turned by half a turn): ChartMatch::ambiguous is set, and the corners are positions without
//!    trustworthy ids. Hole counts that make every neighbourhood different remove the ambiguity.
//! 4. Each matched square is refined on its own (refineSquares()): its edges are searched for along their normals
//!    (searchAlongNormal()), a line is fitted to each edge, and the corners are where the lines meet. No
//!    homography is assumed over the whole chart, so lens distortion doesn't bias the corners.
//!
//! Coordinates are (row, col), pixel centres at whole numbers, in the image's own coordinates (its range may start
//! anywhere). A region's outline may be its pixels' corners (toPolygon() or convexHull() of a Boundary): the half
//! pixel this adds round a region doesn't matter, as only the rough corners come from it.
//!
//! Only squares seen as regions are refined and reported, and only those that agree with the rest of the chart
//! seen through a lens: a square partly hidden is left out (ChartParams::consistency), and the rest still found.
//! Squares that touch (a chessboard) can merge into one region at a corner; where they're found separately (as on
//! the ChArUco board below) the black squares alone make a chart, and refineSquares() works on any squares given
//! rough corners.
//!
//! Measured (2026-12-22, GCC 13 Release), a 5 x 7 chart of squares 30 pixels across, rendered exactly (area of each
//! pixel covered) through a homography at turns of -23 to +17 degrees, half of them with barrel distortion of 4% at
//! 300 pixels, blurred 0.7 pixel; corners against the truth, 8 views each:
//!
//! | noise | gradient sigma | RMS error | worst | RMS error / predicted (ChartCorner::sigma) |
//! |---|---|---|---|---|
//! | 2 | 1   | 0.030 px | 0.10 px | 1.15 |
//! | 2 | 1.5 | 0.023 px | 0.07 px | 1.24 |
//! | 2 | 2   | 0.022 px | 0.06 px | 1.34 |
//! | 5 | 1   | 0.054 px | 0.15 px | 1.06 |
//! | 5 | 1.5 | 0.047 px | 0.12 px | 1.14 |
//! | 5 | 2   | 0.046 px | 0.12 px | 1.24 |
//!
//! Sigma 1 suits small squares; larger is a little more accurate where the squares' edges are a few sigma apart.
//! The predicted sigma is low by up to a third on these views, more at larger sigma.
//!
//! 99% of the corners were found. Detection, refinement and checks included (gradient and regions not), takes about
//! 10 ms for a chart of 35 squares and 114 regions (74 from the chart, 40 others), and 40 ms for a chart of 108
//! squares at 1080p (159 regions). Matching tries every region as every square of its kind in each turn, so its work
//! grows with regions times squares; coded squares (hole counts) cut it, as a wrong match soon puts squares where
//! others of another kind are.
//!
//! On real video (2026-12-22): a phone's 1280 x 720 H.264 frames of a printed 7 x 5 ChArUco board, squares about 50
//! pixels, handheld with some motion blur, the 18 black squares as the chart. All 18 were matched in each of 9
//! frames, the half turn reported as ambiguous (the board's black squares look the same turned, with no markers
//! read); 14-18 kept after the lens check, the rest one column of the board (likely not flat on its box). The
//! squares came out 0.003-0.009 square thinner than the model each side (0.15-0.45 pixel), varying from frame to
//! frame, more along one axis than the other: blur in gamma-encoded video thins dark squares along the motion.
//! The lens model, inset included, fitted to 0.2-0.38 pixel RMS. Where two black squares meet, the mean of their
//! two corners was 0.13-0.21 pixel RMS from OpenCV 4.6's ChArUco corners, after taking 0.5 pixel off each of
//! OpenCV's coordinates: its corners turn out half a pixel larger than a half turn of the image gives, in both.
//!
//! Deterministic, no threads. Thread-safe: no shared state.

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include "Ravl2/Image/EdgeDetector.hh"

namespace Ravl2
{
  //! @brief One square of a chart.
  struct ChartSquare {
    //! Corners in chart units (row, col), in order round the square. Any start and either way round, but the same
    //! way round for every square of a chart.
    std::array<Point<float, 2>, 4> corners {Point<float, 2>::Zero(), Point<float, 2>::Zero(), Point<float, 2>::Zero(),
                                            Point<float, 2>::Zero()};
    bool dark = true;//!< Darker than its surround
    int holes = 0;   //!< Holes in it (lighter patches for a dark square)
  };

  //! @brief A chart: its squares. A corner's id is square * 4 + its index in ChartSquare::corners.
  struct ChartModel {
    std::vector<ChartSquare> squares;

    //! @brief A grid of dark squares, 'size' across, 'pitch' apart (pitch > size), square (r, c) at index
    //! r * cols + c, its corners from (r * pitch, c * pitch) clockwise in the image (top left, top right, bottom
    //! right, bottom left).
    [[nodiscard]] static ChartModel grid(int rows, int cols, float size, float pitch);
  };

  //! @brief A region found in the image, as a candidate square.
  struct ChartRegion {
    std::vector<Point<float, 2>> outline;//!< Its outer boundary (row, col), in order
    bool dark = true;                    //!< Darker than its surround (an MSER of the image, not of its negative)
    int holes = -1;                      //!< Holes in it, or -1 if not known (then it matches squares with any)
  };

  //! @brief Settings of detectChart() and refineSquares().
  struct ChartParams {
    float minSide = 8;           //!< Smallest side of a candidate square (pixels)
    float quadFit = 0.85f;       //!< Least ratio of a candidate's quadrilateral area to its outline's (and of outline to quadrilateral)
    float matchTolerance = 0.25f;//!< How far a square may be from where a match puts it, as a fraction of its side
    std::size_t minSquares = 4;  //!< Fewest squares a match must explain
    float reach = 3;             //!< How far each way an edge is searched for from its rough place (pixels)
    float cornerMargin = 0.15f;  //!< Fraction of each edge, at each end, left out of the edge's fit (corners round off)
    float spacing = 1;           //!< Between searches along an edge (pixels)
    float minStrength = 2;       //!< Weakest edge taken (gradient, image units per pixel)
    int iterations = 2;          //!< Rounds of searching and refitting each square
    //! A refined square is dropped if a corner is farther than this (pixels), and than 4 times the median corner,
    //! from a model of the chart's view through a lens (a homography, then radial distortion, and the squares'
    //! edges inset by a common amount), fitted robustly to all the corners: a square cut by something in front of
    //! it looks like a smaller square.
    float consistency = 0.3f;
  };

  //! @brief A corner placed by refineSquares().
  struct ChartCorner {
    int id = 0;                                     //!< square * 4 + corner
    Point<float, 2> image = Point<float, 2>::Zero();//!< (row, col)
    //! Its standard deviation (pixels, each way), from the scatter of its two edges' points about their lines,
    //! allowing for the gradient's smoothing making nearby searches see the same noise
    float sigma = 0;
  };

  //! @brief A chart found by detectChart().
  struct ChartMatch {
    //! Chart to image: (row, col, 1) of the image is proportional to homography * (row, col, 1) of the chart. Fitted
    //! to the refined corners; with a lens that distorts, use the corners, not this.
    Matrix<float, 3, 3> homography = Matrix<float, 3, 3>::Identity();
    std::vector<int> regions;        //!< For each chart square, the index of its region, or -1 if not found or dropped
    std::vector<ChartCorner> corners;//!< Of every square found, refined and agreeing with its neighbours, by id
    std::size_t squares = 0;         //!< Chart squares whose corners are given
    float rms = 0;                   //!< RMS distance of the corners from where the homography puts them (pixels)
    //! RMS distance of the corners from the lens model of ChartParams::consistency (pixels); 0 if fewer than four
    //! squares, when no model is fitted or squares checked.
    float lensRms = 0;
    //! How far the squares' edges are inside the chart's (chart units; negative: outside), fitted with the lens
    //! model: printing commonly thins black squares by a fraction of a millimetre, and the corners found are the
    //! printed squares'. chartPosition(model, id, inset) is where each corner found is on the chart. 0 if no model
    //! was fitted.
    float inset = 0;
    //! Another match, with different ids, explains as many squares: the corners' positions are good, their ids
    //! may not be. 'alternatives' holds the other matches' homographies.
    bool ambiguous = false;
    std::vector<Matrix<float, 3, 3>> alternatives;
  };

  //! @brief Find a chart among regions, and place its corners from the image's edges.
  //! @param model The chart.
  //! @param regions Candidate regions, both polarities in one list.
  //! @param gradient The image's gradient, from gaussianGradient().
  //! @return The match explaining the most squares, or nothing if none explains params.minSquares.
  [[nodiscard]] std::optional<ChartMatch> detectChart(const ChartModel &model, const std::vector<ChartRegion> &regions,
                                                      const ImageGradient &gradient, const ChartParams &params = {});

  //! @brief Place squares' corners from their edges, each square on its own.
  //! @param model The chart.
  //! @param rough For each chart square, rough corners in the image (in the order of ChartSquare::corners, within
  //! about params.reach of the truth), or nothing to leave it out.
  //! @param gradient The image's gradient.
  //! @return Corners of the squares whose four edges were all found, by id.
  [[nodiscard]] std::vector<ChartCorner> refineSquares(const ChartModel &model,
                                                       const std::vector<std::optional<std::array<Point<float, 2>, 4>>> &rough,
                                                       const ImageGradient &gradient, const ChartParams &params = {});

  //! @brief Which way, and how far, corner 'id' (square * 4 + corner) moves on the chart when its square's edges
  //! move inwards by 1 (chart units): (1, 1) towards the centre for a square's corner.
  [[nodiscard]] Vector<float, 2> insetDirection(const ChartModel &model, int id);

  //! @brief Where corner 'id' is on the chart when the squares' edges are 'inset' inside the model's
  //! (ChartMatch::inset): the chart point to pair with the corner found, for a calibration.
  [[nodiscard]] Point<float, 2> chartPosition(const ChartModel &model, int id, float inset = 0);

  //! @brief The homography (chart to image, as ChartMatch::homography) best fitting point pairs, by the normalised
  //! direct linear transform. Nothing if fewer than four pairs or they're degenerate.
  [[nodiscard]] std::optional<Matrix<float, 3, 3>> fitHomography(const std::vector<Point<float, 2>> &chart,
                                                                 const std::vector<Point<float, 2>> &image);

}// namespace Ravl2
