// This file is part of RAVL, Recognition And Vision Library
// Copyright (C) 2002, University of Surrey
// This code may be redistributed under the terms of the GNU Lesser
// General Public License (LGPL). See the lgpl.licence file for details or
// see http://www.gnu.org/copyleft/lesser.html
// file-header-ends-here
//! docentry="Ravl.API.3D.Mesh"
//! author="Charles Galambos"

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>
#include <cereal/cereal.hpp>
#include <cereal/types/vector.hpp>
#include "Ravl2/3D/Tri.hh"
#include "Ravl2/Index.hh"
#include "Ravl2/Geometry/Range.hh"
#include "Ravl2/Geometry/Isometry3.hh"

namespace Ravl2
{

  //! A triangle mesh: a list of vertices and a list of triangles, each holding the indices of its three
  //! vertices.
  //!
  //! Both lists can be changed freely (`vertices()`, `faces()`); a face must refer to vertices that exist,
  //! which the constructors, `isValid()` and loading check. Face winding is counter-clockwise seen from
  //! the front (see `Tri`). Normals are not kept up to date automatically: call `updateVertexNormals()`
  //! after moving vertices.

  template<class RealT>
  class TriMesh
  {
  public:
    //! An empty mesh.
    TriMesh() = default;

    //! Construct from vertices and faces.
    //! @throws std::out_of_range if a face refers to a vertex that isn't in the list.
    TriMesh(std::vector<Vertex<RealT>> vertices,std::vector<Tri<RealT>> faces,bool haveTextureCoord = false)
      : mVertices(std::move(vertices)),
        mFaces(std::move(faces)),
        mHaveTexture(haveTextureCoord)
    { requireValid(); }

    //! Construct from vertex positions and a flat list of indices, three to a face; normals are computed.
    //! @throws std::invalid_argument if the index count isn't a multiple of 3; std::out_of_range if an
    //! index is not a vertex.
    TriMesh(const std::vector<Point<RealT,3>> &positions,const std::vector<unsigned> &faceIndices);

    //! Construct from vertex positions and a face's vertex indices each; normals are computed.
    //! @throws std::out_of_range if an index is not a vertex.
    TriMesh(const std::vector<Point<RealT,3>> &positions,const std::vector<Index<3>> &faceIndices);

    //! The vertices.
    [[nodiscard]] std::vector<Vertex<RealT>> &vertices()
    { return mVertices; }

    //! The vertices.
    [[nodiscard]] const std::vector<Vertex<RealT>> &vertices() const
    { return mVertices; }

    //! The triangles.
    [[nodiscard]] std::vector<Tri<RealT>> &faces()
    { return mFaces; }

    //! The triangles.
    [[nodiscard]] const std::vector<Tri<RealT>> &faces() const
    { return mFaces; }

    //! Position of corner n of a face of this mesh.
    [[nodiscard]] const Point<RealT,3> &position(const Tri<RealT> &face,unsigned n) const
    { return mVertices[face.vertexIndex(n)].position(); }

    //! Does every face refer to vertices in the list?
    [[nodiscard]] bool isValid() const;

    //! Reverse the winding of every face (turning the surface inside out), and negate the normals.
    void flipTriangles();

    //! Average vertex position; zero for an empty mesh.
    [[nodiscard]] Point<RealT,3> centroid() const;

    //! Move every vertex by a rigid transform, rotating the normals.
    void transform(const Isometry3<RealT> &rt);

    //! Each face's three vertex indices in turn.
    [[nodiscard]] std::vector<unsigned> faceIndices() const;

    //! The smallest box holding every vertex; none for an empty mesh.
    [[nodiscard]] std::optional<Range<RealT,3>> bounds() const;

    //! The volume enclosed by a closed mesh: positive when its faces point outwards, negative when they point in.
    [[nodiscard]] RealT volume() const;

    //! Recompute each face's unit normal from its vertices (zero for a degenerate face).
    void updateFaceNormals();

    //! Recompute face normals, and each vertex normal as the area weighted mean of its faces' normals.
    //! Degenerate faces (zero area) add nothing; a vertex with no face of non-zero area gets a zero normal.
    void updateVertexNormals();

    //! Replace each position p by (p + offset) * scale. A negative scale turns the mesh inside out, so the
    //! faces are flipped and the normals negated to keep them pointing outwards.
    void offsetScale(const Vector<RealT,3> &offset,RealT scale);

    //! Do the faces have texture coordinates?
    [[nodiscard]] bool haveTextureCoord() const
    { return mHaveTexture; }

    //! Set whether the faces have texture coordinates.
    void setTextureCoord(bool val)
    { mHaveTexture = val; }

    //! A mesh with this mesh's vertices and faces followed by t2's. Texture coordinates, colours and
    //! texture numbers are kept; the result has texture coordinates if either mesh did.
    [[nodiscard]] TriMesh<RealT> operator+(const TriMesh<RealT> &t2) const;

    //! Give each face its own small patch of the unit texture square, two faces to a square cell.
    //! @return false for a mesh with no faces.
    bool generateTextureCoords();

    //! Serialization: the vertices, the faces without their vertex indices, the texture flag, then the
    //! indices as one list, three to a face. This is the layout RAVL2 has always saved.
    template <class Archive>
    void save(Archive &archive) const
    {
      const std::vector<unsigned> indices = faceIndices();
      archive(cereal::make_nvp("vertices", mVertices),
              cereal::make_nvp("faces", mFaces),
              cereal::make_nvp("haveTexture", mHaveTexture),
              cereal::make_nvp("faceIndices", indices));
    }

    //! Serialization.
    //! @throws std::out_of_range if the index list doesn't match the faces, or refers to a vertex that
    //! isn't in the list.
    template <class Archive>
    void load(Archive &archive)
    {
      std::vector<unsigned> indices;
      archive(cereal::make_nvp("vertices", mVertices),
              cereal::make_nvp("faces", mFaces),
              cereal::make_nvp("haveTexture", mHaveTexture),
              cereal::make_nvp("faceIndices", indices));
      if(indices.size() != mFaces.size() * 3) {
        throw std::out_of_range("TriMesh: the face index list doesn't match the faces");
      }
      for(size_t i = 0; i < mFaces.size(); i++) {
        for(unsigned j = 0; j < 3; j++) {
          mFaces[i].setVertexIndex(j, indices[i * 3 + j]);
        }
      }
      requireValid();
    }

  protected:
    //! Throw std::out_of_range unless isValid().
    void requireValid() const
    {
      if(!isValid())
        throw std::out_of_range("TriMesh: face refers to a vertex that doesn't exist");
    }

    //! (v1 - v0) x (v2 - v0): the face's normal scaled by twice its area.
    [[nodiscard]] Vector<RealT,3> areaNormal(const Tri<RealT> &face) const
    {
      const auto &p0 = position(face, 0);
      return Vector<RealT,3>(position(face, 1) - p0).cross(Vector<RealT,3>(position(face, 2) - p0));
    }

    std::vector<Vertex<RealT>> mVertices; //!< The vertices.
    std::vector<Tri<RealT>> mFaces;       //!< The triangles.
    bool mHaveTexture = false;            //!< Do the faces have texture coordinates?
  };

  template<class RealT>
  TriMesh<RealT>::TriMesh(const std::vector<Point<RealT,3>> &positions,const std::vector<unsigned> &faceIndices)
  {
    if(faceIndices.size() % 3 != 0)
      throw std::invalid_argument("TriMesh: the face index count isn't a multiple of 3");
    mVertices.reserve(positions.size());
    for(const auto &p : positions) {
      mVertices.emplace_back(p);
    }
    mFaces.reserve(faceIndices.size() / 3);
    for(size_t i = 0; i < faceIndices.size(); i += 3) {
      mFaces.emplace_back(faceIndices[i], faceIndices[i + 1], faceIndices[i + 2]);
    }
    requireValid();
    updateVertexNormals();
  }

  template<class RealT>
  TriMesh<RealT>::TriMesh(const std::vector<Point<RealT,3>> &positions,const std::vector<Index<3>> &faceIndices)
  {
    mVertices.reserve(positions.size());
    for(const auto &p : positions) {
      mVertices.emplace_back(p);
    }
    mFaces.reserve(faceIndices.size());
    for(const auto &ind : faceIndices) {
      for(unsigned k = 0; k < 3; k++) {
        if(ind[k] < 0 || size_t(ind[k]) >= mVertices.size())
          throw std::out_of_range("TriMesh: face refers to a vertex that doesn't exist");
      }
      mFaces.emplace_back(unsigned(ind[0]), unsigned(ind[1]), unsigned(ind[2]));
    }
    updateVertexNormals();
  }

  template<class RealT>
  bool TriMesh<RealT>::isValid() const
  {
    const size_t n = mVertices.size();
    for(const auto &face : mFaces) {
      for(unsigned k = 0; k < 3; k++) {
        if(face.vertexIndex(k) >= n)
          return false;
      }
    }
    return true;
  }

  template<class RealT>
  void TriMesh<RealT>::flipTriangles()
  {
    for(auto &face : mFaces) {
      face.flip();
    }
    for(auto &v : mVertices) {
      v.normal() = -v.normal();
    }
  }

  template<class RealT>
  Point<RealT,3> TriMesh<RealT>::centroid() const
  {
    Point<RealT,3> ret = Point<RealT,3>::Zero();
    if(mVertices.empty())
      return ret;
    for(const auto &v : mVertices) {
      ret += v.position();
    }
    return ret / RealT(mVertices.size());
  }

  template<class RealT>
  void TriMesh<RealT>::transform(const Isometry3<RealT> &rt)
  {
    for(auto &v : mVertices) {
      v.position() = rt(v.position());
      v.normal() = rt.rotation()(v.normal());
    }
    for(auto &face : mFaces) {
      face.setFaceNormal(rt.rotation()(face.faceNormal()));
    }
  }

  template<class RealT>
  std::vector<unsigned> TriMesh<RealT>::faceIndices() const
  {
    std::vector<unsigned> ret;
    ret.reserve(mFaces.size() * 3);
    for(const auto &face : mFaces) {
      ret.insert(ret.end(), face.vertexIndices().begin(), face.vertexIndices().end());
    }
    return ret;
  }

  template<class RealT>
  std::optional<Range<RealT,3>> TriMesh<RealT>::bounds() const
  {
    if(mVertices.empty())
      return std::nullopt;
    Point<RealT,3> lo = mVertices.front().position();
    Point<RealT,3> hi = lo;
    for(const auto &v : mVertices) {
      lo = lo.cwiseMin(v.position());
      hi = hi.cwiseMax(v.position());
    }
    return Range<RealT,3>(lo, hi);
  }

  template<class RealT>
  RealT TriMesh<RealT>::volume() const
  {
    double sum = 0;
    for(const auto &face : mFaces) {
      const Vector<double,3> a = position(face, 0).template cast<double>();
      const Vector<double,3> b = position(face, 1).template cast<double>();
      const Vector<double,3> c = position(face, 2).template cast<double>();
      sum += a.dot(b.cross(c));
    }
    return RealT(sum / 6.0);
  }

  template<class RealT>
  void TriMesh<RealT>::updateFaceNormals()
  {
    for(auto &face : mFaces) {
      const Vector<RealT,3> n = areaNormal(face);
      const RealT len = RealT(n.norm());
      face.setFaceNormal(len > RealT(0) ? Vector<RealT,3>(n / len) : Vector<RealT,3>::Zero());
    }
  }

  template<class RealT>
  void TriMesh<RealT>::updateVertexNormals()
  {
    for(auto &v : mVertices) {
      v.normal() = Vector<RealT,3>::Zero();
    }
    for(auto &face : mFaces) {
      const Vector<RealT,3> n = areaNormal(face);
      const RealT len = RealT(n.norm());
      if(!(len > RealT(0)) || !std::isfinite(len)) {
        face.setFaceNormal(Vector<RealT,3>::Zero());
        continue;
      }
      face.setFaceNormal(n / len);
      for(unsigned i = 0; i < 3; i++) {
        mVertices[face.vertexIndex(i)].normal() += n;
      }
    }
    for(auto &v : mVertices) {
      v.makeUnitNormal();
    }
  }

  template<class RealT>
  void TriMesh<RealT>::offsetScale(const Vector<RealT,3> &offset,RealT scale)
  {
    for(auto &v : mVertices) {
      v.position() = (v.position() + offset) * scale;
    }
    if(scale < RealT(0)) {
      flipTriangles();
    }
  }

  template<class RealT>
  TriMesh<RealT> TriMesh<RealT>::operator+(const TriMesh<RealT> &t2) const
  {
    std::vector<Vertex<RealT>> verts;
    verts.reserve(mVertices.size() + t2.mVertices.size());
    verts.insert(verts.end(), mVertices.begin(), mVertices.end());
    verts.insert(verts.end(), t2.mVertices.begin(), t2.mVertices.end());

    std::vector<Tri<RealT>> faces;
    faces.reserve(mFaces.size() + t2.mFaces.size());
    faces.insert(faces.end(), mFaces.begin(), mFaces.end());
    // t2's faces index t2's vertices, which follow this mesh's in 'verts'.
    const auto offset = unsigned(mVertices.size());
    for(auto face : t2.mFaces) {
      for(unsigned j = 0; j < 3; j++) {
        face.setVertexIndex(j, face.vertexIndex(j) + offset);
      }
      faces.push_back(face);
    }
    return TriMesh<RealT>(std::move(verts), std::move(faces), mHaveTexture || t2.mHaveTexture);
  }

  template<class RealT>
  bool TriMesh<RealT>::generateTextureCoords()
  {
    if(mFaces.empty())
      return false;

    // Two triangles to a square cell, cells in a square grid.
    const size_t numSquares = (mFaces.size() + 1) / 2;
    const auto dim = size_t(std::ceil(std::sqrt(double(numSquares))));
    const RealT size = RealT(1) / RealT(dim);
    auto at = [size](size_t cell,RealT frac) { return RealT(cell) * size + size * frac; };
    size_t faceNo = 0;
    for(size_t x = 0; x < dim && faceNo < mFaces.size(); ++x) {
      for(size_t y = 0; y < dim && faceNo < mFaces.size(); ++y) {
        // The triangle in the top left corner of the cell.
        Tri<RealT> &faceTL = mFaces[faceNo++];
        faceTL.setTextureId(0);
        faceTL.setTextureCoord(0, toPoint<RealT>(at(x, RealT(0.05)), at(y, RealT(0.90))));
        faceTL.setTextureCoord(1, toPoint<RealT>(at(x, RealT(0.05)), at(y, RealT(0.05))));
        faceTL.setTextureCoord(2, toPoint<RealT>(at(x, RealT(0.90)), at(y, RealT(0.05))));
        if(faceNo < mFaces.size()) {
          // The triangle in the bottom right corner.
          Tri<RealT> &faceBR = mFaces[faceNo++];
          faceBR.setTextureId(0);
          faceBR.setTextureCoord(0, toPoint<RealT>(at(x, RealT(0.95)), at(y, RealT(0.10))));
          faceBR.setTextureCoord(1, toPoint<RealT>(at(x, RealT(0.95)), at(y, RealT(0.95))));
          faceBR.setTextureCoord(2, toPoint<RealT>(at(x, RealT(0.10)), at(y, RealT(0.95))));
        }
      }
    }
    mHaveTexture = true;
    return true;
  }

  //! The largest n connected pieces of a mesh (faces joined through shared vertices), by number of faces. Removes
  //! the small separate surfaces marching cubes makes of noise and of bubbles inside an object. Vertices no kept
  //! face uses are dropped; faces keep their order.
  template<class RealT>
  [[nodiscard]] TriMesh<RealT> largestComponents(const TriMesh<RealT> &mesh, size_t n = 1)
  {
    const auto &verts = mesh.vertices();
    const auto &faces = mesh.faces();
    // Union-find over the vertices.
    std::vector<unsigned> parent(verts.size());
    for(size_t i = 0; i < parent.size(); i++)
      parent[i] = unsigned(i);
    auto find = [&parent](unsigned x) {
      while(parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
      }
      return x;
    };
    for(const auto &face : faces) {
      const unsigned a = find(face.vertexIndex(0));
      parent[find(face.vertexIndex(1))] = a;
      parent[find(face.vertexIndex(2))] = a;
    }
    // Faces per component, then the n biggest (ties to the component met first).
    std::vector<size_t> faceCount(verts.size(), 0);
    std::vector<unsigned> order;
    for(const auto &face : faces) {
      const unsigned root = find(face.vertexIndex(0));
      if(faceCount[root]++ == 0)
        order.push_back(root);
    }
    std::stable_sort(order.begin(), order.end(), [&faceCount](unsigned a, unsigned b) { return faceCount[a] > faceCount[b]; });
    order.resize(std::min(order.size(), n));
    std::vector<uint8_t> keep(verts.size(), 0);
    for(unsigned root : order)
      keep[root] = 1;

    std::vector<unsigned> newIndex(verts.size(), ~0u);
    std::vector<Vertex<RealT>> newVerts;
    std::vector<Tri<RealT>> newFaces;
    for(auto face : faces) {
      if(keep[find(face.vertexIndex(0))] == 0)
        continue;
      for(unsigned j = 0; j < 3; j++) {
        unsigned &at = newIndex[face.vertexIndex(j)];
        if(at == ~0u) {
          at = unsigned(newVerts.size());
          newVerts.push_back(verts[face.vertexIndex(j)]);
        }
        face.setVertexIndex(j, at);
      }
      newFaces.push_back(face);
    }
    return TriMesh<RealT>(std::move(newVerts), std::move(newFaces), mesh.haveTextureCoord());
  }

  extern template class TriMesh<float>;

}
