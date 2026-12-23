// This file is part of RAVL2, Recognition And Vision Library 2
// MIT licence.

#include "Ravl2/Image/Morphology.hh"

#include <algorithm>
#include <tuple>
#include <cstdint>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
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

  }// namespace

  //! The element's plan and the row buffers, kept between calls (assign/resize reuse their capacity).
  template <typename PixelT>
  struct MorphologyWorkspace<PixelT>::Buffers {
    struct Key {
      int colMin = 0, colMax = 0, row = 0;
    };
    //! Consecutive element rows sharing a run of columns: image rows r + top .. r + top + length - 1.
    struct Block {
      int top = 0;
      int length = 0;
    };
    //! A run of columns: image columns c + lo .. c + hi, its blocks blocks[blockBegin .. blockEnd).
    struct Group {
      int lo = 0, hi = 0;
      int first = 0, last = 0;// image rows reached, relative to the output row
      std::size_t blockBegin = 0, blockEnd = 0;
    };
    //! A group, for short elements: its rows laneRows[rowBegin .. rowEnd), its padded row lanePadded[i].
    struct Lane {
      std::size_t from = 0, skip = 0, copied = 0, w = 1;
      std::size_t rowBegin = 0, rowEnd = 0;
    };
    std::vector<Key> keys;
    std::vector<Block> blocks;
    std::vector<Group> groups;
    std::vector<Lane> lanes;
    std::vector<int> laneRows;
    std::vector<std::vector<PixelT>> lanePadded;
    std::vector<const PixelT *> src;
    std::vector<PixelT> bufferA, bufferB, rowBest, padded, forward, backward, horizontal, rowsForward, rowsBackward;
  };

  template <typename PixelT>
  MorphologyWorkspace<PixelT>::MorphologyWorkspace()
      : mBuffers(std::make_unique<Buffers>())
  {}

  template <typename PixelT>
  MorphologyWorkspace<PixelT>::~MorphologyWorkspace() = default;

  template <typename PixelT>
  MorphologyWorkspace<PixelT>::MorphologyWorkspace(MorphologyWorkspace &&) noexcept = default;

  template <typename PixelT>
  MorphologyWorkspace<PixelT> &MorphologyWorkspace<PixelT>::operator=(MorphologyWorkspace &&) noexcept = default;

  namespace
  {
    //! dilate (sign -1, Max: image at p - d) or erode (sign +1, Min: image at p + d), into 'out', which has the
    //! image's range and shares no pixels with it.
    template <typename OpT, typename PixelT>
    RAVL2_MORPHOLOGY_INLINE void morphBody(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int sign,
                                           typename MorphologyWorkspace<PixelT>::Buffers &buf)
    {
      const IndexRange<2> range = image.range();
      if(range.empty())
        return;
      const PixelT identity = OpT::identity();
      const int height = range[0].size();
      const auto width = std::size_t(range[1].size());

      // The element's rows by their run of columns, in blocks of consecutive rows.
      auto &keys = buf.keys;
      keys.clear();
      for(const auto &run : element.runs())
        keys.push_back({run.colMin, run.colMax, run.row});
      std::sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) {
        return std::tie(a.colMin, a.colMax, a.row) < std::tie(b.colMin, b.colMax, b.row);
      });
      auto &blocks = buf.blocks;
      auto &groups = buf.groups;
      blocks.clear();
      groups.clear();
      for(std::size_t k0 = 0; k0 < keys.size();) {
        std::size_t k1 = k0;
        while(k1 < keys.size() && keys[k1].colMin == keys[k0].colMin && keys[k1].colMax == keys[k0].colMax)
          ++k1;
        typename MorphologyWorkspace<PixelT>::Buffers::Group g;
        g.lo = sign > 0 ? keys[k0].colMin : -keys[k0].colMax;
        g.hi = sign > 0 ? keys[k0].colMax : -keys[k0].colMin;
        g.blockBegin = blocks.size();
        for(std::size_t k = k0; k < k1;) {
          std::size_t e = k;
          while(e + 1 < k1 && keys[e + 1].row == keys[e].row + 1)
            ++e;
          const int a = keys[k].row, b = keys[e].row;
          blocks.push_back({sign > 0 ? a : -b, b - a + 1});
          k = e + 1;
        }
        g.blockEnd = blocks.size();
        g.first = blocks[g.blockBegin].top;
        g.last = g.first;
        for(std::size_t bi = g.blockBegin; bi < g.blockEnd; ++bi) {
          g.first = std::min(g.first, blocks[bi].top);
          g.last = std::max(g.last, blocks[bi].top + blocks[bi].length - 1);
        }
        groups.push_back(g);
        k0 = k1;
      }
      const IndexRange<2> extent = element.range();
      buf.rowBest.resize(width);

      // Short elements, row by row: for each run of columns, the best of the image rows it takes (one pass, straight
      // into its padded row), then the best along that row into the output (stored by the first run, folded in by
      // the rest), so each output row is written once or twice and no strip of rows is kept.
      if(extent[0].size() <= 5) {
        auto &lanes = buf.lanes;
        auto &laneRows = buf.laneRows;
        lanes.clear();
        laneRows.clear();
        if(buf.lanePadded.size() < groups.size())
          buf.lanePadded.resize(groups.size());
        for(std::size_t gi = 0; gi < groups.size(); ++gi) {
          const auto &g = groups[gi];
          typename MorphologyWorkspace<PixelT>::Buffers::Lane lane;
          lane.w = std::size_t(g.hi - g.lo + 1);
          auto &padded = buf.lanePadded[gi];
          padded.assign(width + lane.w - 1, identity);// identity beyond the image's columns, set once
          lane.from = std::size_t(std::clamp(-g.lo, 0, int(padded.size())));
          lane.skip = std::size_t(std::clamp(g.lo, 0, int(width)));
          lane.copied = std::min(width - lane.skip, padded.size() - lane.from);
          lane.rowBegin = laneRows.size();
          for(std::size_t bi = g.blockBegin; bi < g.blockEnd; ++bi)
            for(int d = 0; d < blocks[bi].length; ++d)
              laneRows.push_back(blocks[bi].top + d);
          lane.rowEnd = laneRows.size();
          lanes.push_back(lane);
        }
        auto &src = buf.src;
        for(int r = 0; r < height; ++r) {
          PixelT *o = &out[range[0].min() + r][range[1].min()];
          bool written = false;
          for(std::size_t li = 0; li < lanes.size(); ++li) {
            const auto &lane = lanes[li];
            src.clear();
            for(std::size_t k = lane.rowBegin; k < lane.rowEnd; ++k) {
              const int sRow = r + laneRows[k];
              if(sRow >= 0 && sRow < height)
                src.push_back(&image[range[0].min() + sRow][range[1].min()] + lane.skip);
            }
            if(src.empty())
              continue;
            auto &padded = buf.lanePadded[li];
            PixelT *mid = padded.data() + lane.from;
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
            const PixelT *pr = padded.data();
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
                  slidingBest<OpT>(buf.rowBest.data(), pr, width, lane.w, buf.bufferA, buf.bufferB);
                  foldInto<OpT>(o, buf.rowBest.data(), width);
                } else
                  slidingBest<OpT>(o, pr, width, lane.w, buf.bufferA, buf.bufferB);
                break;
            }
            written = true;
          }
          if(!written)
            std::fill_n(o, width, identity);
        }
        return;
      }

      // Strips of output rows, so the horizontal bests of the rows a strip reaches stay in cache; strips at least
      // twice the element's height, so rows worked out twice (where strips' reaches overlap) stay few.
      const int strip = std::max(32, 2 * extent[0].size());
      auto &padded = buf.padded;
      auto &horizontal = buf.horizontal;
      auto &rowsForward = buf.rowsForward;
      auto &rowsBackward = buf.rowsBackward;
      auto &rowBest = buf.rowBest;
      for(int r0 = 0; r0 < height; r0 += strip) {
        const int r1 = std::min(height, r0 + strip);
        for(int r = r0; r < r1; ++r)
          std::fill_n(&out[range[0].min() + r][range[1].min()], width, identity);
        for(const auto &g : groups) {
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
            slidingBest<OpT>(&horizontal[std::size_t(sIdx - s0) * width], padded.data(), width, w, buf.forward, buf.backward);
          }
          auto hRow = [&](int sIdx) -> const PixelT * {
            return (sIdx >= s0 && sIdx <= s1) ? &horizontal[std::size_t(sIdx - s0) * width] : nullptr;
          };
          for(std::size_t bi = g.blockBegin; bi < g.blockEnd; ++bi) {
            const auto block = blocks[bi];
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
    }

    template <typename OpT, typename PixelT>
    void morphPlain(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int sign,
                    typename MorphologyWorkspace<PixelT>::Buffers &buf)
    {
      morphBody<OpT>(out, image, element, sign, buf);
    }

#if RAVL2_MORPHOLOGY_AVX2
    template <typename OpT, typename PixelT>
    [[gnu::target("avx2")]] void morphAvx2(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int sign,
                                           typename MorphologyWorkspace<PixelT>::Buffers &buf)
    {
      morphBody<OpT>(out, image, element, sign, buf);
    }

    bool haveAvx2()
    {
      static const bool has = __builtin_cpu_supports("avx2") != 0;
      return has;
    }
#endif

    template <typename OpT, typename PixelT>
    void morph(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int sign,
               typename MorphologyWorkspace<PixelT>::Buffers &buf)
    {
#if RAVL2_MORPHOLOGY_AVX2
      if(haveAvx2()) {
        morphAvx2<OpT>(out, image, element, sign, buf);
        return;
      }
#endif
      morphPlain<OpT>(out, image, element, sign, buf);
    }

    //! 'a' given 'range', reallocated (uninitialised) only if its range differs.
    template <typename PixelT>
    void fitRange(Array<PixelT, 2> &a, const IndexRange<2> &range)
    {
      if(a.range() != range)
        a = Array<PixelT, 2>(range, uninitialised);
    }

    //! Whether the pixels of 'a' and 'b' may share memory (their address spans overlap).
    template <typename PixelT>
    bool overlaps(const Array<PixelT, 2> &a, const Array<PixelT, 2> &b)
    {
      if(a.range().empty() || b.range().empty())
        return false;
      auto span = [](const Array<PixelT, 2> &x) {
        const IndexRange<2> &rg = x.range();
        std::uintptr_t lo = std::numeric_limits<std::uintptr_t>::max(), hi = 0;
        for(int r : {rg[0].min(), rg[0].max()})
          for(int c : {rg[1].min(), rg[1].max()}) {
            const auto at = reinterpret_cast<std::uintptr_t>(&x[r][c]);
            lo = std::min(lo, at);
            hi = std::max(hi, at + sizeof(PixelT));
          }
        return std::pair(lo, hi);
      };
      const auto [aLo, aHi] = span(a);
      const auto [bLo, bHi] = span(b);
      return aLo < bHi && bLo < aHi;
    }

    //! The operation 'iterations' times from 'image' into 'out', through workspace stages 'stageA' and 'stageA' + 1.
    template <typename OpT, typename PixelT>
    void repeatedInto(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int sign, int iterations,
                      MorphologyWorkspace<PixelT> &workspace, std::size_t stageA)
    {
      if(iterations < 0)
        throw std::invalid_argument("Morphology: iterations must not be negative");
      if(element.empty())
        throw std::invalid_argument("Morphology: the structuring element is empty");
      const IndexRange<2> range = image.range();
      if(iterations == 0) {
        if(!overlaps(out, image)) {
          fitRange(out, range);
          copy(out, image);
        } else if(out.range() != range || &out[range[0].min()][range[1].min()] != &image[range[0].min()][range[1].min()]) {
          Array<PixelT, 2> &tmp = workspace.stage(stageA);
          fitRange(tmp, range);
          copy(tmp, image);
          fitRange(out, range);
          copy(out, tmp);
        }
        return;
      }
      const Array<PixelT, 2> *current = &image;
      for(int i = 0; i < iterations; ++i) {
        // A stage that isn't 'current' (which is the image, or the other stage).
        Array<PixelT, 2> &stage = workspace.stage(stageA + std::size_t(i % 2));
        const bool last = i + 1 == iterations;
        if(last && !overlaps(out, *current)) {
          fitRange(out, range);
          morph<OpT>(out, *current, element, sign, workspace.buffers());
          return;
        }
        fitRange(stage, range);
        morph<OpT>(stage, *current, element, sign, workspace.buffers());
        current = &stage;
      }
      // The result is in a stage: 'out' overlapped what the last pass read.
      fitRange(out, range);
      copy(out, *current);
    }
  }// namespace

  template <typename PixelT>
  void dilate(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
              int iterations)
  {
    repeatedInto<Max<PixelT>>(out, image, element, -1, iterations, workspace, 0);
  }

  template <typename PixelT>
  void erode(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
             int iterations)
  {
    repeatedInto<Min<PixelT>>(out, image, element, 1, iterations, workspace, 0);
  }

  template <typename PixelT>
  void open(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
            int iterations)
  {
    // Eroded into stage 2, through stages 0 and 1; then dilated from there into 'out'.
    repeatedInto<Min<PixelT>>(workspace.stage(2), image, element, 1, iterations, workspace, 0);
    repeatedInto<Max<PixelT>>(out, workspace.stage(2), element, -1, iterations, workspace, 0);
  }

  template <typename PixelT>
  void close(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
             int iterations)
  {
    repeatedInto<Max<PixelT>>(workspace.stage(2), image, element, -1, iterations, workspace, 0);
    repeatedInto<Min<PixelT>>(out, workspace.stage(2), element, 1, iterations, workspace, 0);
  }

  template <typename PixelT>
  void dilate(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    MorphologyWorkspace<PixelT> workspace;
    dilate(out, image, element, workspace, iterations);
  }

  template <typename PixelT>
  void erode(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    MorphologyWorkspace<PixelT> workspace;
    erode(out, image, element, workspace, iterations);
  }

  template <typename PixelT>
  void open(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    MorphologyWorkspace<PixelT> workspace;
    open(out, image, element, workspace, iterations);
  }

  template <typename PixelT>
  void close(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    MorphologyWorkspace<PixelT> workspace;
    close(out, image, element, workspace, iterations);
  }

  template <typename PixelT>
  Array<PixelT, 2> dilate(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    Array<PixelT, 2> out;
    dilate(out, image, element, iterations);
    return out;
  }

  template <typename PixelT>
  Array<PixelT, 2> erode(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    Array<PixelT, 2> out;
    erode(out, image, element, iterations);
    return out;
  }

  template <typename PixelT>
  Array<PixelT, 2> open(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    Array<PixelT, 2> out;
    open(out, image, element, iterations);
    return out;
  }

  template <typename PixelT>
  Array<PixelT, 2> close(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations)
  {
    Array<PixelT, 2> out;
    close(out, image, element, iterations);
    return out;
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

#define RAVL2_MORPHOLOGY_INSTANTIATE(PixelT)                                                                                          \
  template class MorphologyWorkspace<PixelT>;                                                                                         \
  template Array<PixelT, 2> dilate(const Array<PixelT, 2> &, const StructuringElement &, int);                                        \
  template Array<PixelT, 2> erode(const Array<PixelT, 2> &, const StructuringElement &, int);                                         \
  template Array<PixelT, 2> open(const Array<PixelT, 2> &, const StructuringElement &, int);                                          \
  template Array<PixelT, 2> close(const Array<PixelT, 2> &, const StructuringElement &, int);                                         \
  template void dilate(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int); \
  template void erode(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);  \
  template void open(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);   \
  template void close(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);  \
  template void dilate(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                \
  template void erode(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                 \
  template void open(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                  \
  template void close(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);
  RAVL2_MORPHOLOGY_INSTANTIATE(uint8_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(uint16_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(int16_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(int32_t)
  RAVL2_MORPHOLOGY_INSTANTIATE(float)
  RAVL2_MORPHOLOGY_INSTANTIATE(double)
#undef RAVL2_MORPHOLOGY_INSTANTIATE

}// namespace Ravl2
