
#include "Ravl2/Image/Remap.hh"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace Ravl2
{
  RemapTable::RemapTable(const RemapMap &map)
      : mEntries(map.range(), uninitialised)
  {
    const IndexRange<2> &range = map.range();
    if(range.empty())
      return;
    // Points further out than this are no point: well beyond any image, and int32 safe.
    constexpr float limit = float(1 << 30);
    const auto width = static_cast<size_t>(range[1].size());
    for(int r : range[0]) {
      const Point<float, 2> *points = &map[r][range[1].min()];
      Entry *entries = &mEntries[r][range[1].min()];
      for(size_t c = 0; c < width; c++) {
        const float pr = points[c][0];
        const float pc = points[c][1];
        Entry &e = entries[c];
        // NaN fails these.
        if(!(pr > -limit && pr < limit && pc > -limit && pc < limit)) {
          e = Entry {};
          continue;
        }
        const double fr = std::floor(double(pr));
        const double fc = std::floor(double(pc));
        e.row = static_cast<int32_t>(fr);
        e.col = static_cast<int32_t>(fc);
        // Truncated: a fraction of at least a half is at least half the scale, so nearest stays exact.
        e.rowFraction = static_cast<uint16_t>((double(pr) - fr) * fractionScale);
        e.colFraction = static_cast<uint16_t>((double(pc) - fc) * fractionScale);
      }
    }
  }

  namespace
  {
    constexpr int kScale = RemapTable::fractionScale;
    constexpr int kShift = 2 * RemapTable::fractionBits;
    constexpr int kRound = 1 << (kShift - 1);

    //! The blend of remapBlend() for one channel: exact in 32 bits (255 * 2^22 + 2^21 < 2^31).
    inline int blendByte(int a, int b, int c, int d, int u, int t)
    {
      const int top = a * (kScale - t) + b * t;
      const int bottom = c * (kScale - t) + d * t;
      return (top * (kScale - u) + bottom * u + kRound) >> kShift;
    }

    //! A pixel at the source's edge, or outside it: neighbours outside count as 'outside'.
    template <size_t ChannelsN>
    void edgePixel(uint8_t *out, const RemapTable::Entry &e, const detail::RemapBytes &s, const uint8_t *outside)
    {
      const int64_t r0 = e.row;
      const int64_t c0 = e.col;
      if(e.row == RemapTable::noPoint || r0 < int64_t(s.rowMin) - 1 || r0 > s.rowMax || c0 < int64_t(s.colMin) - 1 || c0 > s.colMax) {
        for(size_t k = 0; k < ChannelsN; k++)
          out[k] = outside[k];
        return;
      }
      auto pixel = [&](int64_t r, int64_t c) -> const uint8_t * {
        if(r < s.rowMin || r > s.rowMax || c < s.colMin || c > s.colMax)
          return outside;
        return s.base + std::ptrdiff_t(r - s.rowMin) * s.rowStride + std::ptrdiff_t(c - s.colMin) * std::ptrdiff_t(ChannelsN);
      };
      const uint8_t *a = pixel(r0, c0);
      const uint8_t *b = pixel(r0, c0 + 1);
      const uint8_t *c = pixel(r0 + 1, c0);
      const uint8_t *d = pixel(r0 + 1, c0 + 1);
      for(size_t k = 0; k < ChannelsN; k++)
        out[k] = uint8_t(blendByte(a[k], b[k], c[k], d[k], e.rowFraction, e.colFraction));
    }

    //! A row, a block of pixels at a time: copy the four neighbours of each, channels in the pixel's own order, and
    //! each pixel's fractions once per channel, then blend the block in one loop over its bytes, which vectorises.
    template <size_t ChannelsN>
    [[gnu::always_inline]] inline void rowBilinear(uint8_t *out, const RemapTable::Entry *entries, size_t width, const detail::RemapBytes &s,
                                                   const uint8_t *outside)
    {
      constexpr size_t block = 64;
      constexpr size_t bytes = block * ChannelsN;
      // One element more, for whole-word copies of 3-byte pixels (the last word's top byte is spare).
      alignas(64) uint8_t a[bytes + 1] = {};
      alignas(64) uint8_t b[bytes + 1] = {};
      alignas(64) uint8_t c[bytes + 1] = {};
      alignas(64) uint8_t d[bytes + 1] = {};
      alignas(64) uint16_t u[bytes + 1] = {};
      alignas(64) uint16_t t[bytes + 1] = {};
      alignas(64) uint8_t result[bytes];
      bool interior[block];
      for(size_t first = 0; first < width; first += block) {
        const size_t count = std::min(block, width - first);
        bool all = true;
        for(size_t i = 0; i < count; i++) {
          const RemapTable::Entry &e = entries[first + i];
          const bool in = e.row >= s.rowMin && e.row < s.rowMax && e.col >= s.colMin && e.col < s.colMax;
          interior[i] = in;
          all = all && in;
          if(!in)
            continue;
          const uint8_t *top = s.base + std::ptrdiff_t(e.row - s.rowMin) * s.rowStride + std::ptrdiff_t(e.col - s.colMin) * std::ptrdiff_t(ChannelsN);
          const uint8_t *bottom = top + s.rowStride;
          const size_t at = i * ChannelsN;
          if constexpr(ChannelsN == 3 && std::endian::native == std::endian::little) {
            // Each pixel as one word: bytes 0 to 3 of the pair, or 2 to 5 shifted down (both within the pair).
            const auto word = [](const uint8_t *p) {
              uint32_t w;
              std::memcpy(&w, p, 4);
              return w;
            };
            const uint32_t wa = word(top);
            const uint32_t wb = word(top + 2) >> 8;
            const uint32_t wc = word(bottom);
            const uint32_t wd = word(bottom + 2) >> 8;
            std::memcpy(a + at, &wa, 4);
            std::memcpy(b + at, &wb, 4);
            std::memcpy(c + at, &wc, 4);
            std::memcpy(d + at, &wd, 4);
            const uint64_t wu = uint64_t(e.rowFraction) * 0x0001000100010001u;
            const uint64_t wt = uint64_t(e.colFraction) * 0x0001000100010001u;
            std::memcpy(u + at, &wu, 8);
            std::memcpy(t + at, &wt, 8);
          } else {
            for(size_t k = 0; k < ChannelsN; k++) {
              a[at + k] = top[k];
              b[at + k] = top[ChannelsN + k];
              c[at + k] = bottom[k];
              d[at + k] = bottom[ChannelsN + k];
              u[at + k] = e.rowFraction;
              t[at + k] = e.colFraction;
            }
          }
        }
        for(size_t i = 0; i < bytes; i++)
          result[i] = uint8_t(blendByte(a[i], b[i], c[i], d[i], u[i], t[i]));
        uint8_t *to = out + first * ChannelsN;
        if(all) {
          std::memcpy(to, result, count * ChannelsN);
          continue;
        }
        for(size_t i = 0; i < count; i++) {
          if(interior[i])
            std::memcpy(to + i * ChannelsN, result + i * ChannelsN, ChannelsN);
          else
            edgePixel<ChannelsN>(to + i * ChannelsN, entries[first + i], s, outside);
        }
      }
    }

    //! A row of nearest samples, a block at a time: the byte offset of each pixel's source (or -1 for outside) in a
    //! loop that vectorises, then the copies.
    template <size_t BytesN>
    [[gnu::always_inline]] inline void rowNearest(uint8_t *out, const RemapTable::Entry *entries, size_t width, const detail::RemapBytes &s,
                                                  const uint8_t *outside)
    {
      constexpr size_t block = 128;
      constexpr int half = RemapTable::fractionScale / 2;
      alignas(64) int32_t offset[block];
      // In unsigned 32 bits: a row (or col) outside, noPoint included, wraps to at least the count.
      const auto rows = uint32_t(s.rowMax - s.rowMin + 1);
      const auto cols = uint32_t(s.colMax - s.colMin + 1);
      const auto stride = int32_t(s.rowStride);
      for(size_t first = 0; first < width; first += block) {
        const size_t count = std::min(block, width - first);
        const RemapTable::Entry *e = entries + first;
        if constexpr(sizeof(RemapTable::Entry) == 12 && std::endian::native == std::endian::little) {
          // The entries as words (row, col, both fractions), so the loop vectorises.
          alignas(64) uint32_t words[3 * block];
          std::memcpy(words, e, count * sizeof(RemapTable::Entry));
          for(size_t i = 0; i < count; i++) {
            const uint32_t fractions = words[3 * i + 2];
            // floor(p + 0.5): the next pixel when the fraction (below 2048) is at least a half, bit 10.
            const uint32_t nr = words[3 * i] + ((fractions >> (RemapTable::fractionBits - 1)) & 1u) - uint32_t(s.rowMin);
            const uint32_t nc = words[3 * i + 1] + ((fractions >> (16 + RemapTable::fractionBits - 1)) & 1u) - uint32_t(s.colMin);
            const bool in = nr < rows && nc < cols;
            offset[i] = in ? int32_t(nr) * stride + int32_t(nc) * int32_t(BytesN) : -1;
          }
        } else {
          for(size_t i = 0; i < count; i++) {
            // floor(p + 0.5): the next pixel when the fraction is at least a half.
            const uint32_t nr = uint32_t(e[i].row) + uint32_t(e[i].rowFraction >= half) - uint32_t(s.rowMin);
            const uint32_t nc = uint32_t(e[i].col) + uint32_t(e[i].colFraction >= half) - uint32_t(s.colMin);
            const bool in = nr < rows && nc < cols;
            offset[i] = in ? int32_t(nr) * stride + int32_t(nc) * int32_t(BytesN) : -1;
          }
        }
        uint8_t *to = out + first * BytesN;
        if constexpr(BytesN == 1 || BytesN == 2 || BytesN == 4 || BytesN == 8) {
          // As whole words: read pixel (rowMin, colMin) for points outside, then take 'outside' instead.
          using WordT = std::conditional_t<BytesN == 1, uint8_t, std::conditional_t<BytesN == 2, uint16_t, std::conditional_t<BytesN == 4, uint32_t, uint64_t>>>;
          WordT none;
          std::memcpy(&none, outside, BytesN);
          for(size_t i = 0; i < count; i++) {
            WordT value;
            std::memcpy(&value, s.base + std::max(offset[i], 0), BytesN);
            value = offset[i] >= 0 ? value : none;
            std::memcpy(to + i * BytesN, &value, BytesN);
          }
        } else {
          for(size_t i = 0; i < count; i++) {
            const uint8_t *from = offset[i] >= 0 ? s.base + offset[i] : outside;
            std::memcpy(to + i * BytesN, from, BytesN);
          }
        }
      }
    }

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__AVX2__)
#define RAVL2_REMAP_CLONES [[gnu::target_clones("avx2", "default")]]
#else
#define RAVL2_REMAP_CLONES
#endif

    RAVL2_REMAP_CLONES void rowBilinear1(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowBilinear<1>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowBilinear2(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowBilinear<2>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowBilinear3(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowBilinear<3>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowBilinear4(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowBilinear<4>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowNearest1(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowNearest<1>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowNearest2(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowNearest<2>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowNearest3(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowNearest<3>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowNearest4(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowNearest<4>(out, e, w, s, o);
    }
    RAVL2_REMAP_CLONES void rowNearest8(uint8_t *out, const RemapTable::Entry *e, size_t w, const detail::RemapBytes &s, const uint8_t *o)
    {
      rowNearest<8>(out, e, w, s, o);
    }
#undef RAVL2_REMAP_CLONES
  }// namespace

  void detail::remapRowBilinearBytes(uint8_t *out, const RemapTable::Entry *entries, size_t width, const RemapBytes &source, const uint8_t *outside)
  {
    switch(source.channels) {
      case 1: rowBilinear1(out, entries, width, source, outside); break;
      case 2: rowBilinear2(out, entries, width, source, outside); break;
      case 3: rowBilinear3(out, entries, width, source, outside); break;
      case 4: rowBilinear4(out, entries, width, source, outside); break;
      default: break;
    }
  }

  void detail::remapRowNearestBytes(uint8_t *out, const RemapTable::Entry *entries, size_t width, const RemapBytes &source, const uint8_t *outside)
  {
    switch(source.channels) {
      case 1: rowNearest1(out, entries, width, source, outside); break;
      case 2: rowNearest2(out, entries, width, source, outside); break;
      case 3: rowNearest3(out, entries, width, source, outside); break;
      case 4: rowNearest4(out, entries, width, source, outside); break;
      case 8: rowNearest8(out, entries, width, source, outside); break;
      default: break;
    }
  }

}// namespace Ravl2
