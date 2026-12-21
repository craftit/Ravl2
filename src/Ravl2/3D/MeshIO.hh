//! Reading and writing triangle meshes: Wavefront OBJ (with MTL materials) and PLY (ASCII and binary).
//!
//! The formats are registered with RavlIO, so `ioLoad(mesh, "model.ply")` and `ioSave("model.obj", mesh)` work for
//! `TriMesh<float>` and `TexTriMesh<float>`. Static builds must call `initMeshIO()` once (as `initIO()`).
//! Loading a `TexTriMesh` loads its texture images too (through RavlIO, so their formats must be linked);
//! loading a `TriMesh` doesn't.
//!
//! Conventions, both formats:
//! - Texture coordinates in files are (u, v) with v up from the bottom of the image; a `Tri` holds
//!   (row, col) = (1 - v, u).
//! - Faces with more than three corners are split into a fan of triangles from the first corner.
//! - If the file has vertex normals they are kept; otherwise they are computed (`updateVertexNormals()`).
//!   Face normals are always computed.
//! - Texture file names are relative to the mesh file, and kept so in `texFilenames()`.
//! - Face colours are read (OBJ's material `Kd`) but not written; vertex colours are skipped.
//!
//! OBJ: `v`, `vt`, `vn`, `f` (any of `a`, `a/b`, `a//c`, `a/b/c`, negative indices counting back), `mtllib`,
//! `usemtl`; other statements (groups, smoothing, lines, points) are ignored. A position used with two different
//! normals becomes two vertices; otherwise vertex i is the file's i-th position. A material's `map_Kd` is its
//! texture and its `Kd` the face colour. Written: `v` and `vn` per vertex, distinct `vt`, and for a `TexTriMesh`
//! an MTL file (same name, `.mtl`) with a material per texture, and the texture images.
//!
//! PLY: `format ascii`, `binary_little_endian` and `binary_big_endian` 1.0, any property types. Read from
//! `vertex`: x, y, z, nx, ny, nz, and texture coordinates as texture_u/texture_v, u/v or s/t; from `face`:
//! vertex_indices (or vertex_index), texcoord (MeshLab's per corner list) and texnumber; `comment TextureFile`
//! names the textures (MeshLab and BOP). Other elements and properties, such as vertex colours, are skipped.
//! Written: binary little endian (or ASCII with the format hint `"plyFormat": "ascii"`), float positions and
//! normals, faces as `list uchar int vertex_indices`, texture coordinates per corner as `texcoord`.

#pragma once

#include <filesystem>
#include <string>
#include "Ravl2/3D/TexTriMesh.hh"

namespace Ravl2
{
  //! Read an OBJ file.
  //! @param loadTextures Load the texture images named by its materials (else only their names).
  //! @throws std::runtime_error if the file can't be read or is malformed.
  [[nodiscard]] TexTriMesh<float> readObj(const std::filesystem::path &filename, bool loadTextures = true);

  //! Write a mesh as OBJ, without materials.
  //! @throws std::runtime_error if the file can't be written.
  void writeObj(const std::filesystem::path &filename, const TriMesh<float> &mesh);

  //! Write a textured mesh as OBJ, with an MTL file beside it and the texture images (named by
  //! `texFilenames()`, or `<name>_<n>.png` where it has none).
  //! @throws std::runtime_error if a file can't be written.
  void writeObj(const std::filesystem::path &filename, const TexTriMesh<float> &mesh);

  //! Read a PLY file.
  //! @param loadTextures Load the texture images named by its `TextureFile` comments (else only their names).
  //! @throws std::runtime_error if the file can't be read or is malformed.
  [[nodiscard]] TexTriMesh<float> readPly(const std::filesystem::path &filename, bool loadTextures = true);

  //! Write a mesh as PLY: binary little endian, or ASCII.
  //! @throws std::runtime_error if the file can't be written.
  void writePly(const std::filesystem::path &filename, const TriMesh<float> &mesh, bool ascii = false);

  //! Write a textured mesh as PLY, with `comment TextureFile` lines and the texture images beside it.
  //! @throws std::runtime_error if a file can't be written.
  void writePly(const std::filesystem::path &filename, const TexTriMesh<float> &mesh, bool ascii = false);

  //! Register the OBJ and PLY formats with RavlIO. Static builds call this once; it's harmless to repeat.
  void initMeshIO();
}
