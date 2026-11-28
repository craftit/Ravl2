//
// A single-page vector document with physical units, written as PDF or SVG.
//

#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Types.hh"

namespace Ravl2
{
  //! An sRGB colour for vector output.
  struct VectorColour {
    uint8_t red = 0;
    uint8_t green = 0;
    uint8_t blue = 0;
    bool operator==(const VectorColour &) const = default;
  };

  //! @brief One page of vector graphics in millimetres, for output that must keep its physical size.
  //!
  //! For printing calibration targets, rulers and test charts at exact sizes: unlike an image, a PDF or SVG page
  //! carries its size, and a PDF printed at "actual size" (no fit-to-page) comes out at the stated millimetres.
  //!
  //! Coordinates follow RAVL2's image convention: a point is (down, across) in millimetres from the top-left of
  //! the page, i.e. (row, column). Ranges are Range<float, 2> in the same order.
  //!
  //! Save with ioSave("board.pdf", doc) or ioSave("board.svg", doc), or call toPdf() / toSvg().
  //!
  //! @code
  //! VectorDocument doc(VectorDocument::a4Portrait());
  //! doc.addRectangle(Range<float, 2>(toPoint<float>(20, 20), toPoint<float>(52, 52)));   // 32 mm square
  //! doc.addLine(toPoint<float>(280, 20), toPoint<float>(280, 120), 0.3f);                  // 100 mm ruler
  //! doc.addText(toPoint<float>(275, 20), "100 mm", 4.0f);
  //! ioSave("board.pdf", doc);
  //! @endcode
  //!
  //! Text uses the PDF base font Helvetica (no embedding) and is limited to printable ASCII; other characters
  //! are replaced with '?'.
  class VectorDocument
  {
  public:
    //! A4, 210 mm wide by 297 mm tall, as (height, width).
    [[nodiscard]] static Vector<float, 2> a4Portrait() { return toVector<float>(297, 210); }
    //! A4 landscape, as (height, width).
    [[nodiscard]] static Vector<float, 2> a4Landscape() { return toVector<float>(210, 297); }

    //! A blank page of 'pageSize' millimetres, (height, width).
    explicit VectorDocument(const Vector<float, 2> &pageSize = a4Portrait());

    //! Page size in millimetres, (height, width).
    [[nodiscard]] const Vector<float, 2> &pageSize() const { return mPageSize; }

    //! Filled rectangle.
    void addRectangle(const Range<float, 2> &rect, VectorColour fill = {});

    //! Straight line 'width' millimetres wide.
    void addLine(const Point<float, 2> &from, const Point<float, 2> &to, float width, VectorColour colour = {});

    //! Open (or 'closed') line through 'points'.
    void addPolyline(const std::vector<Point<float, 2>> &points, float width, VectorColour colour = {}, bool closed = false);

    //! Filled polygon.
    void addPolygon(const std::vector<Point<float, 2>> &points, VectorColour fill = {});

    //! Text with its baseline starting at 'at'. 'size' is the font size (em height) in millimetres.
    void addText(const Point<float, 2> &at, const std::string &text, float size, VectorColour colour = {});

    //! @brief Draw the dark pixels of a two-level image as filled rectangles covering 'placement'.
    //! Pixels below 'threshold' are drawn in 'colour'. Each pixel covers placement.size() / image size;
    //! horizontal runs, then identical runs in consecutive rows, are merged, so a marker board becomes a few
    //! hundred rectangles rather than a bitmap, and edges stay sharp at any printer resolution.
    //! @return the number of rectangles added.
    size_t addBinaryImage(const Array<uint8_t, 2> &image, const Range<float, 2> &placement, uint8_t threshold = 128, VectorColour colour = {});

    //! Number of items drawn.
    [[nodiscard]] size_t size() const { return mItems.size(); }

    //! The page as a PDF 1.4 file.
    [[nodiscard]] std::string toPdf() const;

    //! The page as an SVG file, sized in millimetres.
    [[nodiscard]] std::string toSvg() const;

    //! Write as PDF or SVG, chosen by the file extension (.pdf / .svg).
    //! @return false if the file can't be written or the extension is neither.
    bool save(const std::string &filename) const;

  private:
    struct Rect {
      Range<float, 2> rect;
      VectorColour fill;
    };
    struct Path {
      std::vector<Point<float, 2>> points;
      VectorColour colour;
      float width = 0;// 0 = filled
      bool closed = false;
    };
    struct Text {
      Point<float, 2> at;
      std::string text;
      float size = 0;
      VectorColour colour;
    };
    using Item = std::variant<Rect, Path, Text>;

    Vector<float, 2> mPageSize;
    std::vector<Item> mItems;
  };

}// namespace Ravl2
