//
// OpenCV interop: strides of sub-arrays and 4-channel images.
//

#include <array>
#include <cmath>
#include <stdexcept>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Array.hh"
#include "Ravl2/OpenCV/Image.hh"
#include "Ravl2/OpenCV/Geometry.hh"
#include "Ravl2/OpenCV/ImageIO.hh"
#include "Ravl2/IO/Load.hh"
#include "Ravl2/IO/Save.hh"
#include <filesystem>
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/3D/PinholeCameraFisheye.hh"
#include "Ravl2/Geometry/ScaleTranslate.hh"
#include "Ravl2/Image/BilinearInterpolation.hh"
#include "Ravl2/Image/Morphology.hh"
#include "Ravl2/Image/DistanceTransform.hh"
#include "Ravl2/Image/Remap.hh"
#include "Ravl2/Image/Warp.hh"
#include "Ravl2/Image/WarpScale.hh"
#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

namespace Ravl2
{
  TEST_CASE("RGB and RGBA images convert to and from OpenCV with the channels swapped")
  {
    // OpenCV is BGR; RAVL2 video and display images are RGB. These conversions copy and swap.
    Array<PixelRGB8, 2> rgb({2, 3});
    for(int r = 0; r < 2; ++r)
      for(int c = 0; c < 3; ++c)
        rgb[r][c] = PixelRGB8(uint8_t(10 * r + c), 100, 200);
    cv::Mat bgr = toCvMat(rgb);
    REQUIRE(bgr.type() == CV_8UC3);
    CHECK(bgr.rows == 2);
    CHECK(bgr.cols == 3);
    CHECK(bgr.at<cv::Vec3b>(1, 2)[0] == 200);// blue first
    CHECK(bgr.at<cv::Vec3b>(1, 2)[2] == 12);
    // A sub-array keeps its own pixels.
    auto window = clip(rgb, IndexRange<2>({{1, 1}, {1, 2}}));
    cv::Mat part = toCvMat(window);
    CHECK(part.cols == 2);
    CHECK(part.at<cv::Vec3b>(0, 0)[2] == 11);

    Array<PixelRGB8, 2> back = toArray<PixelRGB8, 2>(bgr);
    CHECK(back.range() == rgb.range());
    CHECK(back[1][2] == rgb[1][2]);
    bgr.at<cv::Vec3b>(0, 0) = cv::Vec3b(0, 0, 0);
    CHECK(back[0][0] == rgb[0][0]);// a copy, not a view

    cv::Mat grey(2, 2, CV_8UC1, cv::Scalar(42));
    CHECK(toArray<PixelRGB8, 2>(grey)[1][1] == PixelRGB8(42, 42, 42));
    CHECK_THROWS_AS((toArray<PixelRGB8, 2>(cv::Mat(2, 2, CV_32FC1))), std::runtime_error);

    Array<PixelRGBA8, 2> rgba({1, 1}, PixelRGBA8(1, 2, 3, 4));
    cv::Mat bgra = toCvMat(rgba);
    REQUIRE(bgra.type() == CV_8UC4);
    CHECK(bgra.at<cv::Vec4b>(0, 0) == cv::Vec4b(3, 2, 1, 4));
    CHECK(toArray<PixelRGBA8, 2>(bgra)[0][0] == rgba[0][0]);
  }

  TEST_CASE("PinholeCamera4 matches OpenCV's distortion model")
  {
    // OpenCV intrinsics, extrinsics and distortion (k1, k2, p1, p2, k3), as cv::calibrateCamera returns them.
    const double fx = 610, fy = 605, cx = 330, cy = 236;
    const std::array<double, 5> dist {-0.31, 0.11, 0.0012, -0.0009, -0.018};
    cv::Mat K(cv::Matx33d(fx, 0, cx, 0, fy, cy, 0, 0, 1));// (Mat_ << values isn't in OpenCV 5)
    cv::Mat distMat(1, 5, CV_64F, const_cast<double *>(dist.data()));
    const cv::Vec3d rvec(0.05, -0.1, 0.02);
    const cv::Vec3d tvec(0.1, -0.05, 0.4);
    cv::Matx33d Rcv;
    cv::Rodrigues(rvec, Rcv);
    const auto cam = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      cx, cy, fx, fy, toMatrix<double, 3, 3>(Rcv), Vector<double, 3>(tvec[0], tvec[1], tvec[2]), IndexRange<2>({480, 640}), dist);

    std::vector<cv::Point3d> world;
    for(double x : {-0.2, 0.0, 0.15})
      for(double y : {-0.15, 0.05, 0.2})
        world.emplace_back(x, y, 1.0 + 0.3 * x);
    std::vector<cv::Point2d> projected;
    cv::projectPoints(world, rvec, tvec, K, distMat, projected);
    for(size_t i = 0; i < world.size(); ++i) {
      Vector<double, 2> z;
      cam.project(z, Vector<double, 3>(world[i].x, world[i].y, world[i].z));
      // RAVL2 gives (row, col) = OpenCV's (y, x).
      CHECK(std::abs(z[0] - projected[i].y) < 1e-6);
      CHECK(std::abs(z[1] - projected[i].x) < 1e-6);
    }

    // Undistortion agrees with OpenCV's to its iteration tolerance (OpenCV iterates a fixed number of times).
    std::vector<cv::Point2d> undistorted;
    cv::undistortPoints(projected, undistorted, K, distMat, cv::noArray(), K,
                        cv::TermCriteria(cv::TermCriteria::COUNT | cv::TermCriteria::EPS, 100, 1e-14));
    for(size_t i = 0; i < projected.size(); ++i) {
      const auto u = cam.undistort(Vector<double, 2>(projected[i].y, projected[i].x));
      CHECK(std::abs(u[0] - undistorted[i].y) < 1e-6);
      CHECK(std::abs(u[1] - undistorted[i].x) < 1e-6);
    }
  }

  TEST_CASE("PinholeCameraFisheye matches OpenCV's fisheye model")
  {
    // A GoPro-like calibration: K and D as cv::fisheye::calibrate returns them (skew fixed at 0).
    const double fx = 870, fy = 868, cx = 960, cy = 540;
    const std::array<double, 4> D {0.052, -0.021, 0.0068, -0.0012};
    cv::Mat K(cv::Matx33d(fx, 0, cx, 0, fy, cy, 0, 0, 1));// (Mat_ << values isn't in OpenCV 5)
    cv::Mat Dmat(1, 4, CV_64F, const_cast<double *>(D.data()));
    const cv::Vec3d rvec(0.03, 0.08, -0.01);
    const cv::Vec3d tvec(0.05, 0.02, 0.1);
    cv::Matx33d Rcv;
    cv::Rodrigues(rvec, Rcv);
    const auto cam = PinholeCameraFisheye<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      cx, cy, fx, fy, toMatrix<double, 3, 3>(Rcv), Vector<double, 3>(tvec[0], tvec[1], tvec[2]), IndexRange<2>({1080, 1920}), D);

    // Points out to about 70 degrees from the axis, where a GoPro's wide modes reach.
    std::vector<cv::Point3d> world;
    for(double x : {-2.5, -0.8, 0.0, 0.6, 2.2})
      for(double y : {-1.2, 0.0, 1.4})
        world.emplace_back(x, y, 1.0);
    std::vector<cv::Point2d> projected;
    cv::fisheye::projectPoints(world, projected, rvec, tvec, K, Dmat);
    for(size_t i = 0; i < world.size(); ++i) {
      Vector<double, 2> z;
      cam.project(z, Vector<double, 3>(world[i].x, world[i].y, world[i].z));
      CHECK(std::abs(z[0] - projected[i].y) < 1e-6);// RAVL2 (row, col) = OpenCV (y, x)
      CHECK(std::abs(z[1] - projected[i].x) < 1e-6);
    }

    std::vector<cv::Point2d> undistorted;
    cv::fisheye::undistortPoints(projected, undistorted, K, Dmat, cv::noArray(), K,
                                 cv::TermCriteria(cv::TermCriteria::MAX_ITER + cv::TermCriteria::EPS, 100, 1e-14));
    for(size_t i = 0; i < projected.size(); ++i) {
      const auto u = cam.undistort(Vector<double, 2>(projected[i].y, projected[i].x));
      CHECK(std::abs(u[0] - undistorted[i].y) < 1e-6);
      CHECK(std::abs(u[1] - undistorted[i].x) < 1e-6);
    }
  }

  TEST_CASE("Affine converts to and from cv::Affine3")
  {
    // toAffine read nonexistent members and toCvAffine called nonexistent rotation(): neither compiled.
    Matrix<double, 3, 3> rot;
    rot << 0, -1, 0, 1, 0, 0, 0, 0, 1;
    const Affine<double, 3> aff(rot, Vector<double, 3>(1, 2, 3));
    const cv::Affine3<double> cvAff = toCvAffine(aff);
    CHECK(cvAff.matrix(0, 1) == -1.0);
    CHECK(cvAff.matrix(2, 3) == 3.0);
    const Affine<double, 3> back = toAffine(cvAff);
    CHECK((back.SRMatrix() - rot).norm() < 1e-12);
    CHECK((back.translation() - Vector<double, 3>(1, 2, 3)).norm() < 1e-12);
  }

  TEST_CASE("toCvMat keeps the row pitch of a sub-array")
  {
    Array<uint8_t, 2> img({10, 10});
    for(int r = 0; r < 10; ++r)
      for(int c = 0; c < 10; ++c)
        img[r][c] = uint8_t(10 * r + c);
    ArrayView<uint8_t, 2> view(img, IndexRange<2>({{2, 4}, {3, 5}}));
    cv::Mat mat = toCvMat(view);
    REQUIRE(mat.rows == 3);
    REQUIRE(mat.cols == 3);
    CHECK(mat.at<uint8_t>(0, 0) == 23);
    CHECK(mat.at<uint8_t>(1, 0) == 33);// was 26 when the step was ignored
    CHECK(mat.at<uint8_t>(2, 2) == 45);
  }

  TEST_CASE("toCvMat rejects negative strides")
  {
    Array<uint8_t, 2> img({10, 10}, 0);
    // Rows in reverse order.
    std::array<std::ptrdiff_t, 2> strides {-10, 1};
    ArrayView<uint8_t, 2> flipped(&img[9][0], IndexRange<2>({10, 10}), strides);
    CHECK_THROWS_AS(toCvMat(flipped), std::invalid_argument);
  }

  TEST_CASE("toArray reads 4-channel images with their own stride")
  {
    cv::Mat mat(3, 6, CV_8UC4, cv::Scalar(0, 0, 0, 0));
    mat.at<cv::Vec4b>(2, 5) = cv::Vec4b(1, 2, 3, 4);
    auto arr = toArray<PixelBGRA8, 2>(mat);
    CHECK(arr.stride(0) == 6);
    CHECK(arr[2][5] == PixelBGRA8(1, 2, 3, 4));
    CHECK(arr[1][5] == PixelBGRA8(0, 0, 0, 0));
  }
  TEST_CASE("OpenCV image IO keeps alpha and 16-bit colour")
  {
    initOpenCVImageIO();
    // TIFF: a format only the OpenCV handler reads and writes here.
    const auto dir = std::filesystem::temp_directory_path();
    {
      Array<PixelRGBA8, 2> rgba({4, 5});
      for(int r = 0; r < 4; ++r)
        for(int c = 0; c < 5; ++c)
          rgba(r, c) = PixelRGBA8(uint8_t(10 * r), uint8_t(20 * c), 200, uint8_t(30 + 40 * r));
      const auto path = (dir / "ravl2_opencv_rgba.tiff").string();
      REQUIRE(ioSave(path, rgba));
      Array<PixelRGBA8, 2> back;
      REQUIRE(ioLoad(back, path));
      REQUIRE(back.range() == rgba.range());
      CHECK(back(3, 4) == rgba(3, 4));// alpha 150 survives (it was dropped on load)
      std::filesystem::remove(path);
    }
    {
      Array<PixelRGB16, 2> rgb16({3, 3});
      for(int r = 0; r < 3; ++r)
        for(int c = 0; c < 3; ++c)
          rgb16(r, c) = PixelRGB16(uint16_t(1000 * r + 7), uint16_t(20000 + c), uint16_t(65535 - r));
      const auto path = (dir / "ravl2_opencv_rgb16.tiff").string();
      REQUIRE(ioSave(path, rgb16));
      Array<PixelRGB16, 2> back;
      REQUIRE(ioLoad(back, path));
      REQUIRE(back.range() == rgb16.range());
      CHECK(back(2, 1) == rgb16(2, 1));// all 16 bits, channels in RAVL2's order
      Array<PixelRGB8, 2> back8;
      REQUIRE(ioLoad(back8, path));
      CHECK(std::abs(int(back8(2, 1)[1]) - 78) <= 1);// 20001 * 255 / 65535
      std::filesystem::remove(path);
    }
  }
  TEST_CASE("toCvMat of an Array keeps the Array's pixels alive")
  {
    cv::Mat mat;
    cv::Mat roi;
    {
      Array<float, 2> image({20, 30});
      for(int r = 0; r < 20; ++r)
        for(int c = 0; c < 30; ++c)
          image(r, c) = float(r * 100 + c);
      mat = toCvMat(image);
      CHECK(mat.u != nullptr);
      roi = mat(cv::Rect(5, 2, 10, 10));
      // Writes go through to the array: it's shared, not copied.
      mat.at<float>(0, 0) = -1.0f;
      CHECK(image(0, 0) == -1.0f);
    }
    // 'image' is gone; the Mats still hold its buffer (an AddressSanitizer build checks there's no use after free).
    CHECK(mat.at<float>(19, 29) == 1929.0f);
    CHECK(roi.at<float>(1, 2) == 307.0f);
    cv::Mat copy = mat;
    mat.release();
    CHECK(copy.at<float>(3, 4) == 304.0f);
    copy.release();
    CHECK(roi.at<float>(0, 0) == 205.0f);
    // A Mat that views the array can be reallocated like any other.
    roi.create(4, 4, CV_8UC1);
    CHECK(roi.type() == CV_8UC1);

    // BGR8 (shared, not swapped) too.
    cv::Mat bgr;
    {
      Array<PixelBGR8, 2> image({4, 4});
      fill(image, PixelBGR8(1, 2, 3));
      bgr = toCvMat(image);
    }
    CHECK(bgr.at<cv::Vec3b>(3, 3)[2] == 3);
  }

  TEST_CASE("OpenCV and RAVL2 positions on an image agree")
  {
    // The OpenCV part of test_pixel_convention.cc: an L on an image not starting at (0, 0), upright and turned by
    // 180 degrees, with positions found by one library and checked by the other.
    const IndexRange<2> frame({{-37, 26}, {21, 100}});
    const Point<double, 2> origin = toPoint<double>(frame.min());// toCvMat() starts at (0, 0)
    const auto cvCentroid = [&origin](const cv::Mat &mat) {
      const cv::Moments m = cv::moments(mat);
      return Point<double, 2>(toImagePoint(cv::Point2d(m.m10 / m.m00, m.m01 / m.m00)) + origin);
    };
    for(const bool turned : {false, true}) {
      CAPTURE(turned);
      Array<float, 2> img(frame, 0.0f);
      double n = 0;
      Point<double, 2> truth = Point<double, 2>::Zero();
      for(int r = 14; r < 44; ++r)
        for(int c = 18; c < 60; ++c)
          if(c < 30 || r >= 36) {
            const Index<2> at = turned ? toIndex(frame.max(0) - r, frame.max(1) - c) : toIndex(frame.min(0) + r, frame.min(1) + c);
            img[at] = 1.0f;
            truth += toPoint<double>(at);
            n += 1;
          }
      truth /= n;
      const cv::Mat mat = toCvMat(img);
      CHECK((cvCentroid(mat) - truth).norm() < 1e-6);

      // The same shift by both libraries. Each maps target to source positions.
      const Vector<float, 2> shift = toVector<float>(2.25f, -3.5f);
      Array<float, 2> warped(frame, 0.0f);
      warp(warped, img, ScaleTranslate<float, 2>(toVector<float>(1, 1), shift));
      const cv::Matx23d cvShift(1, 0, double(shift[1]), 0, 1, double(shift[0]));
      cv::Mat cvWarped;
      cv::warpAffine(mat, cvWarped, cvShift, mat.size(), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP);
      CHECK(cv::norm(cvWarped, toCvMat(warped), cv::NORM_INF) < 1e-3);
      CHECK((cvCentroid(cvWarped) - (truth - shift.cast<double>())).norm() < 1e-3);

      // Interpolation at a position.
      const Point<float, 2> at = truth.cast<float>() + toVector<float>(0.3f, 0.4f);
      Array<float, 2> ramp(frame);
      for(int r : frame.range(0))
        for(int c : frame.range(1))
          ramp[r][c] = float(3 * r + 7 * c);
      cv::Mat sample;
      cv::getRectSubPix(toCvMat(ramp), cv::Size(1, 1), toCvImagePoint<float>(at - origin.cast<float>()), sample);
      CHECK(std::abs(sample.at<float>(0, 0) - interpolateBilinear(ramp, at)) < 1e-2f);
    }
  }

  TEST_CASE("warpScale places pixels as cv::resize does")
  {
    Array<float, 2> img({24, 32});
    for(int r = 0; r < 24; ++r)
      for(int c = 0; c < 32; ++c)
        img[r][c] = float(std::sin(0.4 * r) + std::cos(0.3 * c));
    for(const auto &[rows, cols] : {std::array {60, 50}, std::array {48, 64}, std::array {25, 33}}) {// enlarging
      Array<float, 2> ours({rows, cols});
      REQUIRE(warpScale(ours, img));
      cv::Mat theirs;
      cv::resize(toCvMat(img), theirs, cv::Size(cols, rows), 0, 0, cv::INTER_LINEAR);
      CHECK(cv::norm(theirs, toCvMat(ours), cv::NORM_INF) < 1e-3);
    }
    Array<float, 2> ours({12, 16});// reducing
    REQUIRE(warpScale(ours, img));
    cv::Mat theirs;
    cv::resize(toCvMat(img), theirs, cv::Size(16, 12), 0, 0, cv::INTER_AREA);
    CHECK(cv::norm(theirs, toCvMat(ours), cv::NORM_INF) < 1e-3);
  }

  TEST_CASE("OpenCV rectangles convert to the same pixels")
  {
    const IndexRange<2> pixels({{3, 7}, {10, 21}});
    const cv::Rect rect = toCvRect(pixels);
    CHECK(rect == cv::Rect(10, 3, 12, 5));
    CHECK(toIndexRange(rect) == pixels);
    CHECK(toIndexRange(cv::Rect(4, 5, 0, 0)).empty());

    // A rectangle drawn by OpenCV has the centre RAVL2 gives it, and covers the same pixels.
    Array<uint8_t, 2> img({30, 40}, uint8_t(0));
    cv::Mat mat = toCvMat(img);
    mat(rect).setTo(cv::Scalar(1));
    for(int r : img.range(0))
      for(int c : img.range(1))
        REQUIRE(int(img[r][c]) == int(pixels.contains(toIndex(r, c))));
    const cv::Moments m = cv::moments(mat);
    const Point<double, 2> centre = toImagePoint(cv::Point2d(m.m10 / m.m00, m.m01 / m.m00));
    CHECK((toRange<double>(pixels).center() - centre).norm() < 1e-9);

    // Real rectangles keep their corner positions.
    const cv::Rect2f area = toCvRect(toRange<float>(pixels));
    CHECK(area == cv::Rect2f(9.5f, 2.5f, 12.0f, 5.0f));
    CHECK(toInnerIndexRange(toRange(area)) == pixels);
  }

  TEST_CASE("Morphology matches cv::morphologyEx with OpenCV's elements")
  {
    // The calls EnkiVision makes: ellipses 3 to 81 across (OpenCV's 3 x 3 ellipse is a cross), rectangles, closes
    // repeated twice; on an odd-sized mask and a float image, so the edges count.
    Array<uint8_t, 2> mask({97, 131});
    Array<float, 2> grey({97, 131});
    for(int r : mask.range(0))
      for(int c : mask.range(1)) {
        const auto h = std::uint32_t(r * 7919 + c * 104729) * 2654435761u;
        mask[r][c] = (h >> 29) == 0 ? 255 : 0;
        grey[r][c] = float(h >> 20) * 0.25f;
      }
    struct Case {
      int shape;
      int size;
      int op;
      int iterations;
    };
    for(const Case k : {Case {cv::MORPH_ELLIPSE, 3, cv::MORPH_OPEN, 1}, Case {cv::MORPH_ELLIPSE, 3, cv::MORPH_CLOSE, 2},
                        Case {cv::MORPH_ELLIPSE, 5, cv::MORPH_OPEN, 1}, Case {cv::MORPH_RECT, 5, cv::MORPH_OPEN, 1},
                        Case {cv::MORPH_ELLIPSE, 9, cv::MORPH_CLOSE, 1}, Case {cv::MORPH_RECT, 15, cv::MORPH_CLOSE, 1},
                        Case {cv::MORPH_ELLIPSE, 15, cv::MORPH_ERODE, 1}, Case {cv::MORPH_ELLIPSE, 21, cv::MORPH_DILATE, 1},
                        Case {cv::MORPH_ELLIPSE, 81, cv::MORPH_DILATE, 1}, Case {cv::MORPH_RECT, 3, cv::MORPH_ERODE, 2}}) {
      const cv::Mat kernel = cv::getStructuringElement(k.shape, cv::Size(k.size, k.size));
      const StructuringElement element = k.shape == cv::MORPH_RECT ? StructuringElement::rectangle(k.size, k.size) : StructuringElement::ellipse(k.size, k.size);
      auto ours = [&](const auto &image) {
        switch(k.op) {
          case cv::MORPH_OPEN: return open(image, element, k.iterations);
          case cv::MORPH_CLOSE: return close(image, element, k.iterations);
          case cv::MORPH_ERODE: return erode(image, element, k.iterations);
          default: return dilate(image, element, k.iterations);
        }
      };
      cv::Mat cvMask, cvGrey;
      cv::morphologyEx(toCvMat(mask), cvMask, k.op, kernel, cv::Point(-1, -1), k.iterations);
      cv::morphologyEx(toCvMat(grey), cvGrey, k.op, kernel, cv::Point(-1, -1), k.iterations);
      const auto maskOut = ours(mask);
      const auto greyOut = ours(grey);
      int differ = 0;
      for(int r : mask.range(0))
        for(int c : mask.range(1))
          differ += int(maskOut[r][c] != cvMask.at<uint8_t>(r, c)) + int(greyOut[r][c] != cvGrey.at<float>(r, c));
      INFO("shape " << k.shape << " size " << k.size << " op " << k.op << " iterations " << k.iterations);
      CHECK(differ == 0);
    }
  }

  TEST_CASE("Distance transforms match cv::distanceTransform's exact one")
  {
    Array<uint8_t, 2> mask(IndexRange<2>({{0, 120}, {0, 160}}));
    for(int r : mask.range(0))
      for(int c : mask.range(1))
        mask[r][c] = ((r - 60) * (r - 60) + (c - 70) * (c - 70) < 1600 && (r * 31 + c * 17) % 23 != 0) ? 255 : 0;
    // OpenCV measures to the nearest zero pixel: its distance to our set is that of the inverted mask.
    cv::Mat outside;
    cv::Mat inverted = toCvMat(mask) == 0;
    cv::Mat toSet;
    cv::distanceTransform(inverted, toSet, cv::DIST_L2, cv::DIST_MASK_PRECISE, CV_32F);
    cv::distanceTransform(toCvMat(mask), outside, cv::DIST_L2, cv::DIST_MASK_PRECISE, CV_32F);
    const auto ours = distanceToSet(mask);
    const auto field = signedDistance(mask);
    // EnkiVision's signed field from two OpenCV transforms: 0.5 - d inside, d - 0.5 outside.
    float worst = 0;
    float worstSigned = 0;
    for(int r : mask.range(0))
      for(int c : mask.range(1)) {
        worst = std::max(worst, std::abs(ours[r][c] - toSet.at<float>(r, c)));
        const float expected = mask[r][c] != 0 ? 0.5f - outside.at<float>(r, c) : toSet.at<float>(r, c) - 0.5f;
        worstSigned = std::max(worstSigned, std::abs(field[r][c] - expected));
      }
    CHECK(worst < 1e-4f);
    CHECK(worstSigned < 1e-4f);
  }

  TEST_CASE("Undistorting matches cv::initUndistortRectifyMap and cv::remap")
  {
    // A D455-like colour camera at 1280 x 720. OpenCV's intrinsics (cv*): x horizontal (Ravl2 col), y vertical
    // (Ravl2 row).
    const double cvFx = 905.2, cvFy = 903.8, cvCx = 641.3, cvCy = 358.6;
    const std::array<double, 5> coefficients {-0.054, 0.065, 0.0012, -0.0007, -0.021};// OpenCV order k1 k2 p1 p2 k3
    // Ravl2 sizes: 720 rows, 1280 cols.
    const IndexRange<2> frame({720, 1280});
    const auto camera = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
      cvCx, cvCy, cvFx, cvFy, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame, coefficients);
    const RemapMap map = undistortMap(camera, frame);// Ravl2 (row, col) points

    const cv::Mat cvK(cv::Matx33d(cvFx, 0, cvCx, 0, cvFy, cvCy, 0, 0, 1));// (Mat_ << values isn't in OpenCV 5)
    const cv::Mat cvDist(cv::Matx<double, 1, 5>(coefficients[0], coefficients[1], coefficients[2], coefficients[3], coefficients[4]));
    cv::Mat cvMapX, cvMapY;// OpenCV: cvMapX(y, x) is the source x (Ravl2 col), cvMapY(y, x) the source y (Ravl2 row)
    cv::initUndistortRectifyMap(cvK, cvDist, cv::Mat(), cvK, cv::Size(1280, 720), CV_32FC1, cvMapX, cvMapY);

    SECTION("The map agrees to well under 0.01 pixel")
    {
      float worst = 0;
      for(int r : frame[0])
        for(int c : frame[1]) {
          // Ravl2 (row r, col c) is OpenCV (x = c, y = r), read as cvMapX.at(y, x).
          worst = std::max(worst, std::abs(map[r][c][0] - cvMapY.at<float>(r, c)));
          worst = std::max(worst, std::abs(map[r][c][1] - cvMapX.at<float>(r, c)));
        }
      CHECK(worst < 0.01f);
      UNSCOPED_INFO("worst map difference " << worst);
    }
    SECTION("Grey bilinear and depth nearest agree with cv::remap")
    {
      Array<uint8_t, 2> grey(frame);
      Array<uint16_t, 2> depth(frame);
      for(int r : frame[0])
        for(int c : frame[1]) {
          grey[r][c] = uint8_t(128 + 100 * std::sin(r * 0.05) * std::cos(c * 0.03));
          depth[r][c] = uint16_t(800 + (r / 40) * 37 + (c / 50) * 11);// steps: blending would show
        }
      const auto ours = remap(grey, map, RemapSampling::Bilinear);
      const auto oursDepth = remap(depth, map, RemapSampling::Nearest);
      cv::Mat cvGrey, cvDepth;
      cv::remap(toCvMat(grey), cvGrey, cvMapX, cvMapY, cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(0));
      cv::remap(toCvMat(depth), cvDepth, cvMapX, cvMapY, cv::INTER_NEAREST, cv::BORDER_CONSTANT, cv::Scalar(0));
      // OpenCV samples at positions rounded to 1/32 pixel and blends in fixed point; this image changes by at
      // most 3.3 levels a pixel, so the two may differ by a level.
      int worst = 0;
      size_t depthDiffer = 0;
      size_t depthTies = 0;
      for(int r : frame[0])
        for(int c : frame[1]) {
          worst = std::max(worst, std::abs(int(ours[r][c]) - int(cvGrey.at<uint8_t>(r, c))));
          if(oursDepth[r][c] != cvDepth.at<uint16_t>(r, c)) {
            // Allowed only where the point is half way between pixel centres (a rounding tie).
            const float fr = map[r][c][0] - std::floor(map[r][c][0]);
            const float fc = map[r][c][1] - std::floor(map[r][c][1]);
            if(std::abs(fr - 0.5f) < 1e-3f || std::abs(fc - 0.5f) < 1e-3f)
              depthTies++;
            else
              depthDiffer++;
          }
        }
      CHECK(worst <= 1);
      CHECK(depthDiffer == 0);
      UNSCOPED_INFO("depth ties " << depthTies);
    }
  }

}
