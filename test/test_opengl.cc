//
// OpenGL module: what can be tested without a window.
//

#include <array>
#include <cmath>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/OpenGL/DPinholeCamera03D.hh"

namespace Ravl2
{
  TEST_CASE("The OpenGL projection puts points where the camera does")
  {
    const IndexRange<2> frame({{-20, 59}, {30, 129}});
    const auto camera = PinholeCamera0<float>::fromFrame(frame, 1.0f, 2.0f);
    const std::array<float, 16> m = openGLProjection(camera, frame);
    const auto Rt = camera.extrinsicMatrix<CameraCoordinateSystemT::OpenCV>();
    for(const auto &point : {toPoint<float>(0.0f, 0.0f, 2.0f), toPoint<float>(0.2f, -0.3f, 2.0f), toPoint<float>(-0.5f, 0.4f, 3.0f)}) {
      const Eigen::Vector4f world(point[0], point[1], point[2], 1.0f);
      const Eigen::Vector3f p = Rt * world;
      float clip[4] = {};
      for(std::size_t i = 0; i < 4; ++i)
        clip[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
      // The viewport puts -1..1 on the canvas's 100 x 80 pixels, pixel i covering [i, i + 1), y up.
      const float x = (clip[0] / clip[3] + 1) / 2 * 100;
      const float y = (1 - clip[1] / clip[3]) / 2 * 80;
      Point<float, 2> pixel;
      camera.project(pixel, point);
      CHECK(std::abs(y - (pixel[0] - float(frame.min(0)) + 0.5f)) < 1e-3f);
      CHECK(std::abs(x - (pixel[1] - float(frame.min(1)) + 0.5f)) < 1e-3f);
    }
  }
}// namespace Ravl2
