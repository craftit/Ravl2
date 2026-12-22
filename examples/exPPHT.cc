//! @file
//! @brief Straight lines by the Progressive Probabilistic Hough Transform, drawn over the image.
//! @details With --opencv, also times OpenCV's Canny and HoughLinesP on the same image, and draws those lines in
//! blue, ours in red. Example: exPPHT -i photo.png -o lines.png --opencv

#include <chrono>
#include <cstdlib>
#include <spdlog/spdlog.h>
#include <CLI/CLI.hpp>
#include <opencv2/imgproc.hpp>

#include "Ravl2/config.hh"
#include "Ravl2/Geometry/Line2PP.hh"
#include "Ravl2/Image/DrawLine.hh"
#include "Ravl2/Image/PPHT.hh"
#include "Ravl2/OpenCV/Image.hh"
#include "Ravl2/OpenCV/ImageIO.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"
#include "Ravl2/Resource.hh"

int main(int argc, char **argv)
{
  using Clock = std::chrono::steady_clock;
  Ravl2::initOpenCVImageIO();

  CLI::App app {"Line segments by the Progressive Probabilistic Hough Transform"};

  Ravl2::EdgeDetectorParams edges;
  Ravl2::EdgeLineParams lines;
  bool opencv = false;
  bool verbose = false;
  std::string inf = Ravl2::findFileResource("data", "lena.jpg", verbose);
  std::string outf = "display://PPHT";

  app.add_option("-i", inf, "Input image.");
  app.add_option("-o", outf, "Output image.");
  app.add_option("--sigma", edges.sigma, "Gradient smoothing (pixels).");
  app.add_option("--low", edges.lowThreshold, "Edge hysteresis low threshold (grey levels per pixel).");
  app.add_option("--high", edges.highThreshold, "Edge hysteresis high threshold.");
  app.add_option("--corridor", lines.corridor, "Distance of an edgel from its line (pixels).");
  app.add_option("--max-gap", lines.maxGap, "Longest gap between edgels along a line (pixels).");
  app.add_option("--min-length", lines.minLength, "Shortest line (pixels).");
  app.add_option("--min-fill", lines.minFill, "Fewest edgels per pixel of length.");
  app.add_option("--false-positive", lines.falsePositive, "Chance of accepting a line from random votes, per test.");
  app.add_option("--seed", lines.seed, "Order of the votes.");
  app.add_flag("--opencv", opencv, "Also run OpenCV Canny and HoughLinesP, for comparison.");
  app.add_flag("-v", verbose, "List the lines.");
  CLI11_PARSE(app, argc, argv);

  Ravl2::Array<uint8_t, 2> grey;
  Ravl2::Array<Ravl2::PixelRGB8, 2> picture;
  if(!Ravl2::ioLoad(grey, inf) || !Ravl2::ioLoad(picture, inf)) {
    SPDLOG_ERROR("Failed to load image '{}'", inf);
    return EXIT_FAILURE;
  }

  const auto t0 = Clock::now();
  const auto gradient = Ravl2::gaussianGradient(grey, edges.sigma);
  const auto t1 = Clock::now();
  const auto chains = Ravl2::detectEdges(gradient, edges);
  const auto t2 = Clock::now();
  const auto found = Ravl2::houghSegments(chains, grey.range(), lines);
  const auto t3 = Clock::now();
  auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
  std::size_t edgels = 0;
  for(const auto &chain : chains)
    edgels += chain.edgels.size();
  SPDLOG_INFO("{} lines from {} edgels; gradient {:.1f} ms, edges {:.1f} ms, PPHT {:.1f} ms", found.size(), edgels,
              ms(t0, t1), ms(t1, t2), ms(t2, t3));

  if(opencv) {
    const cv::Mat image = Ravl2::toCvMat(grey);
    cv::Mat cvEdges;
    std::vector<cv::Vec4i> cvLines;
    const auto c0 = Clock::now();
    cv::Canny(image, cvEdges, 50, 150);
    const auto c1 = Clock::now();
    cv::HoughLinesP(cvEdges, cvLines, 1, CV_PI / 360, 30, double(lines.minLength), double(lines.maxGap));
    const auto c2 = Clock::now();
    SPDLOG_INFO("OpenCV: {} lines; Canny {:.1f} ms, HoughLinesP {:.1f} ms", cvLines.size(), ms(c0, c1), ms(c1, c2));
    // OpenCV gives (x, y) = (col, row), from the array's own origin.
    const Ravl2::Index<2> origin = grey.range().min();
    for(const auto &l : cvLines)
      Ravl2::DrawLine(picture, Ravl2::PixelRGB8(0, 128, 255),
                      Ravl2::Line2PP<float>(Ravl2::toPoint<float>(float(l[1] + origin[0]), float(l[0] + origin[1])),
                                            Ravl2::toPoint<float>(float(l[3] + origin[0]), float(l[2] + origin[1]))));
  }

  for(const auto &line : found) {
    if(verbose)
      SPDLOG_INFO("({:.2f}, {:.2f}) to ({:.2f}, {:.2f}) length {:.1f} support {} rms {:.3f} votes {}/{}", line.start[0],
                  line.start[1], line.end[0], line.end[1], line.length(), line.support, line.rms, line.votes, line.threshold);
    Ravl2::DrawLine(picture, Ravl2::PixelRGB8(255, 0, 0), Ravl2::Line2PP<float>(line.start, line.end));
  }

  if(!Ravl2::ioSave(outf, picture)) {
    SPDLOG_ERROR("Failed to save image '{}'", outf);
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
