// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2026
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html

#pragma once

#include <concepts>
#include <cstdint>
#include <vector>

#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"

namespace Ravl2
{
  //! MSER extraction using a flood and component stack traversal.
  //! This is an alternative to SegmentExtrema's sorted-pixel traversal, based on the
  //! linear-time algorithm of Nistér and Stewénius. Results can differ where equal-level
  //! pixels produce different component merge orders.
  //! @threadsafe No. Calls mutate per-instance working state.
  template <class PixelT>
  class SegmentExtremaLinear : public SegmentExtremaCore
  {
    static_assert(std::same_as<PixelT, uint8_t> || std::same_as<PixelT, uint16_t>,
                  "SegmentExtremaLinear supports uint8_t and uint16_t pixels");

  public:
    //! Construct an extractor.
    //! @param minRegionSize Minimum region area in pixels.
    //! @param minMargin Minimum intensity-level margin for a stable region.
    //! @param limitMaxValue Pixel values above this limit are treated as barriers.
    explicit SegmentExtremaLinear(uint32_t minRegionSize = 12, int minMargin = 10, int limitMaxValue = 255)
        : SegmentExtremaCore(minRegionSize, minMargin, limitMaxValue)
    {}

    //! Extract boundaries for the stable regions.
    //! @param img Input grayscale image.
    //! @return Boundaries for selected regions.
    //! @throws std::length_error If the image exceeds the supported offset range.
    //! @throws std::out_of_range If a signed input contains a negative value.
    std::vector<Boundary> apply(const Array<PixelT, 2> &img);

    //! Extract stable regions and report their seeds, thresholds, and areas.
    //! @param img Input grayscale image.
    //! @param callback Invoked with seed, threshold, and area for each selected region.
    //! @threadsafe No. Calls mutate per-instance working state.
    template <typename CallbackT>
      requires std::invocable<CallbackT &, const Index<2> &, int, uint32_t>
    void apply(const Array<PixelT, 2> &img, CallbackT &&callback)
    {
      if(img.range().empty())
        return;
      generateRegions(img);
      this->thresholds();
      auto end = this->mRegionMap.begin() + this->mLabelAlloc;
      for(auto region = this->mRegionMap.begin(); region != end; ++region) {
        for(const auto &threshold : region->mThresh)
          callback(region->mMinat, threshold.mThresh, threshold.mArea);
        region->mThresh.clear();
      }
    }

    //! As apply(), each region with the measurements made in finding it (SegmentExtremaCore::ExtremalRegion).
    std::vector<SegmentExtremaCore::ExtremalRegion> applyRegions(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      generateRegions(img);
      this->thresholds();
      return SegmentExtremaCore::growRegionRecords(img, mFlood);
    }

    //! Extract stable regions as masks.
    //! @param img Input grayscale image.
    //! @return One integer mask per selected region.
    //! @throws std::length_error If the image exceeds the supported offset range.
    //! @throws std::out_of_range If a signed input contains a negative value.
    std::vector<Array<int, 2>> applyMask(const Array<PixelT, 2> &img);

  protected:
    //! Build region records from an image with the linear flood traversal.
    void generateRegions(const Array<PixelT, 2> &img);

    //! Build boundaries with this extractor's flood-fill workspace.
    std::vector<Boundary> growRegionBoundary(const Array<PixelT, 2> &img)
    {
      return SegmentExtremaCore::growRegionBoundary(img, mFlood);
    }

    //! Build masks with this extractor's flood-fill workspace.
    std::vector<Array<int, 2>> growRegionMask(const Array<PixelT, 2> &img)
    {
      return SegmentExtremaCore::growRegionMask(img, mFlood);
    }

  private:
    struct Cell {
      PixelT mValue {};
      uint8_t mState = 0;
    };

    //! Stack entry; pixels added at mLevel are counted here and flushed to the region record lazily.
    struct Component {
      int mLevel;
      uint32_t mLabel;
      uint32_t mArea = 0;
      int32_t mPerimeter = 0;
      bool mTouched = false;
    };

    FloodRegionC<PixelT> mFlood;
    std::vector<Cell> mCells;
    std::vector<uint32_t> mLevelCounts;
    std::vector<uint32_t> mBucketStart;
    std::vector<uint32_t> mBucketTop;
    std::vector<uint32_t> mBoundaryPixels;
    std::vector<uint64_t> mLevelBitmap;
    std::vector<Component> mComponents;
    size_t mRows = 0;
    size_t mColumns = 0;
    size_t mPaddedStride = 0;
  };

  extern template class SegmentExtremaLinear<uint8_t>;
  extern template class SegmentExtremaLinear<uint16_t>;
}// namespace Ravl2