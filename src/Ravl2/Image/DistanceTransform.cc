
#include "Ravl2/Image/DistanceTransform.hh"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <span>

namespace Ravl2::detail
{
  void rowSquaredDistances(double *row, size_t width)
  {
    // The nearest 0 at or before each pixel, then at or after it.
    constexpr double inf = std::numeric_limits<double>::infinity();
    std::ptrdiff_t last = -1;
    for(size_t c = 0; c < width; c++) {
      if(row[c] == 0.0)
        last = static_cast<std::ptrdiff_t>(c);
      else if(last >= 0)
        row[c] = static_cast<double>(static_cast<std::ptrdiff_t>(c) - last);
    }
    last = -1;
    for(size_t i = width; i-- > 0;) {
      if(row[i] == 0.0) {
        last = static_cast<std::ptrdiff_t>(i);
        continue;
      }
      const double before = row[i];// the distance back, or infinity
      const double after = last >= 0 ? static_cast<double>(last - static_cast<std::ptrdiff_t>(i)) : inf;
      const double d = std::min(before, after);
      row[i] = d * d;
    }
  }

  void squaredDistanceFromCost(Array<float, 2> &out, DistanceTransformWorkspace &workspace)
  {
    const IndexRange<2> range = workspace.mCost.range();
    if(out.range() != range)
      out = Array<float, 2>(range, uninitialised);
    if(range.empty())
      return;
    const auto width = static_cast<size_t>(range[1].size());
    const auto height = static_cast<size_t>(range[0].size());
    const int c0 = range[1].min();
    const int r0 = range[0].min();
    // mCost holds the distances along rows already; along each column then gives the distance in 2D.
    std::vector<double> &line = workspace.mLine;
    std::vector<double> &result = workspace.mOut;

    // Along each column, a block of columns at a time so the rows are read in runs.
    constexpr size_t block = 8;
    line.resize(block * height);
    result.resize(height);
    for(size_t first = 0; first < width; first += block) {
      const size_t count = std::min(block, width - first);
      for(size_t i = 0; i < height; i++) {
        const double *row = &workspace.mCost[r0 + static_cast<int>(i)][c0] + first;
        for(size_t j = 0; j < count; j++)
          line[j * height + i] = row[j];
      }
      for(size_t j = 0; j < count; j++) {
        squaredDistance1d(result, {}, std::span<const double>(line.data() + j * height, height), workspace.mScratch);
        const int c = c0 + static_cast<int>(first + j);
        for(size_t i = 0; i < height; i++)
          out[r0 + static_cast<int>(i)][c] = static_cast<float>(result[i]);
      }
    }
  }

  void combineSignedDistance(Array<float, 2> &out, const DistanceTransformWorkspace &workspace, SignedDistanceT measure)
  {
    const IndexRange<2> &range = out.range();
    if(range.empty())
      return;
    // From centre to centre, the nearest pixel of the other kind is at least 1 away; the edge between them half a
    // pixel nearer.
    const float shift = measure == SignedDistanceT::ToSurface ? 0.5f : 0.0f;
    const auto width = static_cast<size_t>(range[1].size());
    for(int r : range[0]) {
      float *toInside = &out[r][range[1].min()];
      const float *toOutside = &workspace.mOther[r][range[1].min()];
      for(size_t c = 0; c < width; c++) {
        const bool inside = toInside[c] == 0.0f;
        toInside[c] = inside ? -(std::sqrt(toOutside[c]) - shift) : std::sqrt(toInside[c]) - shift;
      }
    }
  }

}// namespace Ravl2::detail
