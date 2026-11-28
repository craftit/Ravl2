//
// VectorDocument: physical-size PDF and SVG output.
//

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <regex>
#include <string>

#include "Ravl2/Geometry/VectorDocument.hh"
#include "Ravl2/IO/Save.hh"

namespace Ravl2
{
  namespace
  {
    std::string readFile(const std::filesystem::path &path)
    {
      // (Not istreambuf_iterator: GCC 13 gives a false -Wnull-dereference inside it, failing -Werror builds.)
      std::ifstream in(path, std::ios::binary);
      std::ostringstream buffer;
      buffer << in.rdbuf();
      return buffer.str();
    }

    std::filesystem::path tempPath(const std::string &extension)
    {
      const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
      return std::filesystem::temp_directory_path() / ("ravl2-vector-" + std::to_string(unique) + extension);
    }
  }// namespace

  TEST_CASE("VectorDocument merges binary image runs into rectangles")
  {
    VectorDocument doc;
    // A 4x4 checkerboard: 8 dark cells, none adjacent, so 8 rectangles.
    Array<uint8_t, 2> checker({4, 4});
    for(int r = 0; r < 4; ++r)
      for(int c = 0; c < 4; ++c)
        checker[r][c] = ((r + c) % 2 == 0) ? 0 : 255;
    CHECK(doc.addBinaryImage(checker, Range<float, 2>(toPoint<float>(10, 10), toPoint<float>(50, 50))) == 8);

    // A solid block, and an L: rows with the same run merge, so 1 and 2 rectangles.
    Array<uint8_t, 2> block({5, 3}, 0);
    VectorDocument doc2;
    CHECK(doc2.addBinaryImage(block, Range<float, 2>(toPoint<float>(0, 0), toPoint<float>(5, 3))) == 1);
    Array<uint8_t, 2> ell({3, 3}, 255);
    for(int r = 0; r < 3; ++r)
      ell[r][0] = 0;
    ell[2][1] = 0;
    ell[2][2] = 0;
    VectorDocument doc3;
    CHECK(doc3.addBinaryImage(ell, Range<float, 2>(toPoint<float>(0, 0), toPoint<float>(3, 3))) == 2);
    // The block covers its placement exactly.
    const std::string svg = doc2.toSvg();
    CHECK(svg.find("<rect x=\"0\" y=\"0\" width=\"3\" height=\"5\"") != std::string::npos);
  }

  TEST_CASE("VectorDocument writes a well-formed PDF at the page size")
  {
    VectorDocument doc(VectorDocument::a4Portrait());
    doc.addRectangle(Range<float, 2>(toPoint<float>(20, 20), toPoint<float>(52, 52)));
    doc.addLine(toPoint<float>(280, 20), toPoint<float>(280, 120), 0.3f);
    doc.addPolygon({toPoint<float>(100, 100), toPoint<float>(110, 100), toPoint<float>(105, 110)}, VectorColour {255, 0, 0});
    doc.addText(toPoint<float>(275, 20), "100 mm (ruler) \\ caf\xC3\xA9", 4.0f);
    const std::string pdf = doc.toPdf();

    CHECK(pdf.rfind("%PDF-1.4", 0) == 0);
    // A4 in points: 595.276 x 841.890.
    CHECK(pdf.find("/MediaBox [0 0 595.276 841.890]") != std::string::npos);
    // The 32 mm square is 90.709 points on a side, its top 20 mm from the top of the page.
    CHECK(pdf.find("56.693 694.488 90.709 90.709 re f") != std::string::npos);
    // Parentheses and backslashes are escaped; the accented letter becomes one '?'.
    CHECK(pdf.find("(100 mm \\(ruler\\) \\\\ caf?) Tj") != std::string::npos);

    // Every cross-reference offset points at its object, and startxref at the table.
    const auto startxref = pdf.rfind("startxref\n");
    REQUIRE(startxref != std::string::npos);
    const size_t xref = std::stoul(pdf.substr(startxref + 10));
    REQUIRE(pdf.compare(xref, 4, "xref") == 0);
    std::smatch entry;
    std::string table = pdf.substr(xref);
    std::regex inUse("(\\d{10}) 00000 n ");
    int object = 1;
    for(auto it = std::sregex_iterator(table.begin(), table.end(), inUse); it != std::sregex_iterator(); ++it, ++object) {
      const size_t offset = std::stoul((*it)[1].str());
      CHECK(pdf.compare(offset, std::to_string(object).size() + 6, std::to_string(object) + " 0 obj") == 0);
    }
    CHECK(object == 6);
    // The content stream's /Length matches.
    const auto lengthAt = pdf.find("/Length ");
    const size_t length = std::stoul(pdf.substr(lengthAt + 8));
    const auto streamAt = pdf.find("stream\n", lengthAt) + 7;
    CHECK(pdf.compare(streamAt + length, 9, "endstream") == 0);
  }

  TEST_CASE("VectorDocument saves PDF and SVG through ioSave")
  {
    VectorDocument doc(VectorDocument::a4Landscape());
    doc.addRectangle(Range<float, 2>(toPoint<float>(10, 10), toPoint<float>(20, 30)));
    doc.addText(toPoint<float>(40, 10), "a < b & c", 5.0f);
    const auto pdfPath = tempPath(".pdf");
    const auto svgPath = tempPath(".svg");
    REQUIRE(ioSave(pdfPath.string(), doc));
    REQUIRE(ioSave(svgPath.string(), doc));
    CHECK(readFile(pdfPath) == doc.toPdf());
    const std::string svg = readFile(svgPath);
    CHECK(svg.find("width=\"297mm\" height=\"210mm\" viewBox=\"0 0 297 210\"") != std::string::npos);
    CHECK(svg.find("<rect x=\"10\" y=\"10\" width=\"20\" height=\"10\"") != std::string::npos);
    CHECK(svg.find(">a &lt; b &amp; c</text>") != std::string::npos);
    CHECK_FALSE(doc.save(tempPath(".txt").string()));
    std::filesystem::remove(pdfPath);
    std::filesystem::remove(svgPath);
  }
}// namespace Ravl2
