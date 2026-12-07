//! @file Geometry.hh
//! @brief Conversions between Ravl2 and OpenCV geometry types.
//!
//! @section coord_conventions Coordinate conventions
//!
//! **2D image points:**
//! Ravl2 uses (row, col) ordering — index 0 is the vertical axis, index 1 is horizontal.
//! OpenCV uses (x, y) ordering — x is horizontal, y is vertical.
//! All 2D point conversions (toImagePoint, toCvImagePoint, toRange, toCvRect, toVector(cv::Size), toCvSize)
//! swap the two components to account for this.
//! Both have pixel centres at whole numbers, so positions need no offset. toCvMat() doesn't keep an array's origin:
//! pixel (0, 0) of the cv::Mat is the array's range().min().
//!
//! **3D world points:**
//! Both Ravl2 and OpenCV use (x, y, z) ordering for 3D points.
//! toCvPoint3() does NOT swap — the conventions already match.
//!
//! **Camera intrinsics:**
//! PinholeCamera0::intrinsicMatrix<OpenCV>() returns a matrix with fx/fy and cx/cy
//! swapped relative to the Native format, so that the matrix works directly with
//! OpenCV functions like cv::solvePnP when the image points have been converted
//! via toCvPoint().

#pragma once

#include <opencv2/core/types.hpp>
#include <opencv2/core/affine.hpp>
#include <opencv2/calib3d.hpp>

#include "Ravl2/Geometry/Geometry.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Geometry/Affine.hh"
#include "Ravl2/Geometry/Isometry3.hh"
#include "Ravl2/Geometry/Quaternion.hh"

namespace Ravl2
{
  //! Convert OpenCV 2D image point to Ravl2 point.
  //! Swaps (x,y) → (row,col): OpenCV x→col (index 1), OpenCV y→row (index 0).
  template <typename RealT>
  inline constexpr auto toImagePoint(const cv::Point_<RealT> &point)
  {
    return Point<RealT, 2>(point.y, point.x);
  }

  //! @deprecated Use toImagePoint() instead.
  template <typename RealT>
  [[deprecated("Use toImagePoint() instead — makes coordinate swap explicit")]]
  inline constexpr auto toPoint(const cv::Point_<RealT> &point)
  {
    return toImagePoint(point);
  }

  //! Convert Ravl2 2D image point to OpenCV point.
  //! Swaps (row,col) → (x,y): index 1 (col)→x, index 0 (row)→y.
  template <typename RealT>
  inline constexpr auto toCvImagePoint(const Point<RealT, 2> &point)
  {
    return cv::Point_<RealT>(point[1], point[0]);
  }

  //! @deprecated Use toCvImagePoint() instead.
  template <typename RealT>
  [[deprecated("Use toCvImagePoint() instead — makes coordinate swap explicit")]]
  inline constexpr auto toCvPoint(const Point<RealT, 2> &point)
  {
    return toCvImagePoint(point);
  }

  //! Convert Ravl2 Vector to OpenCV Vec. No coordinate swap — elements are copied as-is.
  template <typename RealT, int N, IndexSizeT M = N>
  cv::Vec<RealT, N> toCvVec(const Vector<RealT, M> &vec)
  {
    cv::Vec<RealT, N> result;
    for(int i = 0; i < N; ++i) {
      result[i] = vec[i];
    }
    return result;
  }

  //! Convert Ravl2 fixed-size Matrix to OpenCV dynamic cv::Mat.
  template <typename RealT, IndexSizeT N, IndexSizeT M>
  cv::Mat toCvMat(const Matrix<RealT, N, M> &mat)
  {
    constexpr int rows = static_cast<int>(N);
    constexpr int cols = static_cast<int>(M);
    cv::Mat result(rows, cols, cv::DataType<RealT>::type);
    for(int i = 0; i < rows; ++i) {
      for(int j = 0; j < cols; ++j) {
        result.at<RealT>(i, j) = mat(i, j);
      }
    }
    return result;
  }

  //! Convert Ravl2 fixed-size Matrix to OpenCV fixed-size cv::Matx.
  //! (Declared with IndexSizeT dimensions, which can't be deduced from Eigen's int ones, so it never matched.)
  template <typename RealT, int N, int M>
    requires(N > 0 && M > 0)
  auto toCvMatx(const Eigen::Matrix<RealT, N, M> &mat)
  {
    constexpr int rows = N;
    constexpr int cols = M;
    cv::Matx<RealT, rows, cols> result;
    for(int i = 0; i < rows; ++i) {
      for(int j = 0; j < cols; ++j) {
        result(i, j) = mat(i, j);
      }
    }
    return result;
  }

  //! Convert dynamic cv::Mat to Ravl2 fixed-size Matrix. Throws if dimensions don't match.
  //! Handles type conversion automatically — e.g. a CV_64F mat can be read into a float Matrix.
  template <typename RealT, IndexSizeT N, IndexSizeT M>
  Matrix<RealT, N, M> toMatrix(const cv::Mat &mat)
  {
    constexpr int rows = static_cast<int>(N);
    constexpr int cols = static_cast<int>(M);
    Matrix<RealT, N, M> result;
    if(mat.rows != rows || mat.cols != cols) {
      throw std::runtime_error("toMatrix: cv::Mat has wrong size");
    }
    // Convert to the requested type if the cv::Mat has a different element type.
    // Without this, mat.at<float>() on a CV_64F mat reads garbage.
    if(mat.type() == cv::DataType<RealT>::type) {
      for(int i = 0; i < rows; ++i) {
        for(int j = 0; j < cols; ++j) {
          result(i, j) = mat.at<RealT>(i, j);
        }
      }
    } else {
      cv::Mat converted;
      mat.convertTo(converted, cv::DataType<RealT>::type);
      for(int i = 0; i < rows; ++i) {
        for(int j = 0; j < cols; ++j) {
          result(i, j) = converted.at<RealT>(i, j);
        }
      }
    }
    return result;
  }

  //! Convert fixed-size cv::Matx to Ravl2 fixed-size Matrix.
  template <typename RealT, IndexSizeT N, IndexSizeT M>
  Matrix<RealT, N, M> toMatrix(const cv::Matx<RealT, static_cast<int>(N), static_cast<int>(M)> &mat)
  {
    constexpr int rows = static_cast<int>(N);
    constexpr int cols = static_cast<int>(M);
    Matrix<RealT, N, M> result;
    for(int i = 0; i < rows; ++i) {
      for(int j = 0; j < cols; ++j) {
        result(i, j) = mat(i, j);
      }
    }
    return result;
  }

  //! Convert OpenCV Vec to Ravl2 Vector. No coordinate swap — elements are copied as-is.
  template <typename RealT, IndexSizeT N>
  Vector<RealT, N> toVector(const cv::Vec<RealT, static_cast<int>(N)> &vec)
  {
    constexpr int len = static_cast<int>(N);
    Vector<RealT, N> result;
    for(int i = 0; i < len; ++i) {
      result[i] = vec[i];
    }
    return result;
  }

  //! Convert to Affine<RealT,3>
  template <typename RealT>
  Affine<RealT, 3> toAffine(const cv::Affine3<RealT> &affine)
  {
    // (Read the nonexistent members rvec/tvec; rotation() is the 3x3 matrix, rvec() would be Rodrigues.)
    return Affine<RealT, 3>(toMatrix<RealT, 3, 3>(affine.rotation()), toVector<RealT, 3>(affine.translation()));
  }

  //! Convert to cv::Affine3
  template <typename RealT>
  cv::Affine3<RealT> toCvAffine(const Affine<RealT, 3> &affine)
  {
    const auto &t = affine.translation();
    return cv::Affine3<RealT>(toCvMatx(affine.SRMatrix()), cv::Vec<RealT, 3>(t[0], t[1], t[2]));
  }

  //! Convert a cv::Rect, a rectangle of whole pixels, to the IndexRange of the same pixels.
  //! Swaps x/y → row/col. cv::Rect's br() is one past its last pixel; IndexRange's max() is its last pixel.
  inline constexpr IndexRange<2> toIndexRange(const cv::Rect &rect)
  {
    return IndexRange<2>({{rect.y, rect.y + rect.height - 1}, {rect.x, rect.x + rect.width - 1}});
  }

  //! Convert an IndexRange to the cv::Rect of the same pixels. Swaps row/col → x/y.
  inline constexpr cv::Rect toCvRect(const IndexRange<2> &range)
  {
    return cv::Rect(range.min(1), range.min(0), range.size(1), range.size(0));
  }

  //! Convert a real cv::Rect_ to a Range with the same corner positions. Swaps x/y → row/col via toImagePoint().
  //! For a rectangle of whole pixels (cv::Rect) use toIndexRange(), then toRange() if its area is needed.
  template <typename RealT = float>
    requires std::is_floating_point_v<RealT>
  inline constexpr auto toRange(const cv::Rect_<RealT> &rect)
  {
    return Range<RealT, 2>(toImagePoint(rect.tl()), toImagePoint(rect.br()));
  }

  //! Convert a Range to a real cv::Rect_ with the same corner positions. Swaps row/col → x/y via toCvImagePoint().
  //! Don't round it to get whole pixels: the corners of a pixel are at half numbers. Use toCvRect(IndexRange) for that.
  template <typename RealT>
    requires std::is_floating_point_v<RealT>
  inline constexpr auto toCvRect(const Range<RealT, 2> &range)
  {
    return cv::Rect_<RealT>(toCvImagePoint<RealT>(range.min()), toCvImagePoint<RealT>(range.max()));
  }

  //! Convert a cv::Size to a Vector. Swaps: cv::Size(width,height) → Vector(height,width) = (row,col).
  template <typename RealT>
  inline constexpr auto toVector(const cv::Size_<RealT> &size)
  {
    return Vector<RealT, 2>(size.height, size.width);
  }

  //! Convert a Vector to a cv::Size. Swaps: Vector(row,col) → cv::Size(width=col, height=row).
  template <typename RealT>
  inline constexpr auto toCvSize(const Vector<RealT, 2> &size)
  {
    return cv::Size_<RealT>(size[1], size[0]);
  }

  //! Convert a Ravl2 3D world point to an OpenCV Point3.
  //! No coordinate swap — both libraries use (x,y,z) for 3D world points.
  //! This differs from toCvImagePoint() which DOES swap for 2D image points.
  template <typename RealT>
  inline cv::Point3_<RealT> toCvWorldPoint3(const Point<RealT, 3> &point)
  {
    return cv::Point3_<RealT>(point[0], point[1], point[2]);
  }

  //! @deprecated Use toCvWorldPoint3() instead.
  template <typename RealT>
  [[deprecated("Use toCvWorldPoint3() instead — makes no-swap explicit")]]
  inline cv::Point3_<RealT> toCvPoint3(const Point<RealT, 3> &point)
  {
    return toCvWorldPoint3(point);
  }

  //! Convert OpenCV solvePnP output (rvec, tvec) to an Isometry3 in world coordinates.
  //! solvePnP returns the object-to-camera transform; this converts it to object-to-world
  //! by composing with the inverse of the camera extrinsic (world-to-camera) transform.
  //! @param rvec Rodrigues rotation vector from solvePnP
  //! @param tvec Translation vector from solvePnP
  //! @param cameraR **Pure** extrinsic rotation matrix (world → camera), without any
  //!   coordinate-convention swap. **Do NOT pass PinholeCamera0::R() directly** — that
  //!   includes the (row,col)↔(x,y) swap from fromParameters(). To recover the pure
  //!   extrinsic, use `S * camera.R()` where S = [[0,1,0],[1,0,0],[0,0,1]].
  //! @param cameraT Extrinsic translation (world → camera, in camera coords)
  //! @return Isometry3 taking points from object frame to world frame
  template <typename RealT>
  Isometry3<RealT> isometryFromPnP(const cv::Mat &rvec,
                                    const cv::Mat &tvec,
                                    const Matrix<RealT, 3, 3> &cameraR,
                                    const Vector<RealT, 3> &cameraT)
  {
    // Convert Rodrigues vector to rotation matrix
    cv::Mat rotMat;
    cv::Rodrigues(rvec, rotMat);

    // solvePnP always outputs CV_64F (double) rvec/tvec regardless of input type
    assert(tvec.type() == CV_64F && "isometryFromPnP expects double tvec (as produced by cv::solvePnP)");
    assert(rvec.type() == CV_64F && "isometryFromPnP expects double rvec (as produced by cv::solvePnP)");

    // solvePnP gives object-to-camera transform: p_cam = R_pnp * p_obj + t_pnp
    // Rodrigues/solvePnP output is CV_64F; toMatrix handles the type conversion.
    Matrix<RealT, 3, 3> objToCamR = toMatrix<RealT, 3, 3>(rotMat);
    Vector<RealT, 3> objToCamT;
    for(int i = 0; i < 3; i++) {
      objToCamT[i] = static_cast<RealT>(tvec.at<double>(i));
    }

    // Camera extrinsic: p_cam = cameraR * p_world + cameraT
    // Inverse: p_world = cameraR^T * (p_cam - cameraT)
    // Compose: p_world = cameraR^T * (R_pnp * p_obj + t_pnp - cameraT)
    //                   = (cameraR^T * R_pnp) * p_obj + cameraR^T * (t_pnp - cameraT)
    Matrix<RealT, 3, 3> camRinv = cameraR.transpose();
    Matrix<RealT, 3, 3> finalR = camRinv * objToCamR;
    Vector<RealT, 3> finalT = camRinv * (objToCamT - cameraT);

    // Normalise: the composed rotation matrix may not be perfectly orthogonal,
    // so fromMatrix() can return a slightly non-unit quaternion.
    auto q = Quaternion<RealT>::fromMatrix(finalR);
    q.normalise();
    return Isometry3<RealT>(q, finalT);
  }

  // Provide some common instantiations
#if 0
  extern template cv::Vec<float, 2> toCvVec(const Vector<float, 2> &vec);
  extern template cv::Vec<float, 3> toCvVec(const Vector<float, 3> &vec);
  extern template cv::Vec<double, 2> toCvVec(const Vector<double, 2> &vec);
  extern template cv::Vec<double, 3> toCvVec(const Vector<double, 3> &vec);

  extern template cv::Mat toCvMat(const Matrix<float, 3, 3> &mat);
  extern template cv::Mat toCvMat(const Matrix<double, 3, 3> &mat);
  extern template cv::Mat toCvMat(const Matrix<float, 4, 4> &mat);
  extern template cv::Mat toCvMat(const Matrix<double, 4, 4> &mat);
#endif

}// namespace Ravl2
