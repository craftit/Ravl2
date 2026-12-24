// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2001-12, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.3D.Camera Modelling"

#pragma once

#include <tuple>
#include <vector>
#include "Ravl2/3D/PinholeCamera.hh"
#include "Ravl2/3D/Triangulate.hh"

namespace Ravl2
{

  //: Container for an array of pinhole cameras
  // This wrapper provides IO to construct the appropriate camera models and return access via PinholeCameraT

  template <typename PinholeCameraT, typename RealT>
  class PinholeCameraArray
  {
  public:
    PinholeCameraArray()
    = default;
    // default constructor

    PinholeCameraArray(unsigned size, unsigned distortion);
    // Constructor

  public:
    //: Access the array of cameras
    std::vector<PinholeCameraT> &Array()
    {
      return m_cameras;
    }

    //: Access the array of cameras
    const std::vector<PinholeCameraT> &Array() const
    {
      return m_cameras;
    }

    //: Return the number of cameras in the array
    [[nodiscard]] size_t size() const
    {
      return m_cameras.size();
    }

    // Read-only access to the 'i'-th element of the array.
    const PinholeCameraT &operator[](int i) const
    {
      return m_cameras[i];
    }

    // Read-write access  to the 'i'-th element of the array.
    inline PinholeCameraT &operator[](int i)
    {
      return m_cameras[i];
    }

    //: Return the distortion model used
    // i.e 0 = PinholeCamera0C, 1 = PinholeCamera1C etc.
    // If you need to access the camera parameters you can construct a handle from the base handle as follows
    // PinholeCamera1C c(dynamic_cast<PinholeCameraBody1C&>(camera.Body()));
    [[nodiscard]] unsigned DistortionModel() const
    {
      return m_distortion;
    }

    //! Triangulate a 3-D point from its image in two or more cameras (triangulate() in Triangulate.hh).
    //! @param pt3D Set to the point.
    //! @param points (camera index, image point) pairs.
    //! @return false for fewer than 2 points, a bad camera index, or rays all parallel. A point found behind a
    //!         camera is still returned; use triangulate() to learn that, and how well the point is fixed.
    bool Triangulate(Vector<RealT, 3> &pt3D, const std::vector<std::tuple<unsigned, Vector<RealT, 2>>> &points) const
    {
      std::vector<PinholeCameraT> cameras;
      std::vector<Point<RealT, 2>> pixels;
      for(const auto &point : points) {
        if(std::get<0>(point) >= m_cameras.size())
          return false;
        cameras.push_back(m_cameras[std::get<0>(point)]);
        pixels.push_back(std::get<1>(point));
      }
      const auto found = triangulate<PinholeCameraT, RealT, RealT>(std::span<const PinholeCameraT>(cameras), std::span<const Point<RealT, 2>>(pixels));
      if(!found)
        return false;
      pt3D = found->point.template cast<RealT>();
      return true;
    }

    //: Triangulate points in a set of camera images
    // Returns false if <2 points or singular

  protected:
    unsigned m_distortion = 0;
    std::vector<PinholeCameraT> m_cameras;// The reference counted container
  };

};// namespace Ravl2
