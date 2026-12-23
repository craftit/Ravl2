
#include "Ravl2/Image/Remap.hh"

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

}// namespace Ravl2
