// This file is part of RAVL2, Recognition And Vision Library 2
// MIT licence.

#include "Ravl2/Image/Morphology.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace Ravl2
{
  StructuringElement::StructuringElement(std::vector<Run> runs)
  {
    for(const Run &run : runs)
      if(run.colMax < run.colMin)
        throw std::invalid_argument("StructuringElement: a run's colMax is less than its colMin");
    std::sort(runs.begin(), runs.end(), [](const Run &a, const Run &b) { return a.row != b.row ? a.row < b.row : a.colMin < b.colMin; });
    for(const Run &run : runs) {
      if(!mRuns.empty() && mRuns.back().row == run.row && run.colMin <= mRuns.back().colMax + 1) {
        mRuns.back().colMax = std::max(mRuns.back().colMax, run.colMax);
        continue;
      }
      mRuns.push_back(run);
    }
  }

  StructuringElement StructuringElement::rectangle(const IndexRange<2> &offsets)
  {
    std::vector<Run> runs;
    for(int r : offsets[0])
      runs.push_back({r, offsets[1].min(), offsets[1].max()});
    return StructuringElement(std::move(runs));
  }

  StructuringElement StructuringElement::rectangle(int rows, int cols)
  {
    if(rows <= 0 || cols <= 0)
      return {};
    return rectangle(IndexRange<2>({{-(rows / 2), rows - 1 - rows / 2}, {-(cols / 2), cols - 1 - cols / 2}}));
  }

  StructuringElement StructuringElement::ellipse(int rows, int cols)
  {
    // As OpenCV's getStructuringElement(MORPH_ELLIPSE): anchor at the centre (size / 2), each row's half width
    // c * sqrt(1 - dy^2 / r^2) rounded to nearest.
    if(rows <= 0 || cols <= 0)
      return {};
    const int r = rows / 2, c = cols / 2;
    const double invR2 = r > 0 ? 1.0 / (double(r) * double(r)) : 0;
    std::vector<Run> runs;
    for(int i = 0; i < rows; ++i) {
      const int dy = i - r;
      if(std::abs(dy) > r)
        continue;
      const int dx = int(std::lround(double(c) * std::sqrt(double(r * r - dy * dy) * invR2)));
      const int j1 = std::max(c - dx, 0), j2 = std::min(c + dx + 1, cols);
      if(j2 > j1)
        runs.push_back({dy, j1 - c, j2 - 1 - c});
    }
    return StructuringElement(std::move(runs));
  }

  StructuringElement StructuringElement::cross(int rows, int cols)
  {
    if(rows <= 0 || cols <= 0)
      return {};
    const int r = rows / 2, c = cols / 2;
    std::vector<Run> runs;
    for(int i = 0; i < rows; ++i)
      runs.push_back(i == r ? Run {0, -c, cols - 1 - c} : Run {i - r, 0, 0});
    return StructuringElement(std::move(runs));
  }

  StructuringElement StructuringElement::disc(float radius)
  {
    if(!(radius >= 0))
      return {};
    const int n = int(std::floor(radius));
    const double r2 = double(radius) * double(radius) * (1 + 1e-9);
    std::vector<Run> runs;
    for(int dy = -n; dy <= n; ++dy) {
      const int dx = int(std::floor(std::sqrt(std::max(0.0, r2 - double(dy) * double(dy)))));
      runs.push_back({dy, -dx, dx});
    }
    return StructuringElement(std::move(runs));
  }

  StructuringElement StructuringElement::fromMask(const Array<uint8_t, 2> &mask, const Index<2> &anchor)
  {
    std::vector<Run> runs;
    for(int r : mask.range(0)) {
      int start = 0;
      bool in = false;
      for(int c : mask.range(1)) {
        const bool set = mask[r][c] != 0;
        if(set && !in)
          start = c;
        if(!set && in)
          runs.push_back({r - anchor[0], start - anchor[1], c - 1 - anchor[1]});
        in = set;
      }
      if(in)
        runs.push_back({r - anchor[0], start - anchor[1], mask.range(1).max() - anchor[1]});
    }
    return StructuringElement(std::move(runs));
  }

  std::size_t StructuringElement::size() const
  {
    std::size_t n = 0;
    for(const Run &run : mRuns)
      n += std::size_t(run.colMax - run.colMin + 1);
    return n;
  }

  IndexRange<2> StructuringElement::range() const
  {
    if(mRuns.empty())
      return {};
    int r0 = mRuns.front().row, r1 = mRuns.back().row, c0 = mRuns.front().colMin, c1 = mRuns.front().colMax;
    for(const Run &run : mRuns) {
      c0 = std::min(c0, run.colMin);
      c1 = std::max(c1, run.colMax);
    }
    return IndexRange<2>({{r0, r1}, {c0, c1}});
  }

  StructuringElement StructuringElement::reflected() const
  {
    std::vector<Run> runs;
    for(const Run &run : mRuns)
      runs.push_back({-run.row, -run.colMax, -run.colMin});
    return StructuringElement(std::move(runs));
  }

// The row loops are compiled twice on x86-64 (GCC, Clang): as built, and for AVX2, chosen when the program runs.
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#define RAVL2_MORPHOLOGY_AVX2 1
#define RAVL2_MORPHOLOGY_INLINE [[gnu::always_inline]] inline
#else
#define RAVL2_MORPHOLOGY_AVX2 0
#define RAVL2_MORPHOLOGY_INLINE inline
#endif

  namespace
  {
    template <typename PixelT>
    struct Max {
      static PixelT identity() { return std::numeric_limits<PixelT>::has_infinity ? -std::numeric_limits<PixelT>::infinity() : std::numeric_limits<PixelT>::lowest(); }
      static PixelT best(PixelT a, PixelT b) { return a < b ? b : a; }
    };

    template <typename PixelT>
    struct Min {
      static PixelT identity() { return std::numeric_limits<PixelT>::has_infinity ? std::numeric_limits<PixelT>::infinity() : std::numeric_limits<PixelT>::max(); }
      static PixelT best(PixelT a, PixelT b) { return b < a ? b : a; }
    };

    //! o[i] = best(o[i], a[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void foldInto(PixelT *__restrict o, const PixelT *__restrict a, std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(o[i], a[i]);
    }

    //! o[i] = best(o[i], a[i], b[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void foldInto2(PixelT *__restrict o, const PixelT *__restrict a, const PixelT *__restrict b, std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(o[i], OpT::best(a[i], b[i]));
    }

    //! o[i] = best(o[i], a[i], b[i], c[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void foldInto3(PixelT *__restrict o, const PixelT *__restrict a, const PixelT *__restrict b, const PixelT *__restrict c,
                                           std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(o[i], OpT::best(a[i], OpT::best(b[i], c[i])));
    }

    //! o[i] = best(o[i], a[i], b[i], c[i], d[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void foldInto4(PixelT *__restrict o, const PixelT *__restrict a, const PixelT *__restrict b, const PixelT *__restrict c,
                                           const PixelT *__restrict d, std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(o[i], OpT::best(OpT::best(a[i], b[i]), OpT::best(c[i], d[i])));
    }

    //! o[i] = best(a[i], b[i], c[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void bestOf3(PixelT *__restrict o, const PixelT *__restrict a, const PixelT *__restrict b, const PixelT *__restrict c,
                                         std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(a[i], OpT::best(b[i], c[i]));
    }

    //! o[i] = best(a[i], b[i], c[i], d[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void bestOf4(PixelT *__restrict o, const PixelT *__restrict a, const PixelT *__restrict b, const PixelT *__restrict c,
                                         const PixelT *__restrict d, std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(OpT::best(a[i], b[i]), OpT::best(c[i], d[i]));
    }

    //! o[i] = best(a[i], b[i]) for i < n.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void bestOf(PixelT *__restrict o, const PixelT *a, const PixelT *b, std::size_t n)
    {
      for(std::size_t i = 0; i < n; ++i)
        o[i] = OpT::best(a[i], b[i]);
    }

    //! out[k] = best of in[k .. k + w - 1] for k < n, 'in' holding n + w - 1 values. By doubling: bests of 2, 4,
    //! 8 ... neighbours, then the best of two overlapping spans; log2(w) + 1 passes, each vectorised (a running best
    //! as van Herk's is serial).
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void slidingBest(PixelT *__restrict out, const PixelT *__restrict in, std::size_t n, std::size_t w,
                                             std::vector<PixelT> &bufferA, std::vector<PixelT> &bufferB)
    {
      if(w <= 2) {
        if(w == 1)
          std::copy(in, in + n, out);
        else
          bestOf<OpT>(out, in, in + 1, n);
        return;
      }
      std::size_t len = n + w - 1;
      bufferA.resize(len);
      bufferB.resize(len);
      const PixelT *src = in;
      PixelT *dst = bufferA.data();
      PixelT *spare = bufferB.data();
      std::size_t span = 1;
      // src[i] is the best of in[i .. i + span - 1], for i < len.
      while(span * 2 <= w) {
        len -= span;
        bestOf<OpT>(dst, src, src + span, len);
        span *= 2;
        src = dst;
        std::swap(dst, spare);
      }
      bestOf<OpT>(out, src, src + (w - span), n);
    }

    //! dilate (sign -1, Max: image at p - d) or erode (sign +1, Min: image at p + d).
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE Array<PixelT, 2> morphBody(const Array<PixelT, 2> &image, const StructuringElement &element, int sign)
    {
      if(element.empty())
        throw std::invalid_argument("Morphology: the structuring element is empty");
      const IndexRange<2> range = image.range();
      Array<PixelT, 2> out(range, uninitialised);
      if(range.empty())
        return out;
      const PixelT identity = OpT::identity();
      const int height = range[0].size();
      const auto width = std::size_t(range[1].size());

      // The element's rows by their run of columns, in blocks of consecutive rows. For output (r, c) a group takes
      // image columns c + lo .. c + hi, and a block image rows r + top .. r + top + length - 1.
      struct Block {
        int top = 0;
        int length = 0;
      };
      struct Group {
        int lo = 0, hi = 0;
        int first = 0, last = 0;// image rows reached, relative to the output row
        std::vector<Block> blocks;
      };
      std::map<std::pair<int, int>, std::vector<int>> byColumns;
      for(const auto &run : element.runs())
        byColumns[{run.colMin, run.colMax}].push_back(run.row);
      std::vector<Group> groups;
      for(auto &[cols, rows] : byColumns) {
        Group g;
        g.lo = sign > 0 ? cols.first : -cols.second;
        g.hi = sign > 0 ? cols.second : -cols.first;
        std::sort(rows.begin(), rows.end());
        for(std::size_t k = 0; k < rows.size();) {
          std::size_t e = k;
          while(e + 1 < rows.size() && rows[e + 1] == rows[e] + 1)
            ++e;
          const int a = rows[k], b = rows[e];
          g.blocks.push_back({sign > 0 ? a : -b, b - a + 1});
          k = e + 1;
        }
        g.first = g.blocks.front().top;
        g.last = g.first;
        for(const Block &block : g.blocks) {
          g.first = std::min(g.first, block.top);
          g.last = std::max(g.last, block.top + block.length - 1);
        }
        groups.push_back(std::move(g));
      }
      const IndexRange<2> extent = element.range();

      // Short elements, row by row: for each run of columns, the best of the image rows it takes (one pass, straight
      // into its padded row), then the best along that row into the output (stored by the first run, folded in by
      // the rest), so each output row is written once or twice and no strip of rows is kept.
      if(extent[0].size() <= 5) {
        struct Lane {
          std::vector<PixelT> padded;// identity beyond the image's columns, set once
          std::size_t from = 0, skip = 0, copied = 0, w = 1;
          std::vector<int> rows;// image rows, relative to the output row
        };
        std::vector<Lane> lanes;
        for(const Group &g : groups) {
          Lane lane;
          lane.w = std::size_t(g.hi - g.lo + 1);
          lane.padded.assign(width + lane.w - 1, identity);
          lane.from = std::size_t(std::clamp(-g.lo, 0, int(lane.padded.size())));
          lane.skip = std::size_t(std::clamp(g.lo, 0, int(width)));
          lane.copied = std::min(width - lane.skip, lane.padded.size() - lane.from);
          for(const Block &block : g.blocks)
            for(int d = 0; d < block.length; ++d)
              lane.rows.push_back(block.top + d);
          lanes.push_back(std::move(lane));
        }
        std::vector<const PixelT *> src;
        std::vector<PixelT> bufferA, bufferB, rowBest(width);
        for(int r = 0; r < height; ++r) {
          PixelT *o = &out[range[0].min() + r][range[1].min()];
          bool written = false;
          for(Lane &lane : lanes) {
            src.clear();
            for(int dr : lane.rows) {
              const int sRow = r + dr;
              if(sRow >= 0 && sRow < height)
                src.push_back(&image[range[0].min() + sRow][range[1].min()] + lane.skip);
            }
            if(src.empty())
              continue;
            PixelT *mid = lane.padded.data() + lane.from;
            const std::size_t m = lane.copied;
            switch(src.size()) {
              case 1: std::copy(src[0], src[0] + m, mid); break;
              case 2: bestOf<OpT>(mid, src[0], src[1], m); break;
              case 3: bestOf3<OpT>(mid, src[0], src[1], src[2], m); break;
              default:
                bestOf4<OpT>(mid, src[0], src[1], src[2], src[3], m);
                for(std::size_t k = 4; k < src.size(); ++k)
                  foldInto<OpT>(mid, src[k], m);
                break;
            }
            const PixelT *pr = lane.padded.data();
            switch(lane.w) {
              case 1:
                if(written)
                  foldInto<OpT>(o, pr, width);
                else
                  std::copy(pr, pr + width, o);
                break;
              case 2:
                if(written)
                  foldInto2<OpT>(o, pr, pr + 1, width);
                else
                  bestOf<OpT>(o, pr, pr + 1, width);
                break;
              case 3:
                if(written)
                  foldInto3<OpT>(o, pr, pr + 1, pr + 2, width);
                else
                  bestOf3<OpT>(o, pr, pr + 1, pr + 2, width);
                break;
              case 4:
                if(written)
                  foldInto4<OpT>(o, pr, pr + 1, pr + 2, pr + 3, width);
                else
                  bestOf4<OpT>(o, pr, pr + 1, pr + 2, pr + 3, width);
                break;
              default:
                if(written) {
                  slidingBest<OpT>(rowBest.data(), pr, width, lane.w, bufferA, bufferB);
                  foldInto<OpT>(o, rowBest.data(), width);
                } else
                  slidingBest<OpT>(o, pr, width, lane.w, bufferA, bufferB);
                break;
            }
            written = true;
          }
          if(!written)
            std::fill_n(o, width, identity);
        }
        return out;
      }

      // Strips of output rows, so the horizontal bests of the rows a strip reaches stay in cache; strips at least
      // twice the element's height, so rows worked out twice (where strips' reaches overlap) stay few.
      const int strip = std::max(32, 2 * extent[0].size());
      std::vector<PixelT> padded, forward, backward, horizontal, rowsForward, rowsBackward, rowBest(width);
      for(int r0 = 0; r0 < height; r0 += strip) {
        const int r1 = std::min(height, r0 + strip);
        for(int r = r0; r < r1; ++r)
          std::fill_n(&out[range[0].min() + r][range[1].min()], width, identity);
        for(const Group &g : groups) {
          // Horizontal bests of image rows r0 + first .. r1 - 1 + last (those in the image), at hRow(s).
          const int s0 = std::max(0, r0 + g.first), s1 = std::min(height - 1, r1 - 1 + g.last);
          if(s1 < s0)
            continue;
          const auto w = std::size_t(g.hi - g.lo + 1);
          padded.assign(width + w - 1, identity);
          const std::size_t from = std::size_t(std::clamp(-g.lo, 0, int(padded.size())));
          const std::size_t skip = std::size_t(std::clamp(g.lo, 0, int(width)));
          const std::size_t copied = std::min(width - skip, padded.size() - from);
          horizontal.resize(std::size_t(s1 - s0 + 1) * width);
          for(int sIdx = s0; sIdx <= s1; ++sIdx) {
            const PixelT *row = &image[range[0].min() + sIdx][range[1].min()];
            std::copy(row + skip, row + skip + copied, padded.begin() + std::ptrdiff_t(from));
            slidingBest<OpT>(&horizontal[std::size_t(sIdx - s0) * width], padded.data(), width, w, forward, backward);
          }
          auto hRow = [&](int sIdx) -> const PixelT * {
            return (sIdx >= s0 && sIdx <= s1) ? &horizontal[std::size_t(sIdx - s0) * width] : nullptr;
          };
          for(const Block &block : g.blocks) {
            if(block.length <= 4) {
              // Each output row once, with the best of up to four rows (those in the image).
              for(int r = r0; r < r1; ++r) {
                std::array<const PixelT *, 4> src {};
                std::size_t count = 0;
                for(int d = 0; d < block.length; ++d)
                  if(const PixelT *row = hRow(r + block.top + d))
                    src[count++] = row;
                PixelT *o = &out[range[0].min() + r][range[1].min()];
                switch(count) {
                  case 1: foldInto<OpT>(o, src[0], width); break;
                  case 2: foldInto2<OpT>(o, src[0], src[1], width); break;
                  case 3: foldInto3<OpT>(o, src[0], src[1], src[2], width); break;
                  case 4:
                    foldInto2<OpT>(o, src[0], src[1], width);
                    foldInto2<OpT>(o, src[2], src[3], width);
                    break;
                  default: break;
                }
              }
              continue;
            }
            // Running bests down blocks of 'length' rows, over rows (r0 + top) .. (r1 - 1 + top + length - 1).
            const auto L = std::size_t(block.length);
            const std::size_t padRows = std::size_t(r1 - r0) + L - 1;
            rowsForward.resize(padRows * width);
            rowsBackward.resize(padRows * width);
            auto source = [&](std::size_t i) { return hRow(r0 + block.top + int(i)); };
            auto copyOrFill = [&](PixelT *dst, const PixelT *src) {
              if(src != nullptr)
                std::copy(src, src + width, dst);
              else
                std::fill_n(dst, width, identity);
            };
            for(std::size_t b0 = 0; b0 < padRows; b0 += L) {
              const std::size_t b1 = std::min(b0 + L, padRows);
              copyOrFill(&rowsForward[b0 * width], source(b0));
              for(std::size_t i = b0 + 1; i < b1; ++i) {
                if(const PixelT *src = source(i))
                  bestOf<OpT>(&rowsForward[i * width], &rowsForward[(i - 1) * width], src, width);
                else
                  copyOrFill(&rowsForward[i * width], &rowsForward[(i - 1) * width]);
              }
              copyOrFill(&rowsBackward[(b1 - 1) * width], source(b1 - 1));
              for(std::size_t i = b1 - 1; i > b0; --i) {
                if(const PixelT *src = source(i - 1))
                  bestOf<OpT>(&rowsBackward[(i - 1) * width], &rowsBackward[i * width], src, width);
                else
                  copyOrFill(&rowsBackward[(i - 1) * width], &rowsBackward[i * width]);
              }
            }
            for(int r = r0; r < r1; ++r) {
              const auto k = std::size_t(r - r0);
              bestOf<OpT>(rowBest.data(), &rowsBackward[k * width], &rowsForward[(k + L - 1) * width], width);
              foldInto<OpT>(&out[range[0].min() + r][range[1].min()], rowBest.data(), width);
            }
          }
        }
      }
      return out;
    }

    template <typename OpT, typename PixelT>
    Array<PixelT, 2> morphPlain(const Array<PixelT, 2> &image, const StructuringElement &element, int sign)
    {
      return morphBody<OpT>(image, element, sign);
    }

#if RAVL2_MORPHOLOGY_AVX2
    template <typename OpT, typename PixelT>
    [[gnu::target("avx2")]] Array<PixelT, 2> morphAvx2(const Array<PixelT, 2> &image, const StructuringElement &element, int sign)
    {
      return morphBody<OpT>(image, element, sign);
    }

    bool haveAvx2()
    {
      static const bool has = __builtin_cpu_supports("avx2") != 0;
      return has;
    }
#endif

    template <typename OpT, typename PixelT>
    Array<PixelT, 2> morph(const Array<PixelT, 2> &image, const StructuringElement &element, int sign)
    {
#if RAVL2_MORPHOLOGY_AVX2
      if(haveAvx2())
        return morphAvx2<OpT>(image, element, sign);
#endif
      return morphPlain<OpT>(image, element, sign);
    }
  }// namespace

  namespace
  {
    template <typename OpT, typename PixelT>
    Array<PixelT, 2> repeated(const Array<PixelT, 2> &image, const StructuringElement &element, int sign, int iterations)
    {
      if(iterations < 0)
        throw std::invalid_argument("Morphology: iterations must not be negative");
      if(element.empty())
        throw std::invalid_argument("Morphology: the structuring element is empty");
      if(iterations == 0)
        return clone(image);
      Array<PixelT, 2> out = morph<OpT>(image, element, sign);
      for(int i = 1; i < iterations; ++i)
        out = morph<OpT>(out, element, sign);
      return out;
    }
  }// namespace

  template <typename PixelT>
  Array<PixelT, 2> dilate(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    return repeated<Max<PixelT>>(image, element, -1, iterations);
  }

  template <typename PixelT>
  Array<PixelT, 2> erode(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    return repeated<Min<PixelT>>(image, element, 1, iterations);
  }

  template <typename PixelT>
  Array<PixelT, 2> open(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    return dilate(erode(image, element, iterations), element, iterations);
  }

  template <typename PixelT>
  Array<PixelT, 2> close(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    return erode(dilate(image, element, iterations), element, iterations);
  }

  namespace
  {
    //! Each rectangle moved by every offset in 'offsets' (Minkowski sum), as a set.
    IndexRangeSet<2> sum(const IndexRangeSet<2> &set, const IndexRange<2> &offsets)
    {
      IndexRangeSet<2> out;
      for(const auto &rect : set)
        if(!rect.empty())
          out = out.add(IndexRange<2>({{rect[0].min() + offsets[0].min(), rect[0].max() + offsets[0].max()},
                                       {rect[1].min() + offsets[1].min(), rect[1].max() + offsets[1].max()}}));
      return out;
    }

    IndexRange<2> negated(const IndexRange<2> &offsets)
    {
      return IndexRange<2>({{-offsets[0].max(), -offsets[0].min()}, {-offsets[1].max(), -offsets[1].min()}});
    }
  }// namespace

  IndexRangeSet<2> dilate(const IndexRangeSet<2> &set, const IndexRange<2> &offsets)
  {
    if(offsets.empty())
      throw std::invalid_argument("Morphology: the offsets are empty");
    // p is in the dilation if p - d is in the set for some d: p = s + d.
    return sum(set, offsets);
  }

  IndexRangeSet<2> erode(const IndexRangeSet<2> &set, const IndexRange<2> &offsets)
  {
    if(offsets.empty())
      throw std::invalid_argument("Morphology: the offsets are empty");
    IndexRangeSet<2> nonEmpty;
    for(const auto &rect : set)
      if(!rect.empty())
        nonEmpty.push_back(rect);
    if(nonEmpty.empty())
      return {};
    // p is in the erosion unless p + d is outside the set for some d: p in (outside) - offsets. p + offsets.min()
    // must be in the set, so p is within its bounds moved back by offsets.min(); from there p + d reaches over the
    // bounds widened by the offsets' extent.
    const IndexRange<2> bounds = nonEmpty.enclosingRange();
    const IndexRange<2> candidates({{bounds[0].min() - offsets[0].min(), bounds[0].max() - offsets[0].min()},
                                    {bounds[1].min() - offsets[1].min(), bounds[1].max() - offsets[1].min()}});
    const IndexRange<2> reach({{bounds[0].min(), bounds[0].max() + offsets[0].max() - offsets[0].min()},
                               {bounds[1].min(), bounds[1].max() + offsets[1].max() - offsets[1].min()}});
    const IndexRangeSet<2> outside = nonEmpty.subtractFrom(reach);
    return IndexRangeSet<2>(candidates).subtract(sum(outside, negated(offsets)));
  }

  IndexRangeSet<2> open(const IndexRangeSet<2> &set, const IndexRange<2> &offsets)
  {
    return dilate(erode(set, offsets), offsets);
  }

  IndexRangeSet<2> close(const IndexRangeSet<2> &set, const IndexRange<2> &offsets)
  {
    return erode(dilate(set, offsets), offsets);
  }

#define RAVL2_MORPHOLOGY_INSTANTIATE(PixelT)                                                   \
  template Array<PixelT, 2> dilate(const Array<PixelT, 2> &, const StructuringElement &, int); \
  template Array<PixelT, 2> erode(const Array<PixelT, 2> &, const StructuringElement &, int);  \
  template Array<PixelT, 2> open(const Array<PixelT, 2> &, const StructuringElement &, int);   \
  template Array<PixelT, 2> close(const Array<PixelT, 2> &, const StructuringElement &, int);
  RAVL2_MORPHOLOGY_INSTANTIATE(uint8_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(uint16_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(int16_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(int32_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(float)
  RAVL2_MORPHOLOGY_INSTANTIATE(double)
#undef RAVL2_MORPHOLOGY_INSTANTIATE

}// namespace Ravl2
