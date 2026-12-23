// This file is part of RAVL2, Recognition And Vision Library 2
// MIT licence.

//! @file
//! @brief Grey-level morphology with flat structuring elements: dilate, erode, open and close on images and
//! masks, and on rectangle sets (IndexRangeSet) by rectangles.
//! @details
//! dilate(image, element) at p is the largest image value at p - d over the element's offsets d, so a single bright
//! pixel grows into the element's shape; erode() at p is the smallest value at p + d. On a mask (0 and any other
//! value, as 0 and 255) these are binary dilation and erosion. Pixels outside the image are left out: neither
//! operation grows or shrinks anything from beyond the image's edge, as OpenCV's defaults.
//!
//! An element is a list of horizontal runs of offsets (row, columns from, to), so any shape works. For elements up
//! to 5 rows tall each output row is made directly: for each distinct run of columns the best of the image rows it
//! takes, then the best along the row, in one or two vectorised passes over the row each. Taller elements take,
//! for each run of columns, a sliding best along the rows by doubling (bests of 2, 4, 8 ... neighbours:
//! log2(width) + 1 passes) and, for each block of consecutive element rows, one down the columns (van Herk /
//! Gil-Werman over whole rows), worked in strips of rows that stay in cache. On x86-64 (GCC, Clang) the loops are
//! also compiled for AVX2, used where the processor has it. Coordinates are (row, col) offsets; images keep their
//! own ranges (which may start anywhere).
//!
//! Speed, one thread on one core, dilating a 1920 x 1080 image (2026-12-23, GCC 13 Release, AVX2; OpenCV 4.6, one
//! thread, on the same machine in brackets):
//! | element                  | uint8            | float            |
//! |--------------------------|------------------|------------------|
//! | ellipse(3, 3) (a cross)  | 0.13 ms (0.10)   | 0.77 ms (0.39)   |
//! | rectangle(3, 3)          | 0.09 ms (0.10)   | 0.60 ms (0.41)   |
//! | ellipse(5, 5)            | 0.18 ms (0.22)   | 1.1 ms (0.86)    |
//! | ellipse(9, 9)            | 0.49 ms (0.67)   | 2.2 ms (2.5)     |
//! | rectangle(15, 15)        | 0.34 ms (0.33)   | 1.8 ms (1.2)     |
//! | ellipse(15, 15)          | 1.1 ms (1.9)     | 4.8 ms (7.0)     |
//! | ellipse(81, 81)          | 6.5 ms (56)      | 35 ms (210)      |
//! Float's small elements are bound by memory; 0.1 ms of their time is the new array being zeroed.
//!
//! @code
//! // OpenCV's cv::morphologyEx(mask, out, cv::MORPH_OPEN, cv::getStructuringElement(cv::MORPH_ELLIPSE, {5, 5})):
//! const Array<uint8_t, 2> out = open(mask, StructuringElement::ellipse(5, 5));
//! @endcode
//! All functions are thread-safe.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/IndexRangeSet.hh"

namespace Ravl2
{
  //! @brief A flat structuring element: a set of (row, col) offsets, as horizontal runs.
  class StructuringElement
  {
  public:
    //! Offsets (row, colMin) to (row, colMax), both included.
    struct Run {
      int row = 0;
      int colMin = 0;
      int colMax = 0;
    };

    StructuringElement() = default;

    //! From runs. Runs that overlap or touch on a row are merged. Throws std::invalid_argument if a run is empty
    //! (colMax < colMin).
    explicit StructuringElement(std::vector<Run> runs);

    //! Every offset in 'offsets' (rows and columns), e.g. {{-1, 1}, {-2, 2}} for 3 rows by 5 columns, centred.
    [[nodiscard]] static StructuringElement rectangle(const IndexRange<2> &offsets);

    //! 'rows' by 'cols', centred as OpenCV's: offsets from -(size / 2) to size - 1 - size / 2. MORPH_RECT.
    [[nodiscard]] static StructuringElement rectangle(int rows, int cols);

    //! OpenCV's MORPH_ELLIPSE of 'rows' by 'cols', the same offsets, so results match: each row's half width
    //! rounded from the ellipse through the size's half (3 x 3 is a cross).
    [[nodiscard]] static StructuringElement ellipse(int rows, int cols);

    //! OpenCV's MORPH_CROSS of 'rows' by 'cols'.
    [[nodiscard]] static StructuringElement cross(int rows, int cols);

    //! Offsets within 'radius' (Euclidean) of (0, 0): a disc, 2 floor(radius) + 1 across.
    [[nodiscard]] static StructuringElement disc(float radius);

    //! The non-zero pixels of a mask, each at its index minus 'anchor'.
    [[nodiscard]] static StructuringElement fromMask(const Array<uint8_t, 2> &mask, const Index<2> &anchor);

    //! The runs, by row then column.
    [[nodiscard]] const std::vector<Run> &runs() const { return mRuns; }

    //! Number of offsets.
    [[nodiscard]] std::size_t size() const;

    [[nodiscard]] bool empty() const { return mRuns.empty(); }

    //! The offsets' bounding range; empty for an empty element.
    [[nodiscard]] IndexRange<2> range() const;

    //! The offsets negated: dilating by the reflection is what OpenCV's dilate does with an element that isn't
    //! symmetric about its anchor.
    [[nodiscard]] StructuringElement reflected() const;

  private:
    std::vector<Run> mRuns;
  };

  //! @brief What morphology keeps between calls: its row buffers, the element's plan and intermediate images.
  //! With the output array and a workspace kept from frame to frame, a loop over images of one size with one element
  //! allocates nothing after its first call. Holds no results; not thread-safe, so one per thread.
  //! @code
  //! MorphologyWorkspace<uint8_t> workspace;
  //! Array<uint8_t, 2> cleaned;
  //! const auto element = StructuringElement::ellipse(5, 5);
  //! for(;;) {
  //!   const Array<uint8_t, 2> &mask = nextMask();
  //!   open(cleaned, mask, element, workspace);
  //! }
  //! @endcode
  template <typename PixelT>
  class MorphologyWorkspace
  {
  public:
    struct Buffers;// defined in Morphology.cc

    MorphologyWorkspace();
    ~MorphologyWorkspace();
    MorphologyWorkspace(MorphologyWorkspace &&) noexcept;
    MorphologyWorkspace &operator=(MorphologyWorkspace &&) noexcept;
    MorphologyWorkspace(const MorphologyWorkspace &) = delete;
    MorphologyWorkspace &operator=(const MorphologyWorkspace &) = delete;

    //! Internal: the row buffers and the element's plan.
    [[nodiscard]] Buffers &buffers() { return *mBuffers; }

    //! Internal: intermediate image i, 0 to 2.
    [[nodiscard]] Array<PixelT, 2> &stage(std::size_t i) { return mStages.at(i); }

  private:
    std::unique_ptr<Buffers> mBuffers;
    std::array<Array<PixelT, 2>, 3> mStages;
  };

  //! @brief The largest value of image at p - d over the element's offsets d, for each p. Throws
  //! std::invalid_argument for an empty element. Instantiated for uint8_t, uint16_t, int16_t, int32_t, float and
  //! double.
  //! 'iterations' repeats it, as OpenCV's 'iterations' does (0 gives a copy; negative throws
  //! std::invalid_argument); the same for erode, and for open and close all the erosions, then all the dilations
  //! (or the other way round).
  template <typename PixelT>
  [[nodiscard]] Array<PixelT, 2> dilate(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief The smallest value of image at p + d over the element's offsets d, for each p (the largest value of the
  //! type where they're all outside the image).
  template <typename PixelT>
  [[nodiscard]] Array<PixelT, 2> erode(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief Erode, then dilate: removes bright parts the element doesn't fit in.
  template <typename PixelT>
  [[nodiscard]] Array<PixelT, 2> open(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief Dilate, then erode: fills dark gaps the element doesn't fit in.
  template <typename PixelT>
  [[nodiscard]] Array<PixelT, 2> close(const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief dilate() into 'out', which is reused if its range is the image's (it may be a view into a larger
  //! array, and only its pixels are written) and is otherwise replaced by a new array. 'out' may be 'image' itself
  //! or overlap it: the result is then made in the workspace and copied. Without a workspace one is made for the call.
  template <typename PixelT>
  void dilate(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
              int iterations = 1);

  //! @brief erode() into 'out' (see the dilate() that takes 'out').
  template <typename PixelT>
  void erode(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
             int iterations = 1);

  //! @brief open() into 'out' (see the dilate() that takes 'out').
  template <typename PixelT>
  void open(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
            int iterations = 1);

  //! @brief close() into 'out' (see the dilate() that takes 'out').
  template <typename PixelT>
  void close(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, MorphologyWorkspace<PixelT> &workspace,
             int iterations = 1);

  //! @brief dilate() into 'out', with a workspace for this call only.
  template <typename PixelT>
  void dilate(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief erode() into 'out', with a workspace for this call only.
  template <typename PixelT>
  void erode(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief open() into 'out', with a workspace for this call only.
  template <typename PixelT>
  void open(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief close() into 'out', with a workspace for this call only.
  template <typename PixelT>
  void close(Array<PixelT, 2> &out, const Array<PixelT, 2> &image, const StructuringElement &element, int iterations = 1);

  //! @brief A rectangle set dilated by a rectangle of offsets: every p + d for p in the set and d in 'offsets' (as
  //! dilate() of its pixels by StructuringElement::rectangle(offsets)).
  //! Throws std::invalid_argument if 'offsets' is empty.
  [[nodiscard]] IndexRangeSet<2> dilate(const IndexRangeSet<2> &set, const IndexRange<2> &offsets);

  //! @brief A rectangle set eroded by a rectangle of offsets: every p with p + d in the set for all d in 'offsets'.
  [[nodiscard]] IndexRangeSet<2> erode(const IndexRangeSet<2> &set, const IndexRange<2> &offsets);

  //! @brief Erode then dilate a rectangle set.
  [[nodiscard]] IndexRangeSet<2> open(const IndexRangeSet<2> &set, const IndexRange<2> &offsets);

  //! @brief Dilate then erode a rectangle set.
  [[nodiscard]] IndexRangeSet<2> close(const IndexRangeSet<2> &set, const IndexRange<2> &offsets);

#define RAVL2_MORPHOLOGY_EXTERN(PixelT)                                                                                                      \
  extern template class MorphologyWorkspace<PixelT>;                                                                                         \
  extern template Array<PixelT, 2> dilate(const Array<PixelT, 2> &, const StructuringElement &, int);                                        \
  extern template Array<PixelT, 2> erode(const Array<PixelT, 2> &, const StructuringElement &, int);                                         \
  extern template Array<PixelT, 2> open(const Array<PixelT, 2> &, const StructuringElement &, int);                                          \
  extern template Array<PixelT, 2> close(const Array<PixelT, 2> &, const StructuringElement &, int);                                         \
  extern template void dilate(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int); \
  extern template void erode(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);  \
  extern template void open(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);   \
  extern template void close(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, MorphologyWorkspace<PixelT> &, int);  \
  extern template void dilate(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                \
  extern template void erode(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                 \
  extern template void open(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);                                  \
  extern template void close(Array<PixelT, 2> &, const Array<PixelT, 2> &, const StructuringElement &, int);
  RAVL2_MORPHOLOGY_EXTERN(uint8_t)
  RAVL2_MORPHOLOGY_EXTERN(uint16_t)
  RAVL2_MORPHOLOGY_EXTERN(int16_t)
  RAVL2_MORPHOLOGY_EXTERN(int32_t)
  RAVL2_MORPHOLOGY_EXTERN(float)
  RAVL2_MORPHOLOGY_EXTERN(double)
#undef RAVL2_MORPHOLOGY_EXTERN

}// namespace Ravl2
