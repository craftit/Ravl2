// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.3D.Mesh"
//! author="Charles Galambos"

#pragma once

#include <cereal/cereal.hpp>
#include "Ravl2/Types.hh"

namespace Ravl2
{

  //! Vertex in a mesh: a position and a normal.
  //! A zero normal means the vertex has none (no faces, or only degenerate ones).

  template<class RealT>
  class Vertex
  {
  public:
    //! Default constructor: at the origin, with no normal.
    Vertex() = default;

    //! Constructor from position and normal
    //! @param  pos - position of vertex.
    //! @param  norm - Direction of surface normal at vertex.
    Vertex(const Point<RealT,3> &pos,const Vector<RealT,3> &norm)
      : mAt(pos),
	mNormal(norm)
    {}

    //! Constructor from position; the normal is zero (none).
    //! @param  pos - position of vertex.
    explicit Vertex(const Point<RealT,3> &pos)
      : mAt(pos)
    {}

    //! Access position of vertex.
    [[nodiscard]] Point<RealT,3> &position()
    { return mAt; }

    //! Access position of vertex.
    [[nodiscard]] const Point<RealT,3> &position() const
    { return mAt; }

    //! Access normal at vertex.
    [[nodiscard]] Vector<RealT,3> &normal()
    { return mNormal; }

    //! Access normal at vertex.
    [[nodiscard]] const Vector<RealT,3> &normal() const
    { return mNormal; }

    //! Scale the normal to unit length; a zero normal stays zero.
    void makeUnitNormal()
    {
      RealT normLen = RealT(mNormal.norm());
      if(normLen > RealT(0.0)) {
        mNormal /= normLen;
      }
    }

    //! Serialization support
    template <class Archive>
    constexpr void serialize(Archive &archive)
    {
      archive(cereal::make_nvp("at", mAt));
      archive(cereal::make_nvp("normal", mNormal));
    }

  private:
    Point<RealT,3> mAt = Point<RealT,3>::Zero();        // Position of vertex.
    Vector<RealT,3> mNormal = Vector<RealT,3>::Zero();  // Normal to vertex.
  };

  extern template class Vertex<float>;

}
