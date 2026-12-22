// This file is part of RAVL2, Recognition And Vision Library 2
// Reimplementation (MIT) of the Progressive Probabilistic Hough Transform of J. Matas, C. Galambos and J. Kittler,
// "Robust Detection of Lines Using the Progressive Probabilistic Hough Transform", CVIU 78(1), 2000.

//! @file
//! @brief Straight line segments by the Progressive Probabilistic Hough Transform (PPHT).
//! @details
//! Edgels vote one at a time, in random order, and only for lines near the direction their gradient implies. After
//! each vote the bin it raised most is tested: if its count is one that votes scattered at random would reach with
//! probability below EdgeLineParams::falsePositive (the tail of the count's distribution, for the votes cast so
//! far), the line is taken to be real. Its segment is then traced along a corridor from the edgel that voted,
//! allowing gaps up to maxGap, refitted by total least squares to the edgels' sub-pixel positions and traced once
//! more along the fitted line. The corridor's edgels are withdrawn, whether or not they make a segment long and
//! full enough to keep: their votes are taken back, and they neither vote nor join another segment.
//! So the work goes to the edgels not yet explained, and strong lines are found after a fraction of the votes.
//!
//! Unlike segments fitted to linked chains (fitSegments()), a line found this way runs on across gaps, junctions
//! and crossings, and through texture that breaks chains up.
//!
//! @code
//! const auto gradient = gaussianGradient(grey, 1.0f);
//! for(const HoughSegment &line : houghSegments(detectEdges(gradient), gradient.range()))
//!   use(line.start, line.end, line.normal);
//! @endcode
//! The order of the votes comes from EdgeLineParams::seed (std::mt19937, the same everywhere), so the same edgels
//! and seed give the same segments; other seeds find the same strong lines, and may split or miss weak ones.
//! Thread-safe: each call has its own accumulator.
//!
//! Measured (2026-12-22, GCC 13 Release), 24 rotated rectangles of random contrast on smoothed-noise texture, 1280 x
//! 720, blur 0.8, noise 4, sigma 1; then with 600 discs of radius 2-6 scattered over them as occluders:
//!
//! | | Sides' length found | Segments on a side | Ends from the true line | Time |
//! |---|---|---|---|---|
//! | houghSegments() | 91-94%, occluded 86-88% | 98-100% | 0.05-0.07 px | 2-6 ms |
//! | fitSegments() on the chains | 89-93%, occluded 83-86% | 98-100% | 0.06-0.08 px | 0.2 ms |
//! | OpenCV Canny + HoughLinesP | 94-96%, occluded 88-91% | 100%, occluded 83-90% | 0.36-0.42 px | 9-18 ms |
//!
//! (Edge detection, about 20 ms, isn't in the times.) On a 1080p frame of foliage, 250,000 edgels: 125 ms
//! (HoughLinesP 140 ms).

#pragma once

#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/Image/EdgeDetector.hh"

namespace Ravl2
{
  //! @brief Parameters for houghSegments().
  struct EdgeLineParams {
    float angleResolution = std::numbers::pi_v<float> / 360;//!< Accumulator bin in line angle (radians; 0.5 degree)
    float distanceResolution = 1.0f;                        //!< Accumulator bin in distance (pixels)
    //! An edgel votes for, and joins, lines whose normal is within this of its gradient's direction (radians).
    float angleTolerance = std::numbers::pi_v<float> / 18;
    float corridor = 1.5f;//!< Edgels within this distance of the line join it (pixels)
    //! Longest gap between edgels along a segment (pixels). Smoothing ends a break's edgels short: at sigma 1 a
    //! gap of g pixels in a step edge leaves about g + 5 between the edgels either side.
    float maxGap = 5.0f;
    float minLength = 15.0f;//!< Shortest segment kept (pixels, end to end)
    //! Fewest edgels per pixel of length. Short curves and texture make sparse runs; a whole edge has about 1.
    float minFill = 0.6f;
    //! The chance, for each test, that votes scattered at random would reach the bin's count. Smaller finds
    //! fewer false lines and needs more votes to accept a true one.
    double falsePositive = 1e-6;
    unsigned seed = 1;//!< Order of the votes
  };

  //! @brief A line segment found by houghSegments().
  struct HoughSegment {
    Point<float, 2> start = Point<float, 2>::Zero();//!< The first edgel along the line, projected onto it
    Point<float, 2> end = Point<float, 2>::Zero();  //!< The last
    //! Unit normal, towards the brighter side by the edgels' mean gradient. A line whose contrast changes sign
    //! along its length has the majority's.
    Vector<float, 2> normal = Vector<float, 2>::Zero();
    float offset = 0;       //!< normal.dot(p) == offset on the line
    float rms = 0;          //!< RMS distance of its edgels from the line (pixels)
    std::size_t support = 0;//!< Edgels in it
    int votes = 0;          //!< The accumulator count that accepted it
    int threshold = 0;      //!< The count it had to reach, for the votes cast then

    [[nodiscard]] float length() const { return (end - start).norm(); }
  };

  //! @brief Line segments among edgels, by the Progressive Probabilistic Hough Transform.
  //! @param edgels Edge elements with gradient; several in one pixel are fine (exact duplicates count once).
  //! @param range The image's range: edgels outside it are ignored.
  //! @return Segments in the order found (strong, long lines tend to come first).
  [[nodiscard]] std::vector<HoughSegment> houghSegments(const std::vector<Edgel> &edgels, const IndexRange<2> &range,
                                                        const EdgeLineParams &params = {});

  //! houghSegments() on the edgels of chains, as detectEdges() gives them (an edgel in several chains counts once).
  [[nodiscard]] std::vector<HoughSegment> houghSegments(const std::vector<EdgeChain> &chains, const IndexRange<2> &range,
                                                        const EdgeLineParams &params = {});

  //! @brief The vote count houghSegments() needs in a bin: the smallest k with P(X >= k) <= falsePositive, for X
  //! Poisson with mean 'expected' (the limit of the binomial for many votes, each with a small chance of raising
  //! the bin; its tail is slightly heavier, so the threshold is slightly stricter). At least 2.
  [[nodiscard]] int houghThreshold(double expected, double falsePositive);

}// namespace Ravl2
