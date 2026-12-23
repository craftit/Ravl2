// This file is part of RAVL2, Recognition And Vision Library 2
// Clean-room reimplementation (MIT) of the original RAVL edge-detection /
// edge-linking design by George Matas, Radek Marik and Charles Galambos.

#include "Ravl2/Image/EdgeDetector.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>

#include "Ravl2/Geometry/FitLine.hh"

namespace Ravl2
{
  namespace
  {
    // Edge-pixel state (low 2 bits of the working byte image). The upper 6 bits hold, for a
    // 2-neighbour chain pixel, the forward (bits 2-4) and backward (bits 5-7) link directions.
    constexpr uint8_t kProc = 0;    // not an edge / already consumed
    constexpr uint8_t kUnproc = 1;  // candidate edge, not yet reached by a contour
    constexpr uint8_t kJunct = 2;   // junction or end point (chain terminator)
    constexpr uint8_t kInString = 3;// interior of a chain (has stored link directions)

    // 8-neighbour directions, ordered so reverse(d) == (d+4)&7.
    //  0:down 1:down-right 2:right 3:up-right 4:up 5:up-left 6:left 7:down-left
    constexpr std::array<int, 8> kOffRow = {+1, +1, 0, -1, -1, -1, 0, +1};
    constexpr std::array<int, 8> kOffCol = {0, +1, +1, +1, 0, -1, -1, -1};

    int offRow(int dir) { return kOffRow[static_cast<std::size_t>(dir)]; }
    int offCol(int dir) { return kOffCol[static_cast<std::size_t>(dir)]; }

    //! An index outside [lo, hi] reflected back in (the border pixel repeated: lo - 1 -> lo), then clamped, for
    //! images smaller than the filter.
    int reflect(int i, int lo, int hi)
    {
      if(i < lo)
        i = lo + (lo - i - 1);
      else if(i > hi)
        i = hi - (i - hi - 1);
      return std::clamp(i, lo, hi);
    }

    //! The peak of a parabola through (-1, a), (0, m), (1, b), m the largest: its position in (-0.5, 0.5] and
    //! height, and the second derivative. Through the logarithms when all three are positive (exact for a
    //! Gaussian).
    struct Peak {
      float at = 0;
      float height = 0;
      float curvature = 0;// of the values (not the logarithms), at the peak
    };

    Peak peakOf(float a, float m, float b)
    {
      Peak peak {0, m, 0};
      if(a > 0 && b > 0 && m > 0) {
        const float la = std::log(a), lm = std::log(m), lb = std::log(b);
        const float k = la - 2 * lm + lb;
        if(k < 0) {
          peak.at = std::clamp(0.5f * (la - lb) / k, -0.5f, 0.5f);
          peak.height = std::exp(lm - 0.125f * (la - lb) * (la - lb) / k);
          peak.curvature = peak.height * k;// d''/d = (ln d)'' at the peak of a Gaussian
        }
        return peak;
      }
      const float k = a - 2 * m + b;
      if(k < 0) {
        peak.at = std::clamp(0.5f * (a - b) / k, -0.5f, 0.5f);
        peak.height = m - 0.125f * (a - b) * (a - b) / k;
        peak.curvature = k;
      }
      return peak;
    }

    //! Catmull-Rom weights for a sample at fraction f past the second of four pixels.
    std::array<float, 4> cubicWeights(float f)
    {
      const float f2 = f * f, f3 = f2 * f;
      return {-0.5f * f3 + f2 - 0.5f * f, 1.5f * f3 - 2.5f * f2 + 1, -1.5f * f3 + 2 * f2 + 0.5f * f, 0.5f * f3 - 0.5f * f2};
    }

    //! Bicubic (Catmull-Rom) samples of two images of the same range at (r, c), anywhere from the first pixel
    //! centre to the last (pixels beyond the edge repeat it); false outside. Bilinear samples would put a narrow
    //! peak's top up to 0.1 pixel out.
    bool sample(float &a, float &b, const Array<float, 2> &imgA, const Array<float, 2> &imgB, float r, float c)
    {
      const IndexRange<2> &range = imgA.range();
      if(!(r >= float(range[0].min()) && r <= float(range[0].max()) && c >= float(range[1].min()) && c <= float(range[1].max())))
        return false;
      const int r0 = int(std::floor(r));
      const int c0 = int(std::floor(c));
      const auto wr = cubicWeights(r - float(r0));
      const auto wc = cubicWeights(c - float(c0));
      std::array<int, 4> cols {};
      for(int j = 0; j < 4; ++j)
        cols[std::size_t(j)] = std::clamp(c0 - 1 + j, range[1].min(), range[1].max());
      a = 0;
      b = 0;
      for(int i = 0; i < 4; ++i) {
        const int ri = std::clamp(r0 - 1 + i, range[0].min(), range[0].max());
        float rowA = 0, rowB = 0;
        for(std::size_t j = 0; j < 4; ++j) {
          rowA += wc[j] * imgA[ri][cols[j]];
          rowB += wc[j] * imgB[ri][cols[j]];
        }
        a += wr[std::size_t(i)] * rowA;
        b += wr[std::size_t(i)] * rowB;
      }
      return true;
    }
  }// namespace

  namespace
  {
    //! The gradient of valueOf(pixel), a number per pixel.
    template <typename PixelT, typename ValueOfT>
    ImageGradient planeGradient(const Array<PixelT, 2> &image, float sigma, ValueOfT valueOf)
    {
      ImageGradient gradient;
      gradient.sigma = sigma;
      const IndexRange<2> range = image.range();
      if(range.empty() || !(sigma > 0)) {
        gradient.dRow = Array<float, 2>(range);
        gradient.dCol = Array<float, 2>(range);
        return gradient;
      }
      gradient.dRow = Array<float, 2>(range, uninitialised);
      gradient.dCol = Array<float, 2>(range, uninitialised);
      const int radius = std::max(1, int(std::ceil(3.5f * sigma)));
      std::vector<float> smooth(std::size_t(2 * radius + 1)), derivative(smooth.size());
      double smoothSum = 0, momentSum = 0;
      for(int j = -radius; j <= radius; ++j) {
        const double g = std::exp(-double(j * j) / (2.0 * double(sigma) * double(sigma)));
        smoothSum += g;
        momentSum += double(j * j) * g;
      }
      for(int j = -radius; j <= radius; ++j) {
        const double g = std::exp(-double(j * j) / (2.0 * double(sigma) * double(sigma)));
        smooth[std::size_t(j + radius)] = float(g / smoothSum);
        // sum_j derivative[j] * I(x + j) is the slope of a ramp I(x) = x: 1.
        derivative[std::size_t(j + radius)] = float(double(j) * g / momentSum);
      }
      // The image, mirrored beyond its edges, as float.
      const IndexRange<2> extended = range.expand(radius);
      Array<float, 2> padded(extended, uninitialised);
      for(int r : extended[0]) {
        const int sr = reflect(r, range[0].min(), range[0].max());
        for(int c : extended[1])
          padded[r][c] = valueOf(image[sr][reflect(c, range[1].min(), range[1].max())]);
      }
      // Down the columns: smoothed, and differentiated.
      const IndexRange<2> columnPass(range[0], extended[1]);
      Array<float, 2> vSmooth(columnPass, uninitialised), vDerivative(columnPass, uninitialised);
      for(int r : range[0])
        for(int c : extended[1]) {
          float s = 0, d = 0;
          for(int j = -radius; j <= radius; ++j) {
            const float v = padded[r + j][c];
            s += smooth[std::size_t(j + radius)] * v;
            d += derivative[std::size_t(j + radius)] * v;
          }
          vSmooth[r][c] = s;
          vDerivative[r][c] = d;
        }
      // Along the rows.
      for(int r : range[0])
        for(int c : range[1]) {
          float dRow = 0, dCol = 0;
          for(int j = -radius; j <= radius; ++j) {
            dRow += smooth[std::size_t(j + radius)] * vDerivative[r][c + j];
            dCol += derivative[std::size_t(j + radius)] * vSmooth[r][c + j];
          }
          gradient.dRow[r][c] = dRow;
          gradient.dCol[r][c] = dCol;
        }
      return gradient;
    }

    template <typename PixelT>
    constexpr bool isColour = requires { PixelT::channel_count; };

    //! Di Zenzo: the colour change in its steepest direction, from the channels' gradients; see gaussianGradient().
    template <typename PixelT>
    ImageGradient colourGradient(const Array<PixelT, 2> &image, float sigma)
    {
      std::array<ImageGradient, 3> channels {
        planeGradient(image, sigma, [](const PixelT &p) { return float(p.template get<ImageChannel::Red>()); }),
        planeGradient(image, sigma, [](const PixelT &p) { return float(p.template get<ImageChannel::Green>()); }),
        planeGradient(image, sigma, [](const PixelT &p) { return float(p.template get<ImageChannel::Blue>()); })};
      ImageGradient gradient;
      gradient.sigma = sigma;
      const IndexRange<2> range = image.range();
      gradient.dRow = Array<float, 2>(range, uninitialised);
      gradient.dCol = Array<float, 2>(range, uninitialised);
      constexpr std::array<float, 3> brightness {0.299f, 0.587f, 0.114f};
      for(int r : range[0])
        for(int c : range[1]) {
          std::array<float, 3> gr {}, gc {};
          float a = 0, b = 0, d = 0;
          for(std::size_t k = 0; k < 3; ++k) {
            gr[k] = channels[k].dRow[r][c];
            gc[k] = channels[k].dCol[r][c];
            a += gr[k] * gr[k];
            b += gr[k] * gc[k];
            d += gc[k] * gc[k];
          }
          a /= 3;
          b /= 3;
          d /= 3;
          const float half = (a - d) / 2;
          const float lambda = (a + d) / 2 + std::hypot(half, b);
          float outR = 0, outC = 0;
          if(lambda > 0) {
            // The eigenvector of [a b; b d] for lambda, from whichever form is better conditioned.
            float vr = a >= d ? lambda - d : b;
            float vc = a >= d ? b : lambda - a;
            const float n = std::hypot(vr, vc);
            if(n > 0) {
              vr /= n;
              vc /= n;
            } else {
              vr = a >= d ? 1.0f : 0.0f;
              vc = a >= d ? 0.0f : 1.0f;
            }
            const float magnitude = std::sqrt(lambda);
            // Signed by the change in brightness along it; where that is small (colours of about equal
            // brightness), by the first of red, green and blue that changes clearly, which stays the same along an
            // edge whatever the noise.
            std::array<float, 3> along {};
            float lum = 0;
            for(std::size_t k = 0; k < 3; ++k) {
              along[k] = vr * gr[k] + vc * gc[k];
              lum += brightness[k] * along[k];
            }
            float sign = lum >= 0 ? 1.0f : -1.0f;
            if(std::abs(lum) < 0.1f * magnitude) {
              for(std::size_t k = 0; k < 3; ++k)
                if(std::abs(along[k]) >= 0.25f * magnitude) {
                  sign = along[k] >= 0 ? 1.0f : -1.0f;
                  break;
                }
            }
            outR = sign * magnitude * vr;
            outC = sign * magnitude * vc;
          }
          gradient.dRow[r][c] = outR;
          gradient.dCol[r][c] = outC;
        }
      for(auto &channel : channels) {
        gradient.channelRow.push_back(std::move(channel.dRow));
        gradient.channelCol.push_back(std::move(channel.dCol));
      }
      return gradient;
    }
  }// namespace

  template <typename PixelT>
  ImageGradient gaussianGradient(const Array<PixelT, 2> &image, float sigma)
  {
    if constexpr(isColour<PixelT>)
      return colourGradient(image, sigma);
    else
      return planeGradient(image, sigma, [](PixelT v) { return float(v); });
  }

  std::vector<EdgeChain> detectEdges(const ImageGradient &gradient, const EdgeDetectorParams &params)
  {
    std::vector<EdgeChain> chains;
    const IndexRange<2> range = gradient.range();
    const IndexRange<2> inner = range.shrink(1);
    if(inner.empty())
      return chains;
    const auto &dRow = gradient.dRow;
    const auto &dCol = gradient.dCol;

    Array<float, 2> mag(range, uninitialised);
    for(int r : range[0])
      for(int c : range[1])
        mag[r][c] = std::hypot(dRow[r][c], dCol[r][c]);

    // --- 1. Maxima across the edge, compared along the row or column nearest the gradient (Devernay), with the
    // sub-pixel step along it. A tie goes to the pixel before, so a ridge two pixels wide gives one edge. ---
    Array<uint8_t, 2> state(range, uninitialised);
    Array<float, 2> step(range, uninitialised);// sub-pixel shift along the axis compared
    Array<uint8_t, 2> alongCols(range, uninitialised);
    fill(state, kProc);
    fill(step, 0.0f);
    fill(alongCols, uint8_t(0));
    for(int r : inner[0])
      for(int c : inner[1]) {
        const float m = mag[r][c];
        if(!(m > params.lowThreshold))
          continue;
        const bool cols = std::abs(dCol[r][c]) >= std::abs(dRow[r][c]);
        const float before = cols ? mag[r][c - 1] : mag[r - 1][c];
        const float after = cols ? mag[r][c + 1] : mag[r + 1][c];
        if(!(m > before && m >= after))
          continue;
        state[r][c] = kUnproc;
        alongCols[r][c] = cols ? 1 : 0;
        step[r][c] = peakOf(before, m, after).at;
      }

    auto isEdge = [&](int r, int c) { return (state[r][c] & 3) != kProc; };

    // --- 2. Hysteresis: from each strong (> high) candidate, flood the connected candidate set,
    // marking chain interiors (exactly 2 edge neighbours, with their two link directions) and
    // junctions/ends (otherwise). 4-connected first; a diagonal only counts if neither orthogonal
    // neighbour it sits between is present (avoids staircase double-counting). Only inner pixels are ever
    // candidates, so the neighbours read are inside the range. ---
    auto labelContour = [&](int sr, int sc) {
      std::vector<std::pair<int, int>> stack;
      stack.emplace_back(sr, sc);
      state[sr][sc] = uint8_t((state[sr][sc] & ~3) | kInString);
      while(!stack.empty()) {
        const auto [r, c] = stack.back();
        stack.pop_back();
        std::array<int, 8> dirs {};
        std::size_t n = 0;
        const bool down = isEdge(r + 1, c), right = isEdge(r, c + 1), up = isEdge(r - 1, c), left = isEdge(r, c - 1);
        if(down)
          dirs[n++] = 0;
        if(right)
          dirs[n++] = 2;
        if(up)
          dirs[n++] = 4;
        if(left)
          dirs[n++] = 6;
        if(params.eightConnect) {
          if(!(down || right) && isEdge(r + 1, c + 1))
            dirs[n++] = 1;
          if(!(right || up) && isEdge(r - 1, c + 1))
            dirs[n++] = 3;
          if(!(up || left) && isEdge(r - 1, c - 1))
            dirs[n++] = 5;
          if(!(left || down) && isEdge(r + 1, c - 1))
            dirs[n++] = 7;
        }
        for(std::size_t k = 0; k < n; k++) {
          const int nr = r + offRow(dirs[k]), nc = c + offCol(dirs[k]);
          if((state[nr][nc] & 3) == kUnproc) {
            stack.emplace_back(nr, nc);
            state[nr][nc] = uint8_t((state[nr][nc] & ~3) | kInString);
          }
        }
        uint8_t &val = state[r][c];
        if(n != 2)
          val = uint8_t((val & ~3) | kJunct);
        else// store the two link directions (state bits preserved)
          val = uint8_t(val | (uint8_t(dirs[0]) << 2) | (uint8_t(dirs[1]) << 5));
      }
    };
    for(int r : inner[0])
      for(int c : inner[1])
        if(mag[r][c] > params.highThreshold && (state[r][c] & 3) == kUnproc)
          labelContour(r, c);

    // --- 3. Walk each chain from an interior pixel, both directions, to its terminators. ---
    auto getDir = [](uint8_t v, int fb) { return (fb == 0) ? ((v >> 2) & 7) : ((v >> 5) & 7); };
    auto makeEdgel = [&](int r, int c) {
      Edgel e;
      const float s = step[r][c];
      e.at = alongCols[r][c] != 0 ? Point<float, 2>(float(r), float(c) + s) : Point<float, 2>(float(r) + s, float(c));
      e.grad = Vector<float, 2>(dRow[r][c], dCol[r][c]);
      e.magnitude = mag[r][c];
      return e;
    };
    for(int sr : inner[0]) {
      for(int sc : inner[1]) {
        if((state[sr][sc] & 3) != kInString)
          continue;
        std::deque<std::pair<int, int>> chain;
        bool closed = false;
        const uint8_t sval = state[sr][sc];
        state[sr][sc] = uint8_t((sval & ~3) | kProc);// consume (link dirs preserved)
        chain.emplace_back(sr, sc);
        for(int fb = 0; fb <= 1 && !closed; fb++) {
          int dir = getDir(sval, fb);
          int nr = sr + offRow(dir), nc = sc + offCol(dir);
          while((state[nr][nc] & 3) == kInString) {
            uint8_t &pval = state[nr][nc];
            pval = uint8_t((pval & ~3) | kProc);
            if(fb == 0)
              chain.emplace_back(nr, nc);
            else
              chain.emplace_front(nr, nc);
            const int rev = (dir + 4) & 7;
            int nd = getDir(pval, 0);
            if(nd == rev)
              nd = getDir(pval, 1);
            dir = nd;
            nr += offRow(dir);
            nc += offCol(dir);
          }
          if((state[nr][nc] & 3) == kJunct) {// include the terminating junction as an endpoint
            if(fb == 0)
              chain.emplace_back(nr, nc);
            else
              chain.emplace_front(nr, nc);
          } else if(fb == 0 && nr == sr && nc == sc && chain.size() > 2) {
            closed = true;// round a loop and back to the start
          }
        }
        if(int(chain.size()) < params.minChainLength)
          continue;
        EdgeChain out;
        out.closed = closed;
        out.edgels.reserve(chain.size());
        for(const auto &[r, c] : chain)
          out.edgels.push_back(makeEdgel(r, c));
        chains.push_back(std::move(out));
      }
    }
    return chains;
  }

  template <typename PixelT>
  std::vector<EdgeChain> detectEdges(const Array<PixelT, 2> &image, const EdgeDetectorParams &params)
  {
    return detectEdges(gaussianGradient(image, params.sigma), params);
  }

  std::vector<EdgeSegment> fitSegments(const EdgeChain &chain, float tolerance, std::size_t minEdgels)
  {
    std::vector<EdgeSegment> segments;
    const auto &edgels = chain.edgels;
    const std::size_t n = edgels.size();
    if(n < 2)
      return segments;
    // Points in order; a closed chain comes back to its first.
    auto at = [&](std::size_t i) -> const Point<float, 2> & { return edgels[i % n].at; };
    const std::size_t end = chain.closed ? n : n - 1;

    // Pieces [lo, hi] (inclusive), split at the farthest point from the chord until all are within tolerance.
    std::vector<std::pair<std::size_t, std::size_t>> pieces;
    std::vector<std::pair<std::size_t, std::size_t>> todo;
    if(chain.closed) {
      std::size_t far = 0;
      float farthest = -1;
      for(std::size_t i = 1; i < n; ++i) {
        const float d = (at(i) - at(0)).norm();
        if(d > farthest) {
          farthest = d;
          far = i;
        }
      }
      todo.emplace_back(far, end);
      todo.emplace_back(0, far);
    } else {
      todo.emplace_back(0, end);
    }
    while(!todo.empty()) {
      const auto [lo, hi] = todo.back();
      todo.pop_back();
      const Point<float, 2> a = at(lo);
      const Vector<float, 2> chord = at(hi) - a;
      const float length = chord.norm();
      std::size_t split = lo;
      float worst = 0;
      for(std::size_t i = lo + 1; i < hi; ++i) {
        const Vector<float, 2> v = at(i) - a;
        const float d = length > 0 ? std::abs(v[0] * chord[1] - v[1] * chord[0]) / length : v.norm();
        if(d > worst) {
          worst = d;
          split = i;
        }
      }
      if(worst > tolerance && split > lo && split < hi) {
        todo.emplace_back(split, hi);// done second: pieces come out in order
        todo.emplace_back(lo, split);
      } else {
        pieces.emplace_back(lo, hi);
      }
    }

    for(auto [lo, hi] : pieces) {
      // Fit, then trim the ends that bend away (corners, rounded by the gradient's sigma) and fit again.
      Line2ABC<float> line(0, 0, 0);// set by fit(); a value here quiets GCC -O2 -Wmaybe-uninitialized
      std::optional<float> rms;
      std::vector<Point<float, 2>> points;
      for(int pass = 0; pass < 2 && hi + 1 >= lo + minEdgels; ++pass) {
        points.clear();
        for(std::size_t i = lo; i <= hi; ++i)
          points.push_back(at(i));
        rms = fit(line, points);
        if(!rms || pass == 1)
          break;
        const float limit = tolerance / 4;
        auto off = [&](std::size_t i) { return std::abs(line.A() * at(i)[0] + line.B() * at(i)[1] + line.C()); };
        const std::size_t oldLo = lo, oldHi = hi;
        while(hi > lo && off(lo) > limit)
          ++lo;
        while(hi > lo && off(hi) > limit)
          --hi;
        if(lo == oldLo && hi == oldHi)
          break;
      }
      if(!rms || hi + 1 < lo + minEdgels || points.size() != hi - lo + 1)
        continue;
      Vector<float, 2> grad = Vector<float, 2>::Zero();
      float strength = 0;
      for(std::size_t i = lo; i <= hi; ++i) {
        grad += edgels[i % n].grad;
        strength += edgels[i % n].magnitude;
      }
      EdgeSegment segment;
      segment.normal = Vector<float, 2>(line.A(), line.B());
      segment.offset = -line.C();
      if(segment.normal.dot(grad) < 0) {
        segment.normal = -segment.normal;
        segment.offset = -segment.offset;
      }
      auto project = [&](const Point<float, 2> &p) -> Point<float, 2> { return p - (segment.normal.dot(p) - segment.offset) * segment.normal; };
      segment.start = project(points.front());
      segment.end = project(points.back());
      segment.rms = *rms;
      segment.strength = strength / float(points.size());
      segment.first = lo % n;
      segment.last = hi % n;
      segments.push_back(segment);
    }
    return segments;
  }

  std::vector<EdgeCandidate> searchAlongNormal(const ImageGradient &gradient, const Point<float, 2> &point, const Vector<float, 2> &normal,
                                               const EdgeSearchParams &params)
  {
    std::vector<EdgeCandidate> found;
    const float length = normal.norm();
    if(!(length > 0) || !std::isfinite(length) || !(params.maxOffset > params.minOffset))
      return found;
    const Vector<float, 2> u = normal / length;
    // Samples where the line crosses whole rows (or columns, whichever it crosses more often), so the gradient is
    // interpolated only along them, where an edge's profile is stretched by at least sqrt 2: interpolating across a
    // narrow profile (sigma 1) misplaces it by up to 0.03 pixel, depending on where the samples fall.
    const int major = std::abs(u[0]) >= std::abs(u[1]) ? 0 : 1;
    const float step = u[major] > 0 ? 1.0f : -1.0f; // along 'major', per sample
    const float spacing = 1.0f / std::abs(u[major]);// along the line, per sample
    const double startAt = double(point[major]) + double(params.minOffset) * double(u[major]);
    const double firstLine = step > 0 ? std::ceil(startAt - 1e-6) : std::floor(startAt + 1e-6);
    const float t0 = float((firstLine - double(point[major])) / double(u[major]));
    if(!std::isfinite(t0) || !(params.maxOffset >= t0))
      return found;
    const std::size_t count = std::size_t(std::floor((params.maxOffset - t0) / spacing + 1e-4f)) + 1;
    if(count < 3 || count > 100000)
      return found;
    const bool unsignedChange = params.polarity == EdgePolarity::Unsigned;
    if(gradient.channelRow.size() != gradient.channelCol.size())
      throw std::invalid_argument("searchAlongNormal: the gradient has unequal numbers of channel rows and columns");
    // The gradient along the normal, and its magnitude, at each sample; NaN outside the image.
    std::vector<float> along(count), magnitude(count);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for(std::size_t i = 0; i < count; ++i) {
      const float t = t0 + float(i) * spacing;
      std::array<float, 2> at {point[0] + t * u[0], point[1] + t * u[1]};
      at[std::size_t(major)] = float(firstLine + double(step) * double(i));// exactly on the row (or column)
      const float r = at[0];
      const float c = at[1];
      float gr = 0, gc = 0;
      if(sample(gr, gc, gradient.dRow, gradient.dCol, r, c)) {
        along[i] = gr * u[0] + gc * u[1];
        magnitude[i] = std::hypot(gr, gc);
        if(unsignedChange) {
          if(gradient.channelRow.empty()) {
            along[i] = std::abs(along[i]);
          } else {
            // The colour change across the line: the channels' changes along it, as a root mean square.
            float sum = 0;
            for(std::size_t k = 0; k < gradient.channelRow.size(); ++k) {
              float cr = 0, cc = 0;
              if(!sample(cr, cc, gradient.channelRow[k], gradient.channelCol[k], r, c))
                sum = nan;
              const float a = cr * u[0] + cc * u[1];
              sum += a * a;
            }
            along[i] = std::sqrt(sum / float(gradient.channelRow.size()));
          }
        }
      } else {
        along[i] = nan;
        magnitude[i] = nan;
      }
    }
    // Second derivative of the Gaussian: the noise in the gradient's slope per unit of image noise.
    const float s = gradient.sigma;
    const float slopeNoise = s > 0 ? params.noiseSigma * std::sqrt(3.0f / (16.0f * std::numbers::pi_v<float> * s * s * s * s * s * s)) : 0;
    for(std::size_t i = 1; i + 1 < count; ++i) {
      const float d = along[i];
      if(!std::isfinite(d) || !std::isfinite(along[i - 1]) || !std::isfinite(along[i + 1]) || d == 0)
        continue;
      const float sign = d > 0 ? 1.0f : -1.0f;
      // Extrema of the same sign: compare with the neighbours, flipped to the peak's sign.
      const float a = sign * along[i - 1], m = sign * d, b = sign * along[i + 1];
      if(!(m > a && m >= b))
        continue;
      const Peak peak = peakOf(a, m, b);
      const float offset = t0 + (float(i) + peak.at) * spacing;
      if(peak.height < params.minStrength)
        continue;
      EdgeCandidate edge;
      edge.offset = offset;
      edge.strength = sign * peak.height;
      edge.cosine = magnitude[i] > 0 ? std::min(1.0f, m / magnitude[i]) : 0;
      const float curvature = std::abs(peak.curvature) / (spacing * spacing);
      edge.sigma = curvature > 0 ? slopeNoise / curvature : 0;
      found.push_back(edge);
    }
    return found;
  }

  template ImageGradient gaussianGradient(const Array<uint8_t, 2> &, float);
  template ImageGradient gaussianGradient(const Array<uint16_t, 2> &, float);
  template ImageGradient gaussianGradient(const Array<float, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelRGB8, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelBGR8, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelRGBA8, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelBGRA8, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelRGB16, 2> &, float);
  template ImageGradient gaussianGradient(const Array<PixelRGB32F, 2> &, float);
  template std::vector<EdgeChain> detectEdges(const Array<uint8_t, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<uint16_t, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<float, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelRGB8, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelBGR8, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelRGBA8, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelBGRA8, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelRGB16, 2> &, const EdgeDetectorParams &);
  template std::vector<EdgeChain> detectEdges(const Array<PixelRGB32F, 2> &, const EdgeDetectorParams &);

}// namespace Ravl2
