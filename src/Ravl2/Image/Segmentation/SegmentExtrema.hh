// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! author="Charles Galambos, based on code by Jiri Matas."
//! example="extrema.cc"

#pragma once

#include <concepts>
#include <type_traits>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <bit>
#include <vector>
#include <spdlog/spdlog.h>
#include "Ravl2/Index.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Image/Segmentation/FloodRegion.hh"
#include "Ravl2/IndexRangeSet.hh"

namespace Ravl2
{

  //! Shared region records, threshold selection, and output generation for extrema extractors.
  namespace detail
  {
    //! @brief A set of crack edges for tracing one region's boundary: open addressing in one reused table.
    //! @details Edges are kept relative to a centre (the region's seed), so any two within 2^30 of it fit one
    //! 64-bit key. Only insertion and lookup; nothing is iterated, so the order of the table never shows.
    class CrackEdgeSet
    {
    public:
      //! Empty the set and size it for about `expected` edges, keyed relative to `centre`.
      void reset(const Index<2> &centre, size_t expected)
      {
        mCentre = centre;
        size_t capacity = 16;
        while(capacity < expected * 2)
          capacity *= 2;
        mSlots.assign(capacity, kEmpty);
        setShift(capacity);
        mCount = 0;
      }

      //! Add an edge; true if it was not there already.
      bool insert(const CrackC &edge)
      {
        if((mCount + 1) * 2 > mSlots.size())
          grow();
        return insertKey(key(edge));
      }

      [[nodiscard]] bool contains(const CrackC &edge) const
      {
        const uint64_t k = key(edge);
        const size_t mask = mSlots.size() - 1;
        for(size_t slot = hashOf(k);; slot = (slot + 1) & mask) {
          if(mSlots[slot] == k)
            return true;
          if(mSlots[slot] == kEmpty)
            return false;
        }
      }

    private:
      static constexpr uint64_t kEmpty = ~uint64_t(0);// Never a key: a key's top bit is clear.
      static constexpr int64_t kBias = int64_t(1) << 30;

      [[nodiscard]] uint64_t key(const CrackC &edge) const
      {
        const int64_t row = int64_t(edge.at()[0]) - mCentre[0] + kBias;
        const int64_t col = int64_t(edge.at()[1]) - mCentre[1] + kBias;
        assert(row >= 0 && row < 2 * kBias && col >= 0 && col < 2 * kBias);
        return (uint64_t(row) << 33) | (uint64_t(col) << 2) | uint64_t(edge.crackCode());
      }

      [[nodiscard]] size_t hashOf(uint64_t k) const
      {
        return size_t((k * 0x9E3779B97F4A7C15ull) >> mShift);
      }

      void setShift(size_t capacity)
      {
        mShift = 64 - unsigned(std::countr_zero(capacity));
      }

      bool insertKey(uint64_t k)
      {
        const size_t mask = mSlots.size() - 1;
        for(size_t slot = hashOf(k);; slot = (slot + 1) & mask) {
          if(mSlots[slot] == k)
            return false;
          if(mSlots[slot] == kEmpty) {
            mSlots[slot] = k;
            ++mCount;
            return true;
          }
        }
      }

      void grow()
      {
        std::vector<uint64_t> old(mSlots.size() * 2, kEmpty);
        old.swap(mSlots);
        setShift(mSlots.size());
        mCount = 0;
        for(const uint64_t k : old) {
          if(k != kEmpty)
            insertKey(k);
        }
      }

      std::vector<uint64_t> mSlots;
      Index<2> mCentre {};
      size_t mCount = 0;
      unsigned mShift = 60;
    };
  }// namespace detail

  class SegmentExtremaCore
  {
  public:
    using RealT = float;

    //! Constructor.
    //! \param minRegionSize - Minimum region size to detect.
    //! \param nMinMargin - Threshold for region stability.
    //! \param nlimitMaxValue - Maximum pixel value.
    //! \param maxRegionSize - Maximum region size. (0 = the area of each image processed)
    SegmentExtremaCore(uint32_t minRegionSize, int nMinMargin, int nlimitMaxValue = 255, size_t maxRegionSize = 0)
        : mLabelAlloc(0),
          mMinSize(minRegionSize),
          mMaxSize(maxRegionSize),
          mMaxSizeIsImageArea(maxRegionSize == 0),
          mMinMargin(nMinMargin),
          mLimitMaxValue(std::max(nlimitMaxValue, 3))
    {
      histStack.reserve(100);
    }

    SegmentExtremaCore(const SegmentExtremaCore &) = delete;
    SegmentExtremaCore &operator=(const SegmentExtremaCore &) = delete;

    ~SegmentExtremaCore() = default;

  public:
    //! Access minimum size.
    [[nodiscard]] auto minSize() const
    {
      return mMinSize;
    }

    //! Access maximum size.
    [[nodiscard]] auto maxSize() const
    {
      return mMaxSize;
    }

    //! Access minimum margin
    [[nodiscard]] auto minMargin() const
    {
      return mMinMargin;
    }

    //! Access value limit
    [[nodiscard]] auto limitMaxValue() const
    {
      return mLimitMaxValue;
    }

    //! Reject regions that touch the image boundary.
    void setRejectBorderRegions(bool reject)
    {
      mRejectBorderRegions = reject;
    }

    //! Check whether regions touching the image boundary are rejected.
    [[nodiscard]] bool rejectBorderRegions() const
    {
      return mRejectBorderRegions;
    }

    //! @brief How far apart in area a region's thresholds must be.
    //! Within one region, a threshold whose area (at the start of its margin) is less than this times the last
    //! kept one's replaces it if it is more stable, and is dropped otherwise. Larger values report fewer, more
    //! different sizes of each region: 1.25 matches OpenCV's minDiversity of 0.2; 1 thins nothing. With
    //! SegmentExtremaER's region selector it thins the levels the selector chooses the same way.
    //! Until set, the default depends on how levels are chosen: 1.15 for MSER selection, 1 (no thinning) with a
    //! region selector, so each keeps its results from before the ratio applied to selectors.
    //! @throws std::invalid_argument for a ratio under 1 or not finite.
    void setMinAreaRatio(double ratio)
    {
      if(!std::isfinite(ratio) || ratio < 1.0)
        throw std::invalid_argument("SegmentExtrema: minAreaRatio must be finite and at least 1 (1 thins nothing)");
      mMinAreaRatio = ratio;
    }

    //! The minimum area ratio for MSER selection: as set, else 1.15.
    [[nodiscard]] double minAreaRatio() const
    {
      return mMinAreaRatio.value_or(kDefaultMinAreaRatio);
    }

    //! The minimum area ratio for a region selector: as set, else 1 (no thinning).
    [[nodiscard]] double selectorMinAreaRatio() const
    {
      return mMinAreaRatio.value_or(1.0);
    }

    //! MSER selection's default minimum area ratio.
    static constexpr double kDefaultMinAreaRatio = 1.15;

    //! @brief Report only the most stable levels of each region (default off).
    //! Off, every level whose margin is over the minimum is a candidate, so a region that stays stable while it
    //! grows is reported every minAreaRatio() of area. On, only levels where the margin is a local maximum (the
    //! middle of a flat top) are, as in Nistér and Stewénius's and OpenCV's MSER.
    //! (Twins come from one region record: when two regions merge, the larger keeps its record and goes on.)
    //! MSER selection only: SegmentExtremaER refuses it with a region selector (std::invalid_argument from
    //! setRegionSelector() or apply()), since the selector chooses the levels.
    void setStableLevelsOnly(bool only)
    {
      mStableLevelsOnly = only;
    }

    //! Whether only the most stable levels are reported.
    [[nodiscard]] bool stableLevelsOnly() const
    {
      return mStableLevelsOnly;
    }


    //! @brief One extremal region as found, with the measurements made in finding it (applyRegions()).
    //! @details All are measured at no extra cost: they are kept while the regions are found, and apply() drops them.
    struct ExtremalRegion {
      Boundary boundary;               //!< As apply() gives it: the outer contour and any holes, not ordered.
      int threshold = 0;               //!< The grey level the region is cut at (its pixels are at or below it).
      int margin = 0;                  //!< Stability: how many grey levels the region stays about this size (its area grows by about one
                                       //!< ring of pixels, 2.1 sqrt(area), over the margin). Larger is more stable.
      uint32_t area = 0;               //!< Pixels.
      int32_t perimeter = 0;           //!< Crack edges, holes' included (exact where the engine counts them; see Boundary::size()).
      int32_t euler = 0;               //!< Euler number (1 - holes) at the threshold: SegmentExtremaER only, 0 from the other engines.
      int minValue = 0;                //!< The region's darkest grey level (where it starts).
      int mergeValue = 0;              //!< The grey level at which it merges into another region (the image's maximum if never).
      bool touchesImageBorder = false; //!< It reaches the image's (or the region of interest's) edge at this threshold.
    };

  protected:
    //! Extrema threshold information.

    class ExtremaThreshold
    {
    public:
      int mThresh;           //!< Threshold value.
      int mPos;              //!< Start of margin.  (mThresh = pos + margin/2)
      int mMargin;           //!< Measure of stability.
      uint32_t mArea;        //!< Expected area of region.
      int32_t mPerimeter = 0;//!< Expected crack-edge count, including holes.
      int32_t mEuler = 0;    //!< Euler number at the selected threshold.
    };

    //! Per-level changes to region area and perimeter.
    struct LevelStats
    {
      uint32_t mArea = 0;
      int32_t mPerimeter = 0;
    };

    //! Extremal region

    class ExtremaRegion
    {
    public:
      //! Constructor.
      ExtremaRegion() = default;

      // Move only: the histogram is owned.
      ExtremaRegion(const ExtremaRegion &) = delete;
      ExtremaRegion &operator=(const ExtremaRegion &) = delete;
      ExtremaRegion(ExtremaRegion &&) noexcept = default;
      ExtremaRegion &operator=(ExtremaRegion &&) noexcept = default;
      ~ExtremaRegion() = default;

      std::unique_ptr<LevelStats[]> mHist;//!< Histogram of area and perimeter changes by level.

      //! The histogram, indexed by pixel value.
      [[nodiscard]] LevelStats *hist() const { return mHist.get(); }

      std::vector<ExtremaThreshold> mThresh;//!< thresholds

      int mMaxValue = 0;
      int mMinValue = 0;
      Index<2> mMinat {};
      ExtremaRegion *mClosed = nullptr;
    };

    //! Frequently accessed counters and histogram pointer for one region.
    struct RegionCounts
    {
      LevelStats *mHist = nullptr;
      uint32_t mTotal = 0;
      int32_t mPerimeter = 0;
      int mTouchLevel = std::numeric_limits<int>::max();//!< First level at which this region touches the image edge.
    };

    struct HistStackC
    {
      HistStackC(int nmax, std::unique_ptr<LevelStats[]> nstack)
          : max(nmax),
            data(std::move(nstack))
      {}
      int max = 0;
      std::unique_ptr<LevelStats[]> data;
    };

    //! Prepare region records for an image, keeping at least the requested capacity.
    void setupRegions(const IndexRange<2> &rect, size_t minCapacity = 0);

    //! Create a region record and return its non-zero label.
    uint32_t newRegion(const Index<2> &seed, int level, int perimeterDelta);

    //! Close one region into another at the given level.
    void closeRegion(uint32_t fromLabel, uint32_t intoLabel, int level);

    //! Generate thresholds.
    void thresholds();

    //! Resolve a non-zero label to its region record.
    [[nodiscard]] ExtremaRegion &region(uint32_t label)
    {
      assert(label != 0);
      return mRegionMap[size_t(label - 1)];
    }

    //! Get frequently accessed counters for a non-zero label.
    [[nodiscard]] RegionCounts &counts(uint32_t label)
    {
      assert(label != 0);
      return mRegionCounts[size_t(label)];
    }

    //! Get a new histogram.
    std::unique_ptr<LevelStats[]> popHist(int level)
    {
      assert(level >= 0);
      if(histStack.empty()) {
        assert(mLimitMaxValue > 0);
        return std::make_unique<LevelStats[]>(size_t(mLimitMaxValue + 2));
      }
      HistStackC &ret = histStack.back();
      std::unique_ptr<LevelStats[]> rret = std::move(ret.data);
      int clearSize = std::max(ret.max + 1, 3) - level;
      histStack.pop_back();
      if(clearSize > 0)
        std::fill_n(rret.get() + level, clearSize, LevelStats {});
      return rret;
    }

    //! Return an unused histogram to the pool.
    void pushHist(std::unique_ptr<LevelStats[]> stack, int used)
    {
      histStack.emplace_back(used, std::move(stack));
    }

    //! Trace one contour from a known crack edge.
    template <bool kCheckBounds, class PixelT>
    bool traceContour(const Array<PixelT, 2> &img,
                      int threshold,
                      const CrackC &startEdge,
                      Boundary &boundary,
                      size_t reserveEdges,
                      uint64_t maxEdges) const;

    //! Trace the outer contour and discover hole contours until the perimeter is complete.
    template <bool kCheckBounds, class PixelT>
    bool traceRegionBoundary(const Array<PixelT, 2> &img,
                             const Index<2> &seed,
                             int threshold,
                             uint32_t area,
                             int32_t perimeter,
                             Boundary &boundary) const;

    //! Build region boundaries with the supplied flood-fill workspace.
    template <class PixelT>
    std::vector<Boundary> growRegionBoundary(const Array<PixelT, 2> &img, FloodRegionC<PixelT> &flood);

    template <class PixelT>
    void growRegionBoundary(const Array<PixelT, 2> &img,
                            FloodRegionC<PixelT> &flood,
                            std::vector<Boundary> &boundaries,
                            ExtremaRegion &region);

    //! Build region boundaries with their measurements (applyRegions()).
    template <class PixelT>
    std::vector<ExtremalRegion> growRegionRecords(const Array<PixelT, 2> &img, FloodRegionC<PixelT> &flood);

    //! Trace each of a region's thresholds and pass it on: emit(Boundary &&, const ExtremaThreshold &, bool touchesImageBorder).
    template <class PixelT, class EmitT>
    void traceRegionThresholds(const Array<PixelT, 2> &img, FloodRegionC<PixelT> &flood, ExtremaRegion &region, EmitT &&emit);

    //! Build region masks with the supplied flood-fill workspace.
    template <class PixelT>
    std::vector<Array<int, 2>> growRegionMask(const Array<PixelT, 2> &img, FloodRegionC<PixelT> &flood);

    template <class PixelT>
    std::vector<Array<int, 2>> growRegionMask(FloodRegionC<PixelT> &flood, ExtremaRegion &region);


    bool mPerimeterExact = false;
    std::vector<ExtremaRegion> mRegionMap;
    std::vector<RegionCounts> mRegionCounts;//!< Hot counters indexed by region label; slot zero is unused.
    unsigned mLabelAlloc = 0;
    IndexRange<1> mValueRange;            // Range of pixel values.

    // Parameters.

    size_t mMinSize = 0;
    size_t mMaxSize = 0;
    bool mMaxSizeIsImageArea = true;// Set mMaxSize to the area of each image.
    bool mRejectBorderRegions = false;
    int mMinMargin = 0;
    std::optional<double> mMinAreaRatio;//!< Unset: the default for how levels are chosen.
    bool mStableLevelsOnly = false;
    const int mLimitMaxValue = 0;// Maximum image value that will be encountered.

  private:
    std::vector<ExtremaThreshold> mThreshBuf;//!< Working space for thresholds().
    std::vector<uint32_t> mCumHist;          //!< Working space for thresholds().
    std::vector<int32_t> mCumPerimeter;      //!< Working space for thresholds().
    std::vector<std::pair<int, int>> mLevelMargins;//!< Working space for thresholds(): (level, margin).

    std::vector<HistStackC> histStack;

    // Working space for traceRegionBoundary(), which is otherwise const: edges seen, and edges output.
    mutable detail::CrackEdgeSet mSeenEdges;
    mutable detail::CrackEdgeSet mOutputEdgeSet;
  };

  //! Matas sorted-pixel traversal state and region-generation implementation.
  class SegmentExtremaBase : public SegmentExtremaCore
  {
  public:
    SegmentExtremaBase(uint32_t minRegionSize, int nMinMargin, int limitMaxValue = 255, size_t maxRegionSize = 0)
        : SegmentExtremaCore(minRegionSize, nMinMargin, limitMaxValue, maxRegionSize),
          mStride(0),
          mOrigin(nullptr)
    {}

    SegmentExtremaBase(const SegmentExtremaBase &) = delete;
    SegmentExtremaBase &operator=(const SegmentExtremaBase &) = delete;
    ~SegmentExtremaBase() = default;

    //! Setup Matas traversal buffers for an image size.
    void SetupImage(const IndexRange<2> &rect);

    //! Generate regions using the sorted-pixel traversal.
    void GenerateRegions();

    //! Generate regions while optionally collecting additional per-level statistics.
    template <class StatsT>
    void generateRegions(StatsT &stats);

    //! Get number of levels being considered.
    [[nodiscard]] unsigned levels() const
    {
      return mLevelStart.empty() ? 0u : unsigned(mLevelStart.size() - 1);
    }

  protected:
    //! Find the labels around the pixel 'pix'.
    int connectedLabels(uint32_t *pix, uint32_t *labelArray, int &labelledNeighbours);
    uint32_t addRegion(uint32_t *pix, int level, int perimeterDelta);
    void addPixel(uint32_t *pix, int level, uint32_t reg, int perimeterDelta);
    uint32_t mergeRegions(uint32_t *pix, int level, uint32_t *labels, int n, int perimeterDelta);
    uint32_t findLabel(uint32_t *lab);
    void preparePixelOrder();
    void prepareEdgePixels();
    void clearRoiLabels(const IndexRange<2> &imageRange, const IndexRangeSet<2> &roi);

    //! Image-edge pixel offset and its intensity level.
    struct EdgePixel
    {
      uint32_t mOffset;
      int mLevel;
    };

    Array<uint32_t, 2> mPixs;
    bool mLabelsClear = false;
    std::vector<uint32_t> mParent;
    std::vector<uint32_t> mSortedPixels;
    std::vector<uint32_t> mLevelStart;
    std::vector<uint32_t> mLevelWrite;
    std::vector<uint32_t> mEdgePixels;
    std::vector<uint32_t> mEdgeLevelStart;
    std::vector<EdgePixel> mEdgeScratch;
    std::ptrdiff_t mStride;
    uint32_t *mOrigin;
  };

  //! @brief Maximally Stable Extremal Region's  (MSER's)

  // <p>In most images there are regions that can be detected with high repeatability since they
  // possess some distinguishing, invariant and stable property, the so called extremal regions.
  // Extremal regions have two desirable properties.  Firstly, the set is closed under
  // continuous (and thus perspective) transformation of image coordinates
  // and, secondly, it is closed under monotonic transformation of image intensities.
  // This class is an implementation of an efficient (near linear complexity) and practically
  // fast detection algorithm
  // for an affine-invariant stable subset of extremal regions, the maximally stable extremal
  // regions.</p>

  // <p> The concept can be explained informally as follows. Imagine all possible thresholdings
  // of a gray-level image I. We will refer to the pixels below a threshold as "black" and
  // to those above or equal as "white". If we were shown a movie of thresholded images It,
  // with frame t corresponding to threshold t, we would see first a white image. Subsequently
  // black spots corresponding to local intensity minima will appear and grow. At some point
  // regions corresponding to two local minima will merge. Finally, the last image will be
  // black. The set of all connected components of all frames of the movie is the set of all
  // maximal regions; minimal regions could be obtained by inverting the intensity of I and
  // running the same process.</p>

  // <p>References: <a href="http://cmp.felk.cvut.cz/~matas/papers/matas-bmvc02.pdf">J Matas et al. BMVC 2002</a>; Image and Vision Computing, 22(10):761-767, September 2004. </p>

  template <class PixelT>
  class SegmentExtrema : public SegmentExtremaBase
  {
  public:
    //! @brief Constructor.
    //! @param minRegionSize - Minimum region size in pixels to detect.
    //! @param theMinMargin - Threshold for region stability.
    //! @param nLimitMaxPixelValue - Maximum pixel value to consider; pixels above it are ignored.
    explicit SegmentExtrema(uint32_t minRegionSize = 12, int theMinMargin = 10, int nLimitMaxPixelValue = 255)
        : SegmentExtremaBase(minRegionSize, theMinMargin, nLimitMaxPixelValue)
    {
      assert(minRegionSize > 0);
      assert(nLimitMaxPixelValue > 0);
    }

    //! @brief Segment image with boundaries
    //! The boundaries generated by this function are not ordered. If you require ordered
    //! boundaries you can use its 'order()' method to sort them.
    std::vector<Boundary> apply(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      sortPixels(img);
      GenerateRegions();
      thresholds();
      return growRegionBoundary(img);
    }

    //! @brief As apply(), each region with the measurements made in finding it (ExtremalRegion: margin, area, perimeter, ...).
    std::vector<ExtremalRegion> applyRegions(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      sortPixels(img);
      GenerateRegions();
      thresholds();
      return SegmentExtremaCore::growRegionRecords(img, mFlood);
    }

    //! @brief Segment image using callback
    //! The callback is given, a location of a pixel inside the boundary, the threshold and
    //! @param img Image to segment.
    //! @param callback Callback to apply to each region.
    //! The argument for the callback are:
    //!   Index<2> - location in a region
    //!   int - Threshold to apply
    //!   size_t - Expected area of the region.

    template <typename CallbackT>
      requires std::invocable<CallbackT &, const Index<2> &, int, uint32_t>
    void apply(const Array<PixelT, 2> &img, CallbackT &&callback)
    {
      // (Unconstrained, this overload also captured apply(img, roi), which then didn't compile.)
      if(img.range().empty())
        return;
      sortPixels(img);
      GenerateRegions();
      thresholds();

      auto end = mRegionMap.begin();
      end += mLabelAlloc;
      for(auto it = mRegionMap.begin(); it != end; ++it) {

        for(const auto &at : it->mThresh) {
          callback(it->mMinat, at.mThresh, at.mArea);
        }
        it->mThresh.clear();
      }
    }

    //! @brief Segment image into label images.
    //! Generates labeled images.
    std::vector<Array<int, 2>> applyMask(const Array<PixelT, 2> &img)
    {
      if(img.range().empty())
        return {};
      sortPixels(img);
      GenerateRegions();
      thresholds();
      return growRegionMask(img);
    }

    //! Apply operation to the specified non-overlapping regions of interest.
    //! With border rejection enabled, regions touching the ROI boundary are rejected.
    //! The returned boundaries are not ordered.
    //! @throws std::invalid_argument if clipped ROI rectangles overlap.
    std::vector<Boundary> apply(const Array<PixelT, 2> &img, const IndexRangeSet<2> &roi)
    {
      if(img.range().empty())
        return {};
      sortPixels(img, roi);
      if(mValueRange.empty())
        return {};
      mLabelsClear = false;
      GenerateRegions();
      clearRoiLabels(img.range(), roi);
      if(mLabelAlloc == 0)
        return {};
      thresholds();
      if(mRejectBorderRegions)
        return growRegionBoundary(img);
      const auto roiImage = makeRoiImage(img, roi);
      return growRegionBoundary(roiImage);
    }

    //! Apply operation to the specified non-overlapping regions of interest and generate masks.
    //! With border rejection enabled, regions touching the ROI boundary are rejected.
    //! @throws std::invalid_argument if clipped ROI rectangles overlap.
    std::vector<Array<int, 2>> applyMask(const Array<PixelT, 2> &img, const IndexRangeSet<2> &roi)
    {
      if(img.range().empty())
        return {};
      sortPixels(img, roi);
      if(mValueRange.empty())
        return {};
      mLabelsClear = false;
      GenerateRegions();
      clearRoiLabels(img.range(), roi);
      if(mLabelAlloc == 0)
        return {};
      thresholds();
      if(mRejectBorderRegions)
        return growRegionMask(img);
      const auto roiImage = makeRoiImage(img, roi);
      return growRegionMask(roiImage);
    }

  protected:
    //! Sort pixels by value. Pixels above the value limit are ignored.
    //! @throws std::out_of_range if the image contains negative values.
    bool sortPixels(const Array<PixelT, 2> &nimg);

    //! Sort pixels in the specified regions of interest.
    //! @throws std::invalid_argument if clipped ROI rectangles overlap.
    bool sortPixels(const Array<PixelT, 2> &img, const IndexRangeSet<2> &roi);

    //! Make a local image containing only the ROI pixels and a one-pixel exterior fence.
    Array<PixelT, 2> makeRoiImage(const Array<PixelT, 2> &img, const IndexRangeSet<2> &roi) const;

    //! Grow regions using the shared output implementation.
    std::vector<Boundary> growRegionBoundary(const Array<PixelT, 2> &img)
    {
      return SegmentExtremaCore::growRegionBoundary(img, mFlood);
    }

    //! Grow masks using the shared output implementation.
    std::vector<Array<int, 2>> growRegionMask(const Array<PixelT, 2> &img)
    {
      return SegmentExtremaCore::growRegionMask(img, mFlood);
    }

    FloodRegionC<PixelT> mFlood;//!< Region fill code.
  };

  template <class PixelT>
  bool SegmentExtrema<PixelT>::sortPixels(const Array<PixelT, 2> &img)
  {
    SetupImage(img.range());

    mLevelStart.assign(size_t(mLimitMaxValue + 2), 0);
    mEdgeScratch.clear();
    mPerimeterExact = true;
    fill(clipUnsafe(mPixs, img.range()), 0);

    // Count pixels at each level, finding the range of values as we go.
    mValueRange = IndexRange<1>::mostEmpty();
    for(auto it = img.begin(); it.valid(); ++it) {
      const int val = int(*it);
      if(val > mLimitMaxValue)
        continue;
      if(val < 0)
        throw std::out_of_range("SegmentExtrema: negative pixel values are not supported");
      mValueRange.involve(val);
      ++mLevelStart[size_t(val + 1)];
    }

    preparePixelOrder();
    const auto addPixel = [&](int row, int col) {
      const auto index = toIndex(row, col);
      const int val = int(img[index]);
      if(val > mLimitMaxValue)
        return EdgePixel {0, -1};
      auto &label = mPixs[index];
      const uint32_t offset = static_cast<uint32_t>(&label - mOrigin);
      mSortedPixels[--mLevelWrite[size_t(val)]] = offset;
      return EdgePixel {offset, val};
    };
    const auto addEdgePixel = [&](int row, int col) {
      EdgePixel edge = addPixel(row, col);
      if(edge.mLevel >= 0)
        mEdgeScratch.push_back(edge);
    };
    const auto &rows = img.range().range(0);
    const auto &cols = img.range().range(1);
    for(int col = cols.min(); col <= cols.max(); ++col)
      addEdgePixel(rows.min(), col);
    for(int row = rows.min() + 1; row < rows.max(); ++row) {
      addEdgePixel(row, cols.min());
      if(cols.max() != cols.min()) {
        for(int col = cols.min() + 1; col < cols.max(); ++col)
          addPixel(row, col);
        addEdgePixel(row, cols.max());
      }
    }
    if(rows.max() != rows.min()) {
      for(int col = cols.min(); col <= cols.max(); ++col)
        addEdgePixel(rows.max(), col);
    }
    prepareEdgePixels();
    mLabelsClear = !mValueRange.empty();
    return true;
  }

  template <class PixelT>
  bool SegmentExtrema<PixelT>::sortPixels(const Array<PixelT, 2> &img, const IndexRangeSet<2> &roi)
  {
    SetupImage(img.range());

    mLevelStart.assign(size_t(mLimitMaxValue + 2), 0);
    mEdgeScratch.clear();
    mPerimeterExact = true;

    std::vector<IndexRange<2>> roiRanges;
    for(auto rit : roi) {
      IndexRange<2> rng = rit;
      if(!rng.clipBy(img.range()) || rng.empty())
        continue;
      for(const auto &previous : roiRanges) {
        if(rng.min(0) <= previous.max(0) && previous.min(0) <= rng.max(0)
           && rng.min(1) <= previous.max(1) && previous.min(1) <= rng.max(1))
          throw std::invalid_argument("SegmentExtrema: ROI rectangles must not overlap");
      }
      roiRanges.push_back(rng);
    }

    if(!mLabelsClear) {
      fill(clipUnsafe(mPixs, img.range()), 0);
      mLabelsClear = true;
    }

    // Mark ROI pixels and count the levels considered by the region scan.
    mValueRange = IndexRange<1>::mostEmpty();
    size_t roiArea = 0;
    mLabelsClear = false;
    for(const auto &rng : roiRanges) {
      for(int row = rng.min(0); row <= rng.max(0); ++row) {
        for(int col = rng.min(1); col <= rng.max(1); ++col) {
          const auto index = toIndex(row, col);
          auto &mark = mPixs[index];
          mark = 1;
          ++roiArea;
          const int val = int(img[index]);
          if(val > mLimitMaxValue)
            continue;
          if(val < 0)
            throw std::out_of_range("SegmentExtrema: negative pixel values are not supported");
          mValueRange.involve(val);
          ++mLevelStart[size_t(val + 1)];
        }
      }
    }
    if(mMaxSizeIsImageArea)
      mMaxSize = roiArea;

    preparePixelOrder();

    // Place each ROI pixel; only rectangle borders can touch the ROI boundary.
    for(const auto &rng : roiRanges) {
      for(int row = rng.min(0); row <= rng.max(0); ++row) {
        for(int col = rng.min(1); col <= rng.max(1); ++col) {
          const auto index = toIndex(row, col);
          auto &mark = mPixs[index];
          mark = 2;
          const int val = int(img[index]);
          if(val > mLimitMaxValue)
            continue;
          auto *label = &mark;
          const uint32_t offset = static_cast<uint32_t>(label - mOrigin);
          mSortedPixels[--mLevelWrite[size_t(val)]] = offset;
          const bool rectangleBorder = row == rng.min(0) || row == rng.max(0) || col == rng.min(1)
            || col == rng.max(1);
          if(rectangleBorder
             && (mPixs[toIndex(row - 1, col)] == 0 || mPixs[toIndex(row + 1, col)] == 0
                 || mPixs[toIndex(row, col - 1)] == 0 || mPixs[toIndex(row, col + 1)] == 0))
            mEdgeScratch.push_back({offset, val});
        }
      }
    }

    // Restore the zero-initialized label image before GenerateRegions() consumes it.
    for(const auto &rng : roiRanges) {
      for(int row = rng.min(0); row <= rng.max(0); ++row) {
        for(int col = rng.min(1); col <= rng.max(1); ++col)
          mPixs[toIndex(row, col)] = 0;
      }
    }
    mLabelsClear = true;
    prepareEdgePixels();
    return true;
  }

  template <class PixelT>
  Array<PixelT, 2> SegmentExtrema<PixelT>::makeRoiImage(const Array<PixelT, 2> &img,
                                                        const IndexRangeSet<2> &roi) const
  {
    IndexRange<2> bounds = roi.enclosingRange();
    if(!bounds.clipBy(img.range()) || bounds.empty())
      return {};
    bounds = bounds.expand(1);
    bounds.clipBy(img.range());
    Array<PixelT, 2> roiImage(bounds, PixelT(mValueRange.max()));
    for(auto rit : roi) {
      IndexRange<2> rng = rit;
      if(!rng.clipBy(img.range()) || rng.empty())
        continue;
      for(int row = rng.min(0); row <= rng.max(0); ++row) {
        for(int col = rng.min(1); col <= rng.max(1); ++col) {
          const auto index = toIndex(row, col);
          roiImage[index] = img[index];
        }
      }
    }
    return roiImage;
  }

  template <bool kCheckBounds, class PixelT>
  bool SegmentExtremaCore::traceContour(const Array<PixelT, 2> &img,
                                        int threshold,
                                        const CrackC &startEdge,
                                        Boundary &boundary,
                                        size_t reserveEdges,
                                        uint64_t maxEdges) const
  {
    const auto *origin = img.origin_address();
    const std::ptrdiff_t rowStride = img.strides()[0];
    const std::ptrdiff_t colStride = img.strides()[1];
    const auto pixelAddress = [origin, rowStride, colStride](const Index<2> &at) {
      return origin + rowStride * at[0] + colStride * at[1];
    };
    const auto inside = [&img, threshold, &pixelAddress](const Index<2> &at) {
      (void)img;
      if constexpr(kCheckBounds) {
        return img.range().contains(at) && int(*pixelAddress(at)) <= threshold;
      } else {
        assert(img.range().contains(at));
        return int(*pixelAddress(at)) <= threshold;
      }
    };
    if(!inside(startEdge.leftPixel()) || inside(startEdge.rightPixel()))
      return false;

    CrackC edge = startEdge;
    std::vector<CrackC> edges;
    edges.reserve(reserveEdges);

    for(uint64_t count = 0; count < maxEdges; ++count) {
      edges.push_back(edge);
      const auto vertex = edge.vertexEnd();
      CrackC nextEdge;
      int nextRank = std::numeric_limits<int>::max();
      bool northwest;
      bool northeast;
      bool southwest;
      bool southeast;
      if constexpr(kCheckBounds) {
        northwest = inside(toIndex(vertex[0] - 1, vertex[1] - 1));
        northeast = inside(toIndex(vertex[0] - 1, vertex[1]));
        southwest = inside(toIndex(vertex[0], vertex[1] - 1));
        southeast = inside(vertex);
      } else {
        assert(img.range().contains(toIndex(vertex[0] - 1, vertex[1] - 1)));
        assert(img.range().contains(toIndex(vertex[0] - 1, vertex[1])));
        assert(img.range().contains(toIndex(vertex[0], vertex[1] - 1)));
        assert(img.range().contains(vertex));
        const PixelT *vertexPixel = pixelAddress(vertex);
        northwest = int(*(vertexPixel - rowStride - colStride)) <= threshold;
        northeast = int(*(vertexPixel - rowStride)) <= threshold;
        southwest = int(*(vertexPixel - colStride)) <= threshold;
        southeast = int(*vertexPixel) <= threshold;
      }
      for(int direction = 0; direction < 4; ++direction) {
        const bool isBoundary = direction == 0 ? southeast && !southwest : direction == 1 ? northeast && !southeast : direction == 2 ? northwest && !northeast : southwest && !northwest;
        if(!isBoundary)
          continue;
        CrackC candidate(vertex, static_cast<CrackCodeT>(direction));
        int relative = (direction - int(edge.crackCode()) + 4) % 4;
        int rank = relative == 1 ? 0 : relative == 0 ? 1 : relative == 3 ? 2 : 3;
        if(rank < nextRank) {
          nextEdge = candidate;
          nextRank = rank;
        }
      }
      if(nextRank == std::numeric_limits<int>::max())
        return false;
      if(nextEdge == startEdge) {
        Boundary traced(std::move(edges), BoundaryOrientationT::INSIDE_LEFT);
        boundary = std::move(traced);
        return true;
      }
      edge = nextEdge;
    }
    return false;
  }

  template <bool kCheckBounds, class PixelT>
  bool SegmentExtremaCore::traceRegionBoundary(const Array<PixelT, 2> &img,
                                               const Index<2> &seed,
                                               int threshold,
                                               uint32_t area,
                                               int32_t perimeter,
                                               Boundary &boundary) const
  {
    if(perimeter <= 0 || !img.range().contains(seed))
      return false;
    const auto *origin = img.origin_address();
    const std::ptrdiff_t rowStride = img.strides()[0];
    const std::ptrdiff_t colStride = img.strides()[1];
    const auto pixelAddress = [origin, rowStride, colStride](const Index<2> &at) {
      return origin + rowStride * at[0] + colStride * at[1];
    };
    const auto inside = [&img, threshold, &pixelAddress](const Index<2> &at) {
      (void)img;
      if constexpr(kCheckBounds) {
        return img.range().contains(at) && int(*pixelAddress(at)) <= threshold;
      } else {
        assert(img.range().contains(at));
        return int(*pixelAddress(at)) <= threshold;
      }
    };
    if(!inside(seed))
      return false;

    const int row = seed[0];
    int scanColumn = seed[1];
    Boundary outer;
    int64_t outerArea = 0;
    int64_t initialHoleArea = 0;
    std::vector<Boundary> initialHoles;
    while(true) {
      if constexpr(kCheckBounds) {
        while(scanColumn <= img.range().max(1) && !inside(toIndex(row, scanColumn)))
          scanColumn++;
        if(scanColumn > img.range().max(1))
          return false;
      } else {
        assert(scanColumn <= img.range().max(1));
        assert(inside(toIndex(row, scanColumn)));
      }
      int rightColumn = scanColumn;
      if constexpr(kCheckBounds) {
        while(rightColumn < img.range().max(1) && inside(toIndex(row, rightColumn + 1)))
          rightColumn++;
      } else {
        while(inside(toIndex(row, rightColumn + 1)))
          rightColumn++;
      }

      Boundary contour;
      const CrackC startEdge = CrackC::fromPixel(toIndex(row, rightColumn), CrackCode(CrackCodeT::CR_UP));
      if(!traceContour<kCheckBounds>(img, threshold, startEdge, contour, size_t(perimeter), uint64_t(perimeter)))
        return false;
      if(initialHoles.empty() && contour.size() == size_t(perimeter)) {
        boundary = std::move(contour);
        return true;
      }
      const int contourArea = contour.area();
      if(contourArea > 0) {
        outerArea = contourArea;
        outer = std::move(contour);
        break;
      }
      if(contourArea == 0)
        return false;
      initialHoleArea += contourArea;
      initialHoles.push_back(std::move(contour));

      int rightCrossing = std::numeric_limits<int>::min();
      for(const auto &edge : initialHoles.back().edges()) {
        int crossingRow;
        if(edge.crackCode() == CrackCodeT::CR_DOWN)
          crossingRow = edge.at()[0];
        else if(edge.crackCode() == CrackCodeT::CR_UP)
          crossingRow = edge.at()[0] - 1;
        else
          continue;
        if(crossingRow == row)
          rightCrossing = std::max(rightCrossing, edge.at()[1]);
      }
      if(rightCrossing == std::numeric_limits<int>::min())
        return false;
      if(rightCrossing <= rightColumn)
        return false;
      scanColumn = rightCrossing;
      if constexpr(kCheckBounds) {
        if(scanColumn > img.range().max(1))
          return false;
      }
      assert(inside(toIndex(row, scanColumn)));
    }

    if(initialHoles.empty() && outer.size() == size_t(perimeter) && outerArea == area) {
      boundary = std::move(outer);
      return true;
    }

    std::vector<CrackC> outputEdges;
    outputEdges.reserve(size_t(perimeter));
    auto &seenEdges = mSeenEdges;
    seenEdges.reset(seed, size_t(perimeter));
    auto &outputEdgeSet = mOutputEdgeSet;
    outputEdgeSet.reset(seed, size_t(perimeter));
    int64_t totalArea = outerArea + initialHoleArea;
    for(const auto &edge : outer.edges()) {
      outputEdges.push_back(edge);
      seenEdges.insert(edge);
      outputEdgeSet.insert(edge);
    }
    for(const auto &hole : initialHoles) {
      for(const auto &edge : hole.edges()) {
        if(seenEdges.insert(edge) && outputEdgeSet.insert(edge))
          outputEdges.push_back(edge);
      }
    }
    if(outputEdges.size() == size_t(perimeter) && totalArea == area) {
      boundary = Boundary(std::move(outputEdges), BoundaryOrientationT::INSIDE_LEFT);
      return true;
    }
    if(outputEdges.size() > size_t(perimeter))
      return false;

    const auto &rows = img.range().range(0);
    const auto &cols = img.range().range(1);
    int firstCrossingRow = std::numeric_limits<int>::max();
    int lastCrossingRow = std::numeric_limits<int>::min();
    for(const auto &edge : outer.edges()) {
      int crossingRow;
      if(edge.crackCode() == CrackCodeT::CR_DOWN)
        crossingRow = edge.at()[0];
      else if(edge.crackCode() == CrackCodeT::CR_UP)
        crossingRow = edge.at()[0] - 1;
      else
        continue;
      firstCrossingRow = std::min(firstCrossingRow, crossingRow);
      lastCrossingRow = std::max(lastCrossingRow, crossingRow);
    }
    if(firstCrossingRow > lastCrossingRow)
      return false;
    if constexpr(kCheckBounds) {
      firstCrossingRow = std::max(firstCrossingRow, rows.min());
      lastCrossingRow = std::min(lastCrossingRow, rows.max());
    } else {
      assert(firstCrossingRow >= rows.min());
      assert(lastCrossingRow <= rows.max());
    }
    if(firstCrossingRow > lastCrossingRow)
      return false;
    std::vector<std::vector<int>> crossings(size_t(lastCrossingRow - firstCrossingRow + 1));
    for(const auto &edge : outer.edges()) {
      int crossingRow;
      if(edge.crackCode() == CrackCodeT::CR_DOWN)
        crossingRow = edge.at()[0];
      else if(edge.crackCode() == CrackCodeT::CR_UP)
        crossingRow = edge.at()[0] - 1;
      else
        continue;
      if constexpr(kCheckBounds) {
        if(!rows.contains(crossingRow))
          continue;
      } else {
        assert(crossingRow >= firstCrossingRow && crossingRow <= lastCrossingRow);
      }
      crossings[size_t(crossingRow - firstCrossingRow)].push_back(edge.at()[1]);
    }

    int minOuterRow = std::numeric_limits<int>::max();
    int maxOuterRow = std::numeric_limits<int>::min();
    int minOuterCol = std::numeric_limits<int>::max();
    int maxOuterCol = std::numeric_limits<int>::min();
    for(const auto &edge : outer.edges()) {
      const auto endVertex = edge.vertexEnd();
      minOuterRow = std::min({minOuterRow, edge.at()[0], endVertex[0]});
      maxOuterRow = std::max({maxOuterRow, edge.at()[0], endVertex[0]});
      minOuterCol = std::min({minOuterCol, edge.at()[1], endVertex[1]});
      maxOuterCol = std::max({maxOuterCol, edge.at()[1], endVertex[1]});
    }
    const uint64_t outerBoxArea = uint64_t(int64_t(maxOuterRow) - minOuterRow) *
                                  uint64_t(int64_t(maxOuterCol) - minOuterCol);
    const uint64_t maxContourEdges = outerBoxArea * 4 + 4;

    const auto processContour = [&](const CrackC &startEdge) {
      if(seenEdges.contains(startEdge))
        return true;
      Boundary contour;
      if(!traceContour<kCheckBounds>(img, threshold, startEdge, contour, 0, maxContourEdges))
        return false;
      for(const auto &edge : contour.edges())
        seenEdges.insert(edge);
      const int contourArea = contour.area();
      if(contourArea < 0) {
        totalArea += contourArea;
        for(const auto &edge : contour.edges()) {
          if(outputEdges.size() >= size_t(perimeter))
            return false;
          if(outputEdgeSet.insert(edge))
            outputEdges.push_back(edge);
        }
      }
      if(outputEdges.size() == size_t(perimeter) && totalArea == area)
        return true;
      return outputEdges.size() <= size_t(perimeter);
    };

    for(size_t rowOffset = 0; rowOffset < crossings.size(); ++rowOffset) {
      auto &rowCrossings = crossings[rowOffset];
      std::sort(rowCrossings.begin(), rowCrossings.end());
      if(rowCrossings.size() % 2 != 0)
        return false;
      const int currentRow = firstCrossingRow + int(rowOffset);
      for(size_t crossing = 0; crossing + 1 < rowCrossings.size(); crossing += 2) {
        int firstColumn = rowCrossings[crossing];
        int lastColumn = rowCrossings[crossing + 1];
        if constexpr(kCheckBounds) {
          firstColumn = std::max(firstColumn, cols.min());
          lastColumn = std::min(lastColumn, cols.max() + 1);
        } else {
          assert(firstColumn >= cols.min());
          assert(lastColumn <= cols.max() + 1);
        }
        for(int col = firstColumn; col < lastColumn; ++col) {
          const auto pixel = toIndex(currentRow, col);
          if(!inside(pixel))
            continue;
          if(!inside(up(pixel)) && !processContour(CrackC::fromPixel(pixel, CrackCode(CrackCodeT::CR_LEFT))))
            return false;
          if(!inside(right(pixel)) && !processContour(CrackC::fromPixel(pixel, CrackCode(CrackCodeT::CR_UP))))
            return false;
          if(!inside(down(pixel)) && !processContour(CrackC::fromPixel(pixel, CrackCode(CrackCodeT::CR_RIGHT))))
            return false;
          if(!inside(left(pixel)) && !processContour(CrackC::fromPixel(pixel, CrackCode(CrackCodeT::CR_DOWN))))
            return false;
          if(outputEdges.size() == size_t(perimeter) && totalArea == area) {
            boundary = Boundary(std::move(outputEdges), BoundaryOrientationT::INSIDE_LEFT);
            return true;
          }
        }
      }
    }
    if(outputEdges.size() != size_t(perimeter) || totalArea != area)
      return false;
    boundary = Boundary(std::move(outputEdges), BoundaryOrientationT::INSIDE_LEFT);
    return true;
  }

  template <class PixelT>
  std::vector<Boundary> SegmentExtremaCore::growRegionBoundary(const Array<PixelT, 2> &img,
                                                                FloodRegionC<PixelT> &flood)
  {
    flood.SetupImage(img);

    std::vector<Boundary> bounds;
    bounds.reserve(size_t(img.range().area()) / (mMinSize * 3u));
    if(mLabelAlloc == 0)
      return bounds;
    auto end = mRegionMap.begin();
    end += mLabelAlloc;
    for(auto it = mRegionMap.begin(); it != end; ++it) {
      if(!it->mThresh.empty()) {
        growRegionBoundary(img, flood, bounds, *it);
      }
      it->mThresh.clear();
    }

    return bounds;
  }

  template <class PixelT>
  void SegmentExtremaCore::growRegionBoundary(const Array<PixelT, 2> &img,
                                               FloodRegionC<PixelT> &flood,
                                               std::vector<Boundary> &ret,
                                               ExtremaRegion &region)
  {
    traceRegionThresholds(img, flood, region, [&ret](Boundary &&boundary, const ExtremaThreshold &, bool) { ret.push_back(std::move(boundary)); });
  }

  template <class PixelT>
  std::vector<SegmentExtremaCore::ExtremalRegion> SegmentExtremaCore::growRegionRecords(const Array<PixelT, 2> &img,
                                                                                         FloodRegionC<PixelT> &flood)
  {
    flood.SetupImage(img);
    std::vector<ExtremalRegion> records;
    if(mLabelAlloc == 0)
      return records;
    records.reserve(size_t(img.range().area()) / (mMinSize * 3u));
    auto end = mRegionMap.begin() + mLabelAlloc;
    for(auto it = mRegionMap.begin(); it != end; ++it) {
      if(!it->mThresh.empty()) {
        const ExtremaRegion &region = *it;
        traceRegionThresholds(img, flood, *it, [&records, &region](Boundary &&boundary, const ExtremaThreshold &threshold, bool touches) {
          records.push_back(ExtremalRegion {std::move(boundary), threshold.mThresh, threshold.mMargin, threshold.mArea, threshold.mPerimeter,
                                            threshold.mEuler, region.mMinValue, region.mMaxValue, touches});
        });
      }
      it->mThresh.clear();
    }
    return records;
  }

  template <class PixelT, class EmitT>
  void SegmentExtremaCore::traceRegionThresholds(const Array<PixelT, 2> &img, FloodRegionC<PixelT> &flood, ExtremaRegion &region, EmitT &&emit)
  {
    for(size_t i = 0; i < region.mThresh.size(); i++) {
      Boundary boundary;
      const auto &threshold = region.mThresh[i];
      const size_t regionLabel = size_t(&region - mRegionMap.data()) + 1;
      const bool touchesImageBorder = mRegionCounts[regionLabel].mTouchLevel <= threshold.mThresh;
      bool traced = false;
      if(mPerimeterExact) {
        traced = touchesImageBorder ? traceRegionBoundary<true>(img,
                                                                region.mMinat,
                                                                threshold.mThresh,
                                                                threshold.mArea,
                                                                threshold.mPerimeter,
                                                                boundary)
                                    : traceRegionBoundary<false>(img,
                                                                 region.mMinat,
                                                                 threshold.mThresh,
                                                                 threshold.mArea,
                                                                 threshold.mPerimeter,
                                                                 boundary);
      }
      if(!traced && !flood.GrowRegion(region.mMinat, FloodRegionLessThanThresholdC<PixelT>(PixelT(threshold.mThresh)), boundary, mMaxSize)) {
        SPDLOG_WARN("growRegionBoundary, Failed to grow region at:{} Threshold:{} Area:{} SeedValue:{}", region.mMinat, threshold.mThresh, threshold.mArea, flood.Image()[region.mMinat]);
        continue;
      }
#ifndef NDEBUG
      if(boundary.area() != int(threshold.mArea)) {
        SPDLOG_WARN("Area mismatch, At:{} Threshold:{} Boundary Size={} Area:{} Expected:{} ", region.mMinat, threshold.mThresh, boundary.size(), boundary.area(), threshold.mArea);
      }
      if(mPerimeterExact && boundary.size() != size_t(threshold.mPerimeter))
        SPDLOG_WARN("Perimeter mismatch, At:{} Threshold:{} Boundary Size={} Expected:{}", region.mMinat, threshold.mThresh, boundary.size(), threshold.mPerimeter);
#endif
      emit(std::move(boundary), threshold, touchesImageBorder);
    }
  }

  template <class PixelT>
  std::vector<Array<int, 2>> SegmentExtremaCore::growRegionMask(const Array<PixelT, 2> &img,
                                                                 FloodRegionC<PixelT> &flood)
  {
    flood.SetupImage(img);

    std::vector<Array<int, 2>> masks;
    if(mLabelAlloc == 0)
      return masks;
    auto end = mRegionMap.begin() + mLabelAlloc;
    for(auto it = mRegionMap.begin(); it != end; ++it) {
      if(!it->mThresh.empty()) {
        auto regions = growRegionMask(flood, *it);
        masks.insert(masks.end(), regions.begin(), regions.end());
      }
      it->mThresh.clear();
    }

    return masks;
  }

  template <class PixelT>
  std::vector<Array<int, 2>> SegmentExtremaCore::growRegionMask(FloodRegionC<PixelT> &flood, ExtremaRegion &region)
  {
    std::vector<Array<int, 2>> ret;
    //cerr << " thresholds=" << region.nThresh << "\n";
    for(size_t i = 0; i < region.mThresh.size(); i++) {
      Array<int, 2> mask;
      if(flood.GrowRegion(region.mMinat, FloodRegionLessThanThresholdC<PixelT>(PixelT(region.mThresh[i].mThresh)), mask, 1, mMaxSize))
        ret.push_back(std::move(mask));
    }
    return ret;
  }

}// namespace Ravl2
