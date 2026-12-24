#include <numbers>
#include <random>

#include "Ravl2/Catch2checks.hh"
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/catch_approx.hpp>

#include "Ravl2/IO/Cereal.hh"
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/3D/PinholeCamera3.hh"
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/3D/PinholeCameraFisheye.hh"
#include "Ravl2/3D/Triangulate.hh"
#include "Ravl2/3D/PinholeCamera1.hh"
#include "Ravl2/3D/PinholeCamera2.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Array.hh"

namespace Ravl2
{
  namespace {
    // Test Camera
    template<typename CameraT>
    void testCamera(const CameraT &cam)
    {
      {
        Point<float, 2> pix = {200.0f, 500.0f};
        Point<float, 3> pnt3 = Ravl2::unproject(cam, pix, 1.5f);
        CHECK((euclidDistance(cam.origin(), pnt3) - 1.5f) < 0.001f);

        SPDLOG_INFO("Pnt2 {} -> Pnt3: {}", pix, pnt3);

        Point<float, 2> pixReprojected = project(cam, pnt3);

        Point<float, 2> pixTest = Point<float, 2>::Zero();
        CHECK(cam.projectCheck(pixTest, pnt3));
        CHECK(euclidDistance(pixTest, pix) < 0.003f);

        Point<float, 3> pnt3n = Ravl2::unproject(cam, pix, -1.5f);
        CHECK(!cam.projectCheck(pixTest, pnt3n));
        CHECK(euclidDistance(pixReprojected, pix) < 0.003f);
        CHECK((euclidDistance(cam.origin(), pnt3n) - 1.5f) < 0.001f);
      }

      auto camDir = cam.direction();
      camDir.normalize();
      auto cameraOrigin = cam.origin();

      // Do some tests with the camera
      constexpr float delta = 0.1f;
      constexpr int rangeSize = 10;
      for(int zi = -rangeSize; zi < rangeSize; zi++) {
        float z = static_cast<float>(zi) * delta;
        for(int yi = -rangeSize; yi < rangeSize; yi++) {
          float y = static_cast<float>(yi) * delta;
          for(int xi = -rangeSize; xi < rangeSize; xi++) {
            float x = static_cast<float>(xi) * delta;
            Point<float,3> pnt = {x,y,z};
            Point<float,2> pix = Point<float,2>::Zero();
            if(cam.projectCheck(pix,pnt)) {
              // Check we're in the frame
              if(cam.frame().contains(toIndex(pix))) {
                auto ray = projectRay(cam, pix);
                if(!isNearZero(ray.distance(pnt),1e-4f)) {
                  SPDLOG_INFO("Pnt: {}  Proj: {}  Dist: {}   ", pnt, pix, ray.distance(pnt));
                }
                CHECK(isNearZero(ray.distance(pnt),1e-4f));
                // Check we're in front of the camera
                CHECK(ray.ParClosest(pnt) > 0);

                float dist = euclidDistance(cam.origin(),pnt);
                Point<float,3> pnt3 = unproject(cam,pix,dist);
                if(!isNearZero(euclidDistance(pnt,pnt3),1e-4f)) {
                  SPDLOG_INFO("Pnt: {}  Origin:{}  Proj: {}  Dist: {}   At:{} ", pnt, cam.origin(), pix, dist, pnt3);
                }
                REQUIRE(isNearZero(euclidDistance(pnt,pnt3),1e-4f));

                // Check unprojectZ is sane
                auto unPnt3 = cam.unprojectZ(pix,2.5f);
                CHECK(projectRay(cam,pix).distance(unPnt3) < 1e-4f);
                // We should project to the same z along the camera direction
                CHECK(isNearZero((unPnt3 - cameraOrigin).dot(camDir) - 2.5f, 1e-4f));
              }
            }
          }
        }
      }

    }
  }

  TEST_CASE("PinholeCamera0")
  {

    SECTION("Cereal")
    {
      Matrix<float,3,3> rot  = Matrix<float,3,3>::Identity();
      Vector<float,3> trans =  {5,6,7};
      PinholeCamera0<float> cam(1.0f, 2.0f, 3.0f, 4.0f, rot, trans, IndexRange<2>({{0, 100},{0, 100}}));
      std::stringstream ss;
      {
        cereal::JSONOutputArchive oarchive(ss);
        oarchive(cam);
      }
      //SPDLOG_INFO("Cam {}", ss.str());
      {
        cereal::JSONInputArchive iarchive(ss);
        PinholeCamera0<float> cam2;
        iarchive(cam2);
        EXPECT_FLOAT_EQ(cam.cx(), cam2.cx());
        EXPECT_FLOAT_EQ(cam.cy(), cam2.cy());
        EXPECT_FLOAT_EQ(cam.fx(), cam2.fx());
        EXPECT_FLOAT_EQ(cam.fy(), cam2.fy());
        EXPECT_TRUE(cam.R().isApprox(cam2.R()));
        EXPECT_TRUE(cam.t().isApprox(cam2.t()));
      }
    }
#if 1
    SECTION("Construct Frame")
    {
      //! Construct a camera that fills the image at the given distance
      //    static PinholeCamera0 fromFrame(const IndexRange<2> &frame,
      //                                    float horizontalSize,
      //                                    float distance);
      IndexRange<2> frame = {{20, 89},{10, 99}};
      float distance = 1.5;
      auto cam = PinholeCamera0<float>::fromFrame(frame,0.2f,distance);
      Vector<float, 2> pix;
      Point<float,3> pnt1 = {-0.1f,-0.1f,distance};
      CHECK(cam.projectCheck(pix,pnt1));
      SPDLOG_INFO("Pix1 {}", pix);
      EXPECT_FLOAT_EQ(pix[1], float(frame.min(1)) - 0.5f);// The edge of the first pixel

      Point<float,3> pnt2 = {0.1f,0.1f,distance};
      CHECK(cam.projectCheck(pix,pnt2));
      SPDLOG_INFO("Pix2 {}", pix);
      EXPECT_FLOAT_EQ(pix[1], float(frame.max(1)) + 0.5f);

      {
        Point<float,2> pix2 = {50,50};
        auto unPnt3 = cam.unprojectZ(pix2,2.5f);
        CHECK(projectRay(cam,pix2).distance(unPnt3) < 1e-5f);
        CHECK(isNearZero((unPnt3[2] - cam.origin()[2]) - 2.5f, 1e-4f));
      }
      {
        Point<float,2> pix2 = toPoint<float>(toRange<float>(frame).center());
        auto unPnt3 = cam.unprojectZ(pix2,2.5f);
        SPDLOG_INFO(" UnPnt3: {} ", unPnt3);
        CHECK(isNearZero(unPnt3[0]));
        CHECK(isNearZero(unPnt3[1]));
        Point<float,2> pix2r;
        CHECK(cam.projectCheck(pix2r,unPnt3));
        CHECK(isNearZero(euclidDistance(pix2,pix2r),1e-4f));
      }

      testCamera(cam);
    }
#endif
#if 1
    SECTION("Construct Frame Origin")
    {
      IndexRange<2> frame = {{-50, 50},{-50, 50}};
      const float distance = 1.5;
      const float horizontalSize = 0.2f;
      auto cam = PinholeCamera0<float>::fromFrameOrigin(frame,horizontalSize,distance);
      Vector<float, 2> pix;
      cam.project(pix,toVector<float>(0,0,distance));
      EXPECT_FLOAT_EQ(pix[0], 0);
      EXPECT_FLOAT_EQ(pix[1], 0);
      // horizontalSize spans the image from edge to edge, as fromFrame() takes it.
      cam.project(pix,toVector<float>(horizontalSize/2,0.0,distance));
      SPDLOG_INFO("Pix {}", pix);
      EXPECT_FLOAT_EQ(pix[1], float(frame.max(1)) + 0.5f);
      cam.project(pix,toVector<float>(-horizontalSize/2,0.0,distance));
      SPDLOG_INFO("Pix {}", pix);
      EXPECT_FLOAT_EQ(pix[1], float(frame.min(1)) - 0.5f);

      testCamera(cam);
    }
#endif
#if 1
    SECTION("Check Projective Matrix")
    {
      IndexRange<2> frame = {{0, 480},{0, 640}};
      float f = 1.5;

      auto cam = PinholeCamera0<float>(frame, f, Isometry3<float>::fromEulerXYZTranslation({0.0f,0.1f,0.05f},{0.0f,0.0f,0.0f}));
      //auto cam = PinholeCamera0<float>::fromFrame(frame,0.2f,distance);

      auto mat = cam.projectionMatrix<Ravl2::CameraCoordinateSystemT::Native>();
      SPDLOG_INFO("Mat: {}", mat);

      Vector<float, 3> pnt = {1,2,3};
      Vector<float, 3> pPix = mat * toHomogeneous(pnt);
      Vector<float, 2> pix;
      CHECK(cam.projectCheck(pix,pnt));

      SPDLOG_INFO("Pnt: {}  Proj: {}  Pix: {}  Dist:{} ", pnt, fromHomogeneous(pPix), pix, euclidDistance(fromHomogeneous(pPix),pix));

      CHECK(euclidDistance(fromHomogeneous(pPix),pix) < 0.001f);
      CHECK(cam.isInView(pnt));

      testCamera(cam);
    }
#endif

#if 1
    SECTION("Pinhole0 OpenCV")
    {
      IndexRange<2> frame = {{0, 480},{0, 640}};
      SPDLOG_INFO("Test Pinhole0 OpenCV");
      auto pose = Isometry3<float>::fromEulerXYZTranslation({0.0f,0.0f,0.0f},{0.0f,0.0f,0.0f});
      auto cam = PinholeCamera0<float>::fromParameters<Ravl2::CameraCoordinateSystemT::OpenCV>(318.5f, 241.2f,
                                                                                                                     526.6f, 526.6f,
                                                                                                                     pose.rotation().toMatrix(),
                                                                                                                     pose.translation(),
                                                                                                                     frame);

      Vector<float, 2> pix1;
      CHECK(cam.projectCheck(pix1,toVector<float>(-0.5,-0.2,2.0)));
      Vector<float, 2> pix2;
      CHECK(cam.projectCheck(pix2,toVector<float>(0.5,0.2,2.0)));

      SPDLOG_INFO("Pix1 {}  Pix2 {} ", pix1,pix2);
      CHECK(pix1[1] < pix2[1]);
      CHECK(pix1[0] < pix2[0]);

      CHECK(cam.isInView(toPoint<float>(0,0,1.0)));

      testCamera(cam);
    }
#endif

#if 1
    SECTION("Pinhole3 OpenCV")
    {
      IndexRange<2> frame = {{0, 480},{0, 640}};

      SPDLOG_INFO("Test Pinhole3 OpenCV");
      auto pose = Isometry3<float>::fromEulerXYZTranslation({0.0f,0.1f,0.05f},{0.0f,0.0f,0.0f});
      auto cam = PinholeCamera3<float>::fromParameters<Ravl2::CameraCoordinateSystemT::OpenCV>(318.5f, 241.2f,
                                                                                                                     526.6f, 526.6f,
                                                                                                                     pose.rotation().toMatrix(),
                                                                                                                     pose.translation(),
                                                                                                                     frame,0.1f,0.2f);
      testCamera(cam);
    }
#endif


  }

  //! The camera convention every constructor must share: image points are (row, col) and the
  //! 3D camera frame is OpenCV's (x right, y down, z forward). The images are non-square with an
  //! off-centre principal point, and the translation is non-zero, so a swapped axis, a crossed
  //! principal point or an unswapped translation each show up.
  TEST_CASE("PinholeCamera conventions")
  {
    const IndexRange<2> frame = {{0, 479}, {0, 639}};
    // OpenCV intrinsics: x = col, y = row.
    const float cxCol = 200.0f, cyRow = 100.0f, fxCol = 500.0f, fyRow = 400.0f;
    const Vector<float, 3> t = {0.1f, -0.2f, 0.3f};
    const Point<float, 3> world = {0.2f, 0.1f, 2.0f};
    const Vector<float, 3> camPt = world + t;// R = I
    const float expectRow = cyRow + fyRow * camPt[1] / camPt[2];
    const float expectCol = cxCol + fxCol * camPt[0] / camPt[2];

    SECTION("fromParameters OpenCV projects to (row, col) with an OpenCV-handed frame")
    {
      auto cam = PinholeCamera3<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
        cxCol, cyRow, fxCol, fyRow, Matrix<float, 3, 3>::Identity(), t, frame, 0.0f, 0.0f);
      CHECK(cam.hasCoordSwap());
      Vector<float, 2> pix;
      REQUIRE(cam.projectCheck(pix, world));
      CHECK_THAT(pix[0], Catch::Matchers::WithinAbs(static_cast<double>(expectRow), 1e-3));
      CHECK_THAT(pix[1], Catch::Matchers::WithinAbs(static_cast<double>(expectCol), 1e-3));
      CHECK(cam.isInView(world));

      const Point<float, 3> back = cam.unprojectZ(toPoint<float>(expectRow, expectCol), camPt[2]);
      CHECK(euclidDistance(back, world) < 1e-4f);

      // The translation is part of the extrinsic: origin and extrinsics are the external ones.
      CHECK(euclidDistance(cam.origin(), Point<float, 3>(-t)) < 1e-5f);
      CHECK(cam.extrinsicTranslation().isApprox(t));
      CHECK(cam.extrinsicRotation().isApprox(Matrix<float, 3, 3>::Identity()));

      // The OpenCV projection matrix gives (x, y) = (col, row); the Native one (row, col).
      const Vector<float, 3> xyw = cam.projectionMatrix<CameraCoordinateSystemT::OpenCV>() * toHomogeneous(world);
      CHECK_THAT(xyw[0] / xyw[2], Catch::Matchers::WithinAbs(static_cast<double>(expectCol), 1e-3));
      CHECK_THAT(xyw[1] / xyw[2], Catch::Matchers::WithinAbs(static_cast<double>(expectRow), 1e-3));
      const Vector<float, 3> rcw = cam.projectionMatrix<CameraCoordinateSystemT::Native>() * toHomogeneous(world);
      CHECK_THAT(rcw[0] / rcw[2], Catch::Matchers::WithinAbs(static_cast<double>(expectRow), 1e-3));
      CHECK_THAT(rcw[1] / rcw[2], Catch::Matchers::WithinAbs(static_cast<double>(expectCol), 1e-3));
    }

    SECTION("fromParameters Native takes (row, col)-ordered parameters")
    {
      auto cam = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::Native>(
        cyRow, cxCol, fyRow, fxCol, Matrix<float, 3, 3>::Identity(), t, frame);
      Vector<float, 2> pix;
      REQUIRE(cam.projectCheck(pix, world));
      CHECK_THAT(pix[0], Catch::Matchers::WithinAbs(static_cast<double>(expectRow), 1e-3));
      CHECK_THAT(pix[1], Catch::Matchers::WithinAbs(static_cast<double>(expectCol), 1e-3));
    }

    SECTION("Configuration (default OpenCV) matches fromParameters")
    {
      Configuration config = Configuration::fromJSONString(
        R"({"cx": 200, "cy": 100, "fx": 500, "fy": 400, "t": [0.1, -0.2, 0.3], "frame": "0 479 0 639"})");
      PinholeCamera0<float> cam(config);
      Vector<float, 2> pix;
      REQUIRE(cam.projectCheck(pix, world));
      CHECK_THAT(pix[0], Catch::Matchers::WithinAbs(static_cast<double>(expectRow), 1e-3));
      CHECK_THAT(pix[1], Catch::Matchers::WithinAbs(static_cast<double>(expectCol), 1e-3));
    }

    SECTION("The frame constructor and fromFrame are OpenCV-handed and centred")
    {
      const IndexRange<2> wide = {{0, 99}, {0, 199}};// 100 rows x 200 cols
      const PinholeCamera0<float> camA(wide, 100.0f);
      const auto camB = PinholeCamera0<float>::fromFrame(wide, 1.0f, 1.0f);
      for(const PinholeCamera0<float> *cam : {&camA, &camB}) {
        Vector<float, 2> centre, right, down;
        REQUIRE(cam->projectCheck(centre, toPoint<float>(0.0f, 0.0f, 1.0f)));
        REQUIRE(cam->projectCheck(right, toPoint<float>(0.1f, 0.0f, 1.0f)));
        REQUIRE(cam->projectCheck(down, toPoint<float>(0.0f, 0.1f, 1.0f)));
        CHECK_THAT(centre[0], Catch::Matchers::WithinAbs(49.5, 0.6));
        CHECK_THAT(centre[1], Catch::Matchers::WithinAbs(99.5, 0.6));
        CHECK(right[1] > centre[1]);// +x is right: column increases
        CHECK_THAT(right[0], Catch::Matchers::WithinAbs(static_cast<double>(centre[0]), 1e-4));
        CHECK(down[0] > centre[0]);// +y is down: row increases
        CHECK_THAT(down[1], Catch::Matchers::WithinAbs(static_cast<double>(centre[1]), 1e-4));
      }
    }

    SECTION("Undistortion works across a non-square image")
    {
      // 100 rows x 1000 cols: a point near the right edge is far outside the ROW extent.
      const IndexRange<2> strip = {{0, 99}, {0, 999}};
      auto cam = PinholeCamera3<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
        500.0f, 50.0f, 500.0f, 500.0f, Matrix<float, 3, 3>::Identity(), Vector<float, 3>::Zero(), strip, 0.1f, 0.05f);
      const Point<float, 3> edge = {0.7f, 0.05f, 1.0f};// col ~871, far outside the 100-row extent
      Vector<float, 2> pix;
      REQUIRE(cam.projectCheck(pix, edge));
      REQUIRE(strip.contains(toIndex(pix)));
      CHECK(euclidDistance(cam.unprojectZ(pix, 1.0f), edge) < 1e-3f);
    }

    SECTION("A version-1 archive has its translation swapped on load")
    {
      const auto cam = PinholeCamera0<float>::fromParameters<CameraCoordinateSystemT::OpenCV>(
        cxCol, cyRow, fxCol, fyRow, Matrix<float, 3, 3>::Identity(), t, frame);
      // Version 1 stored the external translation unswapped.
      PinholeCamera0<float> v1 = cam;
      v1.t() = t;
      std::stringstream out;
      {
        cereal::JSONOutputArchive oarchive(out);
        oarchive(v1);
      }
      std::string text = out.str();
      const std::string v2Tag = "\"cereal_class_version\": 2";
      const auto at = text.find(v2Tag);
      REQUIRE(at != std::string::npos);
      text.replace(at, v2Tag.size(), "\"cereal_class_version\": 1");
      std::stringstream in(text);
      PinholeCamera0<float> loaded;
      {
        cereal::JSONInputArchive iarchive(in);
        iarchive(loaded);
      }
      CHECK(loaded.t().isApprox(cam.t()));
      CHECK(loaded.extrinsicTranslation().isApprox(t));
    }
  }

  TEST_CASE("PinholeCamera1 radial distortion inverts and differentiates correctly")
  {
    for(double k1 : {-1e-4, 1e-4}) {// barrel and pincushion
      PinholeCamera1<double> cam(320, 240, 500, 500, k1, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
      const Vector<double, 3> x = toVector<double>(0.3, -0.2, 2.0);

      // Projecting then unprojecting gives back the ray through x (used to be skipped for k1 <= 0).
      Vector<double, 2> z;
      cam.project(z, x);
      Vector<double, 3> dir;
      cam.projectInverseDirection(dir, z);
      CHECK((dir * (x[2] / dir[2]) - x).norm() < 1e-9);

      // undistort() inverts distort().
      const Vector<double, 2> p = toVector<double>(420.0, 170.0);
      CHECK((cam.undistort(cam.distort(p)) - p).norm() < 1e-9);

      // Jacobian matches finite differences.
      Matrix<double, 2, 3> jac;
      cam.projectJacobian(jac, x);
      const double h = 1e-6;
      for(int j = 0; j < 3; ++j) {
        Vector<double, 3> xp = x;
        Vector<double, 3> xm = x;
        xp[j] += h;
        xm[j] -= h;
        Vector<double, 2> zp, zm;
        cam.project(zp, xp);
        cam.project(zm, xm);
        const Vector<double, 2> fd = (zp - zm) / (2 * h);
        CHECK(std::abs(fd[0] - jac(0, j)) < 1e-4);
        CHECK(std::abs(fd[1] - jac(1, j)) < 1e-4);
      }

      // Points behind the camera don't project.
      CHECK_FALSE(cam.projectCheck(z, toVector<double>(0.1, 0.1, -2.0)));
    }
  }

  namespace
  {
    //! Checks shared by the distorting camera models: unprojection inverts projection, undistort() inverts
    //! distort(), and projectJacobian() matches finite differences.
    //! 'pinholeFieldOfView': the model rejects points behind the camera (a fisheye accepts any ray up to its
    //! maxTheta(), which is checked separately).
    template <typename CameraT>
    void checkDistortingCamera(const CameraT &cam, bool pinholeFieldOfView = true)
    {
      for(const auto &x : {toVector<double>(0.3, -0.2, 2.0), toVector<double>(-0.5, 0.6, 1.5), toVector<double>(0.0, 0.0, 3.0)}) {
        Vector<double, 2> z;
        cam.project(z, x);
        Vector<double, 3> dir;
        cam.projectInverseDirection(dir, z);
        CHECK((dir * (x[2] / dir[2]) - x).norm() < 1e-9);
        CHECK((cam.unprojectZ(z, x[2]) - x).norm() < 1e-9);

        Matrix<double, 2, 3> jac;
        cam.projectJacobian(jac, x);
        const double h = 1e-6;
        for(int j = 0; j < 3; ++j) {
          Vector<double, 3> xp = x;
          Vector<double, 3> xm = x;
          xp[j] += h;
          xm[j] -= h;
          Vector<double, 2> zp, zm;
          cam.project(zp, xp);
          cam.project(zm, xm);
          const Vector<double, 2> fd = (zp - zm) / (2 * h);
          CHECK(std::abs(fd[0] - jac(0, j)) < 1e-4);
          CHECK(std::abs(fd[1] - jac(1, j)) < 1e-4);
        }
      }
      const Vector<double, 2> p = toVector<double>(420.0, 170.0);
      CHECK((cam.undistort(cam.distort(p)) - p).norm() < 1e-9);
      // isInView follows the distorted projection.
      for(const auto &x : {toVector<double>(0.3, -0.2, 2.0), toVector<double>(0.3, 0.42, 1.0), toVector<double>(0.5, 0.65, 1.0)}) {
        Vector<double, 2> zx;
        cam.project(zx, x);
        CHECK(cam.isInView(x) == cam.range().contains(toIndex(zx)));
      }
      Vector<double, 2> z;
      if(pinholeFieldOfView)
        CHECK_FALSE(cam.projectCheck(z, toVector<double>(0.1, 0.1, -2.0)));
      else
        CHECK_FALSE(cam.isInView(toVector<double>(0.1, 0.1, -2.0)));// projects, but far outside the image
    }
  }// namespace

  TEST_CASE("PinholeCamera4 (OpenCV distortion) inverts and differentiates correctly")
  {
    const PinholeCamera0<double> base(240, 320, 500, 520, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
    // Barrel with tangential terms, pincushion, and none.
    for(const auto &coefficients : {PinholeCamera4<double>::CoefficientsT {-0.28, 0.09, 0.001, -0.0015, -0.012},
                                    PinholeCamera4<double>::CoefficientsT {0.12, 0.02, -0.002, 0.001, 0.0},
                                    PinholeCamera4<double>::CoefficientsT {}}) {
      const PinholeCamera4<double> cam(base, coefficients);
      checkDistortingCamera(cam);
    }
  }

  TEST_CASE("PinholeCamera1 and PinholeCamera2 use their distortion throughout")
  {
    const PinholeCamera0<double> base(240, 320, 500, 500, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
    for(double k1 : {-2e-4, 2e-4})
      checkDistortingCamera(PinholeCamera1<double>(base, k1));
    // k3, k5 in units of the scaled pixel offset: barrel and pincushion.
    for(double k3 : {-1e-7, 1e-7}) {
      const PinholeCamera2<double> cam(240, 320, 500, 500, 1, 1, k3, k3 * 1e-6, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
      checkDistortingCamera(cam);
    }

    // A point just outside the frame without distortion is inside with strong barrel distortion: isInView has
    // to use the model's own projection (PinholeCamera0's ignored it).
    const PinholeCamera1<double> barrel(base, -5e-4);
    const Vector<double, 3> edge = toVector<double>(0.25, 0.70, 1.0);// pinhole column 670, outside 0..639
    Vector<double, 2> z0;
    base.project(z0, edge);
    REQUIRE_FALSE(base.isInView(edge));
    CHECK(barrel.isInView(edge));
  }

  TEST_CASE("PinholeCamera3 projectJacobian includes its distortion")
  {
    const PinholeCamera0<double> base(240, 320, 500, 500, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
    checkDistortingCamera(PinholeCamera3<double>(base, -0.2, 0.05));
  }

  TEST_CASE("PinholeCameraFisheye inverts, differentiates and handles wide rays")
  {
    // A wide lens (f = 300 px on a 640x480 frame) with GoPro-like coefficients, and the equidistant model.
    const PinholeCamera0<double> base(240, 320, 300, 300, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), IndexRange<2>({480, 640}));
    for(const auto &coefficients : {PinholeCameraFisheye<double>::CoefficientsT {0.03, -0.01, 0.004, -0.001},
                                    PinholeCameraFisheye<double>::CoefficientsT {}}) {
      const PinholeCameraFisheye<double> cam(base, coefficients);
      checkDistortingCamera(cam, false);

      // A ray 100 degrees from the axis (behind the image plane) still projects and unprojects.
      const double angle = 100.0 * std::numbers::pi / 180.0;
      const Vector<double, 3> wide = toVector<double>(std::sin(angle) * 0.6, std::sin(angle) * 0.8, std::cos(angle));
      REQUIRE(cam.maxTheta() > angle);
      Vector<double, 2> z;
      REQUIRE(cam.projectCheck(z, wide * 2.0));
      Vector<double, 3> dir;
      cam.projectInverseDirection(dir, z);
      CHECK((dir - wide).norm() < 1e-9);
    }

    // Coefficients whose polynomial turns over: rays beyond the turning point are rejected.
    const PinholeCameraFisheye<double> folded(base, {-0.3, 0.0, 0.0, 0.0});
    // theta_d = theta - 0.3 theta^3 peaks where 1 - 0.9 theta^2 = 0.
    CHECK(std::abs(folded.maxTheta() - std::sqrt(1 / 0.9)) < 1e-6);
    Vector<double, 2> z;
    CHECK(folded.projectCheck(z, toVector<double>(0.5, 0.0, 1.0)));
    CHECK_FALSE(folded.projectCheck(z, toVector<double>(3.0, 0.0, 1.0)));// 71.6 degrees > 60.9
  }
}

TEST_CASE("triangulate finds a point from its rays, says how well it is fixed, and whether it is in front")
{
  using namespace Ravl2;
  using Catch::Approx;
  std::mt19937 rng(17);
  std::normal_distribution<double> unit(0.0, 1.0);
  const Point<double, 3> truth(0.3, -0.2, 4.0);
  // Cameras round the point, each looking roughly at it.
  std::vector<Isometry3<double>> poses;
  for(int i = 0; i < 5; i++) {
    const Vector<double, 3> centre(-1.0 + 0.5 * i, 0.2 * std::sin(i), 0.1 * i);
    const Quaternion<double> rotation = Quaternion<double>::fromRotationVector({0.05 * unit(rng), 0.05 * unit(rng), 0.05 * unit(rng)});
    poses.emplace_back(rotation, -rotation.rotate<double>(centre));
  }
  auto raysOf = [&](const Point<double, 3> &p, double noise) {
    std::vector<Vector<double, 3>> rays;
    for(const auto &pose : poses) {
      Vector<double, 3> q = pose(p);
      q /= q[2];
      q[0] += noise * unit(rng);
      q[1] += noise * unit(rng);
      rays.push_back(q);
    }
    return rays;
  };
  SECTION("Exact rays, from two views and from five")
  {
    const std::vector<Vector<double, 3>> rays = raysOf(truth, 0);
    for(size_t n : {size_t(2), size_t(5)}) {
      const auto found = triangulate(std::span(poses).first(n), std::span<const Vector<double, 3>>(rays).first(n));
      REQUIRE(found);
      CHECK((found->point - truth).norm() < 1e-9);
      CHECK(found->rms < 1e-12);
      CHECK(found->inFront);
      // The first two centres are 0.5 apart, about 4 from the point.
      if(n == 2)
        CHECK(found->parallax == Approx(0.5 / 4.0).epsilon(0.05));
    }
  }
  SECTION("Noisy rays: the image error is at its least")
  {
    const std::vector<Vector<double, 3>> rays = raysOf(truth, 0.002);
    const auto found = triangulate(std::span<const Isometry3<double>>(poses), std::span<const Vector<double, 3>>(rays));
    REQUIRE(found);
    CHECK(found->inFront);
    CHECK((found->point - truth).norm() < 0.1);
    CHECK(found->rms > 0.0005);
    CHECK(found->rms < 0.005);
    // No small move lowers the error: at right angles to each ray, over the depth along it.
    auto rmsAt = [&](const Point<double, 3> &p) {
      double sum = 0;
      for(size_t i = 0; i < poses.size(); i++) {
        const Vector<double, 3> q = poses[i](p);
        const Vector<double, 3> d = rays[i].normalized();
        const double depth = d.dot(q);
        sum += (q - depth * d).squaredNorm() / (depth * depth);
      }
      return std::sqrt(sum / double(poses.size()));
    };
    CHECK(rmsAt(found->point) == Approx(found->rms).epsilon(1e-9));
    for(int a = 0; a < 3; a++)
      for(double h : {-1e-3, 1e-3}) {
        Point<double, 3> moved = found->point;
        moved[a] += h;
        CHECK(rmsAt(moved) >= found->rms);
      }
  }
  SECTION("Behind the cameras, parallel rays, and too few")
  {
    // Rays that meet behind both cameras.
    const std::array<Isometry3<double>, 2> two {poses[0], poses[1]};
    std::array<Vector<double, 3>, 2> rays;
    // Each ray points forward, along the line through the point behind (-q, q being the point in the camera).
    for(size_t i = 0; i < 2; i++)
      rays[i] = -two[i](Point<double, 3>(0.3, -0.2, -4.0));
    const auto behind = triangulate(std::span<const Isometry3<double>>(two), std::span<const Vector<double, 3>>(rays));
    REQUIRE(behind);
    CHECK_FALSE(behind->inFront);
    // The same direction from two centres: no parallax.
    const std::array<Point<double, 3>, 2> centres {Point<double, 3>(0, 0, 0), Point<double, 3>(1, 0, 0)};
    const std::array<Vector<double, 3>, 2> same {Vector<double, 3>(0, 0, 1), Vector<double, 3>(0, 0, 2)};
    CHECK_FALSE(triangulate(std::span<const Point<double, 3>>(centres), std::span<const Vector<double, 3>>(same)));
    CHECK_FALSE(triangulate(std::span<const Point<double, 3>>(centres).first(1), std::span<const Vector<double, 3>>(same).first(1)));
  }
  SECTION("Pixels in calibrated cameras with distortion, rms in pixels")
  {
    std::vector<PinholeCamera3<double>> cameras;
    std::vector<Point<double, 2>> pixels;
    for(const auto &pose : poses) {
      const PinholeCamera0<double> base(240, 320, 500, 510, pose.rotation().toMatrix(), pose.translation(), IndexRange<2>({480, 640}));
      cameras.emplace_back(base, -0.2, 0.05);
      Vector<double, 2> z;
      REQUIRE(cameras.back().projectCheck(z, truth));
      pixels.push_back(z);
    }
    const auto found = triangulate(std::span<const PinholeCamera3<double>>(cameras), std::span<const Point<double, 2>>(pixels));
    REQUIRE(found);
    CHECK(found->inFront);
    CHECK((found->point - truth).norm() < 1e-6);
    CHECK(found->rms < 1e-6);
    // One pixel moved: the point is where the pixel error is least.
    pixels[2][0] += 2.0;
    const auto moved = triangulate(std::span<const PinholeCamera3<double>>(cameras), std::span<const Point<double, 2>>(pixels));
    REQUIRE(moved);
    CHECK(moved->rms > 0.3);
    CHECK(moved->rms < 2.0);
    auto pixelRms = [&](const Point<double, 3> &p) {
      double sum = 0;
      for(size_t i = 0; i < cameras.size(); i++) {
        Vector<double, 2> z;
        cameras[i].project(z, p);
        sum += (z - pixels[i]).squaredNorm();
      }
      return std::sqrt(sum / double(cameras.size()));
    };
    CHECK(pixelRms(moved->point) == Approx(moved->rms).epsilon(1e-9));
    for(int a = 0; a < 3; a++)
      for(double h : {-1e-4, 1e-4}) {
        Point<double, 3> shifted = moved->point;
        shifted[a] += h;
        CHECK(pixelRms(shifted) >= moved->rms);
      }
  }
}
