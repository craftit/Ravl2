//
// Pinhole camera with OpenCV's standard lens distortion model.
//

#pragma once

#include <array>
#include <algorithm>
#include <cmath>
#include <limits>

#include "Ravl2/3D/PinholeCamera0.hh"

namespace Ravl2
{
  //! @brief Pinhole camera with OpenCV's standard distortion: radial k1, k2, k3 and tangential p1, p2.
  //!
  //! The coefficients mean exactly what they mean in OpenCV, in OpenCV's order (k1, k2, p1, p2, k3), so the
  //! distCoeffs from cv::calibrateCamera can be used as they are:
  //! @code
  //! auto cam = PinholeCamera4<double>::fromParameters<CameraCoordinateSystemT::OpenCV>(
  //!     K(0,2), K(1,2), K(0,0), K(1,1), R, t, frame, {k1, k2, p1, p2, k3});
  //! @endcode
  //! Projection matches cv::projectPoints. With normalised OpenCV coordinates (x', y') and r^2 = x'^2 + y'^2:
  //!   x'' = x' (1 + k1 r^2 + k2 r^4 + k3 r^6) + 2 p1 x'y' + p2 (r^2 + 2 x'^2)
  //!   y'' = y' (1 + k1 r^2 + k2 r^4 + k3 r^6) + p1 (r^2 + 2 y'^2) + 2 p2 x'y'
  //! Internally (like every RAVL2 camera) points are (row, col): the row coordinate is OpenCV's y'.
  //!
  //! Undistortion (projectInverseDirection(), unprojectZ(), undistort()) inverts this by Newton iteration with
  //! the analytic Jacobian; it converges for any point the model maps one-to-one, which for calibrated lenses is
  //! the image and a margin around it.
  //!
  //! For fisheye lenses (fields of view near or above 180 degrees) this model is not suitable.
  template <typename RealT>
  class PinholeCamera4 : public PinholeCamera0<RealT>
  {
  public:
    //! Distortion coefficients in OpenCV's order: k1, k2, p1, p2, k3.
    using CoefficientsT = std::array<RealT, 5>;

    PinholeCamera4() = default;

    //! From an undistorted camera and OpenCV-order coefficients.
    explicit PinholeCamera4(const PinholeCamera0<RealT> &c0, const CoefficientsT &coefficients = {})
        : PinholeCamera0<RealT>(c0),
          mCoefficients(coefficients)
    {}

    //! From a configuration: the PinholeCamera0 parameters plus k1, k2, p1, p2, k3 (each default 0).
    explicit PinholeCamera4(Configuration &config)
        : PinholeCamera0<RealT>(config),
          mCoefficients({config.getNumber<RealT>("k1", "Radial distortion coefficient k1 (OpenCV)", 0.0, -1e4, 1e4),
                         config.getNumber<RealT>("k2", "Radial distortion coefficient k2 (OpenCV)", 0.0, -1e4, 1e4),
                         config.getNumber<RealT>("p1", "Tangential distortion coefficient p1 (OpenCV)", 0.0, -1e4, 1e4),
                         config.getNumber<RealT>("p2", "Tangential distortion coefficient p2 (OpenCV)", 0.0, -1e4, 1e4),
                         config.getNumber<RealT>("k3", "Radial distortion coefficient k3 (OpenCV)", 0.0, -1e4, 1e4)})
    {}

    //! From intrinsics and extrinsics in another convention (normally OpenCV), plus OpenCV-order coefficients.
    template <CameraCoordinateSystemT CoordSys>
    static PinholeCamera4<RealT> fromParameters(RealT cx, RealT cy, RealT fx, RealT fy, const Matrix<RealT, 3, 3> &R,
                                                const Vector<RealT, 3> &t, const IndexRange<2> &frame, const CoefficientsT &coefficients)
    {
      return PinholeCamera4<RealT>(PinholeCamera0<RealT>::template fromParameters<CoordSys>(cx, cy, fx, fy, R, t, frame), coefficients);
    }

    //! Coefficients in OpenCV's order: k1, k2, p1, p2, k3.
    [[nodiscard]] const CoefficientsT &coefficients() const { return mCoefficients; }
    [[nodiscard]] RealT k1() const { return mCoefficients[0]; }
    [[nodiscard]] RealT k2() const { return mCoefficients[1]; }
    [[nodiscard]] RealT p1() const { return mCoefficients[2]; }
    [[nodiscard]] RealT p2() const { return mCoefficients[3]; }
    [[nodiscard]] RealT k3() const { return mCoefficients[4]; }

    //! Project a 3-D point to a (row, col) image point. Divides by zero for points in the camera plane; see
    //! projectCheck().
    void project(Vector<RealT, 2> &z, const Vector<RealT, 3> &x) const
    {
      const Vector<RealT, 3> Rx = this->m_R * x + this->m_t;
      z = toPixel(distort0(toVector<RealT>(Rx[0] / Rx[2], Rx[1] / Rx[2])));
    }

    //! As project(), but false for points nearer than nearPlane().
    bool projectCheck(Vector<RealT, 2> &z, const Vector<RealT, 3> &x) const
    {
      const Vector<RealT, 3> Rx = this->m_R * x + this->m_t;
      if(Rx[2] < this->mNearPlane)
        return false;
      z = toPixel(distort0(toVector<RealT>(Rx[0] / Rx[2], Rx[1] / Rx[2])));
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

    //! Jacobian of project() with respect to the 3-D point, distortion included.
    void projectJacobian(Matrix<RealT, 2, 3> &Jz, const Vector<RealT, 3> &x) const
    {
      const Vector<RealT, 3> Rx = this->m_R * x + this->m_t;
      const RealT invZ = RealT(1) / Rx[2];
      const Vector<RealT, 2> n = toVector<RealT>(Rx[0] * invZ, Rx[1] * invZ);
      // d(normalised point)/d(x)
      Matrix<RealT, 2, 3> Jn;
      for(int j = 0; j < 3; ++j) {
        Jn(0, j) = (this->m_R(0, j) - n[0] * this->m_R(2, j)) * invZ;
        Jn(1, j) = (this->m_R(1, j) - n[1] * this->m_R(2, j)) * invZ;
      }
      Matrix<RealT, 2, 2> F;
      F << this->m_fx, 0, 0, this->m_fy;
      Jz = F * distortJacobian(n) * Jn;
    }

    //! Ray direction (world frame) through image point z: origin() + lambda * x.
    void projectInverseDirection(Vector<RealT, 3> &x, const Vector<RealT, 2> &z) const
    {
      const Vector<RealT, 2> n = undistort0(toNormalised(z));
      x = this->m_R.transpose() * toVector<RealT>(n[0], n[1], 1);
    }

    //! The world point that projects to 'pix' at camera-frame depth 'z'.
    [[nodiscard]] Point<RealT, 3> unprojectZ(const Vector<RealT, 2> &pix, RealT z) const
    {
      const Vector<RealT, 2> n = undistort0(toNormalised(pix));
      return this->m_R.transpose() * (toVector<RealT>(n[0] * z, n[1] * z, z) - this->m_t);
    }

    //! Undistorted (PinholeCamera0) image point to the distorted image point.
    [[nodiscard]] Vector<RealT, 2> distort(const Vector<RealT, 2> &z) const
    {
      return toPixel(distort0(toNormalised(z)));
    }

    //! Distorted image point to the undistorted (PinholeCamera0) image point.
    [[nodiscard]] Vector<RealT, 2> undistort(const Vector<RealT, 2> &z) const
    {
      return toPixel(undistort0(toNormalised(z)));
    }

    //! Serialization support.
    template <class Archive>
    constexpr void serialize(Archive &archive)
    {
      archive(cereal::base_class<PinholeCamera0<RealT>>(this), cereal::make_nvp("k1", mCoefficients[0]),
              cereal::make_nvp("k2", mCoefficients[1]), cereal::make_nvp("p1", mCoefficients[2]),
              cereal::make_nvp("p2", mCoefficients[3]), cereal::make_nvp("k3", mCoefficients[4]));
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

    //! Apply distortion to a normalised (row, col) point: u is OpenCV's y', v its x'.
    [[nodiscard]] Vector<RealT, 2> distort0(const Vector<RealT, 2> &n) const
    {
      const auto [k1, k2, p1, p2, k3] = mCoefficients;
      const RealT u = n[0];
      const RealT v = n[1];
      const RealT r2 = u * u + v * v;
      const RealT radial = 1 + r2 * (k1 + r2 * (k2 + r2 * k3));
      return toVector<RealT>(u * radial + p1 * (r2 + 2 * u * u) + 2 * p2 * u * v,
                             v * radial + 2 * p1 * u * v + p2 * (r2 + 2 * v * v));
    }

    //! d distort0 / d n.
    [[nodiscard]] Matrix<RealT, 2, 2> distortJacobian(const Vector<RealT, 2> &n) const
    {
      const auto [k1, k2, p1, p2, k3] = mCoefficients;
      const RealT u = n[0];
      const RealT v = n[1];
      const RealT r2 = u * u + v * v;
      const RealT radial = 1 + r2 * (k1 + r2 * (k2 + r2 * k3));
      const RealT dRadial = k1 + r2 * (2 * k2 + 3 * k3 * r2);// d radial / d r2
      Matrix<RealT, 2, 2> J;
      J(0, 0) = radial + 2 * u * u * dRadial + 6 * p1 * u + 2 * p2 * v;
      J(0, 1) = 2 * u * v * dRadial + 2 * p1 * v + 2 * p2 * u;
      J(1, 0) = 2 * u * v * dRadial + 2 * p1 * v + 2 * p2 * u;
      J(1, 1) = radial + 2 * v * v * dRadial + 2 * p1 * u + 6 * p2 * v;
      return J;
    }

    //! Invert distort0() by Newton's method, starting from the distorted point.
    [[nodiscard]] Vector<RealT, 2> undistort0(const Vector<RealT, 2> &target) const
    {
      if(std::all_of(mCoefficients.begin(), mCoefficients.end(), [](RealT c) { return c == 0; }))
        return target;
      Vector<RealT, 2> n = target;
      const RealT tolerance = std::numeric_limits<RealT>::epsilon() * 16;
      for(int iter = 0; iter < 30; ++iter) {
        const Vector<RealT, 2> residual = distort0(n) - target;
        const Matrix<RealT, 2, 2> J = distortJacobian(n);
        const RealT det = J(0, 0) * J(1, 1) - J(0, 1) * J(1, 0);
        if(std::abs(det) < std::numeric_limits<RealT>::min())
          break;// outside the region the model maps one-to-one
        const Vector<RealT, 2> step = toVector<RealT>((J(1, 1) * residual[0] - J(0, 1) * residual[1]) / det,
                                                      (J(0, 0) * residual[1] - J(1, 0) * residual[0]) / det);
        n -= step;
        if(step.norm() <= tolerance * (1 + n.norm()))
          break;
      }
      return n;
    }

  private:
    CoefficientsT mCoefficients {};//!< k1, k2, p1, p2, k3 (OpenCV order)
  };

  template <class RealT>
  std::ostream &operator<<(std::ostream &s, const PinholeCamera4<RealT> &v)
  {
    s << static_cast<const PinholeCamera0<RealT> &>(v);
    s << " k1,k2,p1,p2,k3:" << v.k1() << ' ' << v.k2() << ' ' << v.p1() << ' ' << v.p2() << ' ' << v.k3();
    return s;
  }

  extern template class PinholeCamera4<float>;
  extern template class PinholeCamera4<double>;

}// namespace Ravl2

template <typename RealT>
struct fmt::formatter<Ravl2::PinholeCamera4<RealT>> : fmt::ostream_formatter {
};
