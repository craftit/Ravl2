//! @file
//! @brief Example: calibrating a camera from views of a flat chart, with SparseLM.
//!
//! The unknowns are the camera's intrinsics (focal lengths, principal point, lens distortion) and the pose of
//! the chart in each view. Finding the chart's corners in images, and a starting pose for each view, are not
//! shown: here the corners are synthetic and the starting poses are near the truth.

#include <cmath>
#include <random>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/3D/PinholeCamera4.hh"
#include "Ravl2/LeastSquares/CameraIntrinsics.hh"
#include "Ravl2/LeastSquares/SparseLM.hh"

namespace
{
  using namespace Ravl2;

  struct Corner {
    size_t view = 0;
    size_t corner = 0;
    Point<double, 2> image = Point<double, 2>::Zero();//!< (row, col)
  };

  //! Uniform in [-1, 1].
  double unit(std::mt19937 &rng)
  {
    return static_cast<double>(rng()) / 2147483647.5 - 1.0;
  }
}// namespace

int main()
{
  // ---- A chart, a camera with lens distortion, and what it saw in 10 views --------------------------------
  std::mt19937 rng(1);
  const IndexRange<2> frame({{0, 479}, {0, 639}});
  // Arguments: principal point (row, col), focal lengths (rows, cols), the camera's own pose, the image.
  const PinholeCamera0<double> trueBase(245.0, 318.0, 610.0, 605.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame);
  // PinholeCamera4 is OpenCV's model: k1, k2, p1, p2, k3.
  const PinholeCamera4<double> truth(trueBase, {-0.12, 0.05, 0.001, -0.0008, 0.0});

  std::vector<Vector<double, 3>> chart;// 9 x 7 corners, 30 mm apart, in the chart's own frame.
  for(int i = 0; i < 9; i++) {
    for(int j = 0; j < 7; j++)
      chart.emplace_back(0.03 * (i - 4), 0.03 * (j - 3), 0.0);
  }
  const double noise = 0.2;// pixels
  std::vector<Isometry3<double>> truePoses;
  std::vector<Corner> corners;
  for(size_t v = 0; v < 10; v++) {
    // Views from different sides and distances: without tilt, focal length and distance cannot be told apart.
    const double t = static_cast<double>(v);
    const Vector<double, 3> turn(0.5 * std::cos(0.9 * t), 0.5 * std::sin(1.3 * t), 0.3 * std::sin(0.5 * t));
    const Vector<double, 3> shift(0.03 * std::sin(2.0 * t), 0.04 * std::cos(1.7 * t), 0.42 + 0.02 * static_cast<double>(v % 3));
    truePoses.emplace_back(Quaternion<double>::fromRotationVector(turn), shift);
    for(size_t c = 0; c < chart.size(); c++) {
      Point<double, 2> z;
      if(!truth.projectCheck(z, truePoses[v].transform(chart[c])))
        continue;
      const double n0 = unit(rng);
      const double n1 = unit(rng);
      corners.push_back({v, c, z + Point<double, 2>(n0, n1) * noise});
    }
  }

  // ---- The starting guess ----------------------------------------------------------------------------------
  // A guessed focal length, the centre of the image, no distortion.
  PinholeCamera4<double> camera(PinholeCamera0<double>(239.5, 319.5, 560.0, 560.0, Matrix<double, 3, 3>::Identity(), Vector<double, 3>::Zero(), frame));
  // Poses a degree and a centimetre out (in practice: a pose from four or more corners of each view).
  std::vector<Isometry3<double>> poses = truePoses;
  for(auto &pose : poses) {
    Vector<double, 6> off;
    for(int k = 0; k < 6; k++)
      off[k] = unit(rng) * (k < 3 ? 0.02 : 0.01);
    retract(pose, off);
  }

  // ---- The problem -----------------------------------------------------------------------------------------
  // Including CameraIntrinsics.hh makes the camera usable as a block: its step adds to its nine intrinsics.
  SparseLM solver;
  const SparseLM::Block cameraId = solver.addBlock(camera);
  std::vector<SparseLM::Block> poseIds;
  for(auto &pose : poses)
    poseIds.push_back(solver.addBlock(pose));
  solver.setGroupCount(2);// 0: the corners. 1: priors on intrinsics.
  solver.group(0).kernel = RobustKernel::huber(3.0);// In case a corner was found in the wrong place.

  auto terms = [&](auto &acc) {
    const bool jacobians = acc.wantsJacobian();
    for(const Corner &obs : corners) {
      Vector<double, 2> r;
      Matrix<double, 2, 6> Jpose;
      Matrix<double, 2, 9> Jcamera;
      // The null is the Jacobian with respect to the chart's corner, which is known and not an unknown.
      if(reprojectionResidual(r, jacobians ? &Jpose : nullptr, nullptr, jacobians ? &Jcamera : nullptr, camera, poses[obs.view],
                              chart[obs.corner], obs.image))
        acc.add(0, r, noise, acc.block(poseIds[obs.view], Jpose), acc.block(cameraId, Jcamera));
    }
    // To hold a parameter, add a prior: here k3 (the ninth intrinsic) is kept at zero, as a lens this mild
    // cannot fix it.
    Matrix<double, 1, 9> Jk3 = Matrix<double, 1, 9>::Zero();
    Jk3[8] = 1.0;
    acc.add(1, camera.coefficients()[4], 1e-4, acc.block(cameraId, Jk3));
  };

  LMOptions options;
  options.maxIterations = 60;
  const SolveReport report = solver.solve(options, terms);
  fmt::print("{} corners in {} views\n{}\n", corners.size(), poses.size(), toString(report));
  if(!report.usable()) {
    fmt::print("The calibration failed.\n");
    return 1;
  }
  fmt::print("rms reprojection error {:.2f} pixels\n", solver.groupReport(0).rms() * noise);

  // ---- The result, and how well each parameter is known ---------------------------------------------------
  const Vector<double, 9> found = intrinsics(camera);
  const Vector<double, 9> wanted = intrinsics(truth);
  Eigen::MatrixXd covariance = Eigen::MatrixXd::Zero(9, 9);
  if(solver.computeCovariance(terms))
    covariance = solver.covariance(cameraId);
  const std::array<const char *, 9> names {"fx (rows)", "fy (cols)", "cx (row)", "cy (col)", "k1", "k2", "p1", "p2", "k3"};
  fmt::print("{:>10} {:>10} {:>10} {:>10}\n", "", "found", "+/-", "true");
  for(int k = 0; k < 9; k++)
    fmt::print("{:>10} {:>10.4f} {:>10.4f} {:>10.4f}\n", names[static_cast<size_t>(k)], found[k], std::sqrt(covariance(k, k)), wanted[k]);
  return 0;
}
