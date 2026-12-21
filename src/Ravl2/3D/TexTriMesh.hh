// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.3D.Mesh"
//! author="Jonathan Starck"

#pragma once

#include <string>
#include <type_traits>
#include <vector>
#include <cereal/types/base_class.hpp>
#include <cereal/types/string.hpp>
#include "Ravl2/3D/TriMesh.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace Ravl2 {

  //! A triangle mesh with texture images.
  //! A face's texture number picks the image, and its texture coordinates (row, col) in [0, 1] place it.
  //! Each texture may have a file name, which mesh files refer to.
  //!
  //! Copies are deep: a copied mesh has its own copies of the texture images, as of the vertices.

  template<class RealT,class PixelT = PixelRGB8>
  class TexTriMesh
    : public TriMesh<RealT>
  {
  public:
    //! An empty mesh.
    TexTriMesh() = default;

    //! A textured mesh from a mesh and its textures.
    explicit TexTriMesh(TriMesh<RealT> mesh,
                        std::vector<Array<PixelT,2>> textures = {},
                        std::vector<std::string> texFilenames = {})
      : TriMesh<RealT>(std::move(mesh)),
        mTextures(std::move(textures)),
        mFilenames(std::move(texFilenames))
    {}

    //! A textured mesh from vertices, faces with texture coordinates, and the textures.
    //! @throws std::out_of_range if a face refers to a vertex that isn't in the list.
    TexTriMesh(std::vector<Vertex<RealT>> vertices,
               std::vector<Tri<RealT>> faces,
               std::vector<Array<PixelT,2>> textures,
               std::vector<std::string> texFilenames = {})
      : TriMesh<RealT>(std::move(vertices),std::move(faces),true),
        mTextures(std::move(textures)),
        mFilenames(std::move(texFilenames))
    {}

    //! Deep copy.
    TexTriMesh(const TexTriMesh &oth)
      : TriMesh<RealT>(oth),
        mTextures(cloneTextures(oth.mTextures)),
        mFilenames(oth.mFilenames)
    {}

    //! Deep copy.
    TexTriMesh &operator=(const TexTriMesh &oth)
    {
      if(this != &oth) {
        TriMesh<RealT>::operator=(oth);
        mTextures = cloneTextures(oth.mTextures);
        mFilenames = oth.mFilenames;
      }
      return *this;
    }

    TexTriMesh(TexTriMesh &&) noexcept = default;
    TexTriMesh &operator=(TexTriMesh &&) noexcept = default;
    ~TexTriMesh() = default;

    //! The texture images.
    [[nodiscard]] std::vector<Array<PixelT,2>> &textures()
    { return mTextures; }

    //! The texture images.
    [[nodiscard]] const std::vector<Array<PixelT,2>> &textures() const
    { return mTextures; }

    //! The number of textures.
    [[nodiscard]] size_t numTextures() const
    { return mTextures.size(); }

    //! The textures' file names, by texture number (may be fewer than the textures).
    [[nodiscard]] std::vector<std::string> &texFilenames()
    { return mFilenames; }

    //! The textures' file names, by texture number (may be fewer than the textures).
    [[nodiscard]] const std::vector<std::string> &texFilenames() const
    { return mFilenames; }

    //! Give every face its own patch of one new texture (see TriMesh::generateTextureCoords()), replacing
    //! any textures: a size x size image (light grey for PixelRGB8, else PixelT {}), named "texture.png".
    //! @return false for a mesh with no faces.
    bool generateTextureMap(int size = 1024);

    //! Serialization: the mesh, then the textures and their file names.
    //! (save and load, not serialize, so they hide TriMesh's rather than conflict with them.)
    template <class Archive>
    void save(Archive &archive) const
    {
      archive(cereal::base_class<TriMesh<RealT>>(this),
              cereal::make_nvp("textures", mTextures),
              cereal::make_nvp("filenames", mFilenames));
    }

    //! Serialization.
    template <class Archive>
    void load(Archive &archive)
    {
      archive(cereal::base_class<TriMesh<RealT>>(this),
              cereal::make_nvp("textures", mTextures),
              cereal::make_nvp("filenames", mFilenames));
    }

  private:
    static std::vector<Array<PixelT,2>> cloneTextures(const std::vector<Array<PixelT,2>> &from)
    {
      std::vector<Array<PixelT,2>> ret;
      ret.reserve(from.size());
      for(const auto &tex : from) {
        ret.push_back(clone(tex));
      }
      return ret;
    }

    std::vector<Array<PixelT,2>> mTextures;
    std::vector<std::string> mFilenames;
  };

  template<class RealT,class PixelT>
  bool TexTriMesh<RealT,PixelT>::generateTextureMap(int size)
  {
    if(!this->generateTextureCoords())
      return false;
    Array<PixelT,2> image({size, size});
    if constexpr(std::is_same_v<PixelT, PixelRGB8>) {
      fill(image, Tri<RealT>().colour());
    } else {
      fill(image, PixelT {});
    }
    mTextures = {image};
    mFilenames = {"texture.png"};
    return true;
  }

  extern template class TexTriMesh<float,PixelRGB8>;

}
