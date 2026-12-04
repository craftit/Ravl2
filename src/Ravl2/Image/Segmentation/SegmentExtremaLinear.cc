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
    if(paddedArea > std::numeric_limits<uint32_t>::max())
      throw std::length_error("SegmentExtremaLinear: padded image is too large for 32-bit pixel offsets");

    constexpr uint8_t kAccessible = 0x01;
    constexpr uint8_t kAccumulated = 0x02;
    constexpr uint8_t kImageEdge = 0x04;
    constexpr uint8_t kDirectionMask = 0x38;
    constexpr unsigned kDirectionShift = 3;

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
    mLevelCounts.assign(size_t(this->mLimitMaxValue + 1), 0);
    const std::ptrdiff_t inputColStride = img.strides()[1];
    for(size_t row = 0; row < height; ++row) {
      const auto imageRow = range.min(0) + int(row);
      const auto imageCol = range.min(1);
      const PixelT *inputRow = &img[toIndex(imageRow, imageCol)];
      for(size_t col = 0; col < width; ++col) {
        const int value = static_cast<int>(inputRow[std::ptrdiff_t(col) * inputColStride]);
        const size_t offset = (row + 1) * stride + col + 1;
        Cell &cell = mCells[offset];
        if(value < 0)
          throw std::out_of_range("SegmentExtremaLinear: negative pixel values are not supported");
        if(value > this->mLimitMaxValue) {
          cell.mState = kAccessible;
          continue;
        }
        cell.mValue = static_cast<PixelT>(value);
        cell.mState = 0;
        if(row == 0 || row + 1 == height || col == 0 || col + 1 == width)
          cell.mState |= kImageEdge;
        this->mValueRange.involve(value);
        ++mLevelCounts[size_t(value)];
      }
    }
    if(this->mValueRange.empty())
      return;

    const size_t levelCount = mLevelCounts.size();
    mBucketStart.resize(levelCount + 1);
    mBucketStart[0] = 0;
    for(size_t level = 0; level < levelCount; ++level)
      mBucketStart[level + 1] = mBucketStart[level] + mLevelCounts[level];
    mBoundaryPixels.resize(mBucketStart.back());
    mBucketSize.assign(levelCount, 0);
    mLevelBitmap.assign((levelCount + 63) / 64, 0);
    int lowestBoundaryLevel = this->mLimitMaxValue + 1;
    const auto enqueue = [&](uint32_t offset, int level, uint8_t nextDirection) {
      const size_t index = size_t(level);
      assert(mBucketSize[index] < mLevelCounts[index]);
      mBoundaryPixels[mBucketStart[index] + mBucketSize[index]++] = offset;
      mLevelBitmap[index / 64] |= uint64_t(1) << (unsigned(level) % 64);
      lowestBoundaryLevel = std::min(lowestBoundaryLevel, level);
      mCells[offset].mState = uint8_t((mCells[offset].mState & ~kDirectionMask) | (nextDirection << kDirectionShift));
    };
    const auto nextBoundary = [&](int &level, uint32_t &offset) {
      if(lowestBoundaryLevel > this->mLimitMaxValue)
        return false;
      size_t word = size_t(lowestBoundaryLevel) / 64;
      uint64_t levels = mLevelBitmap[word] & (~uint64_t(0) << (unsigned(lowestBoundaryLevel) % 64));
      while(levels == 0) {
        if(++word >= mLevelBitmap.size())
          return false;
        levels = mLevelBitmap[word];
      }
      level = static_cast<int>(word * size_t(64) + size_t(std::countr_zero(levels)));
      uint32_t &size = mBucketSize[size_t(level)];
      assert(size != 0);
      offset = mBoundaryPixels[mBucketStart[size_t(level)] + --size];
      if(size == 0)
        mLevelBitmap[word] &= ~(uint64_t(1) << (unsigned(level) % 64));
      lowestBoundaryLevel = level;
      return true;
    };
    const auto mergeLabels = [&](uint32_t first, uint32_t second, int level) {
      if(first == 0)
        return second;
      if(second == 0 || first == second)
        return first;
      if(this->region(first).mTotal < this->region(second).mTotal)
        std::swap(first, second);
      this->closeRegion(second, first, level);
      return first;
    };
    const auto moveComponent = [&](std::vector<Component> &components, int level) {
      while(components.size() > 1 && level > components.back().mLevel) {
        const Component child = components.back();
        components.pop_back();
        Component &parent = components.back();
        if(level < parent.mLevel) {
          components.push_back({level, child.mLabel});
          return;
        }
        parent.mLabel = mergeLabels(child.mLabel, parent.mLabel, parent.mLevel);
      }
    };

    const std::ptrdiff_t neighbours[4] = {1, std::ptrdiff_t(stride), -1, -std::ptrdiff_t(stride)};
    if(mComponents.capacity() < 8)
      mComponents.reserve(8);
    for(size_t row = 0; row < height; ++row) {
      for(size_t col = 0; col < width; ++col) {
        uint32_t current = static_cast<uint32_t>((row + 1) * stride + col + 1);
        if((mCells[current].mState & kAccessible) != 0)
          continue;

        mCells[current].mState |= kAccessible;
        const int seedLevel = static_cast<int>(mCells[current].mValue);
        mComponents.clear();
        mComponents.push_back({this->mLimitMaxValue + 1, 0});
        mComponents.push_back({seedLevel, 0});
        int currentLevel = seedLevel;
        uint8_t direction = 0;

        while(true) {
          bool descended = false;
          for(; direction < 4; ++direction) {
            const uint32_t neighbour = static_cast<uint32_t>(std::ptrdiff_t(current) + neighbours[direction]);
            if((mCells[neighbour].mState & kAccessible) != 0)
              continue;
            mCells[neighbour].mState |= kAccessible;
            const int neighbourLevel = static_cast<int>(mCells[neighbour].mValue);
            if(neighbourLevel < currentLevel) {
              enqueue(current, currentLevel, uint8_t(direction + 1));
              mComponents.push_back({neighbourLevel, 0});
              current = neighbour;
              currentLevel = neighbourLevel;
              direction = 0;
              descended = true;
              break;
            }
            enqueue(neighbour, neighbourLevel, 0);
          }
          if(descended)
            continue;

          int labelledNeighbours = 0;
          for(const auto neighbourOffset : neighbours) {
            const uint32_t neighbour = static_cast<uint32_t>(std::ptrdiff_t(current) + neighbourOffset);
            if((mCells[neighbour].mState & kAccumulated) != 0)
              ++labelledNeighbours;
          }
          const int perimeterDelta = 4 - 2 * labelledNeighbours;
#ifndef NDEBUG
          assert(labelledNeighbours == 0 || mComponents.back().mLabel != 0);
#endif
          uint32_t activeLabel = mComponents.back().mLabel;
          if(activeLabel == 0) {
            const size_t pixelRow = size_t(current) / stride - 1;
            const size_t pixelCol = size_t(current) % stride - 1;
            const Index<2> seed {range.min(0) + int(pixelRow), range.min(1) + int(pixelCol)};
            activeLabel = this->newRegion(seed, currentLevel, perimeterDelta);
          } else {
            auto &activeRegion = this->region(activeLabel);
            ++activeRegion.hist()[currentLevel].mArea;
            activeRegion.hist()[currentLevel].mPerimeter += perimeterDelta;
            ++activeRegion.mTotal;
            activeRegion.mPerimeter += perimeterDelta;
          }
          if((mCells[current].mState & kImageEdge) != 0)
            this->region(activeLabel).mTouchLevel = std::min(this->region(activeLabel).mTouchLevel, currentLevel);
          mComponents.back().mLabel = activeLabel;
          mCells[current].mState |= kAccumulated;

          int nextLevel = 0;
          uint32_t nextOffset = 0;
          if(!nextBoundary(nextLevel, nextOffset))
            break;
          currentLevel = nextLevel;
          current = nextOffset;
          direction = uint8_t((mCells[current].mState & kDirectionMask) >> kDirectionShift);
          moveComponent(mComponents, currentLevel);
        }

        while(mComponents.size() > 1) {
          const Component child = mComponents.back();
          mComponents.pop_back();
          Component &parent = mComponents.back();
          parent.mLabel = mergeLabels(child.mLabel, parent.mLabel, this->mValueRange.max());
        }
      }
    }
  }

  template class SegmentExtremaLinear<uint8_t>;
  template class SegmentExtremaLinear<uint16_t>;
}// namespace Ravl2