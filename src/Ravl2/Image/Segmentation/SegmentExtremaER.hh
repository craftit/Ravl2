// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2026
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html

#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "Ravl2/Image/Segmentation/SegmentExtrema.hh"

namespace Ravl2
{
  //! Per-level measurements for one connected extremal region.
  struct ExtremaLevelInfo {
    int level = 0;
    uint32_t area = 0;
    int32_t perimeter = 0;
    int32_t euler = 0;
    int margin = 0;
    bool touchesBorder = false;

    //! Number of holes for a connected region, clamped for degenerate cases.
    [[nodiscard]] int holes() const noexcept
    {
      return static_cast<int>(std::max<int64_t>(0, int64_t(1) - euler));
    }
  };

  //! Read-only view of the level measurements for one extremal region.
  class ExtremaRegionView
  {
  public:
    ExtremaRegionView(std::span<const ExtremaLevelInfo> levels, Index<2> seed, int touchLevel)
        : mLevels(levels),
          mSeed(seed),
          mTouchLevel(touchLevel)
    {}

    [[nodiscard]] std::span<const ExtremaLevelInfo> levels() const noexcept { return mLevels; }
    [[nodiscard]] const Index<2> &seed() const noexcept { return mSeed; }
    [[nodiscard]] int minLevel() const noexcept { return mLevels.empty() ? 0 : mLevels.front().level; }
    [[nodiscard]] int lastLevel() const noexcept { return mLevels.empty() ? -1 : mLevels.back().level; }
    [[nodiscard]] int touchLevel() const noexcept { return mTouchLevel; }

    //! Get measurements at an intensity level.
    [[nodiscard]] const ExtremaLevelInfo &at(int level) const
    {
      if(level < minLevel() || level > lastLevel())
        throw std::out_of_range("ExtremaRegionView: level is outside the region range");
      return mLevels[size_t(level - minLevel())];
    }

  private:
    std::span<const ExtremaLevelInfo> mLevels;
    Index<2> mSeed;
    int mTouchLevel;
  };

  //! Additional Euler-number history used only by the ER extractor.
  class ExtremaEulerStats
  {
  public:
    static constexpr bool kEnabled = true;

    //! Prepare reusable storage before processing a frame.
    void beginFrame(size_t, int maxLevel, std::ptrdiff_t stride, size_t paddedArea)
    {
      if(mMaxLevel != maxLevel) {
        for(auto &slot : mSlots) {
          slot.mChanges.reset();
          slot.mLow = 0;
          slot.mHigh = -1;
          slot.mTotal = 0;
        }
        mHistoryPool.clear();
      }
      mMaxLevel = maxLevel;
      mStride = stride;
      mLabelled.resize((paddedArea + 7) / 8 + 1);
      std::fill(mLabelled.begin(), mLabelled.end(), uint8_t(0));
    }

    //! Start Euler history for a newly created region.
    void beginRegion(uint32_t label, int level, std::ptrdiff_t pixelOffset)
    {
      if(mSlots.size() <= size_t(label))
        mSlots.resize(size_t(label) + 1);
      Slot &slot = mSlots[size_t(label)];
      if(!slot.mChanges)
        slot.mChanges = popHistory();
      else
        std::fill_n(slot.mChanges.get() + slot.mLow, size_t(slot.mHigh - slot.mLow + 1), 0);
      slot.mTotal = 1;
      slot.mChanges[size_t(level)] = 1;
      slot.mLow = level;
      slot.mHigh = level;
      setLabelled(pixelOffset);
    }

    //! Add a pixel and record its Euler-number change.
    void addPixel(uint32_t label, int level, std::ptrdiff_t pixelOffset)
    {
      const size_t bit = bitIndex(pixelOffset);
      const uint16_t pattern = static_cast<uint16_t>(rowPattern(bit - size_t(mStride) - 1)
                                                      | (rowPattern(bit - 1) << 3)
                                                      | (rowPattern(bit + size_t(mStride) - 1) << 6));
      const int32_t delta = kEulerDelta[size_t(pattern)];
      Slot &slot = mSlots[size_t(label)];
      slot.mTotal += delta;
      if(slot.mChanges) {
        slot.mChanges[size_t(level)] += delta;
        slot.mHigh = level;
      }
      setLabelled(pixelOffset);
    }

    //! Add a closed component's Euler characteristic into its surviving parent.
    void mergeInto(uint32_t fromLabel, uint32_t intoLabel, int level, bool historyReleased)
    {
      Slot &from = mSlots[size_t(fromLabel)];
      Slot &into = mSlots[size_t(intoLabel)];
      into.mTotal += from.mTotal;
      if(into.mChanges) {
        into.mChanges[size_t(level)] += from.mTotal;
        into.mHigh = level;
      }
      if(historyReleased && from.mChanges) {
        std::fill_n(from.mChanges.get() + from.mLow, size_t(from.mHigh - from.mLow + 1), 0);
        mHistoryPool.push_back(std::move(from.mChanges));
        from.mLow = 0;
        from.mHigh = -1;
      }
    }

    //! Return the level change for a region, or zero when its history was released.
    [[nodiscard]] int32_t change(uint32_t label, int level) const noexcept
    {
      const Slot &slot = mSlots[size_t(label)];
      return slot.mChanges ? slot.mChanges[size_t(level)] : 0;
    }

  private:
    static constexpr std::array<int8_t, 512> kEulerDelta = [] {
      std::array<int8_t, 512> table {};
      for(size_t pattern = 0; pattern < table.size(); ++pattern) {
        const auto has = [pattern](unsigned bit) { return ((pattern >> bit) & 1u) != 0; };
        const int labelledNeighbours = int(has(1)) + int(has(3)) + int(has(5)) + int(has(7));
        const int fullBlocks = int(has(0) && has(1) && has(3)) + int(has(1) && has(2) && has(5))
                             + int(has(3) && has(6) && has(7)) + int(has(5) && has(7) && has(8));
        table[pattern] = static_cast<int8_t>(1 - labelledNeighbours + fullBlocks);
      }
      return table;
    }();

    [[nodiscard]] size_t bitIndex(std::ptrdiff_t pixelOffset) const noexcept
    {
      return static_cast<size_t>(pixelOffset + mStride + 1);
    }

    [[nodiscard]] uint8_t rowPattern(size_t bit) const noexcept
    {
      const size_t byte = bit / 8;
      const unsigned shift = static_cast<unsigned>(bit % 8);
      const uint16_t pair = static_cast<uint16_t>(static_cast<uint16_t>(mLabelled[byte])
                                                  | (static_cast<uint16_t>(mLabelled[byte + 1]) << 8));
      return static_cast<uint8_t>((pair >> shift) & 0x7u);
    }

    void setLabelled(std::ptrdiff_t pixelOffset) noexcept
    {
      const size_t bit = bitIndex(pixelOffset);
      assert((mLabelled[bit / 8] & static_cast<uint8_t>(1u << (bit % 8))) == 0);
      mLabelled[bit / 8] |= static_cast<uint8_t>(1u << (bit % 8));
    }

    struct Slot {
      int32_t mTotal = 0;
      std::unique_ptr<int32_t[]> mChanges;
      int mLow = 0;
      int mHigh = -1;
    };

    std::unique_ptr<int32_t[]> popHistory()
    {
      if(mHistoryPool.empty())
        return std::make_unique<int32_t[]>(size_t(mMaxLevel + 2));
      auto history = std::move(mHistoryPool.back());
      mHistoryPool.pop_back();
      return history;
    }

    std::vector<Slot> mSlots;
    std::vector<std::unique_ptr<int32_t[]>> mHistoryPool;
    std::vector<uint8_t> mLabelled;
    std::ptrdiff_t mStride = 0;
    int mMaxLevel = 0;
  };

  //! MSER extractor with per-level area, perimeter, Euler number and holes information.
  template <class PixelT>
  class SegmentExtremaER : public SegmentExtrema<PixelT>
  {
    static_assert(std::same_as<PixelT, uint8_t> || std::same_as<PixelT, uint16_t>,
                  "SegmentExtremaER supports uint8_t and uint16_t pixels");

  public:
    using LevelFilter = std::function<bool(const ExtremaLevelInfo &)>;
    using RegionSelector = std::function<void(const ExtremaRegionView &, std::vector<int> &)>;

    //! Construct an ER-capable extractor with the usual MSER settings by default.
    //! @param minRegionSize Minimum area for a retained region.
    //! @param minMargin Minimum intensity-level margin for the default MSER selection. With a region selector it is
    //! not a stability limit: it only drops regions that merge fewer than this many levels after they begin.
    //! @param limitMaxValue Values above this limit are treated as barriers.
    explicit SegmentExtremaER(uint32_t minRegionSize = 12, int minMargin = 10, int limitMaxValue = 255)
        : SegmentExtrema<PixelT>(minRegionSize, minMargin, limitMaxValue)
    {}

    //! Filter the normal MSER thresholds using per-level ER measurements.
    void setLevelFilter(LevelFilter filter) { mLevelFilter = std::move(filter); }

    //! @brief Replace the MSER margin search with a caller-provided region selection rule.
    //! The selector chooses each region's levels; minSize, maxSize, border rejection and the level filter still
    //! apply to them, then a ratio set with setMinAreaRatio() thins them as MSER selection does: of levels nearer
    //! in area than that ratio, the one with the larger margin (as MSER measures it) is kept. Unset, there's no
    //! thinning (selectorMinAreaRatio() is 1; MSER selection's default of 1.15 isn't applied). minMargin only drops regions that merge
    //! fewer than minMargin levels after they begin. setStableLevelsOnly(true) can't be combined with a selector
    //! (the selector chooses the levels): it throws std::invalid_argument here, and apply() throws if it was set
    //! afterwards. See "How the settings relate" in SegmentExtrema.md.
    void setRegionSelector(RegionSelector selector)
    {
      if(selector && this->stableLevelsOnly())
        throw std::invalid_argument(stableLevelsConflict());
      mRegionSelector = std::move(selector);
    }

    //! @brief Select the levels where the area variation is a local minimum, as Nistér and Stewénius's MSER.
    //! At level i the variation is (A(i + delta) - A(i - delta)) / A(i): delta levels each side. A level is reported
    //! where that is no more than at the level below, less than at the level above, and at most maxVariation, so a
    //! region needs at least 2 * delta + 3 levels to report any. OpenCV's code measures the same (its documentation
    //! says one side); unlike it, a region isn't measured from fewer than delta levels below i, nor past its merge.
    //! Sets a region selector (see setRegionSelector() for how the other settings then apply).
    void selectStableLevels(int delta, double maxVariation)
    {
      if(delta <= 0 || !std::isfinite(maxVariation) || maxVariation < 0.0)
        throw std::invalid_argument("SegmentExtremaER: invalid stable-level parameters");
      setRegionSelector([delta, maxVariation](const ExtremaRegionView &region, std::vector<int> &selected) {
        const auto levels = region.levels();
        const size_t radius = size_t(delta);
        if(levels.size() <= 2 * radius)
          return;
        std::vector<double> variation(levels.size(), std::numeric_limits<double>::infinity());
        for(size_t i = radius; i + radius < levels.size(); ++i) {
          const uint32_t area = levels[i].area;
          if(area != 0)
            variation[i] = double(levels[i + radius].area - levels[i - radius].area) / double(area);
        }
        for(size_t i = radius + 1; i + radius + 1 < levels.size(); ++i) {
          if(variation[i] <= maxVariation && variation[i] <= variation[i - 1] && variation[i] < variation[i + 1])
            selected.push_back(levels[i].level);
        }
      });
    }

    //! Extract boundaries for selected regions.
    std::vector<Boundary> apply(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      prepare(img);
      return this->growRegionBoundary(img);
    }

    //! As apply(), each region with the measurements made in finding it (SegmentExtremaCore::ExtremalRegion, Euler number included).
    std::vector<SegmentExtremaCore::ExtremalRegion> applyRegions(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      prepare(img);
      return SegmentExtremaCore::growRegionRecords(img, this->mFlood);
    }

    //! Extract masks for selected regions.
    std::vector<Array<int, 2>> applyMask(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      prepare(img);
      return this->growRegionMask(img);
    }

    //! Report selected regions with either the legacy callback or full ER measurements.
    template <class CallbackT>
      requires(std::invocable<CallbackT &, const Index<2> &, int, uint32_t>
               || std::invocable<CallbackT &, const Index<2> &, const ExtremaLevelInfo &>)
    void apply(const Array<PixelT, 2> &img, CallbackT &&callback)
    {
      if(img.range().empty())
        return;
      prepare(img);
      auto end = this->mRegionMap.begin() + this->mLabelAlloc;
      for(auto region = this->mRegionMap.begin(); region != end; ++region) {
        const size_t label = size_t(region - this->mRegionMap.begin()) + 1;
        const auto levels = makeLevelInfo(label);
        for(const auto &threshold : region->mThresh) {
          const ExtremaLevelInfo &info = levels[size_t(threshold.mThresh - region->mMinValue)];
          if constexpr(std::invocable<CallbackT &, const Index<2> &, const ExtremaLevelInfo &>)
            callback(region->mMinat, withMargin(info, threshold.mMargin));
          else
            callback(region->mMinat, threshold.mThresh, threshold.mArea);
        }
        region->mThresh.clear();
      }
    }

  protected:
    //! Run sorting, region construction and the chosen selection rule.
    void prepare(const Array<PixelT, 2> &img)
    {
      this->sortPixels(img);
      this->generateRegions(mEulerStats);
      selectRegions();
    }

    //! Select thresholds and populate the Euler value on each retained record.
    void selectRegions()
    {
      if(mRegionSelector) {
        if(this->stableLevelsOnly())
          throw std::invalid_argument(stableLevelsConflict());
        for(size_t index = 0; index < this->mLabelAlloc; ++index) {
          auto &region = this->mRegionMap[index];
          region.mThresh.clear();
          if(region.mHist == nullptr)
            continue;
          const size_t label = index + 1;
          auto levelInfo = makeLevelInfo(label);
          ExtremaRegionView view(levelInfo, region.mMinat, this->mRegionCounts[label].mTouchLevel);
          std::vector<int> selected;
          mRegionSelector(view, selected);
          std::sort(selected.begin(), selected.end());
          selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
          int lastMargin = 0;
          for(int level : selected) {
            if(level < view.minLevel() || level > view.lastLevel())
              continue;
            auto info = view.at(level);
            if(info.area < this->mMinSize || info.area > this->mMaxSize
               || (this->mRejectBorderRegions && info.touchesBorder))
              continue;
            if(mLevelFilter && !mLevelFilter(info))
              continue;
            typename SegmentExtremaCore::ExtremaThreshold threshold;
            threshold.mThresh = level;
            threshold.mPos = level;
            threshold.mMargin = info.margin;
            threshold.mArea = info.area;
            threshold.mPerimeter = info.perimeter;
            threshold.mEuler = info.euler;
            // Thinned by minAreaRatio, as MSER selection: a level nearer in area to the last kept than the ratio
            // replaces it if its margin is larger, and is dropped otherwise.
            const int margin = mserMargin(view, level);
            if(!region.mThresh.empty() && double(region.mThresh.back().mArea) * this->selectorMinAreaRatio() > double(info.area)) {
              if(margin > lastMargin) {
                region.mThresh.back() = threshold;
                lastMargin = margin;
              }
              continue;
            }
            region.mThresh.push_back(threshold);
            lastMargin = margin;
          }
        }
        return;
      }

      this->thresholds();
      for(size_t index = 0; index < this->mLabelAlloc; ++index) {
        auto &region = this->mRegionMap[index];
        if(region.mThresh.empty())
          continue;
        const size_t label = index + 1;
        auto levelInfo = makeLevelInfo(label);
        auto out = region.mThresh.begin();
        for(auto threshold = region.mThresh.begin(); threshold != region.mThresh.end(); ++threshold) {
          ExtremaLevelInfo info = withMargin(levelInfo[size_t(threshold->mThresh - region.mMinValue)], threshold->mMargin);
          threshold->mEuler = info.euler;
          if(mLevelFilter && !mLevelFilter(info))
            continue;
          *out++ = *threshold;
        }
        region.mThresh.erase(out, region.mThresh.end());
      }
    }

    //! Build cumulative measurements from the two per-level histories.
    std::vector<ExtremaLevelInfo> makeLevelInfo(size_t label) const
    {
      const auto &region = this->mRegionMap[label - 1];
      const auto &counts = this->mRegionCounts[label];
      const int lastLevel = region.mMaxValue - 1;
      std::vector<ExtremaLevelInfo> result;
      if(lastLevel < region.mMinValue || counts.mHist == nullptr)
        return result;
      result.reserve(size_t(lastLevel - region.mMinValue + 1));
      uint32_t area = 0;
      int32_t perimeter = 0;
      int32_t euler = 0;
      for(int level = region.mMinValue; level <= lastLevel; ++level) {
        area += counts.mHist[level].mArea;
        perimeter += counts.mHist[level].mPerimeter;
        euler += mEulerStats.change(static_cast<uint32_t>(label), level);
        result.push_back({level, area, perimeter, euler, 0, level >= counts.mTouchLevel});
      }
      return result;
    }

    //! The message for a selector with setStableLevelsOnly(true).
    static const char *stableLevelsConflict()
    {
      return "SegmentExtremaER: setStableLevelsOnly(true) can't be used with a region selector, which chooses the "
             "levels itself; turn one off (see \"How the settings relate\" in SegmentExtrema.md)";
    }

    //! A level's margin as MSER selection measures it: how many levels, from this one, the area stays under
    //! area + 2.1 sqrt(area) (within the region's levels, so to its merge at most).
    static int mserMargin(const ExtremaRegionView &view, int level)
    {
      const auto levels = view.levels();
      const size_t at = size_t(level - view.minLevel());
      const uint32_t area = levels[at].area;
      const auto bound = intRound<double, uint32_t>(2.1 * std::sqrt(double(area))) + area;
      size_t up = at + 1;
      while(up < levels.size() && levels[up].area < bound)
        ++up;
      return int(up - at);
    }

    static ExtremaLevelInfo withMargin(ExtremaLevelInfo info, int margin)
    {
      info.margin = margin;
      return info;
    }

    ExtremaEulerStats mEulerStats;
    LevelFilter mLevelFilter;
    RegionSelector mRegionSelector;
  };

  extern template class SegmentExtremaER<uint8_t>;
  extern template class SegmentExtremaER<uint16_t>;
}// namespace Ravl2