//! @file Rasterise.cc
//! @brief Drawing a triangle mesh into a camera's view.

#include "Ravl2/3D/Rasterise.hh"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include "Ravl2/Array1.hh"

namespace Ravl2
{
  namespace
  {
    //! Fixed point: 1/256 pixel.
    constexpr int kSubBits = 8;
    constexpr int64_t kSub = int64_t(1) << kSubBits;
    //! Triangles are clipped this far (pixels) outside the image range asked for, which keeps fixed point in range.
    constexpr double kGuard = 4096;

    using V3 = Eigen::Vector3d;

    //! A plane of camera space: points with n.V + offset >= 0 are kept.
    struct ClipPlane {
      V3 n;
      double offset = 0;
      [[nodiscard]] double at(const V3 &v) const
      {
        return n.dot(v) + offset;
      }
    };

    //! Lexicographic order, so that an edge is cut at the same point whichever triangle it is cut for.
    bool before(const V3 &a, const V3 &b)
    {
      if(a[0] != b[0])
        return a[0] < b[0];
      if(a[1] != b[1])
        return a[1] < b[1];
      return a[2] < b[2];
    }

    //! Where the segment a b crosses the plane (fa, fb: the plane's values at a and b, of opposite signs).
    V3 cut(const V3 &a, const V3 &b, double fa, double fb)
    {
      if(before(b, a))
        return cut(b, a, fb, fa);
      return a + (b - a) * (fa / (fa - fb));
    }

    //! A convex polygon of camera space points, at most 3 corners and one more per plane.
    struct Polygon {
      std::array<V3, 9> corner;
      int count = 0;
    };

    //! Keep the part of the polygon on the plane's side (Sutherland-Hodgman).
    void clip(Polygon &out, const Polygon &in, const ClipPlane &plane)
    {
      out.count = 0;
      for(int i = 0; i < in.count; i++) {
        const V3 &a = in.corner[size_t(i)];
        const V3 &b = in.corner[size_t((i + 1) % in.count)];
        const double fa = plane.at(a);
        const double fb = plane.at(b);
        if(fa >= 0)
          out.corner[size_t(out.count++)] = a;
        if((fa >= 0) != (fb >= 0))
          out.corner[size_t(out.count++)] = cut(a, b, fa, fb);
      }
    }

    //! A fixed point pixel position, Ravl2 (row, col).
    using Fixed = std::array<int64_t, 2>;

    int64_t cross(const Fixed &a, const Fixed &b, const Fixed &c)
    {
      return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
    }

    //! The smallest whole pixel at or above a fixed point value, and the largest at or below.
    int64_t ceilPixel(int64_t v)
    {
      return -((-v) >> kSubBits);
    }
    int64_t floorPixel(int64_t v)
    {
      return v >> kSubBits;
    }
  }// namespace

  void MeshRender::prepare(const IndexRange<2> &newRegion, bool barycentrics)
  {
    region = newRegion;
    if(newRegion.empty()) {
      face = Array<int32_t, 2>();
      depth = Array<float, 2>();
      barycentric = Array<Vector<float, 3>, 2>();
      return;
    }
    const auto elements = newRegion.elements();
    if(elements > mCapacity) {
      mFaceBuffer = detail::makeArrayBuffer<int32_t>(elements);
      mDepthBuffer = detail::makeArrayBuffer<float>(elements);
      mCapacity = elements;
    }
    if(barycentrics && elements > mBarycentricCapacity) {
      mBarycentricBuffer = detail::makeArrayBuffer<Vector<float, 3>>(elements);
      mBarycentricCapacity = elements;
    }
    const std::array<std::ptrdiff_t, 2> strides {std::ptrdiff_t(newRegion.size(1)), 1};
    const std::ptrdiff_t origin = -(std::ptrdiff_t(newRegion.min(0)) * strides[0] + std::ptrdiff_t(newRegion.min(1)));
    face = Array<int32_t, 2>(mFaceBuffer.get() + origin, newRegion, strides, mFaceBuffer);
    depth = Array<float, 2>(mDepthBuffer.get() + origin, newRegion, strides, mDepthBuffer);
    std::fill(mFaceBuffer.get(), mFaceBuffer.get() + elements, -1);
    std::fill(mDepthBuffer.get(), mDepthBuffer.get() + elements, 0.0f);
    if(barycentrics) {
      barycentric = Array<Vector<float, 3>, 2>(mBarycentricBuffer.get() + origin, newRegion, strides, mBarycentricBuffer);
      std::fill(mBarycentricBuffer.get(), mBarycentricBuffer.get() + elements, Vector<float, 3>::Zero());
    } else {
      barycentric = Array<Vector<float, 3>, 2>();
    }
  }

  template <typename RealT>
  void rasterise(MeshRender &out, const TriMesh<RealT> &mesh, const PinholeCamera0<RealT> &camera, const IndexRange<2> &imageRange,
                 const RasteriseOptions &options)
  {
    auto &prepared = out.mPrepared;
    prepared.clear();
    if(imageRange.empty() || mesh.faces().empty()) {
      out.prepare(IndexRange<2>());
      return;
    }
    if(imageRange.size(0) > (1 << 20) || imageRange.size(1) > (1 << 20))
      throw std::out_of_range("rasterise: image range over 2^20 pixels across");
    if(!(options.nearZ > 0))
      throw std::invalid_argument("rasterise: nearZ must be above 0");

    // The camera, in its internal (row, col, depth) frame: row = cx + fx X / Z, col = cy + fy Y / Z.
    const Eigen::Matrix3d R = camera.R().template cast<double>();
    const V3 t = camera.t().template cast<double>();
    const double cx = double(camera.cx()), cy = double(camera.cy()), fx = double(camera.fx()), fy = double(camera.fy());
    // The internal frame is a reflection of the world's for most cameras (row and col swap x and y).
    const double handedness = R.determinant() < 0 ? -1.0 : 1.0;

    // Near plane, then the image range with a guard band: row >= lo <=> fx X + (cx - lo) Z >= 0 (as Z > 0), etc.
    const double rowLo = imageRange.min(0) - kGuard, rowHi = imageRange.max(0) + kGuard;
    const double colLo = imageRange.min(1) - kGuard, colHi = imageRange.max(1) + kGuard;
    const std::array<ClipPlane, 5> planes {ClipPlane {V3(0, 0, 1), -options.nearZ}, ClipPlane {V3(fx, 0, cx - rowLo), 0},
                                           ClipPlane {V3(-fx, 0, rowHi - cx), 0}, ClipPlane {V3(0, fy, cy - colLo), 0},
                                           ClipPlane {V3(0, -fy, colHi - cy), 0}};
    const auto toFixed = [&](const V3 &v) -> Fixed {
      return {std::llround((cx + fx * v[0] / v[2]) * double(kSub)), std::llround((cy + fy * v[1] / v[2]) * double(kSub))};
    };

    // Each vertex once (a vertex is in about six faces): its camera space position, whether it is inside every
    // plane, and if so its pixel.
    auto &vertices = out.mVertices;
    vertices.resize(mesh.vertices().size());
    for(size_t v = 0; v < vertices.size(); v++) {
      MeshRender::PreparedVertex &pv = vertices[v];
      pv.camera = R * mesh.vertices()[v].position().template cast<double>() + t;
      pv.inside = true;
      for(const ClipPlane &plane : planes)
        pv.inside = pv.inside && plane.at(pv.camera) >= 0;
      if(pv.inside)
        pv.fixed = toFixed(pv.camera);
    }

    int64_t rowMin = std::numeric_limits<int64_t>::max(), rowMax = std::numeric_limits<int64_t>::min();
    int64_t colMin = rowMin, colMax = rowMax;
    const auto &faces = mesh.faces();
    for(size_t f = 0; f < faces.size(); f++) {
      const Tri<RealT> &tri = faces[f];
      const std::array<const MeshRender::PreparedVertex *, 3> v {&vertices[size_t(tri.vertexIndex(0))], &vertices[size_t(tri.vertexIndex(1))],
                                                                 &vertices[size_t(tri.vertexIndex(2))]};
      // The camera's centre is the origin here, so the face's front is towards it when the volume of the corners
      // (c0 . c1 x c2) is negative, in a frame that isn't a reflection of the world's.
      const double volume = v[0]->camera.dot(v[1]->camera.cross(v[2]->camera));
      const double facing = -volume * handedness;
      if(facing == 0 || (options.culling == FaceCulling::BackFaces && facing < 0))
        continue;

      // The plane's forms: w_i = e_i . d for the ray d = ((r - cx) / fx, (c - cy) / fy, 1) gives the corners'
      // weights w_i / sum and the depth z = volume / sum.
      MeshRender::Prepared base;
      base.face = int32_t(f);
      for(size_t k = 0; k < 3; k++) {
        const V3 e = v[(k + 1) % 3]->camera.cross(v[(k + 2) % 3]->camera);
        base.weight[k] = {e[0] / fx, e[1] / fy, e[2] - e[0] * cx / fx - e[1] * cy / fy};
      }
      base.volume = volume;

      std::array<Fixed, 9> fixed;
      int corners = 3;
      if(v[0]->inside && v[1]->inside && v[2]->inside) {
        for(size_t k = 0; k < 3; k++)
          fixed[k] = v[k]->fixed;
      } else {
        Polygon polygon;
        polygon.count = 3;
        for(size_t k = 0; k < 3; k++)
          polygon.corner[k] = v[k]->camera;
        Polygon other;
        for(const ClipPlane &plane : planes) {
          clip(other, polygon, plane);
          polygon = other;
          if(polygon.count < 3)
            break;
        }
        if(polygon.count < 3)
          continue;
        corners = polygon.count;
        for(int k = 0; k < corners; k++)
          fixed[size_t(k)] = toFixed(polygon.corner[size_t(k)]);
      }
      // A fan of triangles, each turned counter-clockwise on screen (its weights stay its face's).
      for(int k = 1; k + 1 < corners; k++) {
        MeshRender::Prepared piece = base;
        piece.corner = {fixed[0], fixed[size_t(k)], fixed[size_t(k + 1)]};
        const int64_t area = cross(piece.corner[0], piece.corner[1], piece.corner[2]);
        if(area == 0)
          continue;
        if(area < 0)
          std::swap(piece.corner[1], piece.corner[2]);
        for(const Fixed &p : piece.corner) {
          rowMin = std::min(rowMin, p[0]);
          rowMax = std::max(rowMax, p[0]);
          colMin = std::min(colMin, p[1]);
          colMax = std::max(colMax, p[1]);
        }
        prepared.push_back(piece);
      }
    }

    if(prepared.empty()) {
      out.prepare(IndexRange<2>());
      return;
    }
    // The pixel centres within the pieces' box and the image range.
    const int64_t r0 = std::max<int64_t>(ceilPixel(rowMin), imageRange.min(0)), r1 = std::min<int64_t>(floorPixel(rowMax), imageRange.max(0));
    const int64_t c0 = std::max<int64_t>(ceilPixel(colMin), imageRange.min(1)), c1 = std::min<int64_t>(floorPixel(colMax), imageRange.max(1));
    if(r0 > r1 || c0 > c1) {
      out.prepare(IndexRange<2>());
      return;
    }
    out.prepare(IndexRange<2>({{int(r0), int(r1)}, {int(c0), int(c1)}}), options.barycentrics);
    const bool barycentrics = options.barycentrics;
    const IndexRange<2> &region = out.region;

    for(const MeshRender::Prepared &piece : prepared) {
      const auto &p = piece.corner;
      const int top = int(std::max(int64_t(region.min(0)), ceilPixel(std::min({p[0][0], p[1][0], p[2][0]}))));
      const int bottom = int(std::min(int64_t(region.max(0)), floorPixel(std::max({p[0][0], p[1][0], p[2][0]}))));
      const int left = int(std::max(int64_t(region.min(1)), ceilPixel(std::min({p[0][1], p[1][1], p[2][1]}))));
      const int right = int(std::min(int64_t(region.max(1)), floorPixel(std::max({p[0][1], p[1][1], p[2][1]}))));
      if(top > bottom || left > right)
        continue;
      // Edge k runs from corner k to corner k + 1; inside is E >= 0. A centre exactly on an edge is drawn when the
      // edge runs down the rows, or along a row to the right: of two triangles sharing an edge, exactly one.
      std::array<int64_t, 3> rowStart {}, stepCol {}, stepRow {};
      const Fixed first {int64_t(top) * kSub, int64_t(left) * kSub};
      for(size_t k = 0; k < 3; k++) {
        const Fixed &a = p[k];
        const Fixed &b = p[(k + 1) % 3];
        const int64_t dr = b[0] - a[0], dc = b[1] - a[1];
        const bool owned = dr > 0 || (dr == 0 && dc > 0);
        rowStart[k] = cross(a, b, first) - (owned ? 0 : 1);
        stepCol[k] = dr * kSub;
        stepRow[k] = -dc * kSub;
      }
      const auto &w = piece.weight;
      for(int r = top; r <= bottom; r++) {
        std::array<int64_t, 3> e = rowStart;
        // Pixels from 'left', by address (rows contiguous).
        int32_t *faceRow = &out.face[r][left];
        float *depthRow = &out.depth[r][left];
        Vector<float, 3> *baryRow = barycentrics ? &out.barycentric[r][left] : nullptr;
        for(int c = left; c <= right; c++) {
          const auto i = size_t(c - left);
          if((e[0] | e[1] | e[2]) >= 0) {
            const double w0 = w[0][0] * r + w[0][1] * c + w[0][2];
            const double w1 = w[1][0] * r + w[1][1] * c + w[1][2];
            const double w2 = w[2][0] * r + w[2][1] * c + w[2][2];
            const double scale = 1.0 / (w0 + w1 + w2);
            const auto z = float(piece.volume * scale);
            if(faceRow[i] < 0 || z < depthRow[i]) {
              faceRow[i] = piece.face;
              depthRow[i] = z;
              if(baryRow != nullptr)
                baryRow[i] = Vector<float, 3>(float(w0 * scale), float(w1 * scale), float(w2 * scale));
            }
          }
          for(size_t k = 0; k < 3; k++)
            e[k] += stepCol[k];
        }
        for(size_t k = 0; k < 3; k++)
          rowStart[k] += stepRow[k];
      }
    }
  }

  template void rasterise<float>(MeshRender &, const TriMesh<float> &, const PinholeCamera0<float> &, const IndexRange<2> &,
                                 const RasteriseOptions &);
  template void rasterise<double>(MeshRender &, const TriMesh<double> &, const PinholeCamera0<double> &, const IndexRange<2> &,
                                  const RasteriseOptions &);

}// namespace Ravl2
