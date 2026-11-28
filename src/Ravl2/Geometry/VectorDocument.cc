//
// A single-page vector document with physical units, written as PDF or SVG.
//

#include "Ravl2/Geometry/VectorDocument.hh"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <fmt/format.h>

#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/StreamOutput.hh"

namespace Ravl2
{
  namespace
  {
    constexpr double pointsPerMm = 72.0 / 25.4;

    //! Millimetres to PDF points.
    double pt(float mm)
    {
      return double(mm) * pointsPerMm;
    }

    //! Printable ASCII only (Helvetica's standard encoding); anything else becomes '?'.
    std::string asciiText(const std::string &text)
    {
      std::string out;
      out.reserve(text.size());
      for(char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if(c >= 0x80) {
          // Skip UTF-8 continuation bytes so each code point gives one '?'.
          if((c & 0xC0) != 0x80)
            out += '?';
          continue;
        }
        out += (c >= 0x20 && c < 0x7F) ? char(c) : '?';
      }
      return out;
    }

    std::string pdfString(const std::string &text)
    {
      std::string out;
      for(char c : asciiText(text)) {
        if(c == '(' || c == ')' || c == '\\')
          out += '\\';
        out += c;
      }
      return out;
    }

    std::string xmlText(const std::string &text)
    {
      std::string out;
      for(char c : asciiText(text)) {
        switch(c) {
          case '&': out += "&amp;"; break;
          case '<': out += "&lt;"; break;
          case '>': out += "&gt;"; break;
          case '"': out += "&quot;"; break;
          default: out += c;
        }
      }
      return out;
    }

    std::string svgColour(VectorColour c)
    {
      return fmt::format("#{:02x}{:02x}{:02x}", c.red, c.green, c.blue);
    }

    std::string pdfColour(VectorColour c, const char *op)
    {
      return fmt::format("{:.4g} {:.4g} {:.4g} {}\n", c.red / 255.0, c.green / 255.0, c.blue / 255.0, op);
    }
  }// namespace

  VectorDocument::VectorDocument(const Vector<float, 2> &pageSize)
      : mPageSize(pageSize)
  {
    if(!(pageSize[0] > 0 && pageSize[1] > 0))
      throw std::invalid_argument("VectorDocument: page size must be positive");
  }

  void VectorDocument::addRectangle(const Range<float, 2> &rect, VectorColour fill)
  {
    mItems.emplace_back(Rect {rect, fill});
  }

  void VectorDocument::addLine(const Point<float, 2> &from, const Point<float, 2> &to, float width, VectorColour colour)
  {
    addPolyline({from, to}, width, colour, false);
  }

  void VectorDocument::addPolyline(const std::vector<Point<float, 2>> &points, float width, VectorColour colour, bool closed)
  {
    if(points.size() < 2)
      return;
    if(!(width > 0))
      throw std::invalid_argument("VectorDocument: line width must be positive");
    mItems.emplace_back(Path {points, colour, width, closed});
  }

  void VectorDocument::addPolygon(const std::vector<Point<float, 2>> &points, VectorColour fill)
  {
    if(points.size() < 3)
      return;
    mItems.emplace_back(Path {points, fill, 0.0f, true});
  }

  void VectorDocument::addText(const Point<float, 2> &at, const std::string &text, float size, VectorColour colour)
  {
    if(!(size > 0))
      throw std::invalid_argument("VectorDocument: text size must be positive");
    mItems.emplace_back(Text {at, text, size, colour});
  }

  size_t VectorDocument::addBinaryImage(const Array<uint8_t, 2> &image, const Range<float, 2> &placement, uint8_t threshold, VectorColour colour)
  {
    const auto &range = image.range();
    if(range.empty())
      return 0;
    const float cellH = placement.range(0).size() / float(range.size(0));
    const float cellW = placement.range(1).size() / float(range.size(1));

    // Runs of dark pixels in each row, as [first, last] columns. A run identical to one in the row above extends
    // that run's rectangle downwards instead of starting a new one.
    struct Open {
      int first, last, top;
    };
    std::vector<Open> open;// runs continuing from the previous row
    size_t added = 0;
    auto emit = [&](const Open &run, int bottom) {
      const Point<float, 2> min = placement.min() + toVector<float>(float(run.top - range.min(0)) * cellH, float(run.first - range.min(1)) * cellW);
      const Point<float, 2> max = placement.min() + toVector<float>(float(bottom + 1 - range.min(0)) * cellH, float(run.last + 1 - range.min(1)) * cellW);
      addRectangle(Range<float, 2>(min, max), colour);
      ++added;
    };
    for(int r = range.min(0); r <= range.max(0); ++r) {
      std::vector<Open> next;
      const auto row = image[r];
      for(int c = range.min(1); c <= range.max(1);) {
        if(row[c] >= threshold) {
          ++c;
          continue;
        }
        const int first = c;
        while(c <= range.max(1) && row[c] < threshold)
          ++c;
        const int last = c - 1;
        auto same = std::find_if(open.begin(), open.end(), [&](const Open &o) { return o.first == first && o.last == last; });
        if(same != open.end()) {
          next.push_back(*same);
          open.erase(same);
        } else {
          next.push_back(Open {first, last, r});
        }
      }
      for(const auto &ended : open)
        emit(ended, r - 1);
      open = std::move(next);
    }
    for(const auto &ended : open)
      emit(ended, range.max(0));
    return added;
  }

  std::string VectorDocument::toSvg() const
  {
    const float height = mPageSize[0];
    const float width = mPageSize[1];
    std::string svg = fmt::format(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{0:g}mm\" height=\"{1:g}mm\" viewBox=\"0 0 {0:g} {1:g}\">\n",
      width, height);
    for(const auto &item : mItems) {
      if(const auto *rect = std::get_if<Rect>(&item)) {
        svg += fmt::format("<rect x=\"{:g}\" y=\"{:g}\" width=\"{:g}\" height=\"{:g}\" fill=\"{}\"/>\n", rect->rect.min(1), rect->rect.min(0),
                           rect->rect.range(1).size(), rect->rect.range(0).size(), svgColour(rect->fill));
      } else if(const auto *path = std::get_if<Path>(&item)) {
        std::string points;
        for(const auto &p : path->points)
          points += fmt::format("{}{:g},{:g}", points.empty() ? "" : " ", p[1], p[0]);
        if(path->width > 0)
          svg += fmt::format("<{} points=\"{}\" fill=\"none\" stroke=\"{}\" stroke-width=\"{:g}\"/>\n", path->closed ? "polygon" : "polyline",
                             points, svgColour(path->colour), path->width);
        else
          svg += fmt::format("<polygon points=\"{}\" fill=\"{}\"/>\n", points, svgColour(path->colour));
      } else if(const auto *text = std::get_if<Text>(&item)) {
        svg += fmt::format("<text x=\"{:g}\" y=\"{:g}\" font-family=\"Helvetica, Arial, sans-serif\" font-size=\"{:g}\" fill=\"{}\">{}</text>\n",
                           text->at[1], text->at[0], text->size, svgColour(text->colour), xmlText(text->text));
      }
    }
    svg += "</svg>\n";
    return svg;
  }

  std::string VectorDocument::toPdf() const
  {
    // PDF space: points (1/72 inch), origin bottom-left, y up.
    const double pageH = pt(mPageSize[0]);
    const double pageW = pt(mPageSize[1]);
    auto px = [](float col) { return pt(col); };
    auto py = [pageH](float row) { return pageH - pt(row); };

    std::string content;
    for(const auto &item : mItems) {
      if(const auto *rect = std::get_if<Rect>(&item)) {
        content += pdfColour(rect->fill, "rg");
        content += fmt::format("{:.3f} {:.3f} {:.3f} {:.3f} re f\n", px(rect->rect.min(1)), py(rect->rect.max(0)),
                               pt(rect->rect.range(1).size()), pt(rect->rect.range(0).size()));
      } else if(const auto *path = std::get_if<Path>(&item)) {
        content += pdfColour(path->colour, path->width > 0 ? "RG" : "rg");
        if(path->width > 0)
          content += fmt::format("{:.3f} w\n", pt(path->width));
        for(size_t i = 0; i < path->points.size(); ++i)
          content += fmt::format("{:.3f} {:.3f} {}\n", px(path->points[i][1]), py(path->points[i][0]), i == 0 ? "m" : "l");
        if(path->width > 0)
          content += path->closed ? "s\n" : "S\n";
        else
          content += "f\n";
      } else if(const auto *text = std::get_if<Text>(&item)) {
        content += pdfColour(text->colour, "rg");
        content += fmt::format("BT /F1 {:.3f} Tf {:.3f} {:.3f} Td ({}) Tj ET\n", pt(text->size), px(text->at[1]), py(text->at[0]),
                               pdfString(text->text));
      }
    }

    // Objects: 1 catalog, 2 page tree, 3 page, 4 font, 5 content stream.
    std::vector<std::string> objects = {
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      fmt::format("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {:.3f} {:.3f}] /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
                  pageW, pageH),
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>",
      fmt::format("<< /Length {} >>\nstream\n{}endstream", content.size(), content)};
    std::string pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";// binary marker comment, as the spec recommends
    std::vector<size_t> offsets;
    for(size_t i = 0; i < objects.size(); ++i) {
      offsets.push_back(pdf.size());
      pdf += fmt::format("{} 0 obj\n{}\nendobj\n", i + 1, objects[i]);
    }
    const size_t xref = pdf.size();
    pdf += fmt::format("xref\n0 {}\n0000000000 65535 f \n", objects.size() + 1);
    for(size_t offset : offsets)
      pdf += fmt::format("{:010d} 00000 n \n", offset);
    pdf += fmt::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", objects.size() + 1, xref);
    return pdf;
  }

  bool VectorDocument::save(const std::string &filename) const
  {
    const auto dot = filename.rfind('.');
    std::string ext = dot == std::string::npos ? std::string() : filename.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    std::string data;
    if(ext == "pdf")
      data = toPdf();
    else if(ext == "svg")
      data = toSvg();
    else
      return false;
    std::ofstream out(filename, std::ios::binary);
    out.write(data.data(), std::streamsize(data.size()));
    return bool(out);
  }

  namespace
  {
    // ioSave("x.pdf", doc) / ioSave("x.svg", doc). Registered here so any program using VectorDocument has it
    // (a separate file could be dropped from a static link).
    [[maybe_unused]] bool g_regVectorDocument = outputFormatMap().add(std::make_shared<OutputFormatCall>(
      "VectorDocument", "pdf,svg", "file", 0,
      [](const ProbeOutputContext &ctx) -> std::optional<StreamOutputPlan> {
        if(ctx.mSourceType != typeid(VectorDocument))
          return std::nullopt;
        auto stream = std::make_shared<StreamOutputCall<VectorDocument>>(
          [filename = ctx.mFilename](const VectorDocument &doc, std::streampos pos) -> std::streampos {
            if(pos != 0)
              throw std::runtime_error("A vector document file holds one page");
            if(!doc.save(filename))
              throw std::runtime_error(fmt::format("Failed to write '{}'", filename));
            return pos;
          });
        return StreamOutputPlan {stream, {}, 1.0f};
      }));
  }// namespace

}// namespace Ravl2
