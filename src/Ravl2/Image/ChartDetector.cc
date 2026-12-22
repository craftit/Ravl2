// This file is part of RAVL2, Recognition And Vision Library 2

#include "Ravl2/Image/ChartDetector.hh"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <limits>
#include <Eigen/LU>
#include <Eigen/SVD>

#include "Ravl2/Math.hh"
#include "Ravl2/Geometry/FitLine.hh"
#include "Ravl2/LeastSquares/LevenbergMarquardt.hh"

namespace Ravl2
{
  ChartModel ChartModel::grid(int rows, int cols, float size, float pitch)
  {
    ChartModel model;
    for(int r = 0; r < rows; ++r)
      for(int c = 0; c < cols; ++c) {
        const float r0 = float(r) * pitch, c0 = float(c) * pitch;
        ChartSquare square;
        square.corners = {toPoint<float>(r0, c0), toPoint<float>(r0, c0 + size), toPoint<float>(r0 + size, c0 + size),
                          toPoint<float>(r0 + size, c0)};
        model.squares.push_back(square);
      }
    return model;
  }

  Vector<float, 2> insetDirection(const ChartModel &model, int id)
  {
    const auto &q = model.squares.at(std::size_t(id / 4)).corners;
    const auto i = std::size_t(id % 4);
    const Point<float, 2> &p = q[i], &prev = q[(i + 3) % 4], &next = q[(i + 1) % 4];
    const Point<float, 2> mid = (q[0] + q[1] + q[2] + q[3]) / 4.0f;
    // Each edge's unit normal, inwards; the corner moves by d with d . n = 1 for both.
    auto inward = [&](const Point<float, 2> &a, const Point<float, 2> &b) {
      Vector<float, 2> n(-(b - a)[1], (b - a)[0]);
      n.normalize();
      return n.dot(mid - a) < 0 ? Vector<float, 2>(-n) : n;
    };
    const Vector<float, 2> n1 = inward(prev, p), n2 = inward(p, next);
    const float det = n1[0] * n2[1] - n1[1] * n2[0];
    if(std::abs(det) < 1e-6f)
      return Vector<float, 2>::Zero();
    return {(n2[1] - n1[1]) / det, (n1[0] - n2[0]) / det};
  }

  Point<float, 2> chartPosition(const ChartModel &model, int id, float inset)
  {
    return model.squares.at(std::size_t(id / 4)).corners[std::size_t(id % 4)] + inset * insetDirection(model, id);
  }

  namespace
  {
    using Quad = std::array<Point<float, 2>, 4>;
    using Mat3 = Matrix<float, 3, 3>;

    //! H applied to p; nothing if p maps behind or to infinity.
    std::optional<Point<float, 2>> apply(const Mat3 &h, const Point<float, 2> &p)
    {
      const double x = double(h(0, 0)) * double(p[0]) + double(h(0, 1)) * double(p[1]) + double(h(0, 2));
      const double y = double(h(1, 0)) * double(p[0]) + double(h(1, 1)) * double(p[1]) + double(h(1, 2));
      const double w = double(h(2, 0)) * double(p[0]) + double(h(2, 1)) * double(p[1]) + double(h(2, 2));
      if(!(std::abs(w) > 1e-12))
        return std::nullopt;
      return toPoint<float>(float(x / w), float(y / w));
    }

    double signedArea(const std::vector<Point<float, 2>> &poly)
    {
      double area = 0;
      for(std::size_t i = 0; i < poly.size(); ++i) {
        const auto &a = poly[i];
        const auto &b = poly[(i + 1) % poly.size()];
        area += double(a[0]) * double(b[1]) - double(b[0]) * double(a[1]);
      }
      return area / 2;
    }

    double signedArea(const Quad &q) { return signedArea(std::vector<Point<float, 2>>(q.begin(), q.end())); }

    Point<float, 2> centre(const Quad &q) { return (q[0] + q[1] + q[2] + q[3]) / 4.0f; }

    struct Candidate {
      Quad corners;// in the chart's winding
      Point<float, 2> centre;
      float side = 0;
      bool dark = true;
      int holes = -1;
      int region = 0;
    };

    bool compatible(const Candidate &c, const ChartSquare &s) { return c.dark == s.dark && (c.holes < 0 || c.holes == s.holes); }

    //! A quadrilateral close to the outline, in the given winding (sign of signed area), or nothing.
    std::optional<Quad> quadOf(const std::vector<Point<float, 2>> &outline, bool positive, const ChartParams &params)
    {
      if(outline.size() < 4)
        return std::nullopt;
      Point<float, 2> mean = Point<float, 2>::Zero();
      for(const auto &p : outline)
        mean += p;
      mean /= float(outline.size());
      auto farthestFrom = [&](const Point<float, 2> &q) {
        std::size_t best = 0;
        float bestD = -1;
        for(std::size_t i = 0; i < outline.size(); ++i)
          if(const float d = (outline[i] - q).squaredNorm(); d > bestD) {
            bestD = d;
            best = i;
          }
        return outline[best];
      };
      const Point<float, 2> p0 = farthestFrom(mean);
      const Point<float, 2> p2 = farthestFrom(p0);
      const Vector<float, 2> diag = p2 - p0;
      const float diagLength = diag.norm();
      if(!(diagLength > 0))
        return std::nullopt;
      const Vector<float, 2> across(-diag[1] / diagLength, diag[0] / diagLength);
      float most = 0, least = 0;
      Point<float, 2> p1 = p0, p3 = p0;
      for(const auto &p : outline) {
        const float d = across.dot(p - p0);
        if(d > most) {
          most = d;
          p1 = p;
        }
        if(d < least) {
          least = d;
          p3 = p;
        }
      }
      Quad quad {p0, p1, p2, p3};
      if((signedArea(quad) > 0) != positive)
        quad = {p0, p3, p2, p1};
      // Like a quadrilateral: sides long enough, corners not flat, areas close.
      for(int i = 0; i < 4; ++i) {
        const Vector<float, 2> in = quad[std::size_t(i)] - quad[std::size_t((i + 3) % 4)];
        const Vector<float, 2> out = quad[std::size_t((i + 1) % 4)] - quad[std::size_t(i)];
        if(out.norm() < params.minSide)
          return std::nullopt;
        const float cosine = in.dot(out) / (in.norm() * out.norm());
        if(cosine > 0.94f || cosine < -0.94f)// corners between about 20 and 160 degrees
          return std::nullopt;
      }
      const double quadArea = std::abs(signedArea(quad));
      const double outlineArea = std::abs(signedArea(outline));
      if(quadArea < double(params.quadFit) * outlineArea || outlineArea < double(params.quadFit) * quadArea)
        return std::nullopt;
      return quad;
    }

    //! The homography taking four chart points to four image points exactly (h22 = 1), solved as an 8 x 8 system
    //! in coordinates centred and scaled for each set. Nothing if three are in a line.
    std::optional<Mat3> homography4(const Quad &chart, const Quad &image)
    {
      auto normaliser = [](const Quad &q) {
        Eigen::Vector2d mean = Eigen::Vector2d::Zero();
        for(const auto &p : q)
          mean += p.cast<double>();
        mean /= 4;
        double dist = 0;
        for(const auto &p : q)
          dist += (p.cast<double>() - mean).norm();
        const double s = dist > 0 ? 4 * std::sqrt(2.0) / dist : 1.0;
        Eigen::Matrix3d t;
        t << s, 0, -s * mean[0], 0, s, -s * mean[1], 0, 0, 1;
        return t;
      };
      const Eigen::Matrix3d tc = normaliser(chart), ti = normaliser(image);
      Eigen::Matrix<double, 8, 8> a;
      Eigen::Matrix<double, 8, 1> b;
      for(int k = 0; k < 4; ++k) {
        const Eigen::Vector3d x = tc * Eigen::Vector3d(double(chart[std::size_t(k)][0]), double(chart[std::size_t(k)][1]), 1);
        const Eigen::Vector3d y = ti * Eigen::Vector3d(double(image[std::size_t(k)][0]), double(image[std::size_t(k)][1]), 1);
        a.row(2 * k) << x[0], x[1], 1, 0, 0, 0, -y[0] * x[0], -y[0] * x[1];
        a.row(2 * k + 1) << 0, 0, 0, x[0], x[1], 1, -y[1] * x[0], -y[1] * x[1];
        b[2 * k] = y[0];
        b[2 * k + 1] = y[1];
      }
      const Eigen::FullPivLU<Eigen::Matrix<double, 8, 8>> lu(a);
      if(lu.rank() < 8)
        return std::nullopt;
      const Eigen::Matrix<double, 8, 1> h = lu.solve(b);
      Eigen::Matrix3d hn;
      hn << h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], 1;
      Eigen::Matrix3d full = ti.inverse() * hn * tc;
      if(!(std::abs(full(2, 2)) > 1e-12) || !full.allFinite())
        return std::nullopt;
      full /= full(2, 2);
      return Mat3(full.cast<float>());
    }

    //! One explanation of the regions: a homography, and which candidate each chart square is (and its turn).
    struct Hypothesis {
      Mat3 homography;
      std::vector<int> candidate;// per square, -1 for none
      std::vector<int> turn;     // candidate corner (i + turn) % 4 is square corner i
      std::size_t count = 0;
      std::size_t conflicts = 0;// squares where a candidate of the wrong kind is
    };

    bool same(const Hypothesis &a, const Hypothesis &b)
    {
      for(std::size_t j = 0; j < a.candidate.size(); ++j)
        if(a.candidate[j] >= 0 && a.candidate[j] == b.candidate[j] && a.turn[j] == b.turn[j])
          return true;
      return false;
    }

    class Matcher
    {
    public:
      Matcher(const ChartModel &model, std::vector<Candidate> candidates, const ChartParams &params)
          : mModel(model),
            mCandidates(std::move(candidates)),
            mParams(params)
      {
        std::vector<float> sides;
        for(const auto &c : mCandidates)
          sides.push_back(c.side);
        std::nth_element(sides.begin(), sides.begin() + std::ptrdiff_t(sides.size() / 2), sides.end());
        mCell = std::max(1.0f, sides[sides.size() / 2]);
        mMaxSide = *std::max_element(sides.begin(), sides.end());
        // For each square, the squares in order of distance from it on the chart.
        const std::size_t n = model.squares.size();
        mNearest.resize(n * n);
        for(std::size_t j = 0; j < n; ++j) {
          const auto begin = mNearest.begin() + std::ptrdiff_t(j * n);
          std::iota(begin, begin + std::ptrdiff_t(n), std::size_t(0));
          const Point<float, 2> from = centre(model.squares[j].corners);
          std::stable_sort(begin, begin + std::ptrdiff_t(n), [&](std::size_t a, std::size_t b) {
            return (centre(model.squares[a].corners) - from).squaredNorm() < (centre(model.squares[b].corners) - from).squaredNorm();
          });
        }
        mLow = {std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};
        std::pair<int, int> high {std::numeric_limits<int>::min(), std::numeric_limits<int>::min()};
        for(const auto &c : mCandidates) {
          const auto [r, k] = cellOf(c.centre);
          mLow = {std::min(mLow.first, r), std::min(mLow.second, k)};
          high = {std::max(high.first, r), std::max(high.second, k)};
        }
        mRows = high.first - mLow.first + 1;
        mCols = high.second - mLow.second + 1;
        mGrid.assign(std::size_t(mRows) * std::size_t(mCols), {});
        for(std::size_t i = 0; i < mCandidates.size(); ++i) {
          const auto [r, c] = cellOf(mCandidates[i].centre);
          mGrid[std::size_t(r - mLow.first) * std::size_t(mCols) + std::size_t(c - mLow.second)].push_back(int(i));
        }
      }

      //! Which candidate each square is, under h, looking at the squares nearest 'seed' first. Gives up, with a
      //! count of 0, once 'need' squares can't be reached or (with a need) the seed's nearest four aren't there.
      Hypothesis score(const Mat3 &h, std::size_t seed = 0, std::size_t need = 0) const
      {
        Hypothesis hyp;
        score(hyp, h, seed, need);
        return hyp;
      }

      //! score(), into 'hyp' (its vectors reused).
      void score(Hypothesis &hyp, const Mat3 &h, std::size_t seed, std::size_t need) const
      {
        const std::size_t n = mModel.squares.size();
        hyp.homography = h;
        hyp.candidate.assign(n, -1);
        hyp.turn.assign(n, 0);
        hyp.count = 0;
        hyp.conflicts = 0;
        for(std::size_t k = 0; k < n; ++k) {
          // A true seed's own homography puts its nearest neighbours best: if none of the four nearest is there,
          // give up (the match is still found from any two neighbouring squares seen). Nor is it true if squares
          // of the wrong kind (polarity, holes) are often where it puts its own: a grid shifted or turned by a
          // square, on a coded chart. Nor if, short of 'need', it has missed more than twice as many as it found
          // (the squares nearest the seed come first, so a chart partly hidden still gets there).
          if(hyp.count + (n - k) < need || (need > 0 && k == 5 && hyp.count < 2)
             || (need > 0 && hyp.conflicts > 2 + hyp.count / 3) || (hyp.count < need && k > 4 + 3 * hyp.count)) {
            hyp.count = 0;
            return;
          }
          const std::size_t j = mNearest[seed * n + k];
          Quad predicted;
          bool ok = true;
          for(std::size_t i = 0; i < 4 && ok; ++i) {
            const auto p = apply(h, mModel.squares[j].corners[i]);
            ok = p.has_value();
            if(ok)
              predicted[i] = *p;
          }
          if(!ok)
            continue;
          const float side = float(std::sqrt(std::abs(signedArea(predicted))));
          const float tolerance = mParams.matchTolerance * side;
          const Point<float, 2> at = centre(predicted);
          // No candidate is this big (a wrong hypothesis can blow a square up without bound), or it's nowhere.
          if(!(tolerance > 0) || !(side < 2 * mMaxSide) || !std::isfinite(at[0]) || !std::isfinite(at[1]))
            continue;
          // The cells within reach, inside the grid.
          const auto [r0, c0] = cellOf(at - Vector<float, 2>(tolerance, tolerance));
          const auto [r1, c1] = cellOf(at + Vector<float, 2>(tolerance, tolerance));
          float bestError = 2 * tolerance;
          bool clash = false;
          for(int r = std::max(r0, mLow.first); r <= std::min(r1, mLow.first + mRows - 1); ++r)
            for(int c = std::max(c0, mLow.second); c <= std::min(c1, mLow.second + mCols - 1); ++c) {
              const auto *cell = cellAt({r, c});
              if(cell == nullptr)
                continue;
              for(int ci : *cell) {
                const Candidate &cand = mCandidates[std::size_t(ci)];
                if((cand.centre - at).norm() > tolerance)
                  continue;
                if(!compatible(cand, mModel.squares[j])) {
                  // There, and the right size, but the wrong kind.
                  if(std::abs(cand.side - side) < tolerance)
                    clash = true;
                  continue;
                }
                for(int t = 0; t < 4; ++t) {
                  float error = 0;
                  for(std::size_t i = 0; i < 4; ++i)
                    error = std::max(error, (cand.corners[(i + std::size_t(t)) % 4] - predicted[i]).norm());
                  if(error < bestError) {
                    bestError = error;
                    hyp.candidate[j] = ci;
                    hyp.turn[j] = t;
                  }
                }
              }
            }
          if(hyp.candidate[j] >= 0)
            hyp.count++;
          else if(clash)
            hyp.conflicts++;
        }
      }

      //! The homography fitted to every square a hypothesis explains.
      std::optional<Mat3> refit(const Hypothesis &hyp) const
      {
        std::vector<Point<float, 2>> chart, image;
        for(std::size_t j = 0; j < hyp.candidate.size(); ++j) {
          if(hyp.candidate[j] < 0)
            continue;
          const Candidate &cand = mCandidates[std::size_t(hyp.candidate[j])];
          for(std::size_t i = 0; i < 4; ++i) {
            chart.push_back(mModel.squares[j].corners[i]);
            image.push_back(cand.corners[(i + std::size_t(hyp.turn[j])) % 4]);
          }
        }
        return fitHomography(chart, image);
      }

      [[nodiscard]] const std::vector<Candidate> &candidates() const { return mCandidates; }

    private:
      std::pair<int, int> cellOf(const Point<float, 2> &p) const
      {
        // Clamped: a wrong hypothesis may put a point anywhere, and the conversion mustn't overflow.
        auto cell = [&](float x) { return int(std::clamp(std::floor(x / mCell), -1e8f, 1e8f)); };
        return {cell(p[0]), cell(p[1])};
      }
      //! The candidates in a cell, or null outside the grid.
      const std::vector<int> *cellAt(std::pair<int, int> cell) const
      {
        const int r = cell.first - mLow.first, c = cell.second - mLow.second;
        if(r < 0 || c < 0 || r >= mRows || c >= mCols)
          return nullptr;
        return &mGrid[std::size_t(r) * std::size_t(mCols) + std::size_t(c)];
      }

      const ChartModel &mModel;
      std::vector<Candidate> mCandidates;
      ChartParams mParams;
      float mCell = 1;
      float mMaxSide = 0;// of any candidate
      std::pair<int, int> mLow {0, 0};
      int mRows = 0, mCols = 0;
      std::vector<std::vector<int>> mGrid;// candidates by cell of their centre
      std::vector<std::size_t> mNearest;  // row j: squares by distance from square j
    };

    //! Signed distance from a line with a unit normal (as fit() gives).
    float signedDistance(const Line2ABC<float> &line, const Point<float, 2> &p) { return line.A() * p[0] + line.B() * p[1] + line.C(); }

    struct EdgeFit {
      Line2ABC<float> line;
      Vector<float, 2> direction = Vector<float, 2>::Zero();
      float meanAlong = 0;  // mean of the points' positions along the line
      float spreadAlong = 0;// sum of squared deviations of those
      float sd = 0;         // scatter of the points about the line
      std::size_t count = 0;
    };

    //! Search for the edge a-b along its normal and fit a line to what's found.
    std::optional<EdgeFit> fitEdge(const ImageGradient &gradient, const Point<float, 2> &a, const Point<float, 2> &b,
                                   const Point<float, 2> &inside, bool dark, const ChartParams &params)
    {
      const Vector<float, 2> d = b - a;
      const float length = d.norm();
      if(!(length > 0))
        return std::nullopt;
      const Vector<float, 2> u = d / length;
      Vector<float, 2> n(-u[1], u[0]);
      if(n.dot((a + b) / 2.0f - inside) < 0)
        n = -n;// outwards
      // A dark square gets brighter going out.
      const float sign = dark ? 1.0f : -1.0f;
      const IndexRange<2> range = gradient.range();
      const float guard = params.reach + 3;
      std::vector<Point<float, 2>> points;
      for(float t = params.cornerMargin * length; t <= (1 - params.cornerMargin) * length; t += params.spacing) {
        const Point<float, 2> p = a + t * u;
        if(p[0] < float(range[0].min()) + guard || p[0] > float(range[0].max()) - guard || p[1] < float(range[1].min()) + guard
           || p[1] > float(range[1].max()) - guard)
          continue;
        const auto found = searchAlongNormal(gradient, p, n, {.minOffset = -params.reach, .maxOffset = params.reach, .minStrength = params.minStrength});
        const EdgeCandidate *best = nullptr;
        for(const auto &c : found)
          if(c.strength * sign > 0 && (best == nullptr || std::abs(c.strength) > std::abs(best->strength)))
            best = &c;
        if(best != nullptr)
          points.push_back(p + best->offset * n);
      }
      EdgeFit edge;
      for(int pass = 0; pass < 2; ++pass) {
        if(points.size() < 4)
          return std::nullopt;
        const auto rms = fit(edge.line, points);
        if(!rms)
          return std::nullopt;
        if(pass == 0) {
          // Leave out points far off the line (a speck, a neighbour's edge), then fit again.
          const float limit = std::max(3 * *rms, 0.3f);
          std::erase_if(points, [&](const Point<float, 2> &p) { return std::abs(signedDistance(edge.line, p)) > limit; });
        }
      }
      edge.direction = Vector<float, 2>(-edge.line.B(), edge.line.A());
      edge.count = points.size();
      double sumSq = 0, sumAlong = 0;
      for(const auto &p : points) {
        sumSq += double(sqr(signedDistance(edge.line, p)));
        sumAlong += double(edge.direction.dot(p));
      }
      edge.meanAlong = float(sumAlong / double(points.size()));
      double spread = 0;
      for(const auto &p : points)
        spread += double(sqr(edge.direction.dot(p) - edge.meanAlong));
      edge.spreadAlong = float(spread);
      edge.sd = float(std::sqrt(sumSq / double(points.size() - 2)));
      return edge;
    }

    std::optional<Point<float, 2>> meet(const Line2ABC<float> &l1, const Line2ABC<float> &l2)
    {
      const double det = double(l1.A()) * double(l2.B()) - double(l2.A()) * double(l1.B());
      if(std::abs(det) < 1e-9)
        return std::nullopt;
      const double r = (double(l1.B()) * double(l2.C()) - double(l2.B()) * double(l1.C())) / det;
      const double c = (double(l2.A()) * double(l1.C()) - double(l1.A()) * double(l2.C())) / det;
      return toPoint<float>(float(r), float(c));
    }

    //! The standard deviation of an edge line's offset at a point along it.
    double offsetVariance(const EdgeFit &edge, const Point<float, 2> &at)
    {
      const double t = double(edge.direction.dot(at) - edge.meanAlong);
      return double(sqr(edge.sd)) * (1.0 / double(edge.count) + t * t / std::max(1e-9, double(edge.spreadAlong)));
    }

    //! A view of a chart through a lens: a homography, then radial distortion (k1, k2) about a centre near the
    //! image's. Chart points are normalised (mean 0, mean distance 1), image points by the image's centre and
    //! half diagonal. State: h00 h01 h02 h10 h11 h12 h20 h21 (h22 = 1), k1, k2, centre row, centre col.
    using LensState = Eigen::Matrix<double, 13, 1>;// homography (8), k1, k2, centre (2), inset

    struct LensView {
      Eigen::Vector2d chartMean = Eigen::Vector2d::Zero();
      double chartScale = 1;
      Eigen::Vector2d imageCentre = Eigen::Vector2d::Zero();
      double imageScale = 1;

      [[nodiscard]] Eigen::Vector2d chartPoint(const Point<float, 2> &p) const { return (p.cast<double>() - chartMean) * chartScale; }

      [[nodiscard]] Eigen::Vector2d project(const LensState &s, const Eigen::Vector2d &x) const
      {
        const double w = s[6] * x[0] + s[7] * x[1] + 1;
        const Eigen::Vector2d u((s[0] * x[0] + s[1] * x[1] + s[2]) / w, (s[3] * x[0] + s[4] * x[1] + s[5]) / w);
        const Eigen::Vector2d c(s[10], s[11]);
        const Eigen::Vector2d v = u - c;
        const double r2 = v.squaredNorm();
        return imageCentre + imageScale * (c + v * (1 + s[8] * r2 + s[9] * r2 * r2));
      }
    };

    struct LensFit {
      std::vector<double> residuals;// each corner's distance from the model (pixels)
      double inset = 0;             // chart units
    };

    //! Fit the view to the corners, or nothing if the fit fails.
    std::optional<LensFit> lensResiduals(const ChartModel &model, const std::vector<ChartCorner> &corners, const IndexRange<2> &range)
    {
      if(corners.size() < 16)
        return std::nullopt;
      LensView view;
      std::vector<Point<float, 2>> chartPts, imagePts;
      for(const auto &c : corners)
        chartPts.push_back(model.squares[std::size_t(c.id / 4)].corners[std::size_t(c.id % 4)]);
      for(const auto &p : chartPts)
        view.chartMean += p.cast<double>();
      view.chartMean /= double(chartPts.size());
      double spread = 0;
      for(const auto &p : chartPts)
        spread += (p.cast<double>() - view.chartMean).norm();
      view.chartScale = spread > 0 ? double(chartPts.size()) / spread : 1;
      view.imageCentre = Eigen::Vector2d(double(range[0].min() + range[0].max()) / 2, double(range[1].min() + range[1].max()) / 2);
      view.imageScale = std::max(1.0, std::hypot(double(range[0].size()), double(range[1].size())) / 2);
      // Start from the homography of the normalised points.
      std::vector<Point<float, 2>> chartN, imageN;
      for(std::size_t k = 0; k < corners.size(); ++k) {
        chartN.push_back(view.chartPoint(chartPts[k]).cast<float>());
        imageN.push_back(((corners[k].image.cast<double>() - view.imageCentre) / view.imageScale).cast<float>());
      }
      const auto h0 = fitHomography(chartN, imageN);
      if(!h0)
        return std::nullopt;
      LensState state = LensState::Zero();
      for(int k = 0; k < 8; ++k)
        state[k] = double((*h0)(k / 3, k % 3));
      LMWorkspace<LensState> ws;
      constexpr double kSigma = 0.1;// pixels: the corners' accuracy, about
      ws.group(0).kernel = RobustKernel::cauchy(3.0);
      std::vector<Eigen::Vector2d> chartX, insetX;
      for(std::size_t k = 0; k < corners.size(); ++k) {
        chartX.push_back(view.chartPoint(chartPts[k]));
        insetX.push_back(insetDirection(model, corners[k].id).cast<double>() * view.chartScale);
      }
      auto at = [&](const LensState &s, std::size_t k) { return view.project(s, chartX[k] + s[12] * insetX[k]); };
      LMOptions options;
      options.maxIterations = 50;
      const auto report = solveLM(state, ws, options, [&](auto &acc, const LensState &s) {
        for(std::size_t k = 0; k < corners.size(); ++k) {
          const Eigen::Vector2d predicted = at(s, k);
          const Eigen::Vector2d r = predicted - corners[k].image.cast<double>();
          Eigen::Matrix<double, 2, 13> jac = Eigen::Matrix<double, 2, 13>::Zero();
          if(acc.wantsJacobian())
            for(int q = 0; q < 13; ++q) {
              LensState t = s;
              const double step = 1e-7 * std::max(1.0, std::abs(s[q]));
              t[q] += step;
              jac.col(q) = (at(t, k) - predicted) / step;
            }
          acc.add(0, r, jac, kSigma);
        }
        // Keep the centre near the image's (a tenth of the half diagonal): with little distortion nothing else fixes it.
        Eigen::Matrix<double, 2, 13> jc = Eigen::Matrix<double, 2, 13>::Zero();
        jc(0, 10) = 1;
        jc(1, 11) = 1;
        acc.add(1, Eigen::Vector2d(s[10], s[11]), jc, 0.1);
      });
      if(!std::isfinite(report.finalCost))
        return std::nullopt;
      LensFit fit;
      for(std::size_t k = 0; k < corners.size(); ++k)
        fit.residuals.push_back((at(state, k) - corners[k].image.cast<double>()).norm());
      fit.inset = state[12];
      return fit;
    }

    struct Consistency {
      float rms = 0;
      float inset = 0;
    };

    //! Drop the squares (four corners each, in order) with a corner off the lens model of all the corners, the
    //! worst first, refitting after each round. Off means farther than the tolerance and than 4 times the median
    //! corner's distance (a view the model fits less well, say a chart not quite flat, mustn't lose every square),
    //! and at least half the worst's. The RMS of what's left about the model, and the inset fitted.
    Consistency dropInconsistent(const ChartModel &model, std::vector<ChartCorner> &corners, const IndexRange<2> &range, float tolerance)
    {
      for(int round = 0; round < 8; ++round) {
        const auto fit = lensResiduals(model, corners, range);
        if(!fit)
          return {};
        const auto &residuals = fit->residuals;
        std::vector<double> sorted = residuals;
        std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(sorted.size() / 2), sorted.end());
        const double limit = std::max(double(tolerance), 4 * sorted[sorted.size() / 2]);
        std::vector<double> worst(corners.size() / 4, 0);
        double worstAll = 0;
        for(std::size_t k = 0; k < corners.size(); ++k) {
          worst[k / 4] = std::max(worst[k / 4], residuals[k]);
          worstAll = std::max(worstAll, residuals[k]);
        }
        if(worstAll <= limit) {
          double sum = 0;
          for(double r : residuals)
            sum += r * r;
          return {float(std::sqrt(sum / double(residuals.size()))), float(fit->inset)};
        }
        std::vector<ChartCorner> kept;
        for(std::size_t q = 0; q < worst.size(); ++q)
          if(worst[q] <= limit || worst[q] < worstAll / 2)
            kept.insert(kept.end(), corners.begin() + std::ptrdiff_t(4 * q), corners.begin() + std::ptrdiff_t(4 * q + 4));
        corners = std::move(kept);
      }
      return {};
    }
  }// namespace

  std::optional<Matrix<float, 3, 3>> fitHomography(const std::vector<Point<float, 2>> &chart, const std::vector<Point<float, 2>> &image)
  {
    const std::size_t n = chart.size();
    if(n < 4 || image.size() != n)
      return std::nullopt;
    // Normalise each set: centroid at 0, mean distance sqrt(2).
    auto normaliser = [](const std::vector<Point<float, 2>> &pts) {
      Eigen::Vector2d mean = Eigen::Vector2d::Zero();
      for(const auto &p : pts)
        mean += p.cast<double>();
      mean /= double(pts.size());
      double dist = 0;
      for(const auto &p : pts)
        dist += (p.cast<double>() - mean).norm();
      dist /= double(pts.size());
      const double s = dist > 0 ? std::sqrt(2.0) / dist : 1.0;
      Eigen::Matrix3d t;
      t << s, 0, -s * mean[0], 0, s, -s * mean[1], 0, 0, 1;
      return t;
    };
    const Eigen::Matrix3d tc = normaliser(chart), ti = normaliser(image);
    Eigen::MatrixXd a(2 * n, 9);
    for(std::size_t k = 0; k < n; ++k) {
      const Eigen::Vector3d x = tc * Eigen::Vector3d(double(chart[k][0]), double(chart[k][1]), 1);
      const Eigen::Vector3d y = ti * Eigen::Vector3d(double(image[k][0]), double(image[k][1]), 1);
      const auto r = Eigen::Index(2 * k);
      a.row(r) << x[0], x[1], 1, 0, 0, 0, -y[0] * x[0], -y[0] * x[1], -y[0];
      a.row(r + 1) << 0, 0, 0, x[0], x[1], 1, -y[1] * x[0], -y[1] * x[1], -y[1];
    }
    Eigen::JacobiSVD<Eigen::MatrixXd> svd(a, Eigen::ComputeFullV);
    const auto &sv = svd.singularValues();
    // Degenerate: more than one solution (sv[7] near zero alongside sv[8]).
    if(!(sv[7] > 1e-9 * sv[0]))
      return std::nullopt;
    const Eigen::VectorXd h = svd.matrixV().col(8);
    Eigen::Matrix3d hn;
    hn << h[0], h[1], h[2], h[3], h[4], h[5], h[6], h[7], h[8];
    Eigen::Matrix3d full = ti.inverse() * hn * tc;
    if(std::abs(full(2, 2)) > 1e-12)
      full /= full(2, 2);
    else
      full /= full.norm();
    if(!full.allFinite())
      return std::nullopt;
    return Matrix<float, 3, 3>(full.cast<float>());
  }

  std::vector<ChartCorner> refineSquares(const ChartModel &model, const std::vector<std::optional<std::array<Point<float, 2>, 4>>> &rough,
                                         const ImageGradient &gradient, const ChartParams &params)
  {
    std::vector<ChartCorner> out;
    for(std::size_t j = 0; j < model.squares.size() && j < rough.size(); ++j) {
      if(!rough[j])
        continue;
      Quad corners = *rough[j];
      std::array<std::optional<EdgeFit>, 4> edges;
      bool ok = true;
      for(int iteration = 0; iteration < std::max(1, params.iterations) && ok; ++iteration) {
        const Point<float, 2> inside = centre(corners);
        for(std::size_t i = 0; i < 4 && ok; ++i) {
          edges[i] = fitEdge(gradient, corners[i], corners[(i + 1) % 4], inside, model.squares[j].dark, params);
          ok = edges[i].has_value();
        }
        // Corner i is where edge i-1 (into it) meets edge i (out of it).
        for(std::size_t i = 0; i < 4 && ok; ++i) {
          const auto p = meet(edges[(i + 3) % 4]->line, edges[i]->line);
          ok = p.has_value() && (*p - corners[i]).norm() < 2 * params.reach;
          if(ok)
            corners[i] = *p;
        }
      }
      if(!ok)
        continue;
      for(std::size_t i = 0; i < 4; ++i) {
        const EdgeFit &e1 = *edges[(i + 3) % 4];
        const EdgeFit &e2 = *edges[i];
        const double sine = std::abs(double(e1.direction[0]) * double(e2.direction[1]) - double(e1.direction[1]) * double(e2.direction[0]));
        // Searches closer than the gradient's smoothing see the same noise: about 2 sqrt(pi) sigma of edge holds
        // one independent measurement, so the scatter's count overstates what's known by that factor.
        const double correlated = std::max(1.0, 2 * std::sqrt(std::numbers::pi) * double(gradient.sigma) / double(params.spacing));
        const double variance = correlated * (offsetVariance(e1, corners[i]) + offsetVariance(e2, corners[i])) / 2;
        out.push_back({int(j * 4 + i), corners[i], float(std::sqrt(variance) / std::max(sine, 1e-3))});
      }
    }
    return out;
  }

  std::optional<ChartMatch> detectChart(const ChartModel &model, const std::vector<ChartRegion> &regions, const ImageGradient &gradient,
                                        const ChartParams &params)
  {
    if(model.squares.empty())
      return std::nullopt;
    // The chart's winding; squares the other way round can't be matched.
    const bool positive = signedArea(model.squares[0].corners) > 0;
    // A region reaching the image's edge is cut by it (and can't be refined): it's no candidate.
    const IndexRange<2> range = gradient.range();
    auto inside = [&](const std::vector<Point<float, 2>> &outline) {
      for(const auto &p : outline)
        if(p[0] < float(range[0].min()) + 1 || p[0] > float(range[0].max()) - 1 || p[1] < float(range[1].min()) + 1
           || p[1] > float(range[1].max()) - 1)
          return false;
      return true;
    };
    std::vector<Candidate> candidates;
    for(std::size_t r = 0; r < regions.size(); ++r) {
      if(!inside(regions[r].outline))
        continue;
      const auto quad = quadOf(regions[r].outline, positive, params);
      if(!quad)
        continue;
      candidates.push_back({*quad, centre(*quad), float(std::sqrt(std::abs(signedArea(*quad)))), regions[r].dark, regions[r].holes, int(r)});
    }
    if(candidates.size() < params.minSquares)
      return std::nullopt;
    const Matcher matcher(model, std::move(candidates), params);
    const auto &cands = matcher.candidates();

    // Every candidate as every square of its kind, in each turn; keep the best few distinct.
    constexpr std::size_t kKeep = 8;
    std::vector<Hypothesis> kept;
    auto keep = [&](const Hypothesis &hyp) {
      for(auto &k : kept)
        if(same(k, hyp)) {
          if(hyp.count > k.count)
            k = hyp;
          return;
        }
      kept.push_back(hyp);
      std::stable_sort(kept.begin(), kept.end(), [](const Hypothesis &a, const Hypothesis &b) { return a.count > b.count; });
      if(kept.size() > kKeep)
        kept.pop_back();
    };
    // Squares the same shape as the first, moved: their homographies are the first's after a translation.
    const Quad &reference = model.squares[0].corners;
    std::vector<std::optional<Vector<float, 2>>> shift(model.squares.size());
    for(std::size_t j = 0; j < model.squares.size(); ++j) {
      const Vector<float, 2> d = model.squares[j].corners[0] - reference[0];
      bool moved = true;
      for(std::size_t i = 1; i < 4; ++i)
        moved = moved && (model.squares[j].corners[i] - reference[i] - d).norm() <= 1e-6f * (1 + d.norm());
      if(moved)
        shift[j] = d;
    }
    std::array<std::optional<Mat3>, 4> fromReference;
    Hypothesis trial;
    for(const auto &cand : cands) {
      for(int t = 0; t < 4; ++t) {
        Quad imagePts;
        for(std::size_t i = 0; i < 4; ++i)
          imagePts[i] = cand.corners[(i + std::size_t(t)) % 4];
        fromReference[std::size_t(t)] = homography4(reference, imagePts);
      }
      for(std::size_t j = 0; j < model.squares.size(); ++j) {
        if(!compatible(cand, model.squares[j]))
          continue;
        for(int t = 0; t < 4; ++t) {
          std::optional<Mat3> h;
          if(shift[j]) {
            if(fromReference[std::size_t(t)]) {
              Mat3 back = Mat3::Identity();
              back(0, 2) = -(*shift[j])[0];
              back(1, 2) = -(*shift[j])[1];
              h = *fromReference[std::size_t(t)] * back;
            }
          } else {
            Quad imagePts;
            for(std::size_t i = 0; i < 4; ++i)
              imagePts[i] = cand.corners[(i + std::size_t(t)) % 4];
            h = homography4(model.squares[j].corners, imagePts);
          }
          if(!h)
            continue;
          // A hypothesis that can't join the few kept, or explains under half as many squares as the best so far
          // (which a refit might raise, so an alternative as good is still seen), is dropped as soon as that's clear.
          std::size_t need = params.minSquares;
          if(!kept.empty())
            need = std::max(need, (kept.front().count + 1) / 2);
          if(kept.size() >= kKeep)
            need = std::max(need, kept.back().count);
          matcher.score(trial, *h, j, need);
          if(trial.count >= need && trial.count > 0)
            keep(trial);
        }
      }
    }
    if(kept.empty())
      return std::nullopt;
    // Refit each to all it explains, and score again.
    for(auto &hyp : kept)
      for(int round = 0; round < 2; ++round)
        if(const auto h = matcher.refit(hyp)) {
          Hypothesis better = matcher.score(*h);
          if(better.count >= hyp.count)
            hyp = std::move(better);
        }
    std::stable_sort(kept.begin(), kept.end(), [](const Hypothesis &a, const Hypothesis &b) { return a.count > b.count; });
    const Hypothesis &best = kept.front();

    ChartMatch match;
    match.regions.assign(model.squares.size(), -1);
    std::vector<std::optional<Quad>> rough(model.squares.size());
    for(std::size_t j = 0; j < model.squares.size(); ++j) {
      if(best.candidate[j] < 0)
        continue;
      const Candidate &cand = cands[std::size_t(best.candidate[j])];
      match.regions[j] = cand.region;
      Quad q;
      for(std::size_t i = 0; i < 4; ++i)
        q[i] = cand.corners[(i + std::size_t(best.turn[j])) % 4];
      rough[j] = q;
    }
    for(std::size_t k = 1; k < kept.size(); ++k)
      if(kept[k].count >= best.count && !same(kept[k], best)) {
        match.ambiguous = true;
        match.alternatives.push_back(kept[k].homography);
      }

    match.corners = refineSquares(model, rough, gradient, params);
    const Consistency consistency = dropInconsistent(model, match.corners, gradient.range(), params.consistency);
    match.lensRms = consistency.rms;
    match.inset = consistency.inset;
    // What's left.
    std::vector<int> found(model.squares.size(), -1);
    match.squares = 0;
    for(std::size_t k = 0; k < match.corners.size(); k += 4) {
      const auto j = std::size_t(match.corners[k].id / 4);
      found[j] = match.regions[j];
      match.squares++;
    }
    match.regions = std::move(found);
    match.homography = best.homography;
    if(match.corners.size() >= 4) {
      std::vector<Point<float, 2>> chart, image;
      for(const auto &c : match.corners) {
        chart.push_back(chartPosition(model, c.id, match.inset));
        image.push_back(c.image);
      }
      if(const auto h = fitHomography(chart, image)) {
        match.homography = *h;
        double sum = 0;
        for(std::size_t k = 0; k < chart.size(); ++k)
          if(const auto p = apply(*h, chart[k]))
            sum += double((*p - image[k]).squaredNorm());
        match.rms = float(std::sqrt(sum / double(chart.size())));
      }
    }
    return match;
  }

}// namespace Ravl2
