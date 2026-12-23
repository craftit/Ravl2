// This file is part of RAVL2, Recognition And Vision Library 2
// Clean-room reimplementation (MIT) of the original RAVL edge-detection /
// edge-linking design by George Matas, Radek Marik and Charles Galambos.

//! @file
//! @brief Edges with sub-pixel positions: the gradient at a scale, linked edge chains, straight segments fitted to
//! them, and the search for edges along a normal (for measuring an outline against an image).
//! @details
//! Coordinates are (row, col), pixel centres at whole numbers, in the image's own coordinates (its range may start
//! anywhere). Gradients are in the image's units per pixel: a ramp rising one grey level a pixel has gradient 1,
//! and a sharp step of height h has a gradient of about h / (2.5 sigma') at its centre, where sigma' is the
//! gradient's sigma combined with the blur already in the image. Thresholds are in the same units.
//!
//! Accuracy, on straight antialiased steps of 100 grey levels at every orientation and sub-pixel position
//! (test_edgeDetector.cc measures it), as bias / standard deviation in pixels (2026-12-22):
//! | gradient sigma | image blur | noise | edgels          | searchAlongNormal() |
//! |----------------|------------|-------|-----------------|---------------------|
//! | 1              | none       | 0     | 0.005 / 0.025   | 0.004 / 0.026       |
//! | 1              | 0.7        | 0     | 0.000 / 0.0004  | 0.000 / 0.002       |
//! | 1              | 0.7        | 5     | 0.002 / 0.059   | 0.001 / 0.057       |
//! | 2              | none       | 0     | 0.003 / 0.018   | 0.002 / 0.018       |
//! | 2              | 0.7        | 5     | 0.005 / 0.039   | 0.007 / 0.038       |
//! The error on sharp steps (no blur) is mostly the test images': each pixel is the mean of 8 x 8 points, so a step
//! moves in eighths of a pixel. Speed, one thread: a 1280 x 720 grey image takes about 10 ms for the
//! gradient at sigma 1 and 7 ms to detect and link; a search along a normal 16 pixels each way about 1 us.
//!
//! @code
//! const ImageGradient gradient = gaussianGradient(grey, 1.0f);
//! for(const EdgeChain &chain : detectEdges(gradient, {.lowThreshold = 5, .highThreshold = 15}))
//!   for(const EdgeSegment &segment : fitSegments(chain))
//!     use(segment.start, segment.end, segment.normal);
//! // The edges crossing a drawn outline, along its normal at one point:
//! for(const EdgeCandidate &edge : searchAlongNormal(gradient, point, normal, {.minOffset = -8, .maxOffset = 8}))
//!   use(edge.offset, edge.strength);
//! @endcode
//! All functions are thread-safe: they read their arguments and allocate their own working images.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/Image/Edgel.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace Ravl2
{
  //! @brief An image's gradient at one scale, over the image's own range.
  struct ImageGradient {
    Array<float, 2> dRow;//!< Change per pixel down the rows
    Array<float, 2> dCol;//!< Change per pixel along the columns
    float sigma = 0;     //!< The Gaussian's sigma, pixels
    //! Colour images only (empty for grey): each of red, green and blue's own dRow and dCol, for
    //! searchAlongNormal() with EdgePolarity::Unsigned.
    std::vector<Array<float, 2>> channelRow;
    std::vector<Array<float, 2>> channelCol;

    [[nodiscard]] const IndexRange<2> &range() const { return dRow.range(); }
  };

  //! @brief The gradient of an image smoothed by a Gaussian (separable derivative-of-Gaussian filters, sampled, to
  //! 3.5 sigma). The image is mirrored at its edges, so the gradient has the image's range.
  //! @param sigma Pixels; 1 suits sharp images. Larger finds blurred edges and resists noise, but rounds corners.
  //! Instantiated for uint8_t, uint16_t and float images, and colour: PixelRGB8, PixelBGR8, PixelRGBA8, PixelBGRA8
  //! (alpha is left out), PixelRGB16 and PixelRGB32F.
  //! @details For colour, the gradient is the colour change in its steepest direction (Di Zenzo): with g_k the
  //! gradient of red, green and blue, the largest eigenvalue lambda of S = mean_k g_k g_k' and its eigenvector v,
  //! the gradient is +-sqrt(lambda) v. A grey image stored as colour gives its grey gradient, and edges between
  //! colours of equal brightness, which grey can't see, are found. The sign is the change in brightness along v
  //! (BT.601 weights), so dark to light keeps grey's sign; where that is under a tenth of the change (colours of
  //! about equal brightness), the sign of the first of red, green and blue changing by a quarter of it, which stays
  //! the same along such an edge whatever the noise. The channels' own gradients are kept (channelRow, channelCol).
  template <typename PixelT>
  [[nodiscard]] ImageGradient gaussianGradient(const Array<PixelT, 2> &image, float sigma = 1.0f);

  //! @brief Parameters for detectEdges().
  struct EdgeDetectorParams {
    float sigma = 1.0f;        //!< The gradient's sigma, pixels (when detectEdges() is given an image)
    float lowThreshold = 5.0f; //!< Gradient below this is never an edge (units per pixel)
    float highThreshold = 15.0f;//!< A chain needs at least one edgel with gradient above this
    bool eightConnect = true;  //!< Link edge pixels through diagonals (where no side neighbour links them)
    int minChainLength = 3;    //!< Chains with fewer edgels are dropped
  };

  //! @brief An edge traced through the image: edgels in order along it.
  //! A chain ends at an image border, at a gap, or at a junction (the junction's edgel ends each chain that meets
  //! it). A closed chain goes round a loop: its last edgel neighbours its first, which isn't repeated.
  struct EdgeChain {
    std::vector<Edgel> edgels;
    bool closed = false;
  };

  //! @brief Detect edges and link them into chains, with sub-pixel positions (Canny's method, with Devernay's
  //! sub-pixel step).
  //! @details The gradient's magnitude is thinned to its maxima across the edge, compared along the row or column
  //! nearest the gradient's direction. Each maximum is placed at the peak of a parabola through the logarithms of
  //! the three magnitudes (exact for a Gaussian-blurred step along an axis), along that row or column, so it lies on
  //! the edge. Hysteresis keeps the maxima above lowThreshold that connect to one above highThreshold.
  //! See the file's description for the accuracy.
  //! @return The chains, in the order their first edgels are met scanning the image by rows.
  [[nodiscard]] std::vector<EdgeChain> detectEdges(const ImageGradient &gradient, const EdgeDetectorParams &params = {});

  //! detectEdges() on an image: its gaussianGradient() at params.sigma. For the grey and colour pixel types
  //! gaussianGradient() takes.
  template <typename PixelT>
  [[nodiscard]] std::vector<EdgeChain> detectEdges(const Array<PixelT, 2> &image, const EdgeDetectorParams &params = {});

  //! @brief A straight piece of an edge chain.
  struct EdgeSegment {
    Point<float, 2> start = Point<float, 2>::Zero(); //!< The first edgel projected onto the line
    Point<float, 2> end = Point<float, 2>::Zero();   //!< The last edgel projected onto the line
    Vector<float, 2> normal = Vector<float, 2>::Zero();//!< Unit normal, towards the brighter side
    float offset = 0;      //!< normal.dot(p) == offset for points p on the line
    float rms = 0;         //!< RMS distance of the edgels from the line, pixels
    float strength = 0;    //!< Mean gradient magnitude of the edgels
    std::size_t first = 0; //!< Index of the first edgel in the chain
    std::size_t last = 0;  //!< Index of the last edgel (included)

    [[nodiscard]] float length() const { return (end - start).norm(); }
  };

  //! @brief Straight segments of a chain: the chain is split at its point farthest from the line joining the
  //! ends of a piece until every point is within 'tolerance' of it (Ramer, Douglas and Peucker; a closed chain is
  //! first split at the point farthest from its first edgel). Each piece is fitted by total least squares; edgels
  //! at its ends more than tolerance / 4 from the line (corners, rounded by the gradient's sigma) are dropped and
  //! it is fitted again. Pieces left with fewer than 'minEdgels' edgels are dropped.
  //! @param tolerance Pixels.
  [[nodiscard]] std::vector<EdgeSegment> fitSegments(const EdgeChain &chain, float tolerance = 1.0f, std::size_t minEdgels = 8);

  //! @brief Which change searchAlongNormal() measures.
  enum class EdgePolarity {
    //! The gradient along the normal, signed: brighter (or, for colour, as gaussianGradient() signs it) along the
    //! normal is positive.
    Signed,
    //! Its size alone. For colour, the whole colour change across the line, sqrt(mean_k (g_k . n)^2) over red,
    //! green and blue, which an edge's single signed gradient understates where the channels change in different
    //! directions.
    Unsigned
  };

  //! @brief Parameters for searchAlongNormal().
  struct EdgeSearchParams {
    float minOffset = -8;   //!< Search from here along the normal (pixels; negative is behind the point)
    float maxOffset = 8;    //!< to here
    //! Leave out edges weaker than this (absolute gradient along the normal). At 0 even the faint ripples of a
    //! flat area count.
    float minStrength = 0;
    //! The image's noise (standard deviation, image units), for EdgeCandidate::sigma. 0 leaves sigma at 0.
    float noiseSigma = 0;
    EdgePolarity polarity = EdgePolarity::Signed;//!< Signed, or unsigned (the edge's polarity unused)
  };

  //! @brief An edge crossing the line searched.
  struct EdgeCandidate {
    float offset = 0;  //!< Where, along the normal from the point (pixels)
    //! The gradient along the normal there: positive if the image gets brighter along the normal, negative if
    //! darker (for colour, as gaussianGradient() signs it). With EdgePolarity::Unsigned, the size of the change,
    //! always positive.
    float strength = 0;
    float cosine = 0;  //!< |strength| / gradient magnitude: 1 for an edge square across the line, less if oblique
    float sigma = 0;   //!< The offset's standard deviation from image noise (pixels), if noiseSigma was given
  };

  //! @brief The edges crossing a line through 'point' along 'normal': the extrema of the gradient along the
  //! normal, sampled where the line crosses each row (or column, if it crosses more columns), so 1 to 1.4 pixels
  //! apart and interpolated (bicubic) only along that row, each placed by a parabola through the logarithms of the
  //! three samples about it. The result doesn't depend on where along the normal the search starts. Every extremum is returned, not only the strongest, ordered by offset, so a
  //! caller can tell the outline it wants from print beside it. Edges closer together than about two sigma merge.
  //! @details EdgeCandidate::sigma is from the noise and the curvature of the gradient's peak,
  //! sigma_t = noise * |d2G| / |d''(t)|, where |d2G| = sqrt(3 / (16 pi sigma^6)) is the norm of the Gaussian's
  //! second derivative. It matches the spread of offsets on noisy synthetic steps to within 10% at sigma 2 and
  //! errs up to 25% high at sigma 1 on blurred steps. It doesn't count other edges nearby.
  //! @param normal Need not be unit length.
  //! @return Empty if the line leaves the gradient's range (samples outside it are left out) or there's no edge.
  [[nodiscard]] std::vector<EdgeCandidate> searchAlongNormal(const ImageGradient &gradient, const Point<float, 2> &point, const Vector<float, 2> &normal,
                                                             const EdgeSearchParams &params = {});

  extern template ImageGradient gaussianGradient(const Array<uint8_t, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<uint16_t, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<float, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelRGB8, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelBGR8, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelRGBA8, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelBGRA8, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelRGB16, 2> &, float);
  extern template ImageGradient gaussianGradient(const Array<PixelRGB32F, 2> &, float);
  extern template std::vector<EdgeChain> detectEdges(const Array<uint8_t, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<uint16_t, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<float, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelRGB8, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelBGR8, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelRGBA8, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelBGRA8, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelRGB16, 2> &, const EdgeDetectorParams &);
  extern template std::vector<EdgeChain> detectEdges(const Array<PixelRGB32F, 2> &, const EdgeDetectorParams &);

}// namespace Ravl2
