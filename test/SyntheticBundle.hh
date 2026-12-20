//! @file
//! @brief A synthetic bundle adjustment problem: views of a cloud of points from turntable orbits.
//! For tests and benchmarks of the least-squares solvers. Everything follows from the seed.

#pragma once

#include <cmath>
#include <random>
#include <vector>
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/Geometry/Isometry3.hh"

namespace Ravl2::Test
{
  struct BundleObservation {
    uint32_t view = 0;
    uint32_t point = 0;
    Point<double, 2> image;//!< (row, col)
  };

  struct BundleProblem {
    PinholeCamera0<double> camera;
    std::vector<Isometry3<double>> truePoses;//!< Take world points into the camera's frame.
    std::vector<Vector<double, 3>> truePoints;
    std::vector<Isometry3<double>> poses;//!< The starting guess.
    std::vector<Vector<double, 3>> points;
    std::vector<BundleObservation> observations;//!< Ordered by point, then view.
  };

  struct BundleSettings {
    size_t orbits = 1;
    size_t viewsPerOrbit = 15;
    size_t points = 300;
    double pixelNoise = 0.5;
    double outlierShare = 0.02;//!< Observations moved by up to outlierPixels.
    double outlierPixels = 30.0;
    double poseError = 0.02;//!< Starting guess: radians, and a tenth of it in metres.
    double pointError = 0.005;//!< Starting guess: metres.
    //! True: a point is seen from about the same turntable angle in each orbit, as a real surface point is,
    //! so views are linked only to those near them in angle. False: the angles are unrelated, which links
    //! views all over and leaves the reduced system nearly full.
    bool alignedOrbits = true;
    unsigned seed = 1;
  };

  //! Uniform in [-1, 1], the same on every platform.
  inline double bundleUnit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }

  //! Two and three draws, taken one after the other: within one expression their order would differ between
  //! compilers, and the problem with it.
  inline Vector<double, 2> bundleUnit2(std::mt19937 &rng)
  {
    const double a = bundleUnit(rng);
    const double b = bundleUnit(rng);
    return {a, b};
  }

  inline Vector<double, 3> bundleUnit3(std::mt19937 &rng)
  {
    const double a = bundleUnit(rng);
    const double b = bundleUnit(rng);
    const double c = bundleUnit(rng);
    return {a, b, c};
  }

  //! @brief Make a problem. Each point is seen in a run of 3 to 30 neighbouring views of one orbit, and half of
  //! them in a run of a second orbit as well, so the orbits are tied together.
  inline BundleProblem makeBundleProblem(const BundleSettings &settings)
  {
    std::mt19937 rng(settings.seed);
    BundleProblem problem;
    problem.camera = PinholeCamera0<double>(800.0, Point<double, 2>(360.0, 640.0), IndexRange<2>({{0, 719}, {0, 1279}}));
    const double pi = 3.14159265358979323846;
    for(size_t o = 0; o < settings.orbits; o++) {
      const double elevation = 0.25 + 0.35 * static_cast<double>(o);
      for(size_t v = 0; v < settings.viewsPerOrbit; v++) {
        const double turn = 2.0 * pi * static_cast<double>(v) / static_cast<double>(settings.viewsPerOrbit);
        const auto spin = Quaternion<double>::fromRotationVector({0.0, 0.0, turn});
        const auto tilt = Quaternion<double>::fromRotationVector({elevation, 0.0, 0.0});
        problem.truePoses.emplace_back(tilt * spin, Vector<double, 3>(0.0, 0.0, 1.2));
      }
    }
    const size_t views = problem.truePoses.size();
    for(size_t p = 0; p < settings.points; p++) {
      Vector<double, 3> X;
      do {
        X = bundleUnit3(rng);
      } while(X.squaredNorm() > 1.0 || X.squaredNorm() < 0.01);
      problem.truePoints.push_back(X * 0.2);
    }

    for(size_t p = 0; p < settings.points; p++) {
      const size_t firstOrbit = rng() % settings.orbits;
      const bool second = settings.orbits > 1 && (rng() % 2) == 0;
      const size_t otherOrbit = (firstOrbit + 1 + rng() % (settings.orbits > 1 ? settings.orbits - 1 : 1)) % settings.orbits;
      size_t firstStart = 0;
      for(int pass = 0; pass < (second ? 2 : 1); pass++) {
        const size_t orbit = pass == 0 ? firstOrbit : otherOrbit;
        // Runs are mostly short: 3 to 30 views, with a median about 7.
        const double u = 0.5 * (bundleUnit(rng) + 1.0);
        const size_t run = std::min(settings.viewsPerOrbit, static_cast<size_t>(3.0 + 27.0 * u * u * u));
        const size_t freeStart = rng() % settings.viewsPerOrbit;
        const size_t nearStart = (firstStart + settings.viewsPerOrbit + rng() % 7 - 3) % settings.viewsPerOrbit;
        const size_t start = (pass == 0 || !settings.alignedOrbits) ? freeStart : nearStart;
        if(pass == 0)
          firstStart = start;
        for(size_t k = 0; k < run; k++) {
          const size_t view = orbit * settings.viewsPerOrbit + (start + k) % settings.viewsPerOrbit;
          Point<double, 2> z;
          if(!problem.camera.projectCheck(z, problem.truePoses[view].transform(problem.truePoints[p])))
            continue;
          z += bundleUnit2(rng) * settings.pixelNoise;
          if(static_cast<double>(rng() % 100000) < settings.outlierShare * 100000.0)
            z += bundleUnit2(rng) * settings.outlierPixels;
          problem.observations.push_back({static_cast<uint32_t>(view), static_cast<uint32_t>(p), z});
        }
      }
    }
    (void)views;

    problem.poses = problem.truePoses;
    for(auto &pose : problem.poses) {
      const Vector<double, 3> w = bundleUnit3(rng) * settings.poseError;
      const Vector<double, 3> t = bundleUnit3(rng) * (settings.poseError * 0.1);
      pose = Isometry3<double>(Quaternion<double>::fromRotationVector(w) * pose.rotation(), pose.translation() + t);
    }
    problem.points = problem.truePoints;
    for(auto &point : problem.points)
      point += bundleUnit3(rng) * settings.pointError;
    return problem;
  }

}// namespace Ravl2::Test
