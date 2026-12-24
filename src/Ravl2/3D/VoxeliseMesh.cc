#include <algorithm>
#include <array>
#include <cmath>
#include <vector>
#include "Ravl2/3D/VoxeliseMesh.hh"

namespace Ravl2
{
  namespace
  {
    using Vec2 = Vector<double, 2>;

    //! Which side of the edge p-q the point x is: positive on the left going from p to q, negative on the right.
    //! It is worked from the edge's lower end (in x, then y) whichever way it is given, so two faces that share an
    //! edge get the same value negated. A point exactly on the line is moved by (e, e^2), e infinitesimal: so it
    //! is never zero, unless p == q.
    double side(const Vec2 &p, const Vec2 &q, const Vec2 &x)
    {
      const bool flip = q[0] < p[0] || (q[0] == p[0] && q[1] < p[1]);
      const Vec2 &a = flip ? q : p;
      const Vec2 &b = flip ? p : q;
      double e = (b[0] - a[0]) * (x[1] - a[1]) - (b[1] - a[1]) * (x[0] - a[0]);
      if(e == 0) {
        // The change from moving x by (e, e^2): (b0 - a0) e^2 - (b1 - a1) e. Its leading term gives the sign.
        e = (b[1] != a[1]) ? -(b[1] - a[1]) : (b[0] - a[0]);
      }
      return flip ? -e : e;
    }

    //! Where each line along 'axis' through the voxel centres crosses the mesh, in grid coordinates along it.
    //! Lines are indexed by the voxel's index on the other two axes, (axis + 1) % 3 then (axis + 2) % 3.
    Array<std::vector<double>, 2> crossings(const std::vector<Vector<double, 3>> &grid, const TriMesh<float> &mesh, const IndexRange<3> &range, unsigned axis)
    {
      const unsigned u = (axis + 1) % 3;
      const unsigned v = (axis + 2) % 3;
      Array<std::vector<double>, 2> lines(IndexRange<2>(range[u], range[v]));
      for(const auto &face : mesh.faces()) {
        std::array<Vec2, 3> p;
        std::array<double, 3> depth {};
        for(unsigned n = 0; n < 3; n++) {
          const Vector<double, 3> &g = grid[face.vertexIndex(n)];
          p[n] = Vec2(g[u], g[v]);
          depth[n] = g[axis];
        }
        const double area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0]);
        if(area == 0)
          continue;// Seen edge on: no line crosses it.
        const double loU = std::min({p[0][0], p[1][0], p[2][0]});
        const double hiU = std::max({p[0][0], p[1][0], p[2][0]});
        const double loV = std::min({p[0][1], p[1][1], p[2][1]});
        const double hiV = std::max({p[0][1], p[1][1], p[2][1]});
        const int iu0 = std::max(range[u].min(), int(std::ceil(loU)));
        const int iu1 = std::min(range[u].max(), int(std::floor(hiU)));
        const int iv0 = std::max(range[v].min(), int(std::ceil(loV)));
        const int iv1 = std::min(range[v].max(), int(std::floor(hiV)));
        for(int iu = iu0; iu <= iu1; iu++) {
          for(int iv = iv0; iv <= iv1; iv++) {
            const Vec2 x(iu, iv);
            const double s0 = side(p[1], p[2], x);
            const double s1 = side(p[2], p[0], x);
            const double s2 = side(p[0], p[1], x);
            const bool inside = (s0 > 0 && s1 > 0 && s2 > 0) || (s0 < 0 && s1 < 0 && s2 < 0);
            if(!inside)
              continue;
            // Where the line meets the face's plane, from the barycentric weights (sub-areas over the area).
            const double w0 = (p[1][0] - x[0]) * (p[2][1] - x[1]) - (p[1][1] - x[1]) * (p[2][0] - x[0]);
            const double w1 = (p[2][0] - x[0]) * (p[0][1] - x[1]) - (p[2][1] - x[1]) * (p[0][0] - x[0]);
            const double w2 = area - w0 - w1;
            lines[iu][iv].push_back((w0 * depth[0] + w1 * depth[1] + w2 * depth[2]) / area);
          }
        }
      }
      for(auto &line : lines)
        std::sort(line.begin(), line.end());
      return lines;
    }
  }// namespace

  VoxelVolume<uint8_t> voxeliseMesh(const TriMesh<float> &mesh, const VoxelFrame &frame, const IndexRange<3> &range, int minVotes)
  {
    VoxelVolume<uint8_t> occupancy(frame, range);
    if(range.empty())
      return occupancy;
    std::vector<Vector<double, 3>> grid;
    grid.reserve(mesh.vertices().size());
    const double size = double(frame.mVoxelSize);
    for(const auto &vertex : mesh.vertices())
      grid.emplace_back((vertex.position().cast<double>() - frame.mOrigin.cast<double>()) / size);

    Array<uint8_t, 3> votes(range);
    for(unsigned axis = 0; axis < 3; axis++) {
      const unsigned u = (axis + 1) % 3;
      const unsigned v = (axis + 2) % 3;
      const Array<std::vector<double>, 2> lines = crossings(grid, mesh, range, axis);
      for(int iu : range[u]) {
        for(int iv : range[v]) {
          const std::vector<double> &line = lines[Index<2>(iu, iv)];
          if(line.empty())
            continue;
          // Walk along the line, counting the crossings before each voxel centre.
          size_t passed = 0;
          for(int ia : range[axis]) {
            while(passed < line.size() && line[passed] < double(ia))
              passed++;
            if(passed % 2 == 1) {
              Index<3> at;
              at[axis] = ia;
              at[u] = iu;
              at[v] = iv;
              votes[at]++;
            }
          }
        }
      }
    }
    for(int i : range[0])
      for(int j : range[1])
        for(int k : range[2])
          occupancy.voxels()[i][j][k] = votes[i][j][k] >= minVotes ? 1 : 0;
    return occupancy;
  }

  VoxelVolume<uint8_t> voxeliseMesh(const TriMesh<float> &mesh, float voxelSize, int margin, int minVotes)
  {
    const auto bounds = mesh.bounds();
    if(!bounds)
      return {};
    const float spare = voxelSize * float(margin);
    const Point<float, 3> lo = bounds->min() - Point<float, 3>::Constant(spare);
    const Point<float, 3> hi = bounds->max() + Point<float, 3>::Constant(spare);
    const auto [frame, range] = VoxelFrame::covering(lo, hi, voxelSize);
    return voxeliseMesh(mesh, frame, range, minVotes);
  }

}// namespace Ravl2
