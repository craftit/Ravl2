//! @file
//! @brief Benchmark: Ravl2's undistortion (remap) and signed distance transform against OpenCV's, on one core.
//!
//! Undistortion: a D455-like colour camera (k1 k2 p1 p2 k3) at 1280 x 720 and 1920 x 1080. Ravl2 makes the map
//! with undistortMap() and samples through a RemapTable made once; OpenCV makes it with initUndistortRectifyMap
//! (no rotation, same K, CV_32FC1) and samples with cv::remap through fixed-point maps (convertMaps to CV_16SC2),
//! as a live undistorter would. Colour and grey are bilinear, with 0 outside; 16-bit depth is nearest.
//! Distance: the signed distance to an outline (negative inside, zero on the edge between pixels), Ravl2's
//! signedDistance() against two exact cv::distanceTransform calls (DIST_L2, DIST_MASK_PRECISE), one each side,
//! as EnkiVision built its outline fields.
//!
//! It prints the agreement first (map, depth and distances should agree exactly or to float rounding; bilinear
//! differs by a grey level on a few pixels, as OpenCV samples at 1/32 pixel and Ravl2 at 1/2048), then the best
//! time of several runs for each. OpenCV is held to one thread. Results are in src/Ravl2/Image/ReadMe.md.
//!
//! Coordinates: Ravl2 values are (row, col); OpenCV values (cv*) are (x, y) = (col, row).
//!
//! Usage: benchmarkOpenCV [--repeats N]

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <CLI/CLI.hpp>
#include <fmt/core.h>
#include <opencv2/calib3d.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/Image/DistanceTransform.hh"
#include "Ravl2/Image/Remap.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace
{
  using namespace Ravl2;

  //! An OpenCV header over a Ravl2 image's pixels (rows contiguous, as Array(range) makes them).
  template <typename PixelT>
  cv::Mat cvView(Array<PixelT, 2> &image, int cvType)
  {
    return cv::Mat(image.range(0).size(), image.range(1).size(), cvType, &image[image.range(0).min()][image.range(1).min()],
                   size_t(image.strides()[0]) * sizeof(PixelT));
  }

  //! The best mean time, in ms, of five runs of 'repeats' calls each.
  template <typename FuncT>
  double bestTime(int repeats, FuncT &&fn)
  {
    fn();
    double best = std::numeric_limits<double>::max();
    for(int run = 0; run < 5; run++) {
      const auto start = std::chrono::steady_clock::now();
      for(int i = 0; i < repeats; i++)
        fn();
      best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / repeats);
    }
    return best;
  }

  void undistortion(int rows, int cols, int repeats)
  {
    // OpenCV's intrinsics (cv*): x horizontal (Ravl2 col), y vertical (Ravl2 row); scaled from a D455 at 1280 wide.
    const double scale = cols / 1280.0;
    const double cvFx = 905.2 * scale, cvFy = 903.8 * scale, cvCx = 641.3 * scale, cvCy = 358.6 * scale;
    const std::array<double, 5> coefficients {-0.054, 0.065, 0.0012, -0.0007, -0.021};// OpenCV order k1 k2 p1 p2 k3
    const IndexRange<2> frame({rows, cols});                                          // Ravl2 sizes
    const auto camera = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      cvCx, cvCy, cvFx, cvFy, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame, coefficients);

    const auto mapStart = std::chrono::steady_clock::now();
    const RemapMap map = undistortMap(camera, frame);// Ravl2 (row, col) points
    const RemapTable table(map);
    const double mapMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - mapStart).count();

    const cv::Mat cvK(cv::Matx33d(cvFx, 0, cvCx, 0, cvFy, cvCy, 0, 0, 1));
    const cv::Mat cvDist(cv::Matx<double, 1, 5>(coefficients[0], coefficients[1], coefficients[2], coefficients[3], coefficients[4]));
    cv::Mat cvMapX, cvMapY, cvMap1, cvMap2, cvNearest1, cvNearest2;
    cv::initUndistortRectifyMap(cvK, cvDist, cv::Mat(), cvK, cv::Size(cols, rows), CV_32FC1, cvMapX, cvMapY);
    cv::convertMaps(cvMapX, cvMapY, cvMap1, cvMap2, CV_16SC2, false);
    cv::convertMaps(cvMapX, cvMapY, cvNearest1, cvNearest2, CV_16SC2, true);

    float worstMap = 0;
    for(int r : frame[0])
      for(int c : frame[1])
        worstMap = std::max({worstMap, std::abs(map[r][c][0] - cvMapY.at<float>(r, c)), std::abs(map[r][c][1] - cvMapX.at<float>(r, c))});

    Array<PixelRGB8, 2> rgb(frame);
    Array<uint8_t, 2> grey(frame);
    Array<uint16_t, 2> depth(frame);
    for(int r : frame[0])
      for(int c : frame[1]) {
        grey[r][c] = uint8_t(128 + 100 * std::sin(r * 0.05) * std::cos(c * 0.03));
        rgb[r][c] = PixelRGB8(grey[r][c], uint8_t(r), uint8_t(c));
        depth[r][c] = uint16_t(800 + (r / 40) * 37 + (c / 50) * 11);
      }
    Array<PixelRGB8, 2> outRgb;
    Array<uint8_t, 2> outGrey;
    Array<uint16_t, 2> outDepth;
    remap(outGrey, grey, table, RemapSampling::Bilinear);
    remap(outDepth, depth, table, RemapSampling::Nearest);

    const cv::Mat cvRgb = cvView(rgb, CV_8UC3), cvGrey = cvView(grey, CV_8UC1), cvDepth = cvView(depth, CV_16UC1);
    cv::Mat cvOutRgb, cvOutGrey, cvOutDepth;
    cv::remap(cvGrey, cvOutGrey, cvMap1, cvMap2, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
    cv::remap(cvDepth, cvOutDepth, cvNearest1, cvNearest2, cv::INTER_NEAREST, cv::BORDER_CONSTANT, 0);
    size_t greyDiffer = 0, greyWorst = 0, depthDiffer = 0;
    for(int r : frame[0])
      for(int c : frame[1]) {
        const int d = std::abs(int(outGrey[r][c]) - int(cvOutGrey.at<uint8_t>(r, c)));
        greyDiffer += d != 0;
        greyWorst = std::max(greyWorst, size_t(d));
        depthDiffer += outDepth[r][c] != cvOutDepth.at<uint16_t>(r, c);
      }

    const double rgbMs = bestTime(repeats, [&] { remap(outRgb, rgb, table, RemapSampling::Bilinear); });
    const double cvRgbMs = bestTime(repeats, [&] { cv::remap(cvRgb, cvOutRgb, cvMap1, cvMap2, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0); });
    const double greyMs = bestTime(repeats, [&] { remap(outGrey, grey, table, RemapSampling::Bilinear); });
    const double cvGreyMs = bestTime(repeats, [&] { cv::remap(cvGrey, cvOutGrey, cvMap1, cvMap2, cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0); });
    const double depthMs = bestTime(repeats, [&] { remap(outDepth, depth, table, RemapSampling::Nearest); });
    const double cvDepthMs =
      bestTime(repeats, [&] { cv::remap(cvDepth, cvOutDepth, cvNearest1, cvNearest2, cv::INTER_NEAREST, cv::BORDER_CONSTANT, 0); });

    fmt::print("Undistort {} x {}: map worst {:.3g} px (made in {:.0f} ms with its table); grey differs on {:.2f}% of pixels, "
               "at most {}; depth differs on {} pixels\n",
               cols, rows, worstMap, mapMs, 100.0 * double(greyDiffer) / double(frame.elements()), greyWorst, depthDiffer);
    fmt::print("  RGB8   {:6.2f} ms   OpenCV {:6.2f} ms   ({:.2f}x)\n", rgbMs, cvRgbMs, rgbMs / cvRgbMs);
    fmt::print("  grey   {:6.2f} ms   OpenCV {:6.2f} ms   ({:.2f}x)\n", greyMs, cvGreyMs, greyMs / cvGreyMs);
    fmt::print("  depth  {:6.2f} ms   OpenCV {:6.2f} ms   ({:.2f}x)\n", depthMs, cvDepthMs, depthMs / cvDepthMs);
  }

  void signedDistances(int rows, int cols, int repeats)
  {
    // An outline: an ellipse with a notch, filling about half the image.
    const IndexRange<2> range({rows, cols});
    Array<uint8_t, 2> mask(range);
    for(int r : range[0])
      for(int c : range[1]) {
        const double y = (r - rows / 2.0) / (rows * 0.35), x = (c - cols / 2.0) / (cols * 0.35);
        mask[r][c] = (x * x + y * y < 1.0 && !(x > 0.3 && std::abs(y) < 0.15)) ? 255 : 0;
      }
    DistanceTransformWorkspace workspace;
    Array<float, 2> field;
    signedDistance(field, mask, workspace);

    // OpenCV: each side's distance to the other (pixel centres), as Ravl2's ToSurface: -(inside - 0.5), outside - 0.5.
    const cv::Mat cvMask = cvView(mask, CV_8UC1);
    cv::Mat cvOutsideMask, cvToOutside, cvToInside;
    auto cvSigned = [&] {
      cv::bitwise_not(cvMask, cvOutsideMask);
      cv::distanceTransform(cvMask, cvToOutside, cv::DIST_L2, cv::DIST_MASK_PRECISE);
      cv::distanceTransform(cvOutsideMask, cvToInside, cv::DIST_L2, cv::DIST_MASK_PRECISE);
    };
    cvSigned();
    float worst = 0;
    for(int r : range[0])
      for(int c : range[1]) {
        const float expect = mask[r][c] != 0 ? -(cvToOutside.at<float>(r, c) - 0.5f) : cvToInside.at<float>(r, c) - 0.5f;
        worst = std::max(worst, std::abs(field[r][c] - expect));
      }
    const double oursMs = bestTime(repeats, [&] { signedDistance(field, mask, workspace); });
    const double cvMs = bestTime(repeats, cvSigned);
    fmt::print("Signed distance {} x {}: worst difference {:.3g} px\n", cols, rows, worst);
    fmt::print("  Ravl2  {:6.2f} ms   OpenCV {:6.2f} ms   ({:.2f}x)\n", oursMs, cvMs, oursMs / cvMs);
  }
}// namespace

int main(int argc, char **argv)
{
  int repeats = 20;
  CLI::App app {"Ravl2's undistortion and signed distance transform against OpenCV's, on one core"};
  app.add_option("--repeats", repeats, "Calls in each of the five timed runs")->capture_default_str();
  CLI11_PARSE(app, argc, argv);
  cv::setNumThreads(1);

  for(const auto &[rows, cols] : {std::pair {720, 1280}, std::pair {1080, 1920}})
    undistortion(rows, cols, repeats);
  for(const auto &[rows, cols] : {std::pair {400, 400}, std::pair {720, 1280}})
    signedDistances(rows, cols, repeats);
  return 0;
}
