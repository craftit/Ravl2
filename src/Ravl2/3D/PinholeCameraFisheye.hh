//
// Camera with OpenCV's fisheye (Kannala-Brandt) lens model.
//

#pragma once

#include <array>
#include <cmath>
#include <limits>
#include <numbers>

#include "Ravl2/3D/PinholeCamera0.hh"

namespace Ravl2
{
  //! @brief Camera with OpenCV's fisheye lens model (cv::fisheye), for wide-angle lenses such as GoPros.
  //!
  //! A ray at angle theta from the optical axis lands at distance
  //!   theta_d = theta (1 + k1 theta^2 + k2 theta^4 + k3 theta^6 + k4 theta^8)
  //! from the principal point, in normalised (focal-length) units, in the ray's direction around the axis. The
  //! coefficients are cv::fisheye's D = (k1, k2, k3, k4), in that order, so the results of cv::fisheye::calibrate
  //! can be used directly:
  //! @code
  //! auto cam = PinholeCameraFisheye<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
  //!     K(0,2), K(1,2), K(0,0), K(1,1), R, t, frame, {D[0], D[1], D[2], D[3]});
  //! @endcode
  //! Projection matches cv::fisheye::projectPoints. OpenCV's skew (alpha) is not supported: calibrate with
  //! cv::fisheye::CALIB_FIX_SKEW (it is almost always zero anyway).
  //!
  //! theta is measured from the ray itself (atan2), so the model holds up to the widest angle the polynomial
  //! describes, maxTheta(): where theta_d stops increasing, at most pi. Rays beyond it are rejected by
  //! projectCheck() and isInView(). Rays more than 90 degrees from the axis have no undistorted pinhole image,
  //! so undistort() and unprojectZ() only make sense within 90 degrees; projectInverseDirection() works for any
  //! angle up to maxTheta().
  template <typename RealT>
  class PinholeCameraFisheye : public PinholeCamera0<RealT>
  {
  public:
    //! cv::fisheye distortion coefficients: k1, k2, k3, k4.
    using CoefficientsT = std::array<RealT, 4>;

    PinholeCameraFisheye() = default;

    //! From an undistorted camera (its intrinsics) and fisheye coefficients.
    explicit PinholeCameraFisheye(const PinholeCamera0<RealT> &c0, const CoefficientsT &coefficients = {})
        : PinholeCamera0<RealT>(c0),
          mCoefficients(coefficients),
          mMaxTheta(computeMaxTheta(coefficients))
    {}

    //! From a configuration: the PinholeCamera0 parameters plus k1, k2, k3, k4 (each default 0).
    explicit PinholeCameraFisheye(Configuration &config)
        : PinholeCameraFisheye(PinholeCamera0<RealT>(config),
                               CoefficientsT {config.getNumber<RealT>("k1", "Fisheye coefficient k1 (cv::fisheye)", 0.0, -1e4, 1e4),
                                              config.getNumber<RealT>("k2", "Fisheye coefficient k2 (cv::fisheye)", 0.0, -1e4, 1e4),
                                              config.getNumber<RealT>("k3", "Fisheye coefficient k3 (cv::fisheye)", 0.0, -1e4, 1e4),
                                              config.getNumber<RealT>("k4", "Fisheye coefficient k4 (cv::fisheye)", 0.0, -1e4, 1e4)})
    {}

    //! From intrinsics and extrinsics in another convention (normally OpenCV), plus cv::fisheye's D.
    template <CameraCoordinateSystemT CoordSys>
    static PinholeCameraFisheye<RealT> fromParameters(RealT cx, RealT cy, RealT fx, RealT fy, const Matrix<RealT, 3, 3> &R,
                                                      const Vector<RealT, 3> &t, const IndexRange<2> &frame, const CoefficientsT &coefficients)
    {
      return PinholeCameraFisheye<RealT>(PinholeCamera0<RealT>::template fromParameters<CoordSys>(cx, cy, fx, fy, R, t, frame), coefficients);
    }

    //! Coefficients k1, k2, k3, k4.
    [[nodiscard]] const CoefficientsT &coefficients() const { return mCoefficients; }

    //! Widest ray angle from the optical axis (radians) the model describes one-to-one.
    [[nodiscard]] RealT maxTheta() const { return mMaxTheta; }

    //! Project a 3-D point to a (row, col) image point. Undefined at the camera centre; see projectCheck().
    void project(Vector<RealT, 2> &z, const Vector<RealT, 3> &x) const
    {
      z = toPixel(distortRay(this->m_R * x + this->m_t));
    }

    //! As project(), but false for the camera centre, points closer than nearPlane(), and rays wider than
    //! maxTheta().
    bool projectCheck(Vector<RealT, 2> &z, const Vector<RealT, 3> &x) const
    {
      const Vector<RealT, 3> Rx = this->m_R * x + this->m_t;
      if(Rx.norm() < std::max(this->mNearPlane, std::numeric_limits<RealT>::min()))
        return false;
      if(rayAngle(Rx) > mMaxTheta)
        return false;
      z = toPixel(distortRay(Rx));
      return true;
    }

    //! True if 'pnt' projects inside the image frame.
    [[nodiscard]] bool isInView(const Vector<RealT, 3> &pnt) const
    {
      Vector<RealT, 2> pix;
      if(!projectCheck(pix, pnt))
        return false;
      return this->m_frame.contains(toIndex(pix));
    }

    //! Jacobian of project() with respect to the 3-D point.
    void projectJacobian(Matrix<RealT, 2, 3> &Jz, const Vector<RealT, 3> &x) const
    {
      const Vector<RealT, 3> Q = this->m_R * x + this->m_t;
      const RealT rho = std::hypot(Q[0], Q[1]);
      Matrix<RealT, 2, 3> Jd;// d(normalised distorted point) / dQ
      if(rho <= std::numeric_limits<RealT>::epsilon() * Q.norm()) {
        // On the axis theta_d ~ theta ~ rho / z: the pinhole Jacobian.
        const RealT invZ = RealT(1) / Q[2];
        Jd << invZ, 0, -Q[0] * invZ * invZ, 0, invZ, -Q[1] * invZ * invZ;
      } else {
        const RealT theta = std::atan2(rho, Q[2]);
        const RealT thetaD = distortAngle(theta);
        const RealT dThetaD = distortAngleDerivative(theta);
        const Vector<RealT, 2> e = toVector<RealT>(Q[0] / rho, Q[1] / rho);
        const RealT denom = rho * rho + Q[2] * Q[2];
        // d theta / dQ = (z d rho/dQ - rho dz/dQ) / (rho^2 + z^2), with d rho/dQ = (e0, e1, 0).
        const Vector<RealT, 3> dTheta = toVector<RealT>(Q[2] * e[0] / denom, Q[2] * e[1] / denom, -rho / denom);
        // d e / dQ = (I - e e^T) / rho on the first two components.
        Matrix<RealT, 2, 3> dE = Matrix<RealT, 2, 3>::Zero();
        dE.template block<2, 2>(0, 0) = (Matrix<RealT, 2, 2>::Identity() - e * e.transpose()) / rho;
        Jd = dThetaD * e * dTheta.transpose() + thetaD * dE;
      }
      Matrix<RealT, 2, 2> F;
      F << this->m_fx, 0, 0, this->m_fy;
      Jz = F * Jd * this->m_R;
    }

    //! Ray direction (world frame, unit length) through image point z: origin() + lambda * x. Valid for rays up
    //! to maxTheta(), including those more than 90 degrees from the axis.
    void projectInverseDirection(Vector<RealT, 3> &x, const Vector<RealT, 2> &z) const
    {
      x = this->m_R.transpose() * undistortRay(toNormalised(z));
    }

    //! The world point that projects to 'pix' at camera-frame depth 'z' (rays within 90 degrees of the axis).
    [[nodiscard]] Point<RealT, 3> unprojectZ(const Vector<RealT, 2> &pix, RealT z) const
    {
      const Vector<RealT, 3> ray = undistortRay(toNormalised(pix));
      return this->m_R.transpose() * (ray * (z / ray[2]) - this->m_t);
    }

    //! Undistorted (PinholeCamera0) image point to the fisheye image point.
    [[nodiscard]] Vector<RealT, 2> distort(const Vector<RealT, 2> &z) const
    {
      const Vector<RealT, 2> n = toNormalised(z);
      return toPixel(distortRay(toVector<RealT>(n[0], n[1], 1)));
    }

    //! Fisheye image point to the undistorted (PinholeCamera0) image point (rays within 90 degrees).
    [[nodiscard]] Vector<RealT, 2> undistort(const Vector<RealT, 2> &z) const
    {
      const Vector<RealT, 3> ray = undistortRay(toNormalised(z));
      return toPixel(toVector<RealT>(ray[0] / ray[2], ray[1] / ray[2]));
    }

    //! Serialization support.
    template <class Archive>
    void serialize(Archive &archive)
    {
      archive(cereal::base_class<PinholeCamera0<RealT>>(this), cereal::make_nvp("k1", mCoefficients[0]),
              cereal::make_nvp("k2", mCoefficients[1]), cereal::make_nvp("k3", mCoefficients[2]),
              cereal::make_nvp("k4", mCoefficients[3]));
      mMaxTheta = computeMaxTheta(mCoefficients);
    }

  protected:
    [[nodiscard]] Vector<RealT, 2> toNormalised(const Vector<RealT, 2> &pix) const
    {
      return toVector<RealT>((pix[0] - this->m_cx) / this->m_fx, (pix[1] - this->m_cy) / this->m_fy);
    }

    [[nodiscard]] Vector<RealT, 2> toPixel(const Vector<RealT, 2> &n) const
    {
      return toVector<RealT>(this->m_cx + this->m_fx * n[0], this->m_cy + this->m_fy * n[1]);
    }

    //! Angle of a camera-frame ray from the optical axis.
    [[nodiscard]] static RealT rayAngle(const Vector<RealT, 3> &Q)
    {
      return std::atan2(std::hypot(Q[0], Q[1]), Q[2]);
    }

    [[nodiscard]] static RealT distortAngle(RealT theta, const CoefficientsT &k)
    {
      const RealT t2 = theta * theta;
      return theta * (1 + t2 * (k[0] + t2 * (k[1] + t2 * (k[2] + t2 * k[3]))));
    }
    [[nodiscard]] RealT distortAngle(RealT theta) const { return distortAngle(theta, mCoefficients); }

    [[nodiscard]] static RealT distortAngleDerivative(RealT theta, const CoefficientsT &k)
    {
      const RealT t2 = theta * theta;
      return 1 + t2 * (3 * k[0] + t2 * (5 * k[1] + t2 * (7 * k[2] + t2 * 9 * k[3])));
    }
    [[nodiscard]] RealT distortAngleDerivative(RealT theta) const { return distortAngleDerivative(theta, mCoefficients); }

    //! Normalised distorted image point of a camera-frame ray.
    [[nodiscard]] Vector<RealT, 2> distortRay(const Vector<RealT, 3> &Q) const
    {
      const RealT rho = std::hypot(Q[0], Q[1]);
      if(rho == 0)
        return toVector<RealT>(0, 0);
      const RealT theta = std::atan2(rho, Q[2]);
      const RealT scale = distortAngle(theta) / rho;
      return toVector<RealT>(Q[0] * scale, Q[1] * scale);
    }

    //! Unit camera-frame ray through a normalised distorted image point (theta solved by Newton's method).
    [[nodiscard]] Vector<RealT, 3> undistortRay(const Vector<RealT, 2> &d) const
    {
      const RealT thetaD = d.norm();
      if(thetaD == 0)
        return toVector<RealT>(0, 0, 1);
      RealT theta = std::min(thetaD, mMaxTheta);
      for(int iter = 0; iter < 30; ++iter) {
        const RealT derivative = distortAngleDerivative(theta);
        if(!(derivative > 0))
          break;
        const RealT step = (distortAngle(theta) - thetaD) / derivative;
        theta = std::clamp(theta - step, RealT(0), mMaxTheta);
        if(std::abs(step) <= std::numeric_limits<RealT>::epsilon() * 8 * (1 + theta))
          break;
      }
      const RealT s = std::sin(theta) / thetaD;
      return toVector<RealT>(d[0] * s, d[1] * s, std::cos(theta));
    }

    //! Smallest angle in (0, pi] where theta_d stops increasing, else pi.
    [[nodiscard]] static RealT computeMaxTheta(const CoefficientsT &k)
    {
      const RealT pi = std::numbers::pi_v<RealT>;
      constexpr int steps = 2000;
      for(int i = 1; i <= steps; ++i) {
        const RealT theta = pi * RealT(i) / RealT(steps);
        if(!(distortAngleDerivative(theta, k) > 0)) {
          // Refine the crossing by bisection.
          RealT lo = pi * RealT(i - 1) / RealT(steps);
          RealT hi = theta;
          for(int j = 0; j < 60; ++j) {
            const RealT mid = (lo + hi) / 2;
            (distortAngleDerivative(mid, k) > 0 ? lo : hi) = mid;
          }
          return lo;
        }
      }
      return pi;
    }

  private:
    CoefficientsT mCoefficients {};//!< k1, k2, k3, k4
    RealT mMaxTheta = std::numbers::pi_v<RealT>;
  };

  template <class RealT>
  std::ostream &operator<<(std::ostream &s, const PinholeCameraFisheye<RealT> &v)
  {
    const auto &k = v.coefficients();
    s << static_cast<const PinholeCamera0<RealT> &>(v);
    s << " fisheye k1..k4:" << k[0] << ' ' << k[1] << ' ' << k[2] << ' ' << k[3];
    return s;
  }

  extern template class PinholeCameraFisheye<float>;
  extern template class PinholeCameraFisheye<double>;

}// namespace Ravl2

template <typename RealT>
struct fmt::formatter<Ravl2::PinholeCameraFisheye<RealT>> : fmt::ostream_formatter {
};
