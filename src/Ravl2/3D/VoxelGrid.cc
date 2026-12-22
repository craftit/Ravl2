//! Dense voxel grids. See VoxelGrid.hh.

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <deque>
#include <fstream>
#include <vector>
#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include "Ravl2/3D/VoxelGrid.hh"

namespace Ravl2
{
  namespace
  {
    //! A grid's values in C order, with its sizes, so axes can be walked with plain strides.
    template <typename DataT>
    struct Flat {
      std::array<size_t, 3> mSize {};
      std::vector<DataT> mData;

      [[nodiscard]] size_t stride(unsigned axis) const
      {
        return axis == 2 ? 1 : (axis == 1 ? mSize[2] : mSize[1] * mSize[2]);
      }
    };

    template <typename OutT, typename InT, typename FuncT>
    Flat<OutT> flatten(const Array<InT, 3> &a, FuncT &&fn)
    {
      Flat<OutT> f;
      const auto &r = a.range();
      for(unsigned i = 0; i < 3; i++)
        f.mSize[i] = size_t(std::max(r.size(i), 0));
      f.mData.reserve(f.mSize[0] * f.mSize[1] * f.mSize[2]);
      if(r.empty())
        return f;
      for(int i : r[0])
        for(int j : r[1]) {
          const InT *row = &a[i][j][r[2].min()];
          for(size_t k = 0; k < f.mSize[2]; k++)
            f.mData.push_back(fn(row[k]));
        }
      return f;
    }

    template <typename DataT>
    Array<DataT, 3> unflatten(const Flat<DataT> &f, const IndexRange<3> &range)
    {
      Array<DataT, 3> a(range);
      if(range.empty())
        return a;
      size_t at = 0;
      for(int i : range[0])
        for(int j : range[1]) {
          DataT *row = &a[i][j][range[2].min()];
          std::copy_n(f.mData.begin() + std::ptrdiff_t(at), f.mSize[2], row);
          at += f.mSize[2];
        }
      return a;
    }

    //! Call fn(first, count, stride) for every line of a flat grid along an axis.
    template <typename DataT, typename FuncT>
    void forEachLine(const Flat<DataT> &f, unsigned axis, FuncT &&fn)
    {
      const size_t stride = f.stride(axis);
      const size_t count = f.mSize[axis];
      const unsigned a = axis == 0 ? 1 : 0;
      const unsigned b = axis == 2 ? 1 : 2;
      for(size_t p = 0; p < f.mSize[a]; p++)
        for(size_t q = 0; q < f.mSize[b]; q++)
          fn(p * f.stride(a) + q * f.stride(b), count, stride);
    }

    //! One dimensional squared distance transform of sampled function f (Felzenszwalb and Huttenlocher): out[q] =
    //! min over p of (q - p)^2 + f[p]. Infinite samples are skipped; all infinite gives infinite.
    void distance1d(const std::vector<double> &f, std::vector<double> &out, std::vector<size_t> &v, std::vector<double> &z)
    {
      const size_t n = f.size();
      constexpr double inf = std::numeric_limits<double>::infinity();
      v.resize(n);
      z.resize(n + 1);
      size_t k = 0;
      bool any = false;
      for(size_t q = 0; q < n; q++) {
        if(!std::isfinite(f[q]))
          continue;
        if(!any) {
          any = true;
          k = 0;
          v[0] = q;
          z[0] = -inf;
          z[1] = inf;
          continue;
        }
        const double dq = double(q);
        double s = 0;
        while(true) {
          const double dv = double(v[k]);
          s = ((f[q] + dq * dq) - (f[v[k]] + dv * dv)) / (2.0 * dq - 2.0 * dv);
          if(s > z[k] || k == 0)
            break;
          k--;
        }
        k++;
        v[k] = q;
        z[k] = s;
        z[k + 1] = inf;
      }
      out.assign(n, inf);
      if(!any)
        return;
      k = 0;
      for(size_t q = 0; q < n; q++) {
        while(z[k + 1] < double(q))
          k++;
        const double d = double(q) - double(v[k]);
        out[q] = d * d + f[v[k]];
      }
    }

    //! Squared distance transform of a flat grid of 0 (in the set) and infinity, in place.
    void distanceTransform(Flat<double> &g)
    {
      std::vector<double> line, out, z;
      std::vector<size_t> v;
      for(unsigned axis = 0; axis < 3; axis++) {
        forEachLine(g, axis, [&](size_t first, size_t count, size_t stride) {
          line.resize(count);
          for(size_t q = 0; q < count; q++)
            line[q] = g.mData[first + q * stride];
          distance1d(line, out, v, z);
          for(size_t q = 0; q < count; q++)
            g.mData[first + q * stride] = out[q];
        });
      }
    }

    Flat<double> distanceToSetFlat(const Array<uint8_t, 3> &set, bool setValue)
    {
      constexpr double inf = std::numeric_limits<double>::infinity();
      auto g = flatten<double>(set, [setValue](uint8_t v) { return (v != 0) == setValue ? 0.0 : inf; });
      distanceTransform(g);
      return g;
    }

    // ------------------------------------------------------------ npy

    template <typename DataT>
    constexpr const char *npyDescr()
    {
      constexpr bool little = std::endian::native == std::endian::little;
      if constexpr(std::is_same_v<DataT, float>)
        return little ? "<f4" : ">f4";
      else if constexpr(std::is_same_v<DataT, double>)
        return little ? "<f8" : ">f8";
      else if constexpr(std::is_same_v<DataT, uint8_t>)
        return "|u1";
      else if constexpr(std::is_same_v<DataT, uint16_t>)
        return little ? "<u2" : ">u2";
      else if constexpr(std::is_same_v<DataT, int32_t>)
        return little ? "<i4" : ">i4";
      else
        static_assert(sizeof(DataT) == 0, "unsupported voxel type");
    }

    std::filesystem::path sidecar(const std::filesystem::path &filename)
    {
      auto json = filename;
      json.replace_extension(".json");
      return json;
    }
  }// namespace

  Array<float, 3> squaredDistanceToSet(const Array<uint8_t, 3> &set)
  {
    const auto g = distanceToSetFlat(set, true);
    Flat<float> f {g.mSize, std::vector<float>(g.mData.begin(), g.mData.end())};
    return unflatten(f, set.range());
  }

  Array<float, 3> signedDistance(const Array<uint8_t, 3> &occupancy, SignedDistanceT measure)
  {
    const auto toOccupied = distanceToSetFlat(occupancy, true);
    const auto toEmpty = distanceToSetFlat(occupancy, false);
    // From centre to centre, the nearest voxel of the other kind is at least 1 away; the surface of the cubes
    // half a voxel nearer.
    const double shift = measure == SignedDistanceT::ToSurface ? 0.5 : 0.0;
    Flat<float> f {toOccupied.mSize, std::vector<float>(toOccupied.mData.size())};
    for(size_t i = 0; i < f.mData.size(); i++) {
      const bool occupied = toOccupied.mData[i] == 0.0;
      f.mData[i] = float(occupied ? -(std::sqrt(toEmpty.mData[i]) - shift) : std::sqrt(toOccupied.mData[i]) - shift);
    }
    return unflatten(f, occupancy.range());
  }

  Array<uint8_t, 3> dilate(const Array<uint8_t, 3> &occupancy, float radius)
  {
    const auto g = distanceToSetFlat(occupancy, true);
    const double r2 = double(radius) * double(radius);
    Flat<uint8_t> f {g.mSize, std::vector<uint8_t>(g.mData.size())};
    for(size_t i = 0; i < f.mData.size(); i++)
      f.mData[i] = g.mData[i] <= r2 ? 1 : 0;
    return unflatten(f, occupancy.range());
  }

  Array<uint8_t, 3> erode(const Array<uint8_t, 3> &occupancy, float radius)
  {
    // Distance to the nearest empty voxel, with the voxels just outside the grid counting as empty.
    auto g = distanceToSetFlat(occupancy, false);
    const double r2 = double(radius) * double(radius);
    Flat<uint8_t> f {g.mSize, std::vector<uint8_t>(g.mData.size())};
    size_t at = 0;
    for(size_t i = 0; i < g.mSize[0]; i++)
      for(size_t j = 0; j < g.mSize[1]; j++)
        for(size_t k = 0; k < g.mSize[2]; k++, at++) {
          double border = std::numeric_limits<double>::infinity();
          for(const auto &[x, n] : {std::pair {i, g.mSize[0]}, std::pair {j, g.mSize[1]}, std::pair {k, g.mSize[2]}}) {
            const double d = double(std::min(x + 1, n - x));
            border = std::min(border, d * d);
          }
          f.mData[at] = std::min(g.mData[at], border) > r2 ? 1 : 0;
        }
    return unflatten(f, occupancy.range());
  }

  Array<uint8_t, 3> close(const Array<uint8_t, 3> &occupancy, float radius)
  {
    return erode(dilate(occupancy, radius), radius);
  }

  Array<uint8_t, 3> fillHoles(const Array<uint8_t, 3> &occupancy)
  {
    auto f = flatten<uint8_t>(occupancy, [](uint8_t v) { return uint8_t(v != 0 ? 1 : 0); });
    // Mark the empty voxels reachable from the edge as 2.
    std::deque<size_t> queue;
    const auto &n = f.mSize;
    auto visit = [&](size_t at) {
      if(f.mData[at] == 0) {
        f.mData[at] = 2;
        queue.push_back(at);
      }
    };
    size_t at = 0;
    for(size_t i = 0; i < n[0]; i++)
      for(size_t j = 0; j < n[1]; j++)
        for(size_t k = 0; k < n[2]; k++, at++)
          if(i == 0 || j == 0 || k == 0 || i + 1 == n[0] || j + 1 == n[1] || k + 1 == n[2])
            visit(at);
    while(!queue.empty()) {
      const size_t p = queue.front();
      queue.pop_front();
      const size_t i = p / f.stride(0);
      const size_t j = (p / f.stride(1)) % n[1];
      const size_t k = p % n[2];
      if(i > 0)
        visit(p - f.stride(0));
      if(i + 1 < n[0])
        visit(p + f.stride(0));
      if(j > 0)
        visit(p - f.stride(1));
      if(j + 1 < n[1])
        visit(p + f.stride(1));
      if(k > 0)
        visit(p - 1);
      if(k + 1 < n[2])
        visit(p + 1);
    }
    for(auto &v : f.mData)
      v = v == 2 ? 0 : 1;
    return unflatten(f, occupancy.range());
  }

  Array<float, 3> gaussianFilter(const Array<float, 3> &volume, float sigma)
  {
    auto f = flatten<float>(volume, [](float v) { return v; });
    if(!(sigma > 0))
      return unflatten(f, volume.range());
    const int radius = int(4.0 * double(sigma) + 0.5);
    std::vector<double> kernel(size_t(2 * radius + 1));
    double total = 0;
    for(int x = -radius; x <= radius; x++) {
      const double w = std::exp(-0.5 * double(x * x) / (double(sigma) * double(sigma)));
      kernel[size_t(x + radius)] = w;
      total += w;
    }
    for(auto &w : kernel)
      w /= total;
    std::vector<double> line;
    for(unsigned axis = 0; axis < 3; axis++) {
      forEachLine(f, axis, [&](size_t first, size_t count, size_t stride) {
        line.resize(count);
        for(size_t q = 0; q < count; q++)
          line[q] = double(f.mData[first + q * stride]);
        const auto n = std::ptrdiff_t(count);
        for(std::ptrdiff_t q = 0; q < n; q++) {
          double sum = 0;
          for(int x = -radius; x <= radius; x++) {
            // Reflect about the edges: d c b a | a b c d | d c b a (scipy's "reflect").
            std::ptrdiff_t s = q + x;
            while(s < 0 || s >= n) {
              s = s < 0 ? -s - 1 : 2 * n - s - 1;
            }
            sum += kernel[size_t(x + radius)] * line[size_t(s)];
          }
          f.mData[first + size_t(q) * stride] = float(sum);
        }
      });
    }
    return unflatten(f, volume.range());
  }

  VoxelVolume<float> signedDistance(const VoxelVolume<uint8_t> &occupancy, SignedDistanceT measure)
  {
    auto d = signedDistance(occupancy.voxels(), measure);
    const float v = occupancy.frame().mVoxelSize;
    for(int i : d.range(0))
      for(int j : d.range(1))
        for(int k : d.range(2))
          d[i][j][k] *= v;
    return {occupancy.frame(), d};
  }

  VoxelVolume<uint8_t> dilate(const VoxelVolume<uint8_t> &occupancy, float radius)
  {
    return {occupancy.frame(), dilate(occupancy.voxels(), radius / occupancy.frame().mVoxelSize)};
  }

  VoxelVolume<uint8_t> erode(const VoxelVolume<uint8_t> &occupancy, float radius)
  {
    return {occupancy.frame(), erode(occupancy.voxels(), radius / occupancy.frame().mVoxelSize)};
  }

  VoxelVolume<uint8_t> close(const VoxelVolume<uint8_t> &occupancy, float radius)
  {
    return {occupancy.frame(), close(occupancy.voxels(), radius / occupancy.frame().mVoxelSize)};
  }

  VoxelVolume<uint8_t> fillHoles(const VoxelVolume<uint8_t> &occupancy)
  {
    return {occupancy.frame(), fillHoles(occupancy.voxels())};
  }

  VoxelVolume<float> gaussianFilter(const VoxelVolume<float> &volume, float sigma)
  {
    return {volume.frame(), gaussianFilter(volume.voxels(), sigma / volume.frame().mVoxelSize)};
  }

  size_t markPoints(VoxelVolume<uint8_t> &occupancy, const std::vector<Point<float, 3>> &points, float pointSize)
  {
    const auto &frame = occupancy.frame();
    const auto &range = occupancy.range();
    const double v = double(frame.mVoxelSize);
    const double half = double(pointSize) / 2;
    // A face this close to a voxel centre (in voxels) is taken to be on it. Ties are what a lattice of cubes on a
    // finer grid is made of, and the rounding of the points (float, ~1e-5 voxel at 1 mm voxels and 0.1 m) would
    // otherwise decide them: neighbouring cubes would leave a centre to neither, a gap, as often as to both.
    constexpr double tieTolerance = 1e-3;
    auto snap = [](double x) {
      const double r = std::nearbyint(x);
      return std::abs(x - r) < tieTolerance ? r : x;
    };
    size_t missed = 0;
    for(const auto &p : points) {
      IndexRange<3> cover;
      if(pointSize > 0) {
        for(unsigned a = 0; a < 3; a++) {
          const double lo = snap((double(p[a]) - half - double(frame.mOrigin[a])) / v);
          const double hi = snap((double(p[a]) + half - double(frame.mOrigin[a])) / v);
          // Centres c with lo <= c < hi.
          cover[a] = IndexRange<1>(int(std::ceil(lo)), int(std::ceil(hi)) - 1);
        }
      }
      if(cover.empty()) {
        const Index<3> at = frame.nearest(p);
        cover = IndexRange<3>(at, at);
      }
      const IndexRange<3> inside = range.clip(cover);
      if(inside.empty()) {
        missed++;
        continue;
      }
      for(int i : inside[0])
        for(int j : inside[1])
          for(int k : inside[2])
            occupancy.voxels()[i][j][k] = 1;
    }
    return missed;
  }

  size_t fillCavities(VoxelVolume<float> &distance, float level)
  {
    const auto &r = distance.range();
    auto &d = distance.voxels();
    Array<uint8_t, 3> inside(r);
    for(int i : r[0])
      for(int j : r[1])
        for(int k : r[2])
          inside[i][j][k] = d[i][j][k] < level ? 1 : 0;
    const auto filled = fillHoles(inside);
    size_t changed = 0;
    for(int i : r[0])
      for(int j : r[1])
        for(int k : r[2]) {
          float &x = d[i][j][k];
          if(filled[i][j][k] == 0 || inside[i][j][k] != 0 || std::isnan(x))
            continue;
          // Mirror about the level, strictly inside.
          x = std::min(2 * level - x, std::nextafter(level, -std::numeric_limits<float>::infinity()));
          changed++;
        }
    return changed;
  }

  void boundByPlane(VoxelVolume<float> &distance, const Vector<float, 3> &normal, float offset)
  {
    const auto &r = distance.range();
    auto &a = distance.voxels();
    for(int i : r[0])
      for(int j : r[1])
        for(int k : r[2]) {
          float &v = a[i][j][k];
          v = std::max(v, offset - normal.dot(distance.centre(Index<3>(i, j, k))));
        }
  }

  template <typename DataT>
  void saveVoxels(const std::filesystem::path &filename, const VoxelVolume<DataT> &volume)
  {
    const auto &voxels = volume.voxels();
    const auto &frame = volume.frame();
    const auto &r = voxels.range();
    std::ofstream out(filename, std::ios::binary);
    if(!out)
      throw std::runtime_error(fmt::format("Can't open '{}' to write", filename.string()));
    std::string header = fmt::format("{{'descr': '{}', 'fortran_order': False, 'shape': ({}, {}, {}), }}", npyDescr<DataT>(), std::max(r.size(0), 0),
                                     std::max(r.size(1), 0), std::max(r.size(2), 0));
    // Magic (6), version (2) and length (2), then the header padded with spaces and ending in a newline, to a
    // multiple of 64 bytes.
    const size_t total = (10 + header.size() + 1 + 63) / 64 * 64;
    header.append(total - 10 - header.size() - 1, ' ');
    header.push_back('\n');
    out.write("\x93NUMPY\x01\x00", 8);
    const auto len = uint16_t(header.size());
    const std::array<char, 2> lenBytes {char(len & 0xffu), char(len >> 8)};
    out.write(lenBytes.data(), 2);
    out.write(header.data(), std::streamsize(header.size()));
    if(!r.empty()) {
      for(int i : r[0])
        for(int j : r[1])
          out.write(reinterpret_cast<const char *>(&voxels[i][j][r[2].min()]), std::streamsize(sizeof(DataT) * size_t(r.size(2))));
    }
    if(!out)
      throw std::runtime_error(fmt::format("Failed writing '{}'", filename.string()));

    nlohmann::json meta;
    meta["origin"] = {frame.mOrigin[0], frame.mOrigin[1], frame.mOrigin[2]};
    meta["voxelSize"] = frame.mVoxelSize;
    meta["min"] = {r.min(0), r.min(1), r.min(2)};
    const auto first = frame.centre(Index<3>(r.min(0), r.min(1), r.min(2)));
    meta["first"] = {first[0], first[1], first[2]};
    meta["dtype"] = npyDescr<DataT>();
    std::ofstream js(sidecar(filename));
    js << meta.dump(2) << '\n';
    if(!js)
      throw std::runtime_error(fmt::format("Failed writing '{}'", sidecar(filename).string()));
  }

  NpyData readNpy(const std::filesystem::path &filename)
  {
    std::ifstream in(filename, std::ios::binary);
    if(!in)
      throw std::runtime_error(fmt::format("Can't open '{}'", filename.string()));
    std::array<char, 8> magic {};
    if(!in.read(magic.data(), 8) || std::memcmp(magic.data(), "\x93NUMPY", 6) != 0)
      throw std::runtime_error(fmt::format("'{}' isn't a .npy file", filename.string()));
    size_t headerLen = 0;
    if(magic[6] == 1) {
      std::array<unsigned char, 2> b {};
      in.read(reinterpret_cast<char *>(b.data()), 2);
      headerLen = size_t(b[0]) | (size_t(b[1]) << 8);
    } else {
      std::array<unsigned char, 4> b {};
      in.read(reinterpret_cast<char *>(b.data()), 4);
      headerLen = size_t(b[0]) | (size_t(b[1]) << 8) | (size_t(b[2]) << 16) | (size_t(b[3]) << 24);
    }
    if(!in || headerLen > 65536)
      throw std::runtime_error(fmt::format("'{}': bad header", filename.string()));
    std::string header(headerLen, ' ');
    if(!in.read(header.data(), std::streamsize(headerLen)))
      throw std::runtime_error(fmt::format("'{}': the header ends early", filename.string()));

    auto field = [&](const std::string &key) -> std::string {
      const auto at = header.find("'" + key + "'");
      if(at == std::string::npos)
        throw std::runtime_error(fmt::format("'{}': no {} in the header", filename.string(), key));
      return header.substr(header.find(':', at) + 1);
    };
    NpyData ret;
    ret.mDescr = field("descr");
    ret.mDescr = ret.mDescr.substr(ret.mDescr.find('\'') + 1);
    ret.mDescr = ret.mDescr.substr(0, ret.mDescr.find('\''));
    std::string fortran = field("fortran_order");
    fortran = fortran.substr(std::min(fortran.size(), fortran.find_first_not_of(' ')));
    if(fortran.rfind("False", 0) != 0)
      throw std::runtime_error(fmt::format("'{}' is in Fortran order", filename.string()));
    std::string shape = field("shape");
    shape = shape.substr(shape.find('(') + 1);
    shape = shape.substr(0, shape.find(')'));
    size_t count = 1;
    for(size_t pos = 0; pos < shape.size();) {
      const auto comma = shape.find(',', pos);
      const auto word = shape.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      if(word.find_first_not_of(' ') != std::string::npos) {
        const long long n = std::stoll(word);
        if(n < 0)
          throw std::runtime_error(fmt::format("'{}': bad shape", filename.string()));
        ret.mShape.push_back(size_t(n));
        count *= size_t(n);
      }
      if(comma == std::string::npos)
        break;
      pos = comma + 1;
    }
    size_t itemSize = 0;
    for(size_t i = 0; i < ret.mDescr.size(); i++) {
      if(std::isdigit(static_cast<unsigned char>(ret.mDescr[i]))) {
        itemSize = std::stoul(ret.mDescr.substr(i));
        break;
      }
    }
    if(itemSize == 0)
      throw std::runtime_error(fmt::format("'{}': unsupported type {}", filename.string(), ret.mDescr));
    ret.mBytes.resize(count * itemSize);
    if(!in.read(ret.mBytes.data(), std::streamsize(ret.mBytes.size())))
      throw std::runtime_error(fmt::format("'{}': the data ends early", filename.string()));
    return ret;
  }

  template <typename DataT>
  VoxelVolume<DataT> loadVoxels(const std::filesystem::path &filename)
  {
    const NpyData npy = readNpy(filename);
    const bool boolAsUint8 = std::is_same_v<DataT, uint8_t> && npy.mDescr == "|b1";
    if(npy.mDescr != npyDescr<DataT>() && !boolAsUint8)
      throw std::runtime_error(fmt::format("'{}' holds {}, not {}", filename.string(), npy.mDescr, npyDescr<DataT>()));
    if(npy.mShape.size() != 3)
      throw std::runtime_error(fmt::format("'{}' isn't three dimensional", filename.string()));

    Index<3> min(0, 0, 0);
    VoxelFrame frame;
    if(std::ifstream js(sidecar(filename)); js) {
      const auto meta = nlohmann::json::parse(js);
      frame.mOrigin = toPoint<float>(meta["origin"][0].get<float>(), meta["origin"][1].get<float>(), meta["origin"][2].get<float>());
      frame.mVoxelSize = meta["voxelSize"].get<float>();
      if(meta.contains("min"))
        min = Index<3>(meta["min"][0].get<int>(), meta["min"][1].get<int>(), meta["min"][2].get<int>());
    }
    IndexRange<3> range;
    for(unsigned i = 0; i < 3; i++)
      range[i] = IndexRange<1>(min[i], min[i] + int(npy.mShape[i]) - 1);
    Array<DataT, 3> voxels(range);
    if(!range.empty()) {
      const size_t rowBytes = sizeof(DataT) * npy.mShape[2];
      size_t at = 0;
      for(int i : range[0])
        for(int j : range[1]) {
          std::memcpy(&voxels[i][j][range[2].min()], npy.mBytes.data() + at, rowBytes);
          at += rowBytes;
        }
    }
    return {frame, voxels};
  }

  VoxelVolume<float> loadVoxelsAsFloat(const std::filesystem::path &filename)
  {
    const auto descr = readNpy(filename).mDescr;
    auto convert = [&](auto tag) {
      using T = decltype(tag);
      const auto in = loadVoxels<T>(filename);
      VoxelVolume<float> out(in.frame(), in.range());
      const auto &r = in.range();
      for(int i : r[0])
        for(int j : r[1])
          for(int k : r[2])
            out.voxels()[i][j][k] = float(in.voxels()[i][j][k]);
      return out;
    };
    if(descr == npyDescr<float>())
      return loadVoxels<float>(filename);
    if(descr == npyDescr<double>())
      return convert(double());
    if(descr == npyDescr<uint8_t>() || descr == "|b1")
      return convert(uint8_t());
    if(descr == npyDescr<uint16_t>())
      return convert(uint16_t());
    if(descr == npyDescr<int32_t>())
      return convert(int32_t());
    throw std::runtime_error(fmt::format("'{}': unsupported type {}", filename.string(), descr));
  }

  template void saveVoxels(const std::filesystem::path &, const VoxelVolume<float> &);
  template void saveVoxels(const std::filesystem::path &, const VoxelVolume<double> &);
  template void saveVoxels(const std::filesystem::path &, const VoxelVolume<uint8_t> &);
  template void saveVoxels(const std::filesystem::path &, const VoxelVolume<uint16_t> &);
  template void saveVoxels(const std::filesystem::path &, const VoxelVolume<int32_t> &);
  template VoxelVolume<float> loadVoxels(const std::filesystem::path &);
  template VoxelVolume<double> loadVoxels(const std::filesystem::path &);
  template VoxelVolume<uint8_t> loadVoxels(const std::filesystem::path &);
  template VoxelVolume<uint16_t> loadVoxels(const std::filesystem::path &);
  template VoxelVolume<int32_t> loadVoxels(const std::filesystem::path &);
}// namespace Ravl2
