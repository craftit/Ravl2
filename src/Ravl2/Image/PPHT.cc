// This file is part of RAVL2, Recognition And Vision Library 2
// Reimplementation (MIT) of the Progressive Probabilistic Hough Transform of J. Matas, C. Galambos and J. Kittler.

#include "Ravl2/Image/PPHT.hh"

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>
#include <stdexcept>

#include "Ravl2/Geometry/FitLine.hh"

namespace Ravl2
{
  int houghThreshold(double expected, double falsePositive)
  {
    if(!(expected > 0))
      return 2;
    const double logLambda = std::log(expected);
    auto logPmf = [&](double j) { return j * logLambda - expected - std::lgamma(j + 1); };
    // Sum the tail from just above the mean, then step up taking one term off at a time.
    int k = std::max(2, int(std::floor(expected)) + 1);
    double tail = 0;
    for(double j = double(k);; j += 1) {
      const double term = std::exp(logPmf(j));
      tail += term;
      if(term <= tail * 1e-16)
        break;
    }
    while(tail > falsePositive && tail > 0) {
      tail -= std::exp(logPmf(double(k)));
      k++;
    }
    return k;
  }

  namespace
  {
    constexpr uint8_t kUnvoted = 0, kVoted = 1, kRemoved = 2;

    struct Line {
      Vector<float, 2> normal;
      float offset = 0;// normal.dot(p) == offset
    };

    class Engine
    {
    public:
      Engine(const std::vector<Edgel> &edgels, const IndexRange<2> &range, const EdgeLineParams &params)
          : mParams(params),
            mRange(range),
            mHead(range)
      {
        fill(mHead, -1);
        mOrigin = toPoint<float>(float(range[0].min() + range[0].max()) / 2, float(range[1].min() + range[1].max()) / 2);
        mThetaBins = std::max(4, int(std::ceil(std::numbers::pi_v<float> / params.angleResolution)));
        mThetaStep = std::numbers::pi_v<float> / float(mThetaBins);
        const float reach = std::hypot(float(range[0].size()), float(range[1].size())) / 2 + 2;
        mRhoHalf = int(std::ceil(reach / params.distanceResolution));
        mRhoBins = 2 * mRhoHalf + 1;
        mWindow = std::max(0, int(std::round(params.angleTolerance / mThetaStep)));
        mCosTol = std::cos(params.angleTolerance);
        mNormals.resize(std::size_t(mThetaBins));
        for(int i = 0; i < mThetaBins; ++i)
          mNormals[std::size_t(i)] = Vector<float, 2>(std::sin(float(i) * mThetaStep), std::cos(float(i) * mThetaStep));
        mAccumulator.assign(std::size_t(mThetaBins) * std::size_t(mRhoBins), 0);
        // The chance a vote raises a given bin: the angle window over all angles, times the distance bin over
        // the image's extent across lines at that angle.
        mVoteChance.resize(std::size_t(mThetaBins));
        for(int i = 0; i < mThetaBins; ++i) {
          const Vector<float, 2> &n = mNormals[std::size_t(i)];
          const double extent = std::abs(double(n[0])) * double(range[0].size()) + std::abs(double(n[1])) * double(range[1].size()) + 1;
          mVoteChance[std::size_t(i)] = double(2 * mWindow + 1) / double(mThetaBins) * double(params.distanceResolution) / extent;
        }
        // The edgels, once each, in a grid of their pixels.
        for(const Edgel &e : edgels) {
          const float g = e.grad.norm();
          if(!(g > 0) || !std::isfinite(e.at[0]) || !std::isfinite(e.at[1]))
            continue;
          const Index<2> cell(int(std::lround(e.at[0])), int(std::lround(e.at[1])));
          if(!range.contains(cell))
            continue;
          bool duplicate = false;
          for(int k = mHead[cell]; k >= 0; k = mNext[std::size_t(k)])
            duplicate |= mEdgels[std::size_t(k)].at == e.at;
          if(duplicate)
            continue;
          mNext.push_back(mHead[cell]);
          mHead[cell] = int(mEdgels.size());
          mEdgels.push_back(e);
          mDirection.push_back(e.grad / g);
          float phi = std::atan2(e.grad[0], e.grad[1]);// normal angle, (row, col) = (sin, cos)
          if(phi < 0)
            phi += std::numbers::pi_v<float>;
          mCentreBin.push_back(int(std::lround(phi / mThetaStep)) % mThetaBins);
        }
        mState.assign(mEdgels.size(), kUnvoted);
        mStamp.assign(mEdgels.size(), 0);
      }

      std::vector<HoughSegment> run()
      {
        std::vector<HoughSegment> found;
        std::vector<uint32_t> pending(mEdgels.size());
        for(std::size_t i = 0; i < pending.size(); ++i)
          pending[i] = uint32_t(i);
        std::mt19937 rng(mParams.seed);
        while(!pending.empty()) {
          const std::size_t pick = rng() % pending.size();
          const uint32_t e = pending[pick];
          pending[pick] = pending.back();
          pending.pop_back();
          if(mState[e] != kUnvoted)
            continue;
          // Vote, and test the bin this vote raised most.
          const auto [count, thetaBin, rhoBin] = vote(e, +1);
          mState[e] = kVoted;
          mVotes++;
          const int threshold = thresholdFor(thetaBin);
          if(count < threshold)
            continue;
          // The accumulator measures distance from the image's centre.
          const Vector<float, 2> &n = mNormals[std::size_t(thetaBin)];
          const Line hough {n, float(rhoBin - mRhoHalf) * mParams.distanceResolution + n.dot(mOrigin)};
          auto segment = trace(e, hough);
          // Take the corridor's edgels out, whether or not they made a segment: their votes back, and no more
          // voting or joining. So a short run, which can't be a segment, sets off no more traces.
          for(uint32_t k : mRun) {
            if(mState[k] == kVoted) {
              vote(k, -1);
              mVotes--;
            }
            mState[k] = kRemoved;
          }
          if(!segment)
            continue;
          segment->votes = count;
          segment->threshold = threshold;
          found.push_back(*segment);
        }
        return found;
      }

    private:
      struct Peak {
        int count = 0;
        int thetaBin = 0;
        int rhoBin = 0;
      };

      //! Add (or with -1 take back) an edgel's votes; the highest bin it touched.
      Peak vote(uint32_t e, int delta)
      {
        Peak peak;
        const Point<float, 2> p = mEdgels[e].at - mOrigin;
        for(int w = -mWindow; w <= mWindow; ++w) {
          const int t = ((mCentreBin[e] + w) % mThetaBins + mThetaBins) % mThetaBins;
          const Vector<float, 2> &n = mNormals[std::size_t(t)];
          const int r = int(std::lround((n[0] * p[0] + n[1] * p[1]) / mParams.distanceResolution)) + mRhoHalf;
          int &bin = mAccumulator[std::size_t(t) * std::size_t(mRhoBins) + std::size_t(r)];
          bin += delta;
          if(bin > peak.count)
            peak = {bin, t, r};
        }
        return peak;
      }

      //! The count a bin at this angle needs, for the votes in the accumulator now. The expected count is rounded
      //! up to a grid 1% apart (a larger one only raises the threshold), so each is worked out once.
      int thresholdFor(int thetaBin)
      {
        constexpr double kSmallest = 1e-4, kStep = 0.01;
        const double expected = std::max(kSmallest, double(mVotes) * mVoteChance[std::size_t(thetaBin)]);
        const auto index = std::size_t(std::ceil(std::log(expected / kSmallest) / std::log1p(kStep)));
        if(index >= mThresholds.size())
          mThresholds.resize(index + 1, 0);
        int &threshold = mThresholds[index];
        if(threshold == 0)
          threshold = houghThreshold(kSmallest * std::pow(1 + kStep, double(index)), mParams.falsePositive);
        return threshold;
      }

      //! The edgels along a line through edgel 'seed', out to gaps longer than maxGap (into mRun), and their
      //! extent along it.
      std::pair<float, float> collect(uint32_t seed, const Line &line)
      {
        mRun.clear();
        ++mStampNow;
        const Vector<float, 2> along(-line.normal[1], line.normal[0]);
        const float t0 = along.dot(mEdgels[seed].at);
        const Point<float, 2> foot = line.offset * line.normal;
        const int radius = int(std::ceil(mParams.corridor)) + 1;
        float lo = t0, hi = t0;
        auto visit = [&](float t) -> bool {
          const Point<float, 2> q = foot + t * along;
          bool any = false;
          const int qr = int(std::lround(q[0])), qc = int(std::lround(q[1]));
          for(int r = qr - radius; r <= qr + radius; ++r) {
            if(!mRange[0].contains(r))
              continue;
            for(int c = qc - radius; c <= qc + radius; ++c) {
              if(!mRange[1].contains(c))
                continue;
              for(int k = mHead[r][c]; k >= 0; k = mNext[std::size_t(k)]) {
                const auto ku = uint32_t(k);
                if(mState[ku] == kRemoved || mStamp[ku] == mStampNow)
                  continue;
                const Point<float, 2> &at = mEdgels[ku].at;
                const float s = along.dot(at);
                if(std::abs(line.normal.dot(at) - line.offset) > mParams.corridor || s < t - 0.5f || s >= t + 0.5f)
                  continue;
                if(std::abs(line.normal.dot(mDirection[ku])) < mCosTol)
                  continue;
                mStamp[ku] = mStampNow;
                mRun.push_back(ku);
                lo = std::min(lo, s);
                hi = std::max(hi, s);
                any = true;
              }
            }
          }
          return any;
        };
        auto inside = [&](float t) {
          const Point<float, 2> q = foot + t * along;
          return q[0] >= float(mRange[0].min()) - 1 && q[0] <= float(mRange[0].max()) + 1 && q[1] >= float(mRange[1].min()) - 1
            && q[1] <= float(mRange[1].max()) + 1;
        };
        visit(t0);
        for(const float dir : {1.0f, -1.0f}) {
          float last = t0;
          for(float t = t0 + dir; inside(t) && std::abs(t - last) <= mParams.maxGap + 1; t += dir)
            if(visit(t))
              last = dir > 0 ? hi : lo;
        }
        // The seed's own edgel may sit off a line through its bin's centre; it is the line's either way.
        if(mStamp[seed] != mStampNow) {
          mStamp[seed] = mStampNow;
          mRun.push_back(seed);
        }
        return {lo, hi};
      }

      //! Trace, fit, and trace again along the fit; the segment if long enough.
      std::optional<HoughSegment> trace(uint32_t seed, const Line &hough)
      {
        Line line = hough;
        std::vector<Point<float, 2>> points;
        std::optional<float> rms;
        std::pair<float, float> span;
        for(int pass = 0; pass < 2; ++pass) {
          span = collect(seed, line);
          if(span.second - span.first < mParams.minLength || mRun.size() < 3)
            return std::nullopt;
          points.clear();
          for(uint32_t k : mRun)
            points.push_back(mEdgels[k].at);
          Line2ABC<float> fitted;
          rms = fit(fitted, points);
          if(!rms)
            return std::nullopt;
          line = {Vector<float, 2>(fitted.A(), fitted.B()), -fitted.C()};
        }
        HoughSegment segment;
        Vector<float, 2> grad = Vector<float, 2>::Zero();
        for(uint32_t k : mRun)
          grad += mEdgels[k].grad;
        segment.normal = line.normal;
        segment.offset = line.offset;
        if(segment.normal.dot(grad) < 0) {
          segment.normal = -segment.normal;
          segment.offset = -segment.offset;
        }
        const Vector<float, 2> along(-segment.normal[1], segment.normal[0]);
        float lo = std::numeric_limits<float>::max(), hi = std::numeric_limits<float>::lowest();
        for(const auto &p : points) {
          lo = std::min(lo, along.dot(p));
          hi = std::max(hi, along.dot(p));
        }
        if(hi - lo < mParams.minLength || float(mRun.size()) < mParams.minFill * (hi - lo))
          return std::nullopt;
        segment.start = segment.offset * segment.normal + lo * along;
        segment.end = segment.offset * segment.normal + hi * along;
        segment.rms = *rms;
        segment.support = mRun.size();
        return segment;
      }

      EdgeLineParams mParams;
      IndexRange<2> mRange;
      Array<int, 2> mHead;
      std::vector<int> mNext;
      std::vector<Edgel> mEdgels;
      std::vector<Vector<float, 2>> mDirection;
      std::vector<int> mCentreBin;
      std::vector<uint8_t> mState;
      std::vector<uint32_t> mStamp;
      uint32_t mStampNow = 0;
      std::vector<uint32_t> mRun;
      Point<float, 2> mOrigin;
      int mThetaBins = 0;
      float mThetaStep = 0;
      int mRhoHalf = 0;
      int mRhoBins = 0;
      int mWindow = 0;
      float mCosTol = 0;
      std::vector<Vector<float, 2>> mNormals;
      std::vector<int> mAccumulator;
      std::vector<double> mVoteChance;
      std::vector<int> mThresholds;
      std::size_t mVotes = 0;
    };
  }// namespace

  std::vector<HoughSegment> houghSegments(const std::vector<Edgel> &edgels, const IndexRange<2> &range, const EdgeLineParams &params)
  {
    if(!(params.angleResolution > 0) || !(params.distanceResolution > 0) || !(params.corridor > 0) || !(params.maxGap >= 0)
       || !(params.angleTolerance >= 0))
      throw std::invalid_argument("houghSegments: resolutions and corridor must be positive, maxGap and angleTolerance not negative");
    if(range.empty() || edgels.empty())
      return {};
    Engine engine(edgels, range, params);
    return engine.run();
  }

  std::vector<HoughSegment> houghSegments(const std::vector<EdgeChain> &chains, const IndexRange<2> &range, const EdgeLineParams &params)
  {
    std::vector<Edgel> edgels;
    for(const auto &chain : chains)
      edgels.insert(edgels.end(), chain.edgels.begin(), chain.edgels.end());
    return houghSegments(edgels, range, params);
  }

}// namespace Ravl2
