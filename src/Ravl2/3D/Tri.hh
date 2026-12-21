// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.3D.Mesh"
//! author="Charles Galambos"

#pragma once

#include <array>
#include <cstdint>
#include <cereal/cereal.hpp>
#include <cereal/types/array.hpp>
#include "Ravl2/3D/Vertex.hh"
#include "Ravl2/Assert.hh"
#include "Ravl2/Types.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace Ravl2
{
  //! A triangle in a TriMesh: the indices of its three vertices in the mesh's vertex list, a texture
  //! coordinate for each corner, its face normal, a colour and a texture number.
  //!
  //! The vertices are in counter-clockwise order seen from the front: the face normal is
  //! (v1 - v0) x (v2 - v0), normalised. Texture coordinates are (row, col) in [0, 1] with row 0 at the
  //! top of the texture image, the same order as image indices. Everything starts at zero, except the
  //! colour, which is light grey (196, 196, 196).

  template <typename RealT,typename PixelT = PixelRGB8>
  class Tri
  {
  public:
    //! Default constructor: all three corners on vertex 0.
    Tri() = default;

    //! Construct from vertex indices.
    Tri(unsigned v0,unsigned v1,unsigned v2)
      : mVertices {v0, v1, v2}
    {}

    //! Construct from vertex indices and texture coordinates.
    Tri(unsigned v0,unsigned v1,unsigned v2,
        const Point<RealT,2> &tex0,const Point<RealT,2> &tex1, const Point<RealT,2> &tex2,
        uint8_t textureId = 0)
      : mVertices {v0, v1, v2},
        mTexture {tex0, tex1, tex2},
        mTextureId(textureId)
    {}

    //! Construct from vertex indices, texture coordinates and texture number.
    Tri(const std::array<unsigned,3> &v,
        const std::array<Point<RealT,2>,3> &t,
        uint8_t textureId = 0)
      : mVertices(v),
        mTexture(t),
        mTextureId(textureId)
    {}

    //! Reverse the order of the vertices (and their texture coordinates), and negate the face normal.
    void flip()
    {
      std::swap(mVertices[0],mVertices[2]);
      std::swap(mTexture[0],mTexture[2]);
      mNormal = -mNormal;
    }

    //! Index of corner n's vertex in the mesh; n is 0 to 2.
    [[nodiscard]] unsigned vertexIndex(unsigned n) const
    {
      RavlAssert(n < 3);
      return mVertices[n];
    }

    //! Set the index of corner n's vertex in the mesh.
    void setVertexIndex(unsigned n,unsigned index)
    {
      RavlAssert(n < 3);
      mVertices[n] = index;
    }

    //! The three vertex indices.
    [[nodiscard]] const std::array<unsigned,3> &vertexIndices() const
    { return mVertices; }

    //! Unit normal of the triangle's plane (zero for a degenerate triangle).
    [[nodiscard]] const Vector<RealT,3> &faceNormal() const
    { return mNormal; }

    //! Set the face normal.
    void setFaceNormal(const Vector<RealT,3> &val)
    { mNormal = val; }

    //! The texture number.
    [[nodiscard]] uint8_t textureId() const
    { return mTextureId; }

    //! Set the texture number.
    void setTextureId(uint8_t id)
    { mTextureId = id; }

    //! Texture coordinate (row, col) of corner n.
    [[nodiscard]] const Point<RealT,2> &textureCoord(unsigned n) const
    {
      RavlAssert(n < 3);
      return mTexture[n];
    }

    //! Set the texture coordinate (row, col) of corner n.
    void setTextureCoord(unsigned n,const Point<RealT,2> &tc)
    {
      RavlAssert(n < 3);
      mTexture[n] = tc;
    }

    //! The texture coordinates of the three corners.
    [[nodiscard]] const std::array<Point<RealT,2>,3> &textureCoords() const
    { return mTexture; }

    //! Colour of face.
    [[nodiscard]] const PixelT &colour() const
    { return mColour; }

    //! Set colour of face.
    void setColour(const PixelT &col)
    { mColour = col; }

    //! Serialization of everything but the vertex indices, which the mesh saves (see TriMesh::save()).
    template <class Archive>
    void serialize(Archive &archive)
    {
      archive(cereal::make_nvp("texture", mTexture),
              cereal::make_nvp("normal", mNormal),
              cereal::make_nvp("colour", mColour),
              cereal::make_nvp("textureID", mTextureId));
    }

  private:
    std::array<unsigned,3> mVertices {0, 0, 0};
    std::array<Point<RealT,2>,3> mTexture {Point<RealT,2>::Zero(), Point<RealT,2>::Zero(), Point<RealT,2>::Zero()};
    Vector<RealT,3> mNormal = Vector<RealT,3>::Zero();
    PixelT mColour { 196, 196, 196 };
    uint8_t mTextureId = 0;
  };

  extern template class Tri<float>;

}
