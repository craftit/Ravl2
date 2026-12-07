// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2003, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here

#include "Ravl2/OpenGL/DPinholeCamera03D.hh"

namespace Ravl2
{

  std::array<float, 16> openGLProjection(const PinholeCamera0<float> &camera, const IndexRange<2> &region)
  {
    // Pixel centres are at whole numbers, so the region's pixels cover [min - 0.5, max + 0.5], which is -1 to 1 in
    // OpenGL's normalised device coordinates (y up).
    const Range<float, 2> area = toRange<float>(region);
    const float sx = area.size(1);
    const float sy = area.size(0);
    const Eigen::Matrix3f K = camera.intrinsicMatrix<CameraCoordinateSystemT::OpenCV>();
    const float cx = K(0, 2) - area.min(1);
    const float cy = K(1, 2) - area.min(0);
    return {2.0f * K(0, 0) / sx, 0.0f, 0.0f, 0.0f,
            0.0f, -2.0f * K(1, 1) / sy, 0.0f, 0.0f,
            2.0f * cx / sx - 1.0f, 1.0f - 2.0f * cy / sy, 1.01f, 1.0f,
            0.0f, 0.0f, -1.0f, 0.0f};
  }

  bool DPinholeCamera03DBodyC::GUIRender([[maybe_unused]] Canvas3D &c3d) const
  {
    // The intrinsics and the world-to-camera extrinsic are used in the OpenCV frame (x = col, y = row): the
    // camera's internal values are (row, col)-ordered (see PinholeCamera0).
    const Eigen::Matrix<float, 3, 4> Rt = camera.extrinsicMatrix<CameraCoordinateSystemT::OpenCV>();
    const std::array<float, 16> matrixProject = openGLProjection(camera, canvas_region);

    // create homogeneous transform matrix
    float matrixModelView[16] =
    {
      Rt(0,0),  Rt(1,0),  Rt(2,0), 0.0,
      Rt(0,1),  Rt(1,1),  Rt(2,1), 0.0,
      Rt(0,2),  Rt(1,2),  Rt(2,2), 0.0,
      Rt(0,3),  Rt(1,3),  Rt(2,3), 1.0
    };

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(matrixProject.data());

    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(matrixModelView);

    return true;
  }

}
