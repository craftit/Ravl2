//! @file Rasterise.hh
//! @brief Drawing a triangle mesh into a camera's view: per pixel, the nearest face, its depth and where on it.
//!
//! rasterise() draws a TriMesh as a PinholeCamera0 sees it (no lens distortion: draw the undistorted view, then
//! distort it with remap() if needed). For each pixel it gives the nearest face, the camera z of the surface at
//! the pixel's centre, and the pixel centre's barycentric coordinates on that face, from which the caller can
//! interpolate anything held per corner (texture coordinates, normals, colours).
//!
//! Coordinates: pixels are Ravl2 (row, col), sampled at their centres, which are at whole numbers; depth is the
//! camera z of the camera's 3D frame (OpenCV's for cameras made with fromParameters<OpenCV>()), in the mesh's units.
//!
//! Exactness:
//! - Depth and barycentrics are exact for the ray through the pixel centre (worked out from the triangle's plane
//!   per pixel, in double; stored as float), not interpolated across the screen.
//! - Which pixels a triangle covers is decided in fixed point (1/256 pixel), with a fill rule: a pixel centre
//!   exactly on an edge two triangles share is drawn by exactly one of them, so a closed mesh has no gaps and no
//!   pixel drawn twice. The same on every machine. (Depth and barycentrics can differ in their last bit between
//!   builds that fuse multiply-adds differently, as -march=native may.)
//! - Where two faces are at the same depth (as float), the earlier face in the mesh is kept.
//! - Triangles are clipped to the near plane (RasteriseOptions::nearZ), so the camera may be close to or inside
//!   the mesh.
//!
//! The output covers only the pixels the drawn faces project to (MeshRender::region), not the whole image, and its
//! arrays are reused from call to call: once they have grown, drawing allocates nothing. Each vertex is moved into
//! the camera's frame once, however many faces share it. Callers that need only faces and depths (an outline, a
//! mask) can turn off RasteriseOptions::barycentrics.
//! @code
//! MeshRender render;
//! rasterise(render, mesh, camera, camera.range());// camera: PinholeCamera0 (or a view of one), world -> camera
//! for(int r : render.region[0])
//!   for(int c : render.region[1])
//!     if(render.face[r][c] >= 0)
//!       use(render.depth[r][c], render.barycentric[r][c]);
//! @endcode

#pragma once

#include <cstdint>
#include <memory>
#include <vector>
#include "Ravl2/Array.hh"
#include "Ravl2/3D/PinholeCamera0.hh"
#include "Ravl2/3D/TriMesh.hh"

namespace Ravl2
{
  //! Which faces rasterise() draws.
  enum class FaceCulling
  {
    //! Only faces whose front (counter-clockwise winding, as TriMesh's) faces the camera.
    BackFaces,
    //! Both sides of every face (meshes with mixed winding).
    None
  };

  //! Settings of rasterise().
  struct RasteriseOptions {
    FaceCulling culling = FaceCulling::BackFaces;
    //! Nothing nearer the camera than this camera z (in the mesh's units) is drawn: faces crossing it are clipped.
    //! Must be above 0.
    double nearZ = 0.01;
    //! Fill MeshRender::barycentric. Off, it is left empty: callers that need only the face and depth (an
    //! outline, a mask) save writing 12 bytes a pixel.
    bool barycentrics = true;
  };

  //! @brief A mesh drawn into a view: per pixel of 'region', the nearest face and what it shows there.
  //! The arrays are views of buffers this object keeps: the next rasterise() into it overwrites them.
  //! Not thread-safe: draw into one MeshRender per thread.
  class MeshRender
  {
  public:
    //! The pixels drawn: the faces' projection within the image range asked for. Empty when nothing is in view.
    IndexRange<2> region;
    //! The face drawn at each pixel (its index in the mesh), -1 for none.
    Array<int32_t, 2> face;
    //! Camera z of the face at the pixel's centre; 0 for none.
    Array<float, 2> depth;
    //! The pixel centre's barycentric coordinates on its face: the weights of the face's corners 0, 1 and 2,
    //! summing to 1 (perspective correct: the point on the face is their weighted sum). Zero for none. Empty when
    //! RasteriseOptions::barycentrics is off.
    Array<Vector<float, 3>, 2> barycentric;

    //! Set the arrays to cover 'newRegion', as nothing drawn, reusing the buffers where they are large enough;
    //! without barycentrics, that array is left empty.
    void prepare(const IndexRange<2> &newRegion, bool barycentrics = true);

    //! A triangle ready to draw (rasterise()'s working list, kept to reuse its storage).
    struct Prepared;
    //! A mesh vertex in the camera's frame, worked out once for all the faces that use it.
    struct PreparedVertex;

  private:
    std::shared_ptr<int32_t[]> mFaceBuffer;
    std::shared_ptr<float[]> mDepthBuffer;
    std::shared_ptr<Vector<float, 3>[]> mBarycentricBuffer;
    size_t mCapacity = 0;
    size_t mBarycentricCapacity = 0;

  public:
    //! rasterise()'s working storage.
    std::vector<Prepared> mPrepared;
    std::vector<PreparedVertex> mVertices;
  };

  //! A triangle ready to draw: its corners in fixed point (1/256 pixel, Ravl2 row, col) and its plane's linear
  //! forms over the image, from which depth and barycentrics come per pixel.
  struct MeshRender::Prepared {
    std::array<std::array<int64_t, 2>, 3> corner {};//!< (row, col) in 1/256 pixel, oriented counter-clockwise on screen
    std::array<std::array<double, 3>, 3> weight {}; //!< w_i(r, c) = a r + b c + k: corner i's weight times 1/z's scale
    double volume = 0;                              //!< z = volume / (w_0 + w_1 + w_2)
    int32_t face = -1;
  };

  //! A vertex in the camera's internal (row, col, depth) frame; inside every clip plane or not, and if inside, its
  //! pixel in fixed point.
  struct MeshRender::PreparedVertex {
    Vector<double, 3> camera = Vector<double, 3>::Zero();
    std::array<int64_t, 2> fixed {};
    bool inside = false;
  };

  //! @brief Draw a mesh as a camera sees it (see the file's documentation).
  //! @param out The result, its arrays over the pixels drawn; its buffers are reused.
  //! @param mesh The mesh, in world coordinates.
  //! @param camera World to camera; its lens distortion, if any, is not applied (pass the pinhole part).
  //! @param imageRange The pixels that may be drawn, Ravl2 (row, col), usually the camera's frame.
  //! @param options Culling and the near plane.
  template <typename RealT>
  void rasterise(MeshRender &out, const TriMesh<RealT> &mesh, const PinholeCamera0<RealT> &camera, const IndexRange<2> &imageRange,
                 const RasteriseOptions &options = {});

  extern template void rasterise<float>(MeshRender &, const TriMesh<float> &, const PinholeCamera0<float> &, const IndexRange<2> &,
                                        const RasteriseOptions &);
  extern template void rasterise<double>(MeshRender &, const TriMesh<double> &, const PinholeCamera0<double> &, const IndexRange<2> &,
                                         const RasteriseOptions &);

}// namespace Ravl2
