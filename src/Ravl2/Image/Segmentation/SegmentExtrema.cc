// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Charles Galambos, based on code by Jiri Matas."

#include <stdexcept>
#include <limits>
#include <algorithm>
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Image/Segmentation/SegmentExtremaER.hh"
#include "Ravl2/ArrayIterZip.hh"

#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{

  //: Setup structures for a given image size.

  void SegmentExtremaBase::SetupImage(const IndexRange<2> &rect)
  {
    setupRegions(rect);
    IndexRange<2> imgRect = rect.expand(1);
    if(imgRect == mPixs.range())
      return;// Done already.

    if(static_cast<uint64_t>(imgRect.area()) > std::numeric_limits<uint32_t>::max())
      throw std::length_error("SegmentExtrema: image is too large for 32-bit pixel offsets");

    // Allocate region labels.
    mPixs = Array<uint32_t, 2>(imgRect);
    fill(mPixs, 0);
    mLabelsClear = true;
    mOrigin = &(mPixs[rect.min()]);
    mStride = mPixs.stride(0);

    if(mParent.size() < mRegionMap.size() + 1)
      mParent.resize(mRegionMap.size() + 1);
  }

  void SegmentExtremaCore::setupRegions(const IndexRange<2> &rect, size_t minCapacity)
  {
    mLabelAlloc = 0;
    if(mMaxSizeIsImageArea)
      mMaxSize = size_t(rect.area());
    if(rect.empty())
      return;
    // Regions are created only at pixels with no accumulated 4-neighbour, so their seeds form an
    // independent set on the 4-connected grid. Other traversals may request a larger capacity.
    const size_t regionCapacity = minCapacity != 0 ? minCapacity : size_t((rect.area() + 1) / 2);
    if(mRegionMap.size() < regionCapacity)
      mRegionMap.resize(regionCapacity);
    mRegionCounts.resize(mRegionMap.size() + 1);
  }

  uint32_t SegmentExtremaCore::newRegion(const Index<2> &seed, int level, int perimeterDelta)
  {
    if(mLabelAlloc >= mRegionMap.size())
      throw std::logic_error("SegmentExtrema: more regions than the region map allows");
    const uint32_t label = mLabelAlloc + 1;
    ExtremaRegion &newRegion = mRegionMap[mLabelAlloc++];
    RegionCounts &newCounts = counts(label);
    newCounts.mTotal = 1;
    newCounts.mPerimeter = perimeterDelta;
    newCounts.mTouchLevel = std::numeric_limits<int>::max();
    const int firstUnusedLevel = level + 1;
    if(newRegion.mHist == nullptr) {
      newRegion.mHist = popHist(firstUnusedLevel);
    } else {
      const int clearSize = (newRegion.mMaxValue + 1) - firstUnusedLevel;
      if(clearSize > 0)
        std::fill_n(&newRegion.hist()[firstUnusedLevel], clearSize, LevelStats {});
    }
#ifndef NDEBUG
    for(int i = firstUnusedLevel; i <= mValueRange.max(); ++i) {
      if(newRegion.hist()[i].mArea != 0 || newRegion.hist()[i].mPerimeter != 0) {
        SPDLOG_WARN("Non zero at {} Max={}", i, mValueRange.max());
        abort();
      }
    }
#endif
    newCounts.mHist = newRegion.hist();
    newRegion.mMinat = seed;
    newRegion.mMinValue = level;
    newRegion.mMaxValue = mValueRange.max();
    newRegion.hist()[level].mArea = 1;
    newRegion.hist()[level].mPerimeter = perimeterDelta;
    newRegion.mThresh.clear();
    newRegion.mClosed = nullptr;
    return label;
  }

  void SegmentExtremaCore::closeRegion(uint32_t fromLabel, uint32_t intoLabel, int level)
  {
    ExtremaRegion &oldRegion = region(fromLabel);
    ExtremaRegion &parentRegion = region(intoLabel);
    RegionCounts &oldCounts = counts(fromLabel);
    RegionCounts &parentCounts = counts(intoLabel);
    oldRegion.mMaxValue = level;
    oldRegion.mClosed = &parentRegion;
    parentCounts.mTouchLevel = std::min(parentCounts.mTouchLevel, oldCounts.mTouchLevel);

    if(oldRegion.mHist != nullptr
       && (oldCounts.mTotal < mMinSize || ((level - oldRegion.mMinValue) < mMinMargin))) {
      pushHist(std::move(oldRegion.mHist), level);
      oldCounts.mHist = nullptr;
    }

    parentCounts.mTotal += oldCounts.mTotal;
    parentCounts.mPerimeter += oldCounts.mPerimeter;
    parentCounts.mHist[level].mArea += oldCounts.mTotal;
    parentCounts.mHist[level].mPerimeter += oldCounts.mPerimeter;
  }

  void SegmentExtremaBase::preparePixelOrder()
  {
    for(size_t level = 0; level + 1 < mLevelStart.size(); ++level)
      mLevelStart[level + 1] += mLevelStart[level];

    mSortedPixels.resize(mLevelStart.back());
    mLevelWrite.resize(size_t(mLimitMaxValue + 1));
    for(size_t level = 0; level < mLevelWrite.size(); ++level)
      mLevelWrite[level] = mLevelStart[level + 1];
  }

  void SegmentExtremaBase::prepareEdgePixels()
  {
    mEdgeLevelStart.assign(size_t(mLimitMaxValue + 2), 0);
    for(const auto &edge : mEdgeScratch)
      ++mEdgeLevelStart[size_t(edge.mLevel + 1)];
    for(size_t level = 0; level + 1 < mEdgeLevelStart.size(); ++level)
      mEdgeLevelStart[level + 1] += mEdgeLevelStart[level];

    mEdgePixels.resize(mEdgeLevelStart.back());
    auto edgeWrite = mEdgeLevelStart;
    for(const auto &edge : mEdgeScratch)
      mEdgePixels[edgeWrite[size_t(edge.mLevel)]++] = edge.mOffset;
  }

  void SegmentExtremaBase::clearRoiLabels(const IndexRange<2> &imageRange, const IndexRangeSet<2> &roi)
  {
    for(auto rit : roi) {
      IndexRange<2> rng = rit;
      if(!rng.clipBy(imageRange) || rng.empty())
        continue;
      for(int row = rng.min(0); row <= rng.max(0); ++row) {
        for(int col = rng.min(1); col <= rng.max(1); ++col)
          mPixs[toIndex(row, col)] = 0;
      }
    }
    mLabelsClear = true;
  }

  //: Find matching label.
  // This looks at the region assosciated with a given pixel,
  // and resolves any merged regions to the current label.

  inline uint32_t SegmentExtremaBase::findLabel(uint32_t *pix)
  {
    uint32_t label = *pix;
    if(label == 0 || mParent[label] == 0)
      return label;
    uint32_t root = label;
    while(mParent[root] != 0)
      root = mParent[root];
    while(label != root) {
      uint32_t next = mParent[label];
      mParent[label] = root;
      label = next;
    }
    if(*pix != root)
      *pix = root;
    return root;
  }

  //: Find the number of distinct labels around the pixel 'pix'
  // This eliminates duplicate values by comparing each result to
  // those obtained previously.
  // Puts the results into 'labelArray' which must be at least 4 labels long.
  // The total number of labels found is returned.

  inline int SegmentExtremaBase::connectedLabels(uint32_t *pix, uint32_t *labelArray, int &labelledNeighbours)
  {
    //cerr << "SegmentExtremaBase::connectedLabels(), Pix=" << ((void *) pix) << "\n";
    int n = 0;
    labelledNeighbours = 0;
    const uint32_t raw1 = pix[1];
    const uint32_t raw2 = pix[mStride];
    const uint32_t raw3 = pix[-1];
    const uint32_t raw4 = pix[-mStride];
    labelledNeighbours = (raw1 != 0) + (raw2 != 0) + (raw3 != 0) + (raw4 != 0);

    const uint32_t l1 = raw1 == 0 ? 0 : findLabel(pix + 1);
    if(l1 != 0)
      labelArray[n++] = l1;

    const uint32_t l2 = raw2 == 0 ? 0 : (raw2 == raw1 ? l1 : findLabel(pix + mStride));
    if(l2 != 0 && l2 != l1)
      labelArray[n++] = l2;

    const uint32_t l3 = raw3 == 0 ? 0 : (raw3 == raw1 ? l1 : (raw3 == raw2 ? l2 : findLabel(pix - 1)));
    if(l3 != 0 && l3 != l1 && l3 != l2)
      labelArray[n++] = l3;

    const uint32_t l4 = raw4 == 0 ? 0 : (raw4 == raw1 ? l1 : (raw4 == raw2 ? l2 : (raw4 == raw3 ? l3 : findLabel(pix - mStride))));
    if(l4 != 0 && l4 != l1 && l4 != l2 && l4 != l3)
      labelArray[n++] = l4;
    return n;
  }

  inline uint32_t SegmentExtremaBase::addRegion(uint32_t *pix, int level, int perimeterDelta)
  {
    auto offset = pix - mOrigin;
    const Index<2> seed = toIndex((offset / mStride) + 1, (offset % mStride) + 1) + mPixs.range().min();
    const uint32_t label = newRegion(seed, level, perimeterDelta);
    *pix = label;
    mParent[label] = 0;
    ONDEBUG(SPDLOG_INFO("Region mMinat={} level={} Pix={} Offset={} Stride={} origin={}", region(label).mMinat, level, static_cast<void *>(pix), offset, mStride, static_cast<void *>(mOrigin)));
    RavlAssert(&mPixs[region(label).mMinat] == pix);
    return label;
  }

  //: Add pixel to region.

  inline void SegmentExtremaBase::addPixel(uint32_t *pix, int level, uint32_t regLabel, int perimeterDelta)
  {
    RegionCounts &regCounts = counts(regLabel);
    regCounts.mHist[level].mArea++;
    regCounts.mHist[level].mPerimeter += perimeterDelta;
    regCounts.mTotal++;
    regCounts.mPerimeter += perimeterDelta;
    *pix = regLabel;
  }

  //: Add pixel to region.

  inline uint32_t SegmentExtremaBase::mergeRegions(uint32_t *pix, int level, uint32_t *labels, int n, int perimeterDelta)
  {
    ONDEBUG(SPDLOG_INFO("mergeRegions() Pix={} Level={} N={}", static_cast<void *>(pix), level, n));
    auto maxValue = counts(labels[0]).mTotal;
    uint32_t maxLabel = labels[0];

    // Find largest region.
    int i;
    for(i = 1; i < n; i++) {
      auto tot = counts(labels[i]).mTotal;
      if(maxValue < tot) {
        maxLabel = labels[i];
        maxValue = tot;
      }
    }

    // Merge regions, and finalise
    for(i = 0; i < n; i++) {
      if(labels[i] == maxLabel)
        continue;
      mParent[labels[i]] = maxLabel;
      closeRegion(labels[i], maxLabel, level);
    }
    addPixel(pix, level, maxLabel, perimeterDelta);
    return maxLabel;
  }

  //: Generate regions.

  void SegmentExtremaBase::GenerateRegions()
  {
    if(mValueRange.empty())
      return;// Every pixel is above the value limit.
    int clevel = mValueRange.min();
    uint32_t labels[6];

    // For each grey level value in image.
    for(; clevel <= mValueRange.max(); clevel++) {
      const uint32_t levelStart = mLevelStart[size_t(clevel)];
      const uint32_t levelEnd = mLevelStart[size_t(clevel + 1)];
      for(uint32_t pixel = levelStart; pixel < levelEnd; ++pixel) {
        uint32_t *at = mOrigin + mSortedPixels[pixel];

        int labelledNeighbours = 0;
        int n = connectedLabels(at, labels, labelledNeighbours);
        const int perimeterDelta = 4 - 2 * labelledNeighbours;

        switch(n) {
          case 0:// Add a new region ?
            addRegion(at, clevel, perimeterDelta);
            break;

          case 1:// 1 adjacent region to this pixel.
            addPixel(at, clevel, labels[0], perimeterDelta);
            break;

          default:// 2 or more adjacent regions to merge.
            mergeRegions(at, clevel, labels, n, perimeterDelta);
            break;
        }
      }
      const uint32_t edgeStart = mEdgeLevelStart[size_t(clevel)];
      const uint32_t edgeEnd = mEdgeLevelStart[size_t(clevel + 1)];
      for(uint32_t edge = edgeStart; edge < edgeEnd; ++edge) {
        uint32_t label = findLabel(mOrigin + mEdgePixels[edge]);
        if(label != 0)
          counts(label).mTouchLevel = std::min(counts(label).mTouchLevel, clevel);
      }
    }
    ONDEBUG(SPDLOG_INFO("Regions labeled={}", mLabelAlloc));
  }

  template <class StatsT>
  void SegmentExtremaBase::generateRegions(StatsT &stats)
  {
    if(mValueRange.empty())
      return;// Every pixel is above the value limit.
    if constexpr(StatsT::kEnabled)
      stats.beginFrame(mRegionMap.size(), mLimitMaxValue, mStride, static_cast<size_t>(mPixs.range().area()));
    int clevel = mValueRange.min();
    uint32_t labels[6];

    // For each grey level value in image.
    for(; clevel <= mValueRange.max(); clevel++) {
      const uint32_t levelStart = mLevelStart[size_t(clevel)];
      const uint32_t levelEnd = mLevelStart[size_t(clevel + 1)];
      for(uint32_t pixel = levelStart; pixel < levelEnd; ++pixel) {
        uint32_t *at = mOrigin + mSortedPixels[pixel];
        // Got a standard pixel.
        // ONDEBUG(SPDLOG_INFO("Pixel={} Region={}", static_cast<void *>(at), static_cast<void *>(at->region)));

        // Look at the region membership of the pixels surrounding the new
        // one.  n is the number of different regions found.
        int labelledNeighbours = 0;
        int n = connectedLabels(at, labels, labelledNeighbours);
        const int perimeterDelta = 4 - 2 * labelledNeighbours;

        switch(n) {
          case 0:// Add a new region ?
          {
            const uint32_t label = addRegion(at, clevel, perimeterDelta);
            if constexpr(StatsT::kEnabled)
              stats.beginRegion(label, clevel, at - mOrigin);
            break;
          }

          case 1:// 1 adjacent region to this pixel.
            if constexpr(StatsT::kEnabled)
              stats.addPixel(labels[0], clevel, at - mOrigin);
            addPixel(at, clevel, labels[0], perimeterDelta);
            break;

          default:// 2 or more adjacent regions to merge.
          {
            const uint32_t maxLabel = mergeRegions(at, clevel, labels, n, perimeterDelta);
            if constexpr(StatsT::kEnabled) {
              for(int i = 0; i < n; ++i) {
                if(labels[i] != maxLabel)
                  stats.mergeInto(labels[i], maxLabel, clevel, region(labels[i]).mHist == nullptr);
              }
              stats.addPixel(maxLabel, clevel, at - mOrigin);
            }
            break;
          }
        }
      }
      const uint32_t edgeStart = mEdgeLevelStart[size_t(clevel)];
      const uint32_t edgeEnd = mEdgeLevelStart[size_t(clevel + 1)];
      for(uint32_t edge = edgeStart; edge < edgeEnd; ++edge) {
        uint32_t label = findLabel(mOrigin + mEdgePixels[edge]);
        if(label != 0)
          counts(label).mTouchLevel = std::min(counts(label).mTouchLevel, clevel);
      }
    }
    ONDEBUG(SPDLOG_INFO("Regions labeled={}", mLabelAlloc));
  }

  template void SegmentExtremaBase::generateRegions<ExtremaEulerStats>(ExtremaEulerStats &stats);

  //: Generate thresholds

  void SegmentExtremaCore::thresholds()
  {
    ONDEBUG(SPDLOG_INFO("Computing thresholds **********************************************"));
    assert(mLimitMaxValue + 2 < std::numeric_limits<int>::max());
    mThreshBuf.resize(size_t(mLimitMaxValue + 2));
    mCumHist.resize(size_t(mLimitMaxValue + 2));
    mCumPerimeter.resize(size_t(mLimitMaxValue + 2));
    auto &thresh = mThreshBuf;
    auto &chist = mCumHist;
    size_t nthresh = 0;

    auto end = mRegionMap.begin() + mLabelAlloc;

    for(auto it = mRegionMap.begin(); it != end; ++it) {
      const size_t label = size_t(it - mRegionMap.begin()) + 1;
      RegionCounts &regionCounts = mRegionCounts[label];
      if(regionCounts.mTotal < mMinSize || (it->mMaxValue - it->mMinValue) < mMinMargin) {
        it->mThresh.clear();// Ignore these regions.
        continue;       // Not enough levels in the region.
      }
      assert(regionCounts.mHist != nullptr);
      LevelStats *const hist = regionCounts.mHist;
      // Build the cumulative histogram.
      int maxValue = it->mMaxValue;
      int minValue = it->mMinValue;
      const int touchLimit = mRejectBorderRegions ? regionCounts.mTouchLevel : maxValue;
      if(mRejectBorderRegions && touchLimit <= minValue) {
        it->mThresh.clear();
        continue;
      }
      uint32_t sum = 0;
      int32_t perimeter = 0;

      //ONDEBUG(std::cerr << "Hist= " << it->mMinValue << " :");
      ONDEBUG(std::string histStr = fmt::format("Hist= {}->{} :", it->minValue, it->maxValue));
      // Build cumulative histogram.
      for(int i = minValue; i <= maxValue; i++) {
        sum += hist[i].mArea;
        perimeter += hist[i].mPerimeter;
        chist[size_t(i)] = sum;
        mCumPerimeter[size_t(i)] = perimeter;
        ONDEBUG(histStr += fmt::format(" {}", hist[i].mArea));
      }
      assert(chist[size_t(maxValue)] == sum);
      ONDEBUG(SPDLOG_INFO("{}", histStr));

      //ONDEBUG(std::cerr << "  Closed=" << (it->closed != 0)<< "\n");
      ONDEBUG(SPDLOG_INFO("Region={} Min={} Max={} Total={} Closed={}", it - mRegionMap.begin(), minValue, maxValue, sum, it->mClosed != nullptr));
      int up;
      // look for threshold that guarantee area bigger than mMinSize.
      int i;
      for(i = minValue; i <= maxValue; i++) {
        if(chist[size_t(i)] >= mMinSize)
          break;
      }

      // Find thresholds.
      nthresh = 0;
      ONDEBUG(SPDLOG_INFO("Min={} Max={} Init={} MaxSize={}", minValue, maxValue, i, mMaxSize));
      size_t lastThresh = 0;
      if(mStableLevelsOnly) {
        // The margin at every level, then the local maxima (the middle of a flat top) over the minimum.
        mLevelMargins.clear();
        for(up = i + 1; up < maxValue && i < maxValue && i < touchLimit; i++) {
          auto area_i = chist[size_t(i)];
          if(area_i > mMaxSize)
            break;
          auto half_perimeter_i = intRound<double, decltype(area_i)>(2.1 * std::sqrt(double(area_i))) + area_i;
          while(up <= maxValue && chist[size_t(up)] < half_perimeter_i)
            up++;
          mLevelMargins.emplace_back(i, up - i);
        }
        const auto &levels = mLevelMargins;
        for(size_t a = 0; a < levels.size();) {
          size_t b = a;
          while(b + 1 < levels.size() && levels[b + 1].second == levels[a].second)
            ++b;
          const int margin = levels[a].second;
          const bool leftLower = a == 0 || levels[a - 1].second < margin;
          const bool rightLower = b + 1 == levels.size() || levels[b + 1].second < margin;
          const int pos = levels[(a + b) / 2].first;
          if(leftLower && rightLower && margin > mMinMargin && chist[size_t(pos + margin / 2)] <= mMaxSize) {
            ExtremaThreshold &et = thresh[nthresh++];
            et.mPos = pos;
            et.mMargin = margin;
            et.mThresh = pos + margin / 2;
          }
          a = b + 1;
        }
      } else
      for(up = i + 1; up < maxValue && i < maxValue && i < touchLimit; i++) {
        auto area_i = chist[size_t(i)];
        if(area_i > mMaxSize) {
          ONDEBUG(SPDLOG_INFO("Size limit reached. "));
          break;// Quit if area is too large.
        }

        auto half_perimeter_i = intRound<double, decltype(area_i)>(2.1 * std::sqrt(double(area_i))) + area_i;
        if(half_perimeter_i == lastThresh)
          continue;// If the thresholds are the same, the next margin will only be shorter.
        lastThresh = half_perimeter_i;
        while(up <= maxValue && chist[size_t(up)] < half_perimeter_i) {
          up++;
        }

        int margin = up - i;
        ONDEBUG(SPDLOG_INFO("Margin={}", margin));
        // The reported area is at the threshold, which may be over the size limit.
        if(margin > mMinMargin && chist[size_t(i + margin / 2)] <= mMaxSize) {// && margin > prevMargin
          ExtremaThreshold &et = thresh[nthresh++];
          et.mPos = i;
          et.mMargin = margin;
          et.mThresh = i + margin / 2;
          ONDEBUG(SPDLOG_INFO("Threshold={} Area={}", et.mThresh, chist[et.mThresh]));
        }
      }

      // Is region unclosed ? If so, report it just below the maximum value, if its size is in range.
      if(it->mClosed == nullptr && maxValue - 1 >= minValue
         && chist[size_t(maxValue - 1)] >= mMinSize && chist[size_t(maxValue - 1)] <= mMaxSize) {
        ExtremaThreshold &et = thresh[nthresh++];
        et.mPos = maxValue - 1;
        et.mMargin = up - i;
        et.mThresh = maxValue - 1;
      }
      ONDEBUG(SPDLOG_INFO("thresholds={} Kept={}", nthresh, it->nThresh));
      //std::vector<ExtremaThreshold> newthresh = new std::vector<ExtremaThreshold>(nthresh);
      std::vector<ExtremaThreshold> newthresh;
      newthresh.reserve(nthresh);

      unsigned lastSize = 0;
      unsigned lastInd = 0;
      for(unsigned j = 0; j < nthresh; j++) {
        auto size = chist[size_t(thresh[j].mPos)];
        if((lastSize * minAreaRatio()) > size) {// Is size only slightly different ?
          if(thresh[j].mMargin > thresh[lastInd].mMargin) {
            newthresh.back() = thresh[j];// Move threshold if margin is bigger.
            newthresh.back().mArea = chist[size_t(thresh[j].mThresh)];
            newthresh.back().mPerimeter = mCumPerimeter[size_t(thresh[j].mThresh)];
            lastSize = size;
            lastInd = j;
          }
          ONDEBUG(SPDLOG_INFO("Rejecting threshold={} LastArea={} Area={}", thresh[j].thresh, size, chist[thresh[j].thresh]));
          continue;// Reject it, not enough difference.
        }
        newthresh.push_back(thresh[j]);
        newthresh.back().mArea = chist[size_t(thresh[j].mThresh)];
        newthresh.back().mPerimeter = mCumPerimeter[size_t(thresh[j].mThresh)];
        lastSize = size;
        lastInd = j;
      }

      // Thresholds with no pixels between them give the same region: keep the most stable.
      for(size_t j = 1; j < newthresh.size();) {
        auto same = std::find_if(newthresh.begin(), newthresh.begin() + std::ptrdiff_t(j),
                                 [area = newthresh[j].mArea](const ExtremaThreshold &t) { return t.mArea == area; });
        if(same == newthresh.begin() + std::ptrdiff_t(j)) {
          ++j;
          continue;
        }
        if(newthresh[j].mMargin > same->mMargin)
          *same = newthresh[j];
        newthresh.erase(newthresh.begin() + std::ptrdiff_t(j));
      }

      if(!newthresh.empty()) {
        if(mRejectBorderRegions) {
          newthresh.erase(std::remove_if(newthresh.begin(), newthresh.end(), [touchLevel = regionCounts.mTouchLevel](const ExtremaThreshold &threshold) {
                            return threshold.mThresh >= touchLevel;
                          }),
                          newthresh.end());
        }
        it->mThresh = std::move(newthresh);
      } else {
        it->mThresh.clear();
      }
      ONDEBUG(SPDLOG_INFO("thresholds={} Kept={}", nthresh, it->nThresh));
    }// for(SArray1dIterC<ExtremaRegion> it(...
  }

}// namespace Ravl2
