//! Marching cubes. See MarchingCubes.hh.
//!
//! The triangles for each of the 256 corner patterns are worked out once, from the cell's faces, rather than
//! typed in: on each face, the crossing points are joined in pairs (on an ambiguous face, cutting off each
//! inside corner), in a direction set by the face's outward orientation, and the joins are followed round the
//! cell into closed loops, each of which is split into a fan of triangles. A face shared by two cells is seen
//! in opposite directions from each, so the two cells' joins run opposite ways along it: the surfaces meet
//! edge to edge, and consistently oriented.

#include <array>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#include "Ravl2/3D/MarchingCubes.hh"

namespace Ravl2
{
  namespace
  {
    //! Corner c of a cell is at offset (c & 1, (c >> 1) & 1, (c >> 2) & 1) along axes 0, 1, 2.
    std::array<int, 3> cornerOffset(unsigned c)
    {
      return {int(c & 1u), int((c >> 1) & 1u), int((c >> 2) & 1u)};
    }

    struct CellEdge {
      unsigned mA = 0;   //!< The corner at the low end.
      unsigned mB = 0;   //!< The corner at the high end.
      unsigned mAxis = 0;//!< The axis it runs along.
    };

    //! A triangle corner index of 12 + n stands for a vertex added at the centre of the pattern's loop n.
    constexpr unsigned centreBase = 12;

    struct Tables {
      std::array<CellEdge, 12> mEdges {};
      //! For each corner pattern (bit c set: corner c inside), triangles as triples of cell edges (or loop
      //! centres, centreBase + loop).
      std::array<std::vector<std::array<unsigned, 3>>, 256> mTriangles;
      //! For each pattern, the loops (as cell edges) that need a centre vertex.
      std::array<std::vector<std::vector<unsigned>>, 256> mCentreLoops;
    };

    //! The two cell faces an edge lies on, as (axis, side) codes axis * 2 + side.
    std::array<unsigned, 2> edgeFaces(const CellEdge &edge)
    {
      std::array<unsigned, 2> ret {};
      unsigned n = 0;
      for(unsigned axis = 0; axis < 3; axis++) {
        if(axis == edge.mAxis)
          continue;
        ret[n++] = axis * 2 + ((edge.mA >> axis) & 1u);
      }
      return ret;
    }

    bool shareFace(const CellEdge &a, const CellEdge &b)
    {
      const auto fa = edgeFaces(a);
      const auto fb = edgeFaces(b);
      return fa[0] == fb[0] || fa[0] == fb[1] || fa[1] == fb[0] || fa[1] == fb[1];
    }

    unsigned edgeBetween(const std::array<CellEdge, 12> &edges, unsigned a, unsigned b)
    {
      for(unsigned e = 0; e < 12; e++) {
        if((edges[e].mA == a && edges[e].mB == b) || (edges[e].mA == b && edges[e].mB == a))
          return e;
      }
      throw std::logic_error("marchingCubes: no edge between corners");
    }

    Tables makeTables()
    {
      Tables t;
      unsigned n = 0;
      for(unsigned axis = 0; axis < 3; axis++) {
        for(unsigned c = 0; c < 8; c++) {
          if((c >> axis) & 1u)
            continue;
          t.mEdges[n++] = CellEdge {c, c | (1u << axis), axis};
        }
      }

      // Each face's corners in order, anticlockwise seen from outside the cell.
      std::array<std::array<unsigned, 4>, 6> faces {};
      unsigned f = 0;
      for(unsigned axis = 0; axis < 3; axis++) {
        const unsigned u = (axis + 1) % 3;
        const unsigned v = (axis + 2) % 3;
        for(unsigned side = 0; side < 2; side++) {
          const unsigned base = side << axis;
          std::array<unsigned, 4> order {base, base | (1u << u), base | (1u << u) | (1u << v), base | (1u << v)};
          // (u, v, axis) is right handed, so this order is anticlockwise about +axis: right for the far side.
          if(side == 0)
            std::swap(order[1], order[3]);
          faces[f++] = order;
        }
      }

      for(unsigned pattern = 0; pattern < 256; pattern++) {
        auto inside = [pattern](unsigned c) { return ((pattern >> c) & 1u) != 0; };
        // next[e]: the edge the surface's boundary goes to from edge e, round the cell.
        std::array<int, 12> next {};
        next.fill(-1);
        for(const auto &face : faces) {
          for(unsigned k = 0; k < 4; k++) {
            // An inside corner followed by an outside one: the boundary leaves the inside run at this edge and
            // goes back to where the run began. On an ambiguous face each inside corner is its own run.
            const unsigned p = face[k];
            const unsigned q = face[(k + 1) % 4];
            if(!inside(p) || inside(q))
              continue;
            unsigned start = k;
            while(inside(face[(start + 3) % 4]) && (start + 3) % 4 != k)
              start = (start + 3) % 4;
            const unsigned before = face[(start + 3) % 4];
            const unsigned first = face[start];
            const bool ambiguous = inside(face[0]) == inside(face[2]) && inside(face[1]) == inside(face[3]) && inside(face[0]) != inside(face[1]);
            const unsigned from = edgeBetween(t.mEdges, p, q);
            const unsigned to = ambiguous ? edgeBetween(t.mEdges, face[(k + 3) % 4], p) : edgeBetween(t.mEdges, before, first);
            next[from] = int(to);
          }
        }
        std::array<bool, 12> used {};
        for(unsigned e = 0; e < 12; e++) {
          if(next[e] < 0 || used[e])
            continue;
          std::vector<unsigned> loop;
          for(unsigned at = e; !used[at]; at = unsigned(next[at])) {
            used[at] = true;
            loop.push_back(at);
            if(next[at] < 0)
              throw std::logic_error("marchingCubes: open boundary in a cell");
          }
          // A fan from a root whose diagonals don't lie in a cell face: a diagonal in a face could coincide with
          // one from the neighbouring cell, giving an edge four triangles. Without such a root, a fan round a
          // vertex at the loop's centre. Wound so the normal points out.
          const size_t m = loop.size();
          std::optional<size_t> root;
          for(size_t r = 0; r < m && !root; r++) {
            bool ok = true;
            for(size_t j = 2; j + 1 < m && ok; j++)
              ok = !shareFace(t.mEdges[loop[r]], t.mEdges[loop[(r + j) % m]]);
            if(ok)
              root = r;
          }
          if(root) {
            for(size_t i = 1; i + 1 < m; i++)
              t.mTriangles[pattern].push_back({loop[*root], loop[(*root + i + 1) % m], loop[(*root + i) % m]});
          } else {
            const unsigned centre = centreBase + unsigned(t.mCentreLoops[pattern].size());
            t.mCentreLoops[pattern].push_back(loop);
            for(size_t i = 0; i < m; i++)
              t.mTriangles[pattern].push_back({centre, loop[(i + 1) % m], loop[i]});
          }
        }
      }
      return t;
    }

    const Tables &tables()
    {
      static const Tables t = makeTables();
      return t;
    }
  }// namespace

  TriMesh<float> marchingCubes(const VoxelVolume<float> &grid, float isoLevel, int step)
  {
    const Array<float, 3> &volume = grid.voxels();
    const VoxelFrame &frame = grid.frame();
    if(step < 1)
      throw std::invalid_argument("marchingCubes: step must be at least 1");
    const auto &tab = tables();
    const auto &range = volume.range();
    std::array<int, 3> cells {};
    for(unsigned a = 0; a < 3; a++)
      cells[a] = range.empty() ? 0 : (range.size(a) - 1) / step;
    if(cells[0] <= 0 || cells[1] <= 0 || cells[2] <= 0)
      return TriMesh<float>();
    const Index<3> lo = range.min();

    std::vector<Point<float, 3>> positions;
    std::vector<unsigned> indices;
    std::unordered_map<uint64_t, unsigned> edgeVertex;
    const auto n1 = uint64_t(cells[1] + 1);
    const auto n2 = uint64_t(cells[2] + 1);

    auto value = [&](const std::array<int, 3> &g) { return volume[lo[0] + g[0] * step][lo[1] + g[1] * step][lo[2] + g[2] * step]; };
    auto voxelOf = [&](const std::array<int, 3> &g) { return Index<3>(lo[0] + g[0] * step, lo[1] + g[1] * step, lo[2] + g[2] * step); };

    std::array<float, 8> v {};
    std::array<std::array<int, 3>, 8> g {};
    for(int i = 0; i < cells[0]; i++) {
      for(int j = 0; j < cells[1]; j++) {
        for(int k = 0; k < cells[2]; k++) {
          unsigned pattern = 0;
          bool finite = true;
          for(unsigned c = 0; c < 8; c++) {
            const auto off = cornerOffset(c);
            g[c] = {i + off[0], j + off[1], k + off[2]};
            v[c] = value(g[c]);
            if(std::isnan(v[c]))
              finite = false;
            if(v[c] < isoLevel)
              pattern |= 1u << c;
          }
          if(!finite || pattern == 0 || pattern == 255)
            continue;
          auto edgeVertexId = [&](unsigned e) -> unsigned {
            const auto &edge = tab.mEdges[e];
            const auto &ga = g[edge.mA];
            const uint64_t key = ((uint64_t(ga[0]) * n1 + uint64_t(ga[1])) * n2 + uint64_t(ga[2])) * 3 + edge.mAxis;
            auto [it, added] = edgeVertex.try_emplace(key, unsigned(positions.size()));
            if(added) {
              const float a = v[edge.mA];
              const float b = v[edge.mB];
              float s = (isoLevel - a) / (b - a);
              if(!std::isfinite(s))
                s = 0.5f;
              s = std::clamp(s, 0.0f, 1.0f);
              const Point<float, 3> pa = frame.centre(voxelOf(ga));
              const Point<float, 3> pb = frame.centre(voxelOf(g[edge.mB]));
              positions.push_back(pa + s * (pb - pa));
            }
            return it->second;
          };
          // Centre vertices of this cell's loops that need one.
          std::array<unsigned, 4> centres {};
          const auto &centreLoops = tab.mCentreLoops[pattern];
          for(size_t l = 0; l < centreLoops.size(); l++) {
            Point<float, 3> sum = Point<float, 3>::Zero();
            for(unsigned e : centreLoops[l])
              sum += positions[edgeVertexId(e)];
            centres[l] = unsigned(positions.size());
            positions.push_back(sum / float(centreLoops[l].size()));
          }
          for(const auto &tri : tab.mTriangles[pattern]) {
            for(unsigned e : tri)
              indices.push_back(e >= centreBase ? centres[e - centreBase] : edgeVertexId(e));
          }
        }
      }
    }
    return TriMesh<float>(positions, indices);
  }
}// namespace Ravl2
