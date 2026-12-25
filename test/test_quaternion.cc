//
// Created by charles galambos on 22/10/2023.
//

#include <numbers>
#include <random>
#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Geometry/Quaternion.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/Geometry/FitSimilarity.hh"

namespace Ravl2
{
  TEST_CASE("Quaternion")
  {
    using RealT = float;
    //SetSPDLogLevel beQuiet(spdlog::level::off);

    SECTION("AxisAngle rotations")
    {
      // Setup a zero rotation
      Quaternion const q1 = Quaternion<RealT>::fromAngleAxis(0.0, {0.0, 0.0, 1.0});

      // Check we've got a zero rotation
      Vector<RealT,3> const e1 {1.0, 2.0, 3.0};
      Vector<RealT,3> rot = q1.rotate(e1);

      EXPECT_FLOAT_EQ(rot[0], 1.0f);
      EXPECT_FLOAT_EQ(rot[1], 2.0f);
      EXPECT_FLOAT_EQ(rot[2], 3.0f);

      auto q1inv = q1.inverse();
      Vector3f irot = q1inv.rotate(rot);

      EXPECT_FLOAT_EQ(irot[0], 1.0f);
      EXPECT_FLOAT_EQ(irot[1], 2.0f);
      EXPECT_FLOAT_EQ(irot[2], 3.0f);

      // Setup a 90 degree rotation about the z axis
      Quaternion const q2 = Quaternion<RealT>::fromAngleAxis(RealT(std::numbers::pi / 2.0), {0.0, 0.0, 1.0});

      // Check we've got the right rotation
      rot = q2.rotate(e1);
      EXPECT_FLOAT_EQ(rot[0], -2.0f);
      EXPECT_FLOAT_EQ(rot[1], 1.0f);
      EXPECT_FLOAT_EQ(rot[2], 3.0f);

      auto q2inv = q2.inverse();
      irot = q2inv.rotate(rot);

      EXPECT_FLOAT_EQ(irot[0], 1.0f);
      EXPECT_FLOAT_EQ(irot[1], 2.0f);
      EXPECT_FLOAT_EQ(irot[2], 3.0f);

      // Setup a 90 degree rotation about the x axis
      Quaternion const q3 = Quaternion<RealT>::fromAngleAxis(RealT(std::numbers::pi / 2.0), {1.0, 0.0, 0.0});

      // Check we've got the right rotation
      rot = q3.rotate(e1);
      EXPECT_FLOAT_EQ(rot[0], 1.0f);
      EXPECT_FLOAT_EQ(rot[1], -3.0f);
      EXPECT_FLOAT_EQ(rot[2], 2.0f);

      auto q3inv = q3.inverse();
      irot = q3inv.rotate(rot);

      EXPECT_FLOAT_EQ(irot[0], 1.0f);
      EXPECT_NEAR(irot[1], 2.0f, 1e-5f);
      EXPECT_NEAR(irot[2], 3.0f, 1e-5f);

      // Setup a 90 degree rotation about the y axis
      Quaternion const q4 = Quaternion<RealT>::fromAngleAxis(RealT(std::numbers::pi / 2.0), {0.0, 1.0, 0.0});

      // Check we've got the right rotation
      rot = q4.rotate(e1);
      EXPECT_FLOAT_EQ(rot[0], 3.0f);
      EXPECT_FLOAT_EQ(rot[1], 2.0f);
      EXPECT_NEAR(rot[2], -1.0f, 1e-5f);

      auto q4inv = q4.inverse();
      irot = q4inv.rotate(rot);

      EXPECT_NEAR(irot[0], 1.0f, 1e-6f);
      EXPECT_FLOAT_EQ(irot[1], 2.0f);
      EXPECT_FLOAT_EQ(irot[2], 3.0f);

      // Check rotation composition
      Quaternion const q5 = q4inv * q4;
      rot = q5.rotate(e1);

      EXPECT_FLOAT_EQ(rot[0], 1.0f);
      EXPECT_FLOAT_EQ(rot[1], 2.0f);
      EXPECT_FLOAT_EQ(rot[2], 3.0f);
    }

    SECTION("Spherical Linear Interpolation")
    {
      // Setup a zero rotation
      Quaternion const q1 = Quaternion<RealT>::fromAngleAxis(0.0, {0.0, 0.0, 1.0});
      Quaternion const q2 = Quaternion<RealT>::fromAngleAxis(RealT(std::numbers::pi/4.0), {0.0, 0.0, 1.0});

      // At 0 we should be close to q1
      Quaternion const q3 = slerp(q1,q2, 0.0f);
      EXPECT_FLOAT_EQ(q3.angle(),0);

      // At 1 we should be close to q2
      Quaternion const q4 = slerp(q1, q2, 1.0);
      Quaternion const tq4 = q4 * q2.inverse();
      EXPECT_NEAR(tq4.angle(),0,1e-6f);

      Quaternion q5 = slerp(q1,q2, 0.5);
      EXPECT_FLOAT_EQ(q5.angle(),RealT(std::numbers::pi/8.0));// half of the 45 degree rotation

      // At 0.5 we should be halfway between q1 and q2
      const int sampleCount = 10;
      RealT step = RealT(1.0)/sampleCount;
      float f = 0;
      float endAngle = q2.angle();
      for(int i =0; i < sampleCount; i++) {
        Quaternion q6 = slerp(q1,q2, f);
        //SPDLOG_INFO("Angle: {}  Diff: {} ",rad2deg(q6.angle()), (q6.angle() - f*endAngle));
        EXPECT_NEAR(q6.angle(),f*endAngle,1e-7f);
        f += step;
      }
    }

    SECTION("EulerAngles")
    {

      // Setup a zero rotation
      Quaternion<RealT> const qZero = Quaternion<RealT>::fromEulerAnglesXYZ(0.0, 0.0, 0.0);
      EXPECT_FLOAT_EQ(qZero.angle(),0);

      // Setup a 45 degree rotation about the x axis
      Quaternion<RealT> const q1 = Quaternion<RealT>::fromEulerAnglesXYZ((std::numbers::pi / 4.0), 0.0, 0.0);
      EXPECT_FLOAT_EQ(q1.angle(),RealT(std::numbers::pi/4.0));
      auto angles1 = q1.eulerAngles();
      EXPECT_FLOAT_EQ(angles1[0],RealT(std::numbers::pi/4.0));
      EXPECT_FLOAT_EQ(angles1[1],0);
      EXPECT_FLOAT_EQ(angles1[2],0);

      // Setup a 45 degree rotation about the y axis
      Quaternion<RealT> const q2 = Quaternion<RealT>::fromEulerAnglesXYZ(0.0f, RealT(std::numbers::pi / 4.0), 0.0f);
      EXPECT_FLOAT_EQ(q2.angle(),RealT(std::numbers::pi/4.0));
      auto angles2 = q2.eulerAngles();
      EXPECT_FLOAT_EQ(angles2[0],0);
      EXPECT_FLOAT_EQ(angles2[1],RealT(std::numbers::pi/4.0));
      EXPECT_FLOAT_EQ(angles2[2],0);

      // Setup a 45 degree rotation about the z axis
      Quaternion<RealT> const q3 = Quaternion<RealT>::fromEulerAnglesXYZ(0.0f, 0.0f, RealT(std::numbers::pi / 4.0));
      EXPECT_FLOAT_EQ(q3.angle(),RealT(std::numbers::pi/4.0));
      auto angles3 = q3.eulerAngles();
      EXPECT_FLOAT_EQ(angles3[0],0);
      EXPECT_FLOAT_EQ(angles3[1],0);
      EXPECT_FLOAT_EQ(angles3[2],RealT(std::numbers::pi/4.0));

      // Setup a combined rotation
      Quaternion<RealT> const q4 = Quaternion<RealT>::fromEulerAnglesXYZ(RealT(std::numbers::pi / 4.0), RealT(std::numbers::pi / 5.0), RealT(std::numbers::pi / 6.0));
      auto angles4 = q4.eulerAngles();
      EXPECT_FLOAT_EQ(angles4[0],RealT(std::numbers::pi/4.0));
      EXPECT_FLOAT_EQ(angles4[1],RealT(std::numbers::pi/5.0));
      EXPECT_FLOAT_EQ(angles4[2],RealT(std::numbers::pi/6.0));
    }
    SECTION("Inverse")
    {
      Vector3d testVec;
      Vector3d position;
      // Create a random number generator
      std::mt19937 gen(42);// fixed seed: reproducible runs
      std::uniform_real_distribution<double> dis(-1.0, 1.0);

      for(int i = 0; i < 10; i++) {
        // set a random position
        testVec = {dis(gen), dis(gen), dis(gen)};
        position = {dis(gen), dis(gen), dis(gen)};
        Vector3d vec(dis(gen), dis(gen), dis(gen));
        auto q = Quaternion<double>::fromAngleAxis(dis(gen), vec);

        auto restored = q.inverse().rotate(q.rotate(testVec));

        EXPECT_NEAR((restored - testVec).norm(), 0.0, 1e-5);
      }
    }

    SECTION("Rotation matrix")
    {
      std::mt19937 gen(42);// fixed seed: reproducible runs
      std::uniform_real_distribution<RealT> dis(-1.0, 1.0);

      for(int i = 0;i < 5;++i) {
        Vector<RealT,3> vec(dis(gen), dis(gen), dis(gen));
        auto q = Quaternion<RealT>::fromAngleAxis(dis(gen), vec);

        Matrix<RealT, 3, 3> matrix = q.toMatrix();

        auto q2 = Quaternion<RealT>::fromMatrix(matrix);

        //SPDLOG_INFO("q: {} q2: {}", q, q2);
        CHECK((q.asVector() - q2.asVector()).cwiseAbs().sum() < 1e-5f);

        // Check projective matrix
        {
          auto const projMat = q.projectiveMatrix();
          //SPDLOG_INFO("ProjMat:{}", projMat);
          auto const testPnt = toPoint<RealT>(2,3,4);
          auto const pnt = q(testPnt);
          Point<RealT,4> const projPoint = projMat * toHomogeneous(testPnt);
          auto const projPnt = fromHomogeneous(projPoint);
          //SPDLOG_INFO("Pnt:{}  Pnt:{}",pnt, projPnt);
          CHECK(euclidDistance(pnt, projPnt) < 1e-5f);
        }
      }

    }

  }

  TEST_CASE("ApplyAngularVelocity turns about the angular velocity's axis, in the body frame")
  {
    const Quaternion<double> start = Quaternion<double>::fromAngleAxis(0.4, Vector<double, 3>(0.3, -1.0, 0.2).normalized());
    const Vector<double, 3> axis = Vector<double, 3>(1.0, 1.0, 1.0).normalized();
    // 90 degrees about (1,1,1) in half a second: one turn about that axis, on the right (the body's frame).
    const Vector<double, 3> omega = axis * (std::numbers::pi / 2) / 0.5;
    const Quaternion<double> end = ApplyAngularVelocity(start, omega, 0.5);
    const Quaternion<double> expected = start * Quaternion<double>::fromAngleAxis(std::numbers::pi / 2, axis);
    CHECK((end.toMatrix() - expected.toMatrix()).norm() < 1e-12);
    // Constant velocity: two halves make the whole.
    const Quaternion<double> halves = ApplyAngularVelocity(ApplyAngularVelocity(start, omega, 0.25), omega, 0.25);
    CHECK((halves.toMatrix() - end.toMatrix()).norm() < 1e-12);
    // The body's axis stays put: it's the same in the start and end frames.
    CHECK((end.toMatrix() * axis - start.toMatrix() * axis).norm() < 1e-12);
    // No turn, and a tiny one.
    CHECK((ApplyAngularVelocity(start, Vector<double, 3>::Zero().eval(), 1.0).toMatrix() - start.toMatrix()).norm() < 1e-15);
    const Quaternion<double> tiny = ApplyAngularVelocity(start, Vector<double, 3>(1e-9, -2e-9, 3e-9), 1.0);
    CHECK((tiny.toMatrix() - start.toMatrix()).norm() < 1e-8);
    // Float orientation, double velocity.
    const Quaternion<float> f = ApplyAngularVelocity(Quaternion<float>::identity(), omega, 0.5);
    CHECK((f.toMatrix().cast<double>() - Quaternion<double>::fromAngleAxis(std::numbers::pi / 2, axis).toMatrix()).norm() < 1e-6);
  }

  TEST_CASE("Isometry3")
  {
    using RealT = float;

    SECTION("transform")
    {
      Isometry3<RealT> const test
        (Quaternion<RealT>::fromEulerAnglesXYZ(RealT(std::numbers::pi / 4.0), RealT(std::numbers::pi / 5.0),
                                                                   RealT(std::numbers::pi / 6.0)), Vector3f{1, 2, 3}
        );

      Vector<RealT, 3> testVec{3, 2, 1};

      Vector<RealT, 3> restored = test.inverse().transform(test.transform(testVec));

      EXPECT_NEAR(testVec[0], restored[0], RealT(1e-5));
      EXPECT_NEAR(testVec[1], restored[1], RealT(1e-5));
      EXPECT_NEAR(testVec[2], restored[2], RealT(1e-5));

    }

    SECTION("projectiveMatrix")
    {
      Isometry3<RealT> const test
      (Quaternion<RealT>::fromEulerAnglesXYZ(RealT(std::numbers::pi / 4.0), RealT(std::numbers::pi / 5.0),
                                                             RealT(std::numbers::pi / 6.0)), Vector3f{1, 2, 3}
        );

      auto const projMat = test.projectiveMatrix();
      //SPDLOG_INFO("ProjMat:{}", projMat);
      auto const testPnt = toPoint<RealT>(2,3,4);
      auto const pnt = test(testPnt);
      Point<RealT,4> const projPoint = projMat * toHomogeneous(testPnt);
      auto const projPnt = fromHomogeneous(projPoint);
      //SPDLOG_INFO("Pnt:{}", projPnt);
      CHECK(euclidDistance(pnt, projPnt) < 1e-6f);
    }

    SECTION("Fit from points")
    {
      std::vector<Point<RealT,3>> points;
      points.reserve(16);

      points.push_back(toPoint<RealT>(1,4,6));
      points.push_back(toPoint<RealT>(3,2,9));
      points.push_back(toPoint<RealT>(7,3,3));
      points.push_back(toPoint<RealT>(9,7,2));
      points.push_back(toPoint<RealT>(5,3,2));

      // Generate a random rotation.
      std::mt19937 rng(static_cast<std::mt19937::result_type>(random()));
      std::uniform_real_distribution<RealT> randomAngle(-std::numbers::pi_v<RealT>,std::numbers::pi_v<RealT>);
      std::uniform_real_distribution<RealT> randomTranslation(-5.0, 5.0);


      Vector<RealT,3> rotAngle = toVector<RealT>(randomAngle(rng),randomAngle(rng),randomAngle(rng));
      Vector<RealT,3> offset = toVector<RealT>(randomTranslation(rng),randomTranslation(rng),randomTranslation(rng));
      Matrix<RealT,3,3> rot = Quaternion<RealT>::fromEulerAnglesXYZ(rotAngle).toMatrix();

      std::vector<Point<RealT,3>> transformedPoints;
      transformedPoints.reserve(points.size());
      for(auto p : points) {
        transformedPoints.emplace_back((rot * p) + offset);
      }

      Isometry3<RealT> isometry3;
      CHECK(fit(isometry3,transformedPoints,points));

      for(auto p : points) {
        Point<RealT, 3> isoP = isometry3(p);
        Point<RealT, 3> rotP = (rot * p) + offset;
        CHECK((isoP - rotP).cwiseAbs().sum() < 0.0001f);
      }

    }
  }
}