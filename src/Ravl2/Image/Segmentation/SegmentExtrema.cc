// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Charles Galambos, based on code by Jiri Matas."

#include <stdexcept>
#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"
#include "Ravl2/Image/DrawFrame.hh"
#include "Ravl2/ArrayIterZip.hh"

#define DODEBUG 0
#if DODEBUG
#define ONDEBUG(x) x
#else
#define ONDEBUG(x)
#endif

namespace Ravl2
{

  //: Destructor.

  SegmentExtremaBase::~SegmentExtremaBase() = default;// histograms are owned by unique_ptrs

  //: Setup structures for a given image size.

  void SegmentExtremaBase::SetupImage(const IndexRange<2> &rect)
  {
    IndexRange<2> imgRect = rect.expand(1);
    mLabelAlloc = 0;// Reset region allocation counter.
    if(mMaxSizeIsImageArea)
      mMaxSize = size_t(rect.area());
    if(imgRect == mPixs.range())
      return;// Done already.

    // Allocate ExtremaChainPixel image.
    mPixs = Array<ExtremaChainPixel, 2>(imgRect);
    mOrigin = &(mPixs[rect.min()]);
    mStride = mPixs.stride(0);

    // Put a frame of zero labels around the edge.
    ExtremaChainPixel zeroPix {nullptr, nullptr};
    DrawFrame(mPixs, zeroPix, imgRect);

    assert(!rect.empty());
    // Create region map. Pixels point into it, so it can't grow later. A region is only created for a pixel with
    // no labelled 4-neighbour, so creators form an independent set of the grid: at most ceil(area / 2).
    // (area / 2 rounded down overflowed on checkerboard images and 1x1 images.)
    size_t newSize = size_t((rect.area() + 1) / 2);
    if(mRegionMap.size() < newSize)
      mRegionMap.resize(newSize);
  }

  //: Find matching label.
  // This looks at the region assosciated with a given pixel,
  // and resolves any merged regions to the current label.

  inline SegmentExtremaBase::ExtremaRegion *SegmentExtremaBase::findLabel(ExtremaChainPixel *pix)
  {
    ExtremaRegion *lab = pix->mRegion;
    if(lab == nullptr || lab->mMerge == nullptr)
      return lab;
    ExtremaRegion *at = lab->mMerge;
    while(at->mMerge != nullptr)
      at = at->mMerge;
    // Relabel mappings so its faster next time.
    do {
      ExtremaRegion *tmp = lab;
      lab = lab->mMerge;
      tmp->mMerge = at;
    } while(lab != at);
    pix->mRegion = at;// This makes things run slightly faster, but we loose info about the pixel.
    return at;
  }

  //: Find the number of distinct labels around the pixel 'pix'
  // This eliminates duplicate values by comparing each result to
  // those obtained previously.
  // Puts the results into 'labelArray' which must be at least 4 labels long.
  // The total number of labels found is returned.

  inline int SegmentExtremaBase::connectedLabels(ExtremaChainPixel *pix, ExtremaRegion **labelArray)
  {
    //cerr << "SegmentExtremaBase::connectedLabels(), Pix=" << ((void *) pix) << "\n";
    int n = 0;
    ExtremaRegion *l1 = findLabel(pix + 1);
    if(l1 != nullptr) {
      labelArray[n++] = l1;
    }
    ExtremaRegion *l2 = findLabel(pix + mStride);
    if(l2 != nullptr && l2 != l1) {
      labelArray[n++] = l2;
    }
    ExtremaRegion *l3 = findLabel(pix - 1);
    if(l3 != nullptr && l3 != l1 && l3 != l2) {
      labelArray[n++] = l3;
    }
    ExtremaRegion *l4 = findLabel(pix - mStride);
    if(l4 != nullptr && l4 != l1 && l4 != l2 && l4 != l3) {
      labelArray[n++] = l4;
    }
    return n;
  }

  inline void SegmentExtremaBase::addRegion(ExtremaChainPixel *pix, int level)
  {
    if(mLabelAlloc >= mRegionMap.size())
      throw std::logic_error("SegmentExtrema: more regions than the region map allows");
    ExtremaRegion &region = mRegionMap[mLabelAlloc++];
    pix->mRegion = &region;
    region.mTotal = 0;
    region.mMerge = nullptr;//&region;
    int nlevel = level + 1;// Don't need to clear this level as its going to be set anyway
    if(region.mHist == nullptr) {
      region.mHist = popHist(nlevel);
    } else {
      int clearSize = (region.mMaxValue + 1) - nlevel;
      if(clearSize > 0) {
        memset(&(region.hist()[nlevel]), 0, size_t(clearSize) * sizeof(uint32_t));
      }
    }
#ifndef NDEBUG
    // Check the histogram is clear.
    for(int i = nlevel; i <= mValueRange.max(); i++) {
      if(region.hist()[i] != 0) {
        SPDLOG_WARN("Non zero at {} Max={}", i, mValueRange.max());
        abort();
      }
    }
#endif

    auto offset = pix - mOrigin;
    region.mMinat = toIndex((offset / mStride) + 1, (offset % mStride) + 1) + mPixs.range().min();
    ONDEBUG(SPDLOG_INFO("Region mMinat={} level={} Pix={} Offset={} Stride={} origin={}", region.mMinat, level, static_cast<void *>(pix), offset, mStride, static_cast<void *>(mOrigin)));
    RavlAssert(&mPixs[region.mMinat] == pix);
    region.mMinValue = level;
    region.mMaxValue = mValueRange.max();
    region.hist()[level] = 1;
    region.mTotal = 1;
    region.mThresh.clear();
    region.mClosed = nullptr;
  }

  //: Add pixel to region.

  inline void SegmentExtremaBase::addPixel(ExtremaChainPixel *pix, int level, ExtremaRegion *reg)
  {
    reg->hist()[level]++;
    reg->mTotal++;
    pix->mRegion = reg;
  }

  //: Add pixel to region.

  inline void SegmentExtremaBase::mergeRegions(ExtremaChainPixel *pix, int level, ExtremaRegion **labels, int n)
  {
    ONDEBUG(SPDLOG_INFO("mergeRegions() Pix={} Level={} N={}", static_cast<void *>(pix), level, n));
    auto maxValue = labels[0]->mTotal;
    ExtremaRegion *max = labels[0];

    // Find largest region.
    int i;
    for(i = 1; i < n; i++) {
      auto tot = labels[i]->mTotal;
      if(maxValue < tot) {
        max = labels[i];
        maxValue = tot;
      }
    }

    // Merge regions, and finalise
    for(i = 0; i < n; i++) {
      if(labels[i] == max)
        continue;
      ExtremaRegion &oldr = *labels[i];
      oldr.mMaxValue = level;
      oldr.mMerge = max;
      oldr.mClosed = max;

      // If we don't need the histogram, put it back in a pool
      if(oldr.mHist != nullptr && (oldr.mTotal < mMinSize || ((level - oldr.mMinValue) < mMinMargin))) {
        pushHist(std::move(oldr.mHist), level);
      }

      max->mTotal += oldr.mTotal;
      max->hist()[level] += oldr.mTotal;
    }
    addPixel(pix, level, max);
  }

  //: Generate regions.

  void SegmentExtremaBase::GenerateRegions()
  {
    if(mValueRange.empty())
      return;// Every pixel is above the value limit.
    ExtremaChainPixel *at;
    int clevel = mValueRange.min();
    ExtremaRegion *labels[6];

    // For each grey level value in image.
    for(auto lit : clipUnsafe(mLevels, mValueRange)) {
      //ONDEBUG(SPDLOG_INFO("Level={}", clevel));

      // Go through linked list of pixels at the current brightness level.
      for(at = lit; at != nullptr; at = at->mNext) {
        // Got a standard pixel.
        // ONDEBUG(SPDLOG_INFO("Pixel={} Region={}", static_cast<void *>(at), static_cast<void *>(at->region)));

        // Look at the region membership of the pixels surrounding the new
        // one.  n is the number of different regions found.
        int n = connectedLabels(at, labels);

        switch(n) {
          case 0:// Add a new region ?
            addRegion(at, clevel);
            break;

          case 1:// 1 adjacent region to this pixel.
            addPixel(at, clevel, labels[0]);
            break;

          default:// 2 or more adjacent regions to merge.
            mergeRegions(at, clevel, labels, n);
            break;
        }
      }
      clevel++;
    }
    ONDEBUG(SPDLOG_INFO("Regions labeled={}", mLabelAlloc));
  }

  //: Generate thresholds

  void SegmentExtremaBase::thresholds()
  {
    ONDEBUG(SPDLOG_INFO("Computing thresholds **********************************************"));
    assert(mLimitMaxValue + 2 < std::numeric_limits<int>::max());
    mThreshBuf.resize(size_t(mLimitMaxValue + 2));
    mCumHist.resize(size_t(mLimitMaxValue + 2));
    auto &thresh = mThreshBuf;
    auto &chist = mCumHist;
    size_t nthresh = 0;

    auto end = mRegionMap.begin() + mLabelAlloc;

    for(auto it = mRegionMap.begin(); it != end; ++it) {
      if(it->mTotal < mMinSize || (it->mMaxValue - it->mMinValue) < mMinMargin) {
        it->mThresh.clear();// Ignore these regions.
        continue;       // Not enough levels in the region.
      }
      // Build the cumulative histogram.
      int maxValue = it->mMaxValue;
      int minValue = it->mMinValue;
      uint32_t sum = 0;

      //ONDEBUG(std::cerr << "Hist= " << it->mMinValue << " :");
      ONDEBUG(std::string histStr = fmt::format("Hist= {}->{} :", it->minValue, it->maxValue));
      // Build cumulative histogram.
      for(int i = minValue; i <= maxValue; i++) {
        sum += it->hist()[i];
        chist[size_t(i)] = sum;
        ONDEBUG(histStr += fmt::format(" {}", it->hist()[i]));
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
      for(up = i + 1; up < maxValue && i < maxValue; i++) {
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
        if((lastSize * 1.15) > size) {// Is size only slightly different ?
          if(thresh[j].mMargin > thresh[lastInd].mMargin) {
            newthresh.back() = thresh[j];// Move threshold if margin is bigger.
            newthresh.back().mArea = chist[size_t(thresh[j].mThresh)];
            lastSize = size;
            lastInd = j;
          }
          ONDEBUG(SPDLOG_INFO("Rejecting threshold={} LastArea={} Area={}", thresh[j].thresh, size, chist[thresh[j].thresh]));
          continue;// Reject it, not enough difference.
        }
        newthresh.push_back(thresh[j]);
        newthresh.back().mArea = chist[size_t(thresh[j].mThresh)];
        lastSize = size;
        lastInd = j;
      }

      if(!newthresh.empty()) {
        it->mThresh = std::move(newthresh);
      } else {
        it->mThresh.clear();
      }
      ONDEBUG(SPDLOG_INFO("thresholds={} Kept={}", nthresh, it->nThresh));
    }// for(SArray1dIterC<ExtremaRegion> it(...
    //cerr << "SegmentExtremaBase::thresholds() Interesting regions=" << regions <<" \n";
  }
}// namespace Ravl2
