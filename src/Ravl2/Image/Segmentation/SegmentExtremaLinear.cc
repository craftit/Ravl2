// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2026
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html

#include <algorithm>
#include <cassert>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

#include "Ravl2/Image/Segmentation/SegmentExtremaLinear.hh"

namespace Ravl2
{
  template <class PixelT>
  std::vector<Boundary> SegmentExtremaLinear<PixelT>::apply(const Array<PixelT, 2> &img)
  {
    if(img.range().empty())
      return {};
    generateRegions(img);
    this->thresholds();
    return this->growRegionBoundary(img);
  }

  template <class PixelT>
  std::vector<Array<int, 2>> SegmentExtremaLinear<PixelT>::applyMask(const Array<PixelT, 2> &img)
  {
    if(img.range().empty())
      return {};
    generateRegions(img);
    this->thresholds();
    return this->growRegionMask(img);
  }

  template <class PixelT>
  void SegmentExtremaLinear<PixelT>::generateRegions(const Array<PixelT, 2> &img)
  {
    const auto &range = img.range();
    const size_t imageArea = static_cast<size_t>(range.area());
    if(imageArea > std::numeric_limits<uint32_t>::max())
      throw std::length_error("SegmentExtremaLinear: image is too large for 32-bit pixel offsets");

    const size_t width = static_cast<size_t>(range.size(1));
    const size_t height = static_cast<size_t>(range.size(0));
    const size_t stride = width + 2;
    if(height + 2 > std::numeric_limits<size_t>::max() / stride)
      throw std::length_error("SegmentExtremaLinear: padded image dimensions overflow");
    const size_t paddedArea = (height + 2) * stride;
    // Boundary entries pack the next exploration direction into the top bits of the offset.
    constexpr unsigned kDirectionShift = 29;
    constexpr uint32_t kOffsetMask = (uint32_t(1) << kDirectionShift) - 1;
    if(paddedArea > kOffsetMask)
      throw std::length_error("SegmentExtremaLinear: padded image is too large for 29-bit pixel offsets");

    constexpr uint8_t kAccessible = 0x01;
    constexpr uint8_t kAccumulated = 0x02;
    constexpr uint8_t kImageEdge = 0x04;

    this->setupRegions(range);
    this->mValueRange = IndexRange<1>::mostEmpty();
    this->mPerimeterExact = true;

    if(mRows != height || mColumns != width || mPaddedStride != stride) {
      mRows = height;
      mColumns = width;
      mPaddedStride = stride;
      mCells.resize(paddedArea);
      for(auto &cell : mCells)
        cell.mState = kAccessible;
    }

    // Copy the image into the padded cells and count pixels per level. PixelT is unsigned, so only
    // the upper limit needs checking. Edge rows and columns are handled separately so the interior
    // loop has no coordinate tests.
    const int limit = this->mLimitMaxValue;
    mLevelCounts.assign(size_t(limit + 1), 0);
    uint32_t *levelCounts = mLevelCounts.data();
    Cell *cells = mCells.data();
    const std::ptrdiff_t inputColStride = img.strides()[1];
    const auto copyPixel = [&](Cell &cell, PixelT value, uint8_t edgeState) {
      if(int(value) > limit) {
        cell.mState = kAccessible;
        return;
      }
      cell.mValue = value;
      cell.mState = edgeState;
      ++levelCounts[size_t(value)];
    };
    for(size_t row = 0; row < height; ++row) {
      const PixelT *inputRow = &img[toIndex(range.min(0) + int(row), range.min(1))];
      Cell *cellRow = cells + (row + 1) * stride + 1;
      if(row == 0 || row + 1 == height) {
        for(size_t col = 0; col < width; ++col)
          copyPixel(cellRow[col], inputRow[std::ptrdiff_t(col) * inputColStride], kImageEdge);
        continue;
      }
      copyPixel(cellRow[0], inputRow[0], kImageEdge);
      for(size_t col = 1; col + 1 < width; ++col)
        copyPixel(cellRow[col], inputRow[std::ptrdiff_t(col) * inputColStride], 0);
      if(width > 1)
        copyPixel(cellRow[width - 1], inputRow[std::ptrdiff_t(width - 1) * inputColStride], kImageEdge);
    }
    for(int level = 0; level <= limit; ++level) {
      if(levelCounts[level] != 0) {
        this->mValueRange.involve(level);
        break;
      }
    }
    if(this->mValueRange.empty())
      return;
    for(int level = limit; level >= 0; --level) {
      if(levelCounts[level] != 0) {
        this->mValueRange.involve(level);
        break;
      }
    }

    // Each pixel is on the boundary heap at most once, so per-level buckets sized by the level
    // counts are sufficient.
    const size_t levelCount = mLevelCounts.size();
    mBucketStart.resize(levelCount + 1);
    mBucketStart[0] = 0;
    for(size_t level = 0; level < levelCount; ++level)
      mBucketStart[level + 1] = mBucketStart[level] + levelCounts[level];
    mBoundaryPixels.resize(mBucketStart.back());
    mBucketTop.assign(mBucketStart.begin(), mBucketStart.end() - 1);
    mLevelBitmap.assign((levelCount + 63) / 64, 0);

    // Local copies of hot pointers; uint8_t state writes may otherwise force reloads of members.
    const uint32_t *bucketStart = mBucketStart.data();
    uint32_t *bucketTop = mBucketTop.data();
    uint32_t *boundaryPixels = mBoundaryPixels.data();
    uint64_t *levelBitmap = mLevelBitmap.data();
    const size_t bitmapWords = mLevelBitmap.size();
    int lowestBoundaryLevel = limit + 1;

    const auto enqueue = [&](uint32_t offset, int level, uint8_t nextDirection) {
      const size_t index = size_t(level);
      assert(bucketTop[index] < bucketStart[index + 1]);
      boundaryPixels[bucketTop[index]++] = offset | (uint32_t(nextDirection) << kDirectionShift);
      levelBitmap[index / 64] |= uint64_t(1) << (index % 64);
      lowestBoundaryLevel = std::min(lowestBoundaryLevel, level);
    };
    const auto nextBoundary = [&](int &level, uint32_t &entry) {
      if(lowestBoundaryLevel > limit)
        return false;
      size_t word = size_t(lowestBoundaryLevel) / 64;
      uint64_t levels = levelBitmap[word] & (~uint64_t(0) << (unsigned(lowestBoundaryLevel) % 64));
      while(levels == 0) {
        if(++word >= bitmapWords)
          return false;
        levels = levelBitmap[word];
      }
      const size_t index = word * size_t(64) + size_t(std::countr_zero(levels));
      level = static_cast<int>(index);
      entry = boundaryPixels[--bucketTop[index]];
      if(bucketTop[index] == bucketStart[index])
        levelBitmap[word] &= ~(uint64_t(1) << (index % 64));
      lowestBoundaryLevel = level;
      return true;
    };
    // Write a component's pending counts for its level into its region record.
    const auto flush = [&](Component &component) {
      if(component.mArea == 0 && !component.mTouched)
        return;
      assert(component.mLabel != 0);
      auto &regCounts = this->counts(component.mLabel);
      auto &stats = regCounts.mHist[component.mLevel];
      stats.mArea += component.mArea;
      stats.mPerimeter += component.mPerimeter;
      regCounts.mTotal += component.mArea;
      regCounts.mPerimeter += component.mPerimeter;
      if(component.mTouched)
        regCounts.mTouchLevel = std::min(regCounts.mTouchLevel, component.mLevel);
      component.mArea = 0;
      component.mPerimeter = 0;
      component.mTouched = false;
    };
    const auto mergeLabels = [&](uint32_t first, uint32_t second, int level) {
      if(first == 0)
        return second;
      if(second == 0 || first == second)
        return first;
      if(this->counts(first).mTotal < this->counts(second).mTotal)
        std::swap(first, second);
      this->closeRegion(second, first, level);
      return first;
    };
    auto &components = mComponents;
    const auto moveComponent = [&](int level) {
      while(components.size() > 1 && level > components.back().mLevel) {
        Component child = components.back();
        components.pop_back();
        flush(child);
        Component &parent = components.back();
        if(level < parent.mLevel) {
          components.push_back({level, child.mLabel});
          return;
        }
        flush(parent);
        parent.mLabel = mergeLabels(child.mLabel, parent.mLabel, parent.mLevel);
      }
    };

    const std::ptrdiff_t neighbours[4] = {1, std::ptrdiff_t(stride), -1, -std::ptrdiff_t(stride)};
    if(components.capacity() < 8)
      components.reserve(8);
    for(size_t row = 0; row < height; ++row) {
      uint32_t rowOffset = static_cast<uint32_t>((row + 1) * stride + 1);
      for(size_t col = 0; col < width; ++col) {
        uint32_t current = rowOffset + uint32_t(col);
        if((cells[current].mState & kAccessible) != 0)
          continue;

        cells[current].mState |= kAccessible;
        const int seedLevel = static_cast<int>(cells[current].mValue);
        components.clear();
        components.push_back({limit + 1, 0});
        components.push_back({seedLevel, 0});
        int currentLevel = seedLevel;
        uint8_t direction = 0;

        // Look at one neighbour; true if the flood descended into it (it is then the current pixel).
        const auto explore = [&](uint8_t neighbourDirection) {
          const uint32_t neighbour = static_cast<uint32_t>(std::ptrdiff_t(current) + neighbours[neighbourDirection]);
          if((cells[neighbour].mState & kAccessible) != 0)
            return false;
          cells[neighbour].mState |= kAccessible;
          const int neighbourLevel = static_cast<int>(cells[neighbour].mValue);
          if(neighbourLevel < currentLevel) {
            enqueue(current, currentLevel, uint8_t(neighbourDirection + 1));
            components.push_back({neighbourLevel, 0});
            current = neighbour;
            currentLevel = neighbourLevel;
            return true;
          }
          enqueue(neighbour, neighbourLevel, 0);
          return false;
        };
        while(true) {
          // The neighbours from the one a boundary entry resumes at, in order, unrolled.
          switch(direction) {
            case 0:
              if(explore(0)) {
                direction = 0;
                continue;
              }
              [[fallthrough]];
            case 1:
              if(explore(1)) {
                direction = 0;
                continue;
              }
              [[fallthrough]];
            case 2:
              if(explore(2)) {
                direction = 0;
                continue;
              }
              [[fallthrough]];
            case 3:
              if(explore(3)) {
                direction = 0;
                continue;
              }
              [[fallthrough]];
            default:
              break;
          }

          int labelledNeighbours = 0;
          for(const auto neighbourOffset : neighbours) {
            if((cells[std::ptrdiff_t(current) + neighbourOffset].mState & kAccumulated) != 0)
              ++labelledNeighbours;
          }
          const int perimeterDelta = 4 - 2 * labelledNeighbours;
          Component &top = components.back();
          assert(top.mLevel == currentLevel);
          assert(labelledNeighbours == 0 || top.mLabel != 0);
          if(top.mLabel == 0) {
            const size_t pixelRow = size_t(current) / stride - 1;
            const size_t pixelCol = size_t(current) % stride - 1;
            const Index<2> seed {range.min(0) + int(pixelRow), range.min(1) + int(pixelCol)};
            top.mLabel = this->newRegion(seed, currentLevel, perimeterDelta);
          } else {
            ++top.mArea;
            top.mPerimeter += perimeterDelta;
          }
          const uint8_t state = cells[current].mState;
          if((state & kImageEdge) != 0)
            top.mTouched = true;
          cells[current].mState = state | kAccumulated;

          int nextLevel = 0;
          uint32_t nextEntry = 0;
          if(!nextBoundary(nextLevel, nextEntry))
            break;
          current = nextEntry & kOffsetMask;
          direction = uint8_t(nextEntry >> kDirectionShift);
          if(nextLevel != currentLevel) {
            currentLevel = nextLevel;
            moveComponent(currentLevel);
          }
        }

        while(components.size() > 1) {
          Component child = components.back();
          components.pop_back();
          flush(child);
          Component &parent = components.back();
          flush(parent);
          parent.mLabel = mergeLabels(child.mLabel, parent.mLabel, this->mValueRange.max());
        }
      }
    }
  }

  template class SegmentExtremaLinear<uint8_t>;
  template class SegmentExtremaLinear<uint16_t>;
}// namespace Ravl2