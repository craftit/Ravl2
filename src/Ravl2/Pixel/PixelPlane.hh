//
// Created on 08/09/2025.
//

#pragma once

#include <climits>

#include <optional>
#include <memory>
#include <tuple>
#include <utility>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <stdexcept>
#include <vector>
#include <limits>
#include <type_traits>
#include <spdlog/spdlog.h>
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/Colour.hh"
#include "Ravl2/Array.hh"
#include "Ravl2/Types.hh"

namespace Ravl2
{
  // Call to ensure that the conversion functions are registered
  extern void initPlaneConversion();

  //! Helper class for handling scaling between master and plane coordinates with arbitrary dimensions
  template <unsigned Dims, int... Scales>
  struct PlaneScale;

  //! Specialisation for empty scales (base case for recursion)
  template <unsigned Dims>
  struct PlaneScale<Dims> {
    //! Array of scale factors
    static constexpr std::array<int, 0> scales {};

    //! Default scale factor for any dimension
    static constexpr int scale(unsigned) noexcept { return 1; }

    //! Map from master coordinates to plane coordinates
    [[nodiscard]] static constexpr Index<Dims> masterToPlane(const Index<Dims> &masterCoord) noexcept
    {
      // If no scales are provided, return copy of master coordinates
      return masterCoord;
    }

    //! Map from plane coordinates to master coordinates
    [[nodiscard]] static constexpr Index<Dims> planeToMaster(const Index<Dims> &planeCoord) noexcept
    {
      // If no scales are provided, return copy of plane coordinates
      return planeCoord;
    }

    //! Calculate plane dimensions based on master dimensions
    [[nodiscard]] static constexpr IndexRange<Dims> calculateRange(const IndexRange<Dims> &masterRange) noexcept
    {
      // If no scales are provided, return copy of master range
      return masterRange;
    }
  };

  //! Specialization for variadic scales
  template <unsigned Dims, int FirstScale, int... RestScales>
  struct PlaneScale<Dims, FirstScale, RestScales...> {
    //! Array of scale factors
    static constexpr std::array<int, 1 + sizeof...(RestScales)> scales {FirstScale, RestScales...};

    //! Get scale factor for a specific dimension
    static constexpr int scale(unsigned dim) noexcept
    {
      // Use the provided scale for dimensions with explicit scales, default to 1 for others
      if(dim < scales.size()) {
        return scales[dim];
      }
      return 1;// Default scale for dimensions beyond those specified
    }

    //! Map from master coordinates to plane coordinates
    [[nodiscard]] static constexpr Index<Dims> masterToPlane(const Index<Dims> &masterCoord) noexcept
    {
      // Floor, as calculateRange() does: truncating put negative coordinates in the wrong (or no) sample.
      Index<Dims> planeCoord;
      for(unsigned i = 0; i < Dims; ++i) {
        const int a = masterCoord[i];
        const int s = scale(i);
        planeCoord[i] = (a >= 0) ? a / s : -((-a + s - 1) / s);
      }
      return planeCoord;
    }

    //! Map from plane coordinates to master coordinates (top-left corner)
    [[nodiscard]] static constexpr Index<Dims> planeToMaster(const Index<Dims> &planeCoord) noexcept
    {
      Index<Dims> masterCoord;
      for(unsigned i = 0; i < Dims; ++i) {
        masterCoord[i] = planeCoord[i] * scale(i);
      }
      return masterCoord;
    }

    //! Calculate plane dimensions based on master dimensions
    [[nodiscard]] static constexpr IndexRange<Dims> calculateRange(const IndexRange<Dims> &masterRange) noexcept
    {
      // Plane sample p covers master [p*s, p*s + s - 1], so the samples needed are floor(min/s) .. floor(max/s).
      // (Rounding up gave even-sized images an extra chroma row and column, read past the end of the data.)
      auto floorDiv = [](int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); };
      IndexRange<Dims> planeRange;
      for(unsigned i = 0; i < Dims; ++i) {
        const int s = scale(i);
        planeRange.min(i) = floorDiv(masterRange.min(i), s);
        planeRange.max(i) = floorDiv(masterRange.max(i), s);
      }
      return planeRange;
    }
  };

  //! A single plane of pixel data with optional subsampling
  //! @tparam DataT The pixel data type for this plane
  //! @tparam Dims The dimensions of the array
  //! @tparam Channel The channel type this plane represents
  //! @tparam Scales Scaling factors for each dimension (can be less than Dims)
  template <typename DataT, unsigned Dims, ImageChannel Channel, int... Scales>
  class PixelPlane
  {
  public:
    using value_type = DataT;
    using array_type = Array<DataT, Dims>;
    using scale_type = PlaneScale<Dims, Scales...>;
    static constexpr ImageChannel channel = Channel;

    //! Default constructor
    PixelPlane() = default;

    //! Construct with a specified range
    explicit PixelPlane(const IndexRange<Dims> &range)
        : m_data(range)
    {}

    //! Construct with a specified master range (will be scaled)
    PixelPlane(const IndexRange<Dims> &masterRange, bool scale)
        : m_data(scale ? scale_type::calculateRange(masterRange) : masterRange)
    {}

    //! Construct with a specified range and initial value
    PixelPlane(const IndexRange<Dims> &range, const DataT &initialValue)
        : m_data(range, initialValue)
    {}

    //! Construct with a master range that will be scaled and initial value
    PixelPlane(const IndexRange<Dims> &masterRange, bool scale, const DataT &initialValue)
        : m_data(scale ? scale_type::calculateRange(masterRange) : masterRange, initialValue)
    {}

    //! Construct for an existing image.
    PixelPlane(const array_type &array)
        : m_data(array)
    {}

    //! Get the range of this plane
    [[nodiscard]] const IndexRange<Dims> &range() const noexcept
    {
      return m_data.range();
    }

    //! Access the underlying array
    [[nodiscard]] array_type &data() noexcept
    {
      return m_data;
    }

    //! Access the underlying array (const)
    [[nodiscard]] const array_type &data() const noexcept
    {
      return m_data;
    }

    //! Access an element by index (direct plane coordinates)
    [[nodiscard]] DataT &operator[](const Index<Dims> &index)
    {
      return m_data[index];
    }

    //! Access an element by index (direct plane coordinates, const)
    [[nodiscard]] const DataT &operator[](const Index<Dims> &index) const
    {
      return m_data[index];
    }

    //! Access an element using master coordinates (will be scaled)
    [[nodiscard]] DataT &atMaster(const Index<Dims> &masterIndex)
    {
      auto planeIndex = scale_type::masterToPlane(masterIndex);
      return m_data[planeIndex];
    }

    //! Access an element using master coordinates (will be scaled, const)
    [[nodiscard]] const DataT &atMaster(const Index<Dims> &masterIndex) const
    {
      auto planeIndex = scale_type::masterToPlane(masterIndex);
      return m_data[planeIndex];
    }

    //! Get the master-space range this plane covers
    [[nodiscard]] IndexRange<Dims> masterRange() const
    {
      const auto &planeRange = m_data.range();

      // Get min and max indices in plane space
      Index<Dims> planeMin, planeMax;
      for(unsigned i = 0; i < Dims; ++i) {
        planeMin[i] = planeRange.min(i);
        planeMax[i] = planeRange.max(i);
      }

      // Convert to master space using PlaneScale helper
      Index<Dims> masterMin = scale_type::planeToMaster(planeMin);

      // For the max index, we need to account for the fact that each plane coordinate
      // maps to a region in master space with size equal to the scale factor
      Index<Dims> masterMax;
      for(unsigned i = 0; i < Dims; ++i) {
        const int s = scale_type::scale(i);
        // The last master coordinate is (planeMax * s) + (s - 1)
        masterMax[i] = (planeMax[i] * s) + (s - 1);
      }

      // Create range from min and max indices
      return IndexRange<Dims>(masterMin, masterMax);
    }

    //! Begin iterator for the plane data
    [[nodiscard]] auto begin() const
    {
      return m_data.begin();
    }

    //! End iterator for the plane data
    [[nodiscard]] auto end() const
    {
      return m_data.end();
    }

    //! Check if the plane contains a master coordinate
    [[nodiscard]] bool containsMaster(const Index<Dims> &masterIndex) const
    {
      auto planeIndex = scale_type::masterToPlane(masterIndex);
      return m_data.range().contains(planeIndex);
    }

    //! Fill the plane with a value
    void fill(const DataT &value)
    {
      for(auto &pixel : m_data) {
        pixel = value;
      }
    }

    //! Get scale factor for a specific dimension
    [[nodiscard]] static constexpr int getScale(unsigned dim) noexcept
    {
      return scale_type::scale(dim);
    }

    //! Get the channel type of this plane
    [[nodiscard]] static constexpr ImageChannel getChannelType() noexcept
    {
      return Channel;
    }

    //! @brief Where the plane's samples are in the image: sample p along dimension dim is at master position
    //! p * scale + sampleOffset(dim). A subsampled sample is centred on the pixels it stands for, except that a video
    //! family's chroma is in line with the left pixel of each pair (see chromaCositedLeft()).
    [[nodiscard]] static constexpr float sampleOffset(unsigned dim) noexcept
    {
      const int s = scale_type::scale(dim);
      if(s == 1)
        return 0.0f;
      constexpr auto family = ycbcrFamilyOf(Channel);
      if constexpr(Dims >= 2 && family.has_value()) {
        if(dim == Dims - 1 && chromaCositedLeft(*family))
          return 0.0f;
      }
      return float(s - 1) / 2.0f;
    }

  private:
    array_type m_data;
  };

  namespace detail
  {
    //! A sample index along one dimension and its weight.
    struct SampleTap {
      int index = 0;
      float weight = 0.0f;
    };

    //! @brief The two samples to interpolate a plane at master position x along one dimension, linearly.
    //! The plane's samples are at index * scale + offset; beyond the first or last sample (first, last), the end one.
    //! The second tap may have weight 0.
    [[nodiscard]] inline std::array<SampleTap, 2> interpolationTaps(float x, int scale, float offset, int first, int last) noexcept
    {
      const float u = (x - offset) / float(scale);
      const float fl = std::floor(u);
      const int q = int(fl);
      const float f = u - fl;
      if(q < first)
        return {SampleTap {first, 1.0f}, SampleTap {first, 0.0f}};
      if(q >= last)
        return {SampleTap {last, 1.0f}, SampleTap {last, 0.0f}};
      return {SampleTap {q, 1.0f - f}, SampleTap {q + 1, f}};
    }

    //! @brief The source samples, with their weights, that make destination sample p along one dimension.
    //! Where the destination is subsampled, its sample is filtered from the image pixels it stands for: a centred
    //! one averages its block, a left co-sited one weights the pixels around it 1, 2, 1 (for a scale of 2). Pixels
    //! outside the image [lo, hi] are left out. Each pixel's value is interpolated from the source samples, so any
    //! source scale and position works. Same scale and position: the sample itself; same scale, another position:
    //! the source interpolated there.
    [[nodiscard]] inline std::vector<SampleTap> resampleTaps(int p, int dstScale, float dstOffset, int srcScale, float srcOffset,
                                                             int srcFirst, int srcLast, int lo, int hi)
    {
      std::vector<SampleTap> taps;
      if(dstScale == srcScale && dstOffset == srcOffset) {
        taps.push_back({std::clamp(p, srcFirst, srcLast), 1.0f});
        return taps;
      }
      if(dstScale == srcScale) {
        // The same subsampling, the samples somewhere else (JPEG's and video's positions): the source interpolated
        // at the new position. (Filtering pixels interpolated from it blurred it a second time.)
        for(const auto &t : interpolationTaps(float(p * dstScale) + dstOffset, srcScale, srcOffset, srcFirst, srcLast))
          if(t.weight != 0.0f)
            taps.push_back(t);
        return taps;
      }
      const int start = p * dstScale;
      const bool centred = dstScale == 1 || dstOffset != 0.0f;
      const int from = std::max(centred ? start : start - (dstScale - 1), lo);
      const int to = std::min(start + dstScale - 1, hi);
      auto pixelWeight = [&](int x) { return centred ? 1.0f : float(dstScale - std::abs(x - start)); };
      float total = 0.0f;
      for(int x = from; x <= to; ++x)
        total += pixelWeight(x);
      auto add = [&taps](const SampleTap &t, float w) {
        if(t.weight == 0.0f)
          return;
        for(auto &have : taps) {
          if(have.index == t.index) {
            have.weight += w * t.weight;
            return;
          }
        }
        taps.push_back({t.index, w * t.weight});
      };
      if(total == 0.0f) {// No pixel of the image (a sample past its end): the nearest.
        for(const auto &t : interpolationTaps(float(std::clamp(start, lo, hi)), srcScale, srcOffset, srcFirst, srcLast))
          add(t, 1.0f);
        return taps;
      }
      for(int x = from; x <= to; ++x)
        for(const auto &t : interpolationTaps(float(x), srcScale, srcOffset, srcFirst, srcLast))
          add(t, pixelWeight(x) / total);
      return taps;
    }

    //! @brief Fill a 2D plane by resampling: each destination sample is the weighted sum of value(row, col) over
    //! source samples (see resampleTaps()), passed to store() for the destination's type.
    template <typename DstPlaneT, typename ValueFnT, typename StoreFnT>
    void resamplePlane2D(DstPlaneT &dst, const IndexRange<2> &master, const std::array<int, 2> &srcScale,
                         const std::array<float, 2> &srcOffset, const IndexRange<2> &srcRange, ValueFnT &&value, StoreFnT &&store)
    {
      auto &d = dst.data();
      if(d.range().empty() || master.empty() || srcRange.empty())
        return;
      std::array<std::vector<std::vector<SampleTap>>, 2> taps;
      for(unsigned k = 0; k < 2; ++k) {
        for(int p : d.range(k))
          taps[k].push_back(resampleTaps(p, DstPlaneT::getScale(k), DstPlaneT::sampleOffset(k), srcScale[k], srcOffset[k],
                                         srcRange.min(k), srcRange.max(k), master.min(k), master.max(k)));
      }
      // Separable: the source rows a destination row needs, weighted into one row of source columns, then the
      // columns. Where every tap is a sample itself (same scale and position), a copy.
      auto isCopy = [](const std::vector<std::vector<SampleTap>> &t) {
        return std::all_of(t.begin(), t.end(), [](const auto &one) { return one.size() == 1 && one[0].weight == 1.0f; });
      };
      const bool copyCols = isCopy(taps[1]);
      const int sc0 = srcRange.min(1);
      std::vector<float> row(std::size_t(srcRange.size(1)));
      for(int r : d.range(0)) {
        const auto &rowTaps = taps[0][std::size_t(r - d.range(0).min())];
        if(rowTaps.size() == 1 && rowTaps[0].weight == 1.0f) {
          const int sr = rowTaps[0].index;
          for(int c = sc0; c <= srcRange.max(1); ++c)
            row[std::size_t(c - sc0)] = value(sr, c);
        } else {
          std::fill(row.begin(), row.end(), 0.0f);
          for(const auto &rt : rowTaps)
            for(int c = sc0; c <= srcRange.max(1); ++c)
              row[std::size_t(c - sc0)] += rt.weight * value(rt.index, c);
        }
        std::size_t k = 0;
        for(int c : d.range(1)) {
          const auto &colTaps = taps[1][k++];
          if(copyCols) {
            d[r][c] = store(row[std::size_t(colTaps[0].index - sc0)]);
            continue;
          }
          float sum = 0.0f;
          for(const auto &ct : colTaps)
            sum += ct.weight * row[std::size_t(ct.index - sc0)];
          d[r][c] = store(sum);
        }
      }
    }
  }// namespace detail

  //! Collection of image planes with potentially different types and scaling factors
  //! @tparam Dims The number of dimensions for the planar image
  //! @tparam PlaneTypes The types of each plane, including channel and scaling information
  template <unsigned Dims, typename... PlaneTypes>
  class PlanarImage
  {
  public:
    //! Default constructor
    PlanarImage() = default;

    //! Construct with a master range that will be applied to all planes (with appropriate scaling)
    explicit PlanarImage(const IndexRange<Dims> &masterRange)
        : m_planes(std::make_tuple(PlaneTypes(masterRange, true)...))
    {}

    //! Get the number of planes
    [[nodiscard]] static constexpr std::size_t planeCount() noexcept
    {
      return sizeof...(PlaneTypes);
    }

    //! Get a specific plane by index
    template <std::size_t Index>
    [[nodiscard]] auto &plane()
    {
      return std::get<Index>(m_planes);
    }

    //! Get a specific plane by index (const)
    template <std::size_t Index>
    [[nodiscard]] const auto &plane() const
    {
      return std::get<Index>(m_planes);
    }

    //! Get a plane by channel type (compile-time)
    template <ImageChannel Channel>
    [[nodiscard]] decltype(auto) planeByChannel()
    {
      return planeByChannelImpl<Channel>(std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    //! Get a plane by channel type (compile-time, const version)
    template <ImageChannel Channel>
    [[nodiscard]] decltype(auto) planeByChannel() const
    {
      return planeByChannelImpl<Channel>(std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    //! Get the channel type of a specific plane
    template <std::size_t Index>
    [[nodiscard]] static constexpr ImageChannel planeChannelType() noexcept
    {
      return std::tuple_element_t<Index, std::tuple<PlaneTypes...>>::getChannelType();
    }

    //! Master (full resolution) range covered by every plane, i.e. the image size.
    //! (This was the union of the planes' coverage, so subsampled planes of odd-sized images added a row/column.)
    [[nodiscard]] IndexRange<Dims> range() const
    {
      std::optional<IndexRange<Dims>> result;
      using Indices = std::index_sequence_for<PlaneTypes...>;
      applyToEachPlane([&result](const auto &plane) {
        const IndexRange<Dims> covered = plane.masterRange();
        if(!result)
          result = covered;
        else
          (void)result->clipBy(covered);
      },
                       Indices {});
      return result ? *result : IndexRange<Dims>();
    }

    //! Apply a function to each plane
    template <typename FuncT>
    void forEachPlane(FuncT &&func)
    {
      using Indices = std::index_sequence_for<PlaneTypes...>;
      applyToEachPlane(std::forward<FuncT>(func), Indices {});
    }

    //! Apply a function to each plane (const)
    template <typename FuncT>
    void forEachPlane(FuncT &&func) const
    {
      using Indices = std::index_sequence_for<PlaneTypes...>;
      applyToEachPlane(std::forward<FuncT>(func), Indices {});
    }

    //! Make a packed pixel with the same channels as the planar image for a given location.
    //! @return A pixel sampled across the planes in the image for the given location.
    auto at(const Index<Dims> &masterIndex) const
    {
      static_assert(sizeof...(PlaneTypes) > 0, "PlanarImage::at requires at least one plane");
      return samplePackedPixel(masterIndex, std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    //! Make a packed pixel with the same channels as the planar image for a given location of the given type.
    //! @return A pixel sampled across the planes in the image for the given location.
    template <typename ComponentT>
    auto cast(const Index<Dims> &masterIndex) const
    {
      static_assert(sizeof...(PlaneTypes) > 0, "PlanarImage::at requires at least one plane");
      return sampleTypedPackedPixel<ComponentT>(masterIndex, std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    //! Create a packed pixel of type PixelT at the given master coordinate, interpolating subsampled planes
    //! @tparam PixelT The packed pixel type to create
    //! @tparam CompT The component type to use for the pixel
    //! @param masterIndex The master coordinate to sample from
    //! @return A packed pixel containing values from all planes at the given location
    template <template <typename, ImageChannel...> class PixelT, typename CompT, ImageChannel... Channels>
    [[nodiscard]] PixelT<CompT, Channels...> createPackedPixel(const Index<Dims> &masterIndex) const
    {
      // Create the pixel with default values
      PixelT<CompT, Channels...> result;
      // Subsampled planes are interpolated: copying a sample to all the pixels it covers puts it half a pixel off.
      if constexpr(std::is_floating_point_v<CompT>) {
        assign(result, interpolated<CompT>(masterIndex));
      } else {
        using PlaneValueT = typename std::tuple_element_t<0, std::tuple<PlaneTypes...>>::value_type;
        assign(result, interpolated<PlaneValueT>(masterIndex));
      }
      return result;
    }

    //! @brief The pixel at an image position, each subsampled plane interpolated from where its samples are
    //! (see PixelPlane::sampleOffset()), as CompT components. Full resolution planes give their own values.
    //! (at() and cast() give the sample covering the position instead.)
    template <typename CompT>
    [[nodiscard]] auto interpolated(const Index<Dims> &masterIndex) const
    {
      return interpolatedImpl<CompT>(masterIndex, std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    // Helper to get a plane's channel type by runtime index
    [[nodiscard]] constexpr ImageChannel getPlaneChannelType(std::size_t index) const
    {
      ImageChannel result = ImageChannel::Unused;
      auto getChannelForIndex = [&]<std::size_t I>() {
        if(I == index) {
          result = planeChannelType<I>();
          return true;
        }
        return false;
      };

      // Call the helper for each plane index
      applyForIndex(getChannelForIndex, std::make_index_sequence<sizeof...(PlaneTypes)> {});
      return result;
    }

    // Helper to get a plane by runtime index
    [[nodiscard]] constexpr auto &getPlaneByIndex(std::size_t index) const
    {

      auto getPlaneForIndex = [index]<std::size_t I>() {
        if(I == index) {
          return true;
        }
        return false;
      };

      // Call the helper for each plane index
      applyForIndex(getPlaneForIndex, std::make_index_sequence<sizeof...(PlaneTypes)> {});

      // We need to return a reference to avoid copying, but we can't
      // determine the exact type at runtime. Instead, we'll use std::get
      // again with the index we know matches.
      return accessPlaneImpl(index, std::make_index_sequence<sizeof...(PlaneTypes)> {});
    }

    // Helper to access a plane by runtime index
    template <std::size_t... Is>
    [[nodiscard]] constexpr const auto &accessPlaneImpl(std::size_t index, std::index_sequence<Is...>) const
    {
      // We need to use a reference to avoid copying, so create a tuple of references
      // and select the one we need
      using PlaneRefTuple = std::tuple<const std::tuple_element_t<Is, std::tuple<PlaneTypes...>> &...>;
      PlaneRefTuple refs(std::get<Is>(m_planes)...);

      // Use another helper to extract the right reference
      const void *result = nullptr;
      [[maybe_unused]] bool done = ((Is == index ? (result = &std::get<Is>(refs), true) : false) || ...);

      // Cast back to the correct type - this is unsafe but necessary
      // due to the limitation of not being able to return different types
      // based on runtime conditions
      return *static_cast<const std::tuple_element_t<0, std::tuple<PlaneTypes...>> *>(result);
    }

    // Helper to apply a function for a specific index
    template <typename Func, std::size_t... Is>
    constexpr void applyForIndex(Func &&func, std::index_sequence<Is...>) const
    {
      (func.template operator()<Is>() || ...);
    }

  private:
    // Helper to apply a function to each plane using index sequence
    template <typename FuncT, std::size_t... Is>
    constexpr void applyToEachPlane(FuncT &&func, std::index_sequence<Is...>) const
    {
      (func(std::get<Is>(m_planes)), ...);
    }

    // Non-const version
    template <typename FuncT, std::size_t... Is>
    constexpr void applyToEachPlane(FuncT &&func, std::index_sequence<Is...>)
    {
      (func(std::get<Is>(m_planes)), ...);
    }

    // Helper to get a plane by channel type using constexpr recursion to avoid mixed types in folds
    template <ImageChannel Channel, std::size_t I = 0>
    [[nodiscard]] decltype(auto) planeByChannelRec()
    {
      if constexpr(I >= sizeof...(PlaneTypes)) {
        throw std::runtime_error("Channel not found in planar image");
      } else {
        if constexpr(planeChannelType<I>() == Channel) {
          return plane<I>();
        } else {
          return planeByChannelRec<Channel, I + 1>();
        }
      }
    }

    template <ImageChannel Channel, std::size_t I = 0>
    [[nodiscard]] decltype(auto) planeByChannelRec() const
    {
      if constexpr(I >= sizeof...(PlaneTypes)) {
        throw std::runtime_error("Channel not found in planar image");
      } else {
        if constexpr(planeChannelType<I>() == Channel) {
          return plane<I>();
        } else {
          return planeByChannelRec<Channel, I + 1>();
        }
      }
    }

    // Backward-compatible wrappers to satisfy existing calls
    template <ImageChannel Channel, std::size_t... Is>
    [[nodiscard]] decltype(auto) planeByChannelImpl(std::index_sequence<Is...>)
    {
      (void)sizeof...(Is);// unused
      return planeByChannelRec<Channel>();
    }

    template <ImageChannel Channel, std::size_t... Is>
    [[nodiscard]] decltype(auto) planeByChannelImpl(std::index_sequence<Is...>) const
    {
      (void)sizeof...(Is);// unused
      return planeByChannelRec<Channel>();
    }

    //! Check if a specific plane contains a master coordinate
    template <std::size_t PlaneIndex>
    [[nodiscard]] bool containsMaster(const Index<Dims> &masterIndex) const
    {
      return std::get<PlaneIndex>(m_planes).containsMaster(masterIndex);
    }

    //! Helper for getting a component value from the appropriate plane
    template <ImageChannel Channel, std::size_t PlaneIndex>
    [[nodiscard]] auto getChannelFromPlane(const Index<Dims> &masterIndex) const
    {
      return std::get<PlaneIndex>(m_planes).atMaster(masterIndex);
    }

    template <std::size_t... Is>
    [[nodiscard]] auto samplePackedPixel(const Index<Dims> &masterIndex, std::index_sequence<Is...>) const
    {
      using PlaneTuple = std::tuple<PlaneTypes...>;
      using ComponentT = typename std::tuple_element_t<0, PlaneTuple>::value_type;
      constexpr bool allComponentsMatch = ((std::is_same_v<ComponentT, typename std::tuple_element_t<Is, PlaneTuple>::value_type>) && ...);
      static_assert(allComponentsMatch, "PlanarImage::at requires homogeneous component types across planes");
      using PackedPixelT = Pixel<ComponentT, planeChannelType<Is>()...>;
      PackedPixelT packed {};
      auto assignChannel = [&]<std::size_t I>() {
        constexpr ImageChannel channel = planeChannelType<I>();
        const auto &plane = std::get<I>(m_planes);
        if(plane.containsMaster(masterIndex)) {
          const auto rawValue = plane.atMaster(masterIndex);
          packed.template set<channel>(get<channel, ComponentT>(rawValue));
        } else {
          packed.template set<channel>(PixelTypeTraits<ComponentT, channel>::defaultValue);
        }
      };
      (assignChannel.template operator()<Is>(), ...);
      return packed;
    }

    template <typename ComponentT, std::size_t... Is>
    [[nodiscard]] auto sampleTypedPackedPixel(const Index<Dims> &masterIndex, std::index_sequence<Is...>) const
    {
      using PackedPixelT = Pixel<ComponentT, planeChannelType<Is>()...>;
      PackedPixelT packed {};
      auto assignChannel = [&]<std::size_t I>() {
        constexpr ImageChannel channel = planeChannelType<I>();
        const auto &plane = std::get<I>(m_planes);
        if(plane.containsMaster(masterIndex)) {
          const auto rawValue = plane.atMaster(masterIndex);
          packed.template set<channel>(get<channel, ComponentT>(rawValue));
        } else {
          packed.template set<channel>(PixelTypeTraits<ComponentT, channel>::defaultValue);
        }
      };
      (assignChannel.template operator()<Is>(), ...);
      return packed;
    }

    //! One channel of interpolated().
    template <typename CompT, std::size_t I>
    [[nodiscard]] CompT interpolatedChannel(const Index<Dims> &masterIndex) const
    {
      using PlaneT = std::tuple_element_t<I, std::tuple<PlaneTypes...>>;
      using PlaneValueT = typename PlaneT::value_type;
      constexpr ImageChannel channel = PlaneT::getChannelType();
      const auto &plane = std::get<I>(m_planes);
      constexpr bool fullResolution = [] {
        for(unsigned d = 0; d < Dims; ++d)
          if(PlaneT::getScale(d) != 1)
            return false;
        return true;
      }();
      if constexpr(fullResolution || Dims != 2) {
        if(!plane.containsMaster(masterIndex))
          return PixelTypeTraits<CompT, channel>::defaultValue;
        return get<channel, CompT>(plane.atMaster(masterIndex));
      } else {
        const auto &data = plane.data();
        if(data.range().empty())
          return PixelTypeTraits<CompT, channel>::defaultValue;
        const auto rows = detail::interpolationTaps(float(masterIndex[0]), PlaneT::getScale(0), PlaneT::sampleOffset(0), data.range(0).min(), data.range(0).max());
        const auto cols = detail::interpolationTaps(float(masterIndex[1]), PlaneT::getScale(1), PlaneT::sampleOffset(1), data.range(1).min(), data.range(1).max());
        float sum = 0.0f;
        for(const auto &rt : rows)
          for(const auto &ct : cols)
            if(rt.weight * ct.weight != 0.0f) {
              if constexpr(std::is_floating_point_v<CompT>)
                sum += rt.weight * ct.weight * float(get<channel, CompT>(data[rt.index][ct.index]));
              else
                sum += rt.weight * ct.weight * float(data[rt.index][ct.index]);
            }
        if constexpr(std::is_floating_point_v<CompT>) {
          return CompT(sum);
        } else if constexpr(std::is_integral_v<PlaneValueT>) {
          const auto v = PlaneValueT(std::clamp(std::floor(sum + 0.5f), float(std::numeric_limits<PlaneValueT>::lowest()), float(std::numeric_limits<PlaneValueT>::max())));
          return get<channel, CompT>(v);
        } else {
          return get<channel, CompT>(PlaneValueT(sum));
        }
      }
    }

    template <typename CompT, std::size_t... Is>
    [[nodiscard]] auto interpolatedImpl(const Index<Dims> &masterIndex, std::index_sequence<Is...>) const
    {
      Pixel<CompT, planeChannelType<Is>()...> packed;
      ((packed.template set<planeChannelType<Is>()>(interpolatedChannel<CompT, Is>(masterIndex))), ...);
      return packed;
    }

    std::tuple<PlaneTypes...> m_planes;
   };

  namespace detail
  {
    // Implementation helper for convertToPlanar that unpacks the channels from PixelT
    template <unsigned Dims, typename PixelT, std::size_t... Is>
    auto convertToPlanarImpl(const Array<PixelT, Dims> &packedArray, std::index_sequence<Is...>)
    {
      // Get the component type from the pixel
      using ComponentT = typename PixelT::value_type;

      // Create a planar image with appropriate plane types for each channel
      using PlanarType = PlanarImage<Dims, PixelPlane<ComponentT, Dims, PixelT::template getChannelAtIndex<Is>()>...>;

      // Create the planar image with the same range as the packed array
      PlanarType result(packedArray.range());

      // Extract data for each pixel
      for(auto it = packedArray.begin(); it != packedArray.end(); ++it) {
        const auto &pixel = *it;
        const auto &idx = it.index();

        // Simply extract values by index position and assign to the corresponding plane
        // Since both pixel and planes have the same component type, this is safe
        ((result.template plane<Is>()[idx] = pixel[Is]), ...);
      }

      return result;
    }

    // Implementation helper for convertToPacked that combines planar channels into a packed pixel array
    template <typename ComponentT, template <typename, ImageChannel...> class PixelT, unsigned Dims, typename PlanarT, ImageChannel... Channels>
    auto convertToPackedImpl(const PlanarT &planarImage, const IndexRange<Dims> &masterRange)
    {
      // Create the packed array with the same master range
      Array<PixelT<ComponentT, Channels...>, Dims> result(masterRange);
      for(auto it = result.begin(); it != result.end(); ++it) {
        const auto &idx = it.index();
        *it = planarImage.template createPackedPixel<PixelT, ComponentT, Channels...>(idx);
      }
      return result;
    }

    //! The YCbCr family of a planar image whose planes are a family's luma, cb and cr in that order, if it is one.
    template <typename... PlaneTypes>
    constexpr std::optional<YCbCrFamily> planarYCbCrFamily()
    {
      if constexpr(sizeof...(PlaneTypes) != 3) {
        return std::nullopt;
      } else {
        constexpr std::array<ImageChannel, 3> channels {PlaneTypes::getChannelType()...};
        constexpr auto family = ycbcrFamilyOf(channels[0]);
        if constexpr(!family.has_value()) {
          return std::nullopt;
        } else {
          using T = YCbCrTraits<*family>;
          if(channels[0] == T::luma && channels[1] == T::cb && channels[2] == T::cr)
            return family;
          return std::nullopt;
        }
      }
    }

    template <typename PackedPixelT, YCbCrFamily family, typename PlanarT>
    Array<PackedPixelT, 2> ycbcrToRgbRows(const PlanarT &planarImage);

    //! Planar to packed, row by row: each plane's row and column taps are worked out once, not per pixel through
    //! bounds-checked lookups (a 1080p 4:2:0 frame took ~2 s that way in a debug build). Subsampled planes are
    //! interpolated from where their samples are (PixelPlane::sampleOffset()). Each pixel is assembled from the planes
    //! and assigned, so any channel conversion (YCbCr to RGB, ...) applies.
    template <typename PackedPixelT, typename... PlaneTypes>
    Array<PackedPixelT, 2> convertToPackedRows(const PlanarImage<2, PlaneTypes...> &planarImage)
    {
      using SrcCompT = typename std::tuple_element_t<0, std::tuple<PlaneTypes...>>::value_type;
      using SrcPixelT = Pixel<SrcCompT, PlaneTypes::getChannelType()...>;
      constexpr std::size_t numPlanes = sizeof...(PlaneTypes);
      constexpr auto family = planarYCbCrFamily<PlaneTypes...>();
      if constexpr(family.has_value() && std::is_integral_v<SrcCompT>
                   && PackedPixelT::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>()) {
        return ycbcrToRgbRows<PackedPixelT, *family>(planarImage);
      }
      const auto range = planarImage.range();
      Array<PackedPixelT, 2> result(range);
      if(range.empty())
        return result;
      const int c0 = range.min(1);
      const int n = range.size(1);
      struct ColumnTaps {
        int a = 0;
        int b = 0;
        float f = 0.0f;
      };
      return [&]<std::size_t... Ps>(std::index_sequence<Ps...>) {
        // Per master column, the two samples of each plane's row to interpolate (offsets into the row) and weight.
        std::array<std::vector<ColumnTaps>, numPlanes> colTaps;
        auto makeColTaps = [&](const auto &plane) {
          using PlaneT = std::remove_cvref_t<decltype(plane)>;
          std::vector<ColumnTaps> taps(static_cast<std::size_t>(n));
          const auto &cr = plane.data().range(1);
          for(int i = 0; i < n; ++i) {
            const auto t = interpolationTaps(float(c0 + i), PlaneT::getScale(1), PlaneT::sampleOffset(1), cr.min(), cr.max());
            taps[std::size_t(i)] = {t[0].index - cr.min(), t[1].index - cr.min(), t[1].weight};
          }
          return taps;
        };
        ((colTaps[Ps] = makeColTaps(planarImage.template plane<Ps>())), ...);
        for(int r : range[0]) {
          std::array<const SrcCompT *, numPlanes> rowsA {};
          std::array<const SrcCompT *, numPlanes> rowsB {};
          std::array<float, numPlanes> rowF {};
          auto rowsOf = [&]<std::size_t P>() {
            using PlaneT = std::tuple_element_t<P, std::tuple<PlaneTypes...>>;
            const auto &data = planarImage.template plane<P>().data();
            const auto t = interpolationTaps(float(r), PlaneT::getScale(0), PlaneT::sampleOffset(0), data.range(0).min(), data.range(0).max());
            rowsA[P] = &data[t[0].index][data.range(1).min()];
            rowsB[P] = &data[t[1].index][data.range(1).min()];
            rowF[P] = t[1].weight;
          };
          (rowsOf.template operator()<Ps>(), ...);
          auto sample = [&]<std::size_t P>(int i) -> SrcCompT {
            using PlaneT = std::tuple_element_t<P, std::tuple<PlaneTypes...>>;
            const auto &ct = colTaps[P][std::size_t(i)];
            if constexpr(PlaneT::getScale(0) == 1 && PlaneT::getScale(1) == 1) {
              return rowsA[P][ct.a];
            } else {
              const float top = float(rowsA[P][ct.a]) + ct.f * (float(rowsA[P][ct.b]) - float(rowsA[P][ct.a]));
              const float bottom = float(rowsB[P][ct.a]) + ct.f * (float(rowsB[P][ct.b]) - float(rowsB[P][ct.a]));
              const float v = top + rowF[P] * (bottom - top);
              if constexpr(std::is_integral_v<SrcCompT>)
                return SrcCompT(std::clamp(std::floor(v + 0.5f), 0.0f, float(std::numeric_limits<SrcCompT>::max())));
              else
                return SrcCompT(v);
            }
          };
          PackedPixelT *out = &result[r][c0];
          for(int i = 0; i < n; ++i) {
            const SrcPixelT src(sample.template operator()<Ps>(i)...);
            assign(out[i], src);
          }
        }
        return result;
      }(std::make_index_sequence<numPlanes> {});
    }

    // NEW: helper for fully instantiated pixel types (e.g. PixelRGB8)
    template <unsigned Dims, typename PackedPixelT, typename PlanarT, std::size_t... Is>
    auto convertToPackedInstantiatedImpl(const PlanarT &planarImage, std::index_sequence<Is...>)
    {
      using ComponentT = typename PackedPixelT::value_type;
      if constexpr(Dims == 2 && std::is_integral_v<ComponentT>) {
        return convertToPackedRows<PackedPixelT>(planarImage);
      } else {
        Array<PackedPixelT, Dims> result(planarImage.range());
        for(auto it = result.begin(); it != result.end(); ++it) {
          const auto &idx = it.index();
          *it = planarImage.template createPackedPixel<Pixel, ComponentT,
                                                       PackedPixelT::template getChannelAtIndex<Is>()...>(idx);
        }
        return result;
      }
    }

    template <typename PlanarT>
    struct PlanarImageTraits;

    template <unsigned Dims, typename... PlaneTypes>
    struct PlanarImageTraits<PlanarImage<Dims, PlaneTypes...>> {
      static constexpr unsigned dimensions = Dims;
      using plane_tuple = std::tuple<PlaneTypes...>;
      using value_type = typename std::tuple_element_t<0, std::tuple<PlaneTypes...>>::value_type;
    };

    template <ImageChannel Channel, typename TupleT>
    struct TupleHasChannel;

    template <ImageChannel Channel, typename... PlaneTypes>
    struct TupleHasChannel<Channel, std::tuple<PlaneTypes...>> : std::bool_constant<((PlaneTypes::getChannelType() == Channel) || ...)> {};

    template <ImageChannel Channel, typename TupleT>
    inline constexpr bool TupleHasChannelV = TupleHasChannel<Channel, TupleT>::value;

    template <ImageChannel Channel, typename DestPlaneT, typename SrcPlaneT>
    void copyPlaneDataMatchingChannel(DestPlaneT &destPlane, const SrcPlaneT &srcPlane, const auto &masterRange)
    {
      using DestValueT = typename DestPlaneT::value_type;
      if constexpr(std::is_same_v<std::remove_cvref_t<decltype(masterRange)>, IndexRange<2>>) {
        // Resampled where the scales or sample positions differ (4:4:4 to 4:2:0, ...), not copied from the nearest.
        const auto &src = srcPlane.data();
        resamplePlane2D(destPlane, masterRange, {SrcPlaneT::getScale(0), SrcPlaneT::getScale(1)},
                        {SrcPlaneT::sampleOffset(0), SrcPlaneT::sampleOffset(1)}, src.range(),
                        [&src](int r, int c) { return float(get<Channel, float>(src[r][c])); },
                        [](float v) { return get<Channel, DestValueT>(v); });
        return;
      }
      bool missingCoverage = false;
      for(auto it = destPlane.data().begin(); it != destPlane.data().end(); ++it) {
        const auto &planeIndex = it.index();
        auto masterIndex = DestPlaneT::scale_type::planeToMaster(planeIndex);
        if(srcPlane.containsMaster(masterIndex)) {
          const auto &srcValue = srcPlane.atMaster(masterIndex);
          *it = get<Channel, DestValueT>(srcValue);
        } else {
          missingCoverage = true;
          *it = PixelTypeTraits<DestValueT, Channel>::defaultValue;
        }
      }
      if(missingCoverage) {
        SPDLOG_WARN("Planar conversion for channel {} used default values outside source coverage", toString(Channel));
      }
    }

    template <ImageChannel Channel, typename DestPlaneT, typename SrcPlanarT>
    void copyPlaneDataFromPacked(DestPlaneT &destPlane, const SrcPlanarT &srcPlanar)
    {
      using DestValueT = typename DestPlaneT::value_type;
      using SrcValueT = typename PlanarImageTraits<SrcPlanarT>::value_type;
      if constexpr(PlanarImageTraits<SrcPlanarT>::dimensions == 2) {
        // Each source plane resampled to this plane's samples (resampleTaps(): the samples themselves where they
        // are in the same places, a block average from full resolution, ...), then converted sample by sample.
        // (Interpolating every pixel first and averaging back down blurred chroma that didn't move: 1/8, 3/4, 1/8.)
        const auto &master = srcPlanar.range();
        const auto &dstRange = destPlane.data().range();
        if(dstRange.empty() || master.empty())
          return;
        using SrcTuple = typename PlanarImageTraits<SrcPlanarT>::plane_tuple;
        constexpr std::size_t numSrc = std::tuple_size_v<SrcTuple>;
        std::array<Array<float, 2>, numSrc> resampled;
        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
          auto one = [&]<std::size_t I>() {
            using SrcPlaneT = std::tuple_element_t<I, SrcTuple>;
            constexpr ImageChannel srcChannel = SrcPlaneT::getChannelType();
            const auto &src = srcPlanar.template plane<I>().data();
            // (At the destination's sample positions: the channel decides where its samples are.)
            PixelPlane<float, 2, Channel, DestPlaneT::getScale(0), DestPlaneT::getScale(1)> values(master, true);
            resamplePlane2D(values, master, {SrcPlaneT::getScale(0), SrcPlaneT::getScale(1)},
                            {SrcPlaneT::sampleOffset(0), SrcPlaneT::sampleOffset(1)}, src.range(),
                            [&src](int r, int c) { return float(get<srcChannel, float>(src[r][c])); },
                            [](float v) { return v; });
            resampled[I] = values.data();
          };
          (one.template operator()<Is>(), ...);
          for(int r : dstRange[0])
            for(int c : dstRange[1]) {
              Pixel<float, std::tuple_element_t<Is, SrcTuple>::getChannelType()...> pixel;
              ((pixel.template set<std::tuple_element_t<Is, SrcTuple>::getChannelType()>(resampled[Is][r][c])), ...);
              destPlane.data()[r][c] = get<Channel, DestValueT>(pixel);
            }
        }(std::make_index_sequence<numSrc>{});
        return;
      }
      bool missingCoverage = false;
      for(auto it = destPlane.data().begin(); it != destPlane.data().end(); ++it) {
        const auto &planeIndex = it.index();
        auto masterIndex = DestPlaneT::scale_type::planeToMaster(planeIndex);
        // A subsampled plane's first sample covers master pixels from before an image starting on an odd row or
        // column: use the sample's first pixel that is in the image.
        const auto &srcRange = srcPlanar.range();
        for(unsigned d = 0; d < 2; ++d) {
          if(masterIndex[d] < srcRange.min(d) && masterIndex[d] + DestPlaneT::scale_type::scale(d) > srcRange.min(d))
            masterIndex[d] = srcRange.min(d);
        }
        if(srcPlanar.range().contains(masterIndex)) {
          auto packed = srcPlanar.template cast<SrcValueT>(masterIndex);
          *it = get<Channel, DestValueT>(packed);
        } else {
          missingCoverage = true;
          *it = PixelTypeTraits<DestValueT, Channel>::defaultValue;
        }
      }
      if(missingCoverage) {
        SPDLOG_WARN("Planar conversion for channel {} via packed path used default values outside source coverage", toString(Channel));
      }
    }

    template <std::size_t DestIndex, typename DestPlanarT, typename SrcPlanarT>
    void convertSinglePlane(DestPlanarT &dest, const SrcPlanarT &src)
    {
      using DestPlaneRef = decltype(dest.template plane<DestIndex>());
      using DestPlaneT = std::remove_reference_t<DestPlaneRef>;
      constexpr ImageChannel channel = DestPlaneT::getChannelType();
      auto &destPlane = dest.template plane<DestIndex>();

      using SrcPlaneTuple = typename PlanarImageTraits<SrcPlanarT>::plane_tuple;
      if constexpr(TupleHasChannelV<channel, SrcPlaneTuple>) {
        const auto &srcPlane = src.template planeByChannel<channel>();
        copyPlaneDataMatchingChannel<channel>(destPlane, srcPlane, src.range());
      } else {
        SPDLOG_DEBUG("Planar conversion falling back to colour conversion for channel {}", toString(channel));
        copyPlaneDataFromPacked<channel>(destPlane, src);
      }
    }

    template <typename DestPlanarT, typename SrcPlanarT, std::size_t... DestIs>
    void convertMatchingPlanes(DestPlanarT &dest, const SrcPlanarT &src, std::index_sequence<DestIs...>)
    {
      (convertSinglePlane<DestIs>(dest, src), ...);
    }
   }// namespace detail

  //! Convert a packed pixel array to a planar image
  //! This generic implementation extracts channels from the pixel type and creates a corresponding planar image
  //! @tparam Dims The number of dimensions
  //! @tparam PixelT The packed pixel type (e.g., PixelRGB8)
  template <unsigned Dims, typename PixelT>
  auto convertToPlanar(const Array<PixelT, Dims> &packedArray)
  {
    // Use the channel_count from the Pixel class
    return detail::convertToPlanarImpl<Dims>(packedArray, std::make_index_sequence<PixelT::channel_count> {});
  }

  //! Convert a planar image to a packed pixel array
  //! @tparam ComponentT The component type to use for the packed pixel
  //! @tparam PixelT The packed pixel type template (e.g., PixelRGB)
  //! @tparam Channels The specific channels to include in the packed pixel
  //! @tparam Dims The number of dimensions
  //! @tparam PlanarT The planar image type
  //! @param planarImage The planar image to convert
  //! @param masterRange Optional master range to use for the result (defaults to planarImage.masterRange())
  //! @return A packed pixel array containing values from the planar image
  template <typename ComponentT, template <typename, ImageChannel...> class PixelT, ImageChannel... Channels, unsigned Dims, typename... PlaneTypes>
  auto convertToPacked(const PlanarImage<Dims, PlaneTypes...> &planarImage)
  {
    return detail::convertToPackedImpl<ComponentT, PixelT, Dims, PlanarImage<Dims, PlaneTypes...>, Channels...>(
      planarImage, planarImage.range());
  }

  // NEW: overload for already-instantiated pixel types (PixelRGB8 etc.)
  template <typename PackedPixelT, unsigned Dims, typename... PlaneTypes>
  auto convertToPacked(const PlanarImage<Dims, PlaneTypes...> &planarImage)
  {
    return detail::convertToPackedInstantiatedImpl<Dims, PackedPixelT, PlanarImage<Dims, PlaneTypes...>>(
      planarImage, std::make_index_sequence<PackedPixelT::channel_count> {});
  }

  //! Helper alias for 2D planar images (most common case)
  template <typename... PlaneTypes>
  using PlanarImage2D = PlanarImage<2, PlaneTypes...>;

  //! Planar YCbCr 4:4:4 (no subsampling) of a given family (matrix and range, see YCbCrFamily).
  template <typename ComponentT, YCbCrFamily family>
  using YCbCr444Image = PlanarImage2D<
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::luma, 1, 1>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cb, 1, 1>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cr, 1, 1>
    >;

  //! Planar YCbCr 4:2:2 (half horizontal chroma resolution; scales are (row, col)) of a given family.
  template <typename ComponentT, YCbCrFamily family>
  using YCbCr422Image = PlanarImage2D<
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::luma, 1, 1>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cb, 1, 2>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cr, 1, 2>
    >;

  //! Planar YCbCr 4:2:0 (half chroma resolution both ways) of a given family. HD video is usually
  //! YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>.
  template <typename ComponentT, YCbCrFamily family>
  using YCbCr420Image = PlanarImage2D<
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::luma, 1, 1>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cb, 2, 2>,
    PixelPlane<ComponentT, 2, YCbCrTraits<family>::cr, 2, 2>
    >;

  namespace detail
  {
    //! How a family stores Y'CbCr as CompT codes: y = (Y - yOffset) / yScale, c = (C - chromaZero) / cScale.
    template <typename CompT, YCbCrFamily family>
    struct YCbCrCoding {
      static constexpr float unit = float(std::numeric_limits<CompT>::max() + 1.0) / 256.0f;// 1 for 8 bits
      static constexpr bool limited = YCbCrTraits<family>::limited;
      static constexpr float yOffset = limited ? 16.0f * unit : 0.0f;
      static constexpr float yScale = limited ? 219.0f * unit : float(std::numeric_limits<CompT>::max());
      static constexpr float cScale = limited ? 224.0f * unit : float(std::numeric_limits<CompT>::max());
      static constexpr float chromaZero = 128.0f * unit;
    };

    //! Normalised Y'CbCr -> R'G'B' for a family's matrix (row-major 3x3).
    template <YCbCrFamily family>
    constexpr std::array<float, 9> ycbcrToRgbMatrix()
    {
      using T = YCbCrTraits<family>;
      const float kg = 1.0f - T::kr - T::kb;
      return {1.0f, 0.0f, 2.0f * (1.0f - T::kr),
              1.0f, -2.0f * (1.0f - T::kb) * T::kb / kg, -2.0f * (1.0f - T::kr) * T::kr / kg,
              1.0f, 2.0f * (1.0f - T::kb), 0.0f};
    }

    //! Normalised R'G'B' -> Y'CbCr for a family's matrix.
    template <YCbCrFamily family>
    constexpr std::array<float, 9> rgbToYcbcrMatrix()
    {
      using T = YCbCrTraits<family>;
      const float kg = 1.0f - T::kr - T::kb;
      const float sb = 2.0f * (1.0f - T::kb);
      const float sr = 2.0f * (1.0f - T::kr);
      return {T::kr, kg, T::kb,
              -T::kr / sb, -kg / sb, (1.0f - T::kb) / sb,
              (1.0f - T::kr) / sr, -kg / sr, -T::kb / sr};
    }

    constexpr std::array<float, 9> multiply(const std::array<float, 9> &a, const std::array<float, 9> &b)
    {
      std::array<float, 9> r {};
      for(int i = 0; i < 3; ++i)
        for(int j = 0; j < 3; ++j)
          for(int k = 0; k < 3; ++k)
            r[std::size_t(i * 3 + j)] += a[std::size_t(i * 3 + k)] * b[std::size_t(k * 3 + j)];
      return r;
    }

    template <typename CompT>
    inline CompT clampCode(float v)
    {
      return CompT(std::clamp(v + 0.5f, 0.0f, float(std::numeric_limits<CompT>::max())));
    }
  }// namespace detail

  namespace detail
  {
    //! @brief RGB to YCbCr planes of a family, a row at a time. rgbRow(r, red, green, blue) fills normalised (0..1)
    //! R'G'B' for image row r, columns master.min(1).. Luma from each pixel; chroma at each chroma sample from the
    //! pixels it stands for (resampleTaps(): a block average where samples are centred, 1-2-1 where co-sited).
    template <YCbCrFamily family, typename DstPlanarT, typename RgbRowT>
    void rgbToYCbCrRows(DstPlanarT &dst, const IndexRange<2> &master, RgbRowT &&rgbRow)
    {
      using CompT = typename std::remove_cvref_t<decltype(dst.template plane<0>())>::value_type;
      using ChromaT = std::remove_cvref_t<decltype(dst.template plane<1>())>;
      static_assert(std::is_same_v<CompT, typename ChromaT::value_type>, "rgbToYCbCrRows: one component type");
      using D = YCbCrCoding<CompT, family>;
      constexpr auto m = rgbToYcbcrMatrix<family>();
      dst = DstPlanarT(master);
      if(master.empty())
        return;
      auto code = [](float v) {
        if constexpr(std::is_integral_v<CompT>) {
          int i = int(roundSmall(v));
          i = i < 0 ? 0 : i;
          i = i > int(std::numeric_limits<CompT>::max()) ? int(std::numeric_limits<CompT>::max()) : i;
          return CompT(i);
        } else {
          return CompT(v);
        }
      };
      const int c0 = master.min(1);
      const auto n = std::size_t(master.size(1));
      std::vector<float> red(n), green(n), blue(n), cbRow(n), crRow(n);
      auto &lumaData = dst.template plane<0>().data();
      auto &cbData = dst.template plane<1>().data();
      auto &crData = dst.template plane<2>().data();
      const auto &cRange = cbData.range();
      std::vector<std::vector<SampleTap>> colTaps;
      for(int j : cRange[1])
        colTaps.push_back(resampleTaps(j, ChromaT::getScale(1), ChromaT::sampleOffset(1), 1, 0.0f, master.min(1), master.max(1),
                                       master.min(1), master.max(1)));
      // Image rows in chroma row order: each chroma row's taps (vertical siting is always centred, so each image
      // row belongs to one chroma row).
      for(int i : cRange[0]) {
        const auto rowTaps = resampleTaps(i, ChromaT::getScale(0), ChromaT::sampleOffset(0), 1, 0.0f, master.min(0),
                                          master.max(0), master.min(0), master.max(0));
        std::fill(cbRow.begin(), cbRow.end(), 0.0f);
        std::fill(crRow.begin(), crRow.end(), 0.0f);
        for(const auto &rt : rowTaps) {
          rgbRow(rt.index, red.data(), green.data(), blue.data());
          CompT *luma = &lumaData[rt.index][c0];
          const float w = rt.weight;
          for(std::size_t k = 0; k < n; ++k) {
            const float r = red[k], g = green[k], b = blue[k];
            luma[k] = code(D::yOffset + D::yScale * (m[0] * r + m[1] * g + m[2] * b));
            cbRow[k] += w * (m[3] * r + m[4] * g + m[5] * b);
            crRow[k] += w * (m[6] * r + m[7] * g + m[8] * b);
          }
        }
        std::size_t k = 0;
        for(int j : cRange[1]) {
          float cb = 0.0f, cr = 0.0f;
          for(const auto &ct : colTaps[k]) {
            cb += ct.weight * cbRow[std::size_t(ct.index - c0)];
            cr += ct.weight * crRow[std::size_t(ct.index - c0)];
          }
          ++k;
          cbData[i][j] = code(D::chromaZero + D::cScale * cb);
          crData[i][j] = code(D::chromaZero + D::cScale * cr);
        }
      }
    }

    //! True if the planar image has full-resolution red, green and blue planes, and no others.
    template <typename... PlaneTypes>
    constexpr bool isFullResolutionRgb()
    {
      if constexpr(sizeof...(PlaneTypes) != 3) {
        return false;
      } else {
        bool red = false, green = false, blue = false, full = true;
        ((red |= PlaneTypes::getChannelType() == ImageChannel::Red), ...);
        ((green |= PlaneTypes::getChannelType() == ImageChannel::Green), ...);
        ((blue |= PlaneTypes::getChannelType() == ImageChannel::Blue), ...);
        ((full &= PlaneTypes::getScale(0) == 1 && PlaneTypes::getScale(1) == 1), ...);
        return red && green && blue && full;
      }
    }

    //! @brief YCbCr planes to packed RGB, a row at a time: chroma interpolated between rows at chroma resolution,
    //! then to each pixel, then a colour loop the compiler vectorises. (Per pixel through Pixel conversions it
    //! took 14 ms for a 720p JPEG-style 4:2:0 image, 27 ms for video's.)
    template <typename PackedPixelT, YCbCrFamily family, typename PlanarT>
    Array<PackedPixelT, 2> ycbcrToRgbRows(const PlanarT &planarImage)
    {
      using CompT = typename std::remove_cvref_t<decltype(planarImage.template plane<0>())>::value_type;
      using ChromaT = std::remove_cvref_t<decltype(planarImage.template plane<1>())>;
      using OutT = typename PackedPixelT::value_type;
      using C = YCbCrCoding<CompT, family>;
      constexpr auto m = ycbcrToRgbMatrix<family>();
      static constexpr float outMax = std::is_integral_v<OutT> ? float(std::numeric_limits<OutT>::max()) : 1.0f;
      const auto range = planarImage.range();
      // Every channel is set below (red, green, blue, and alpha if there is one), so the new array isn't zeroed first.
      static_assert(PackedPixelT::channel_count == 3 + (PackedPixelT::template hasChannel<ImageChannel::Alpha>() ? 1 : 0));
      Array<PackedPixelT, 2> result(range, uninitialised);
      if(range.empty())
        return result;
      const auto &lumaPlane = planarImage.template plane<0>().data();
      const auto &cbPlane = planarImage.template plane<1>().data();
      const auto &crPlane = planarImage.template plane<2>().data();
      const int c0 = range.min(1);
      const auto n = std::size_t(range.size(1));
      const int cMin = cbPlane.range(1).min();
      const int cMax = cbPlane.range(1).max();
      const auto cCount = std::size_t(cbPlane.range(1).size());
      std::vector<std::array<SampleTap, 2>> colTaps(n);
      for(std::size_t i = 0; i < n; ++i)
        colTaps[i] = interpolationTaps(float(c0 + int(i)), ChromaT::getScale(1), ChromaT::sampleOffset(1), cMin, cMax);
      std::vector<float> rowCb(cCount), rowCr(cCount), cbs(n), crs(n), ys(n);
      for(int r : range[0]) {
        // Chroma of this row, normalised, at chroma resolution.
        const auto rt = interpolationTaps(float(r), ChromaT::getScale(0), ChromaT::sampleOffset(0), cbPlane.range(0).min(), cbPlane.range(0).max());
        const CompT *cbA = &cbPlane[rt[0].index][cMin];
        const CompT *cbB = &cbPlane[rt[1].index][cMin];
        const CompT *crA = &crPlane[rt[0].index][cMin];
        const CompT *crB = &crPlane[rt[1].index][cMin];
        for(std::size_t j = 0; j < cCount; ++j) {
          rowCb[j] = (rt[0].weight * float(cbA[j]) + rt[1].weight * float(cbB[j]) - C::chromaZero) / C::cScale;
          rowCr[j] = (rt[0].weight * float(crA[j]) + rt[1].weight * float(crB[j]) - C::chromaZero) / C::cScale;
        }
        // ... at each pixel.
        for(std::size_t i = 0; i < n; ++i) {
          const auto &t = colTaps[i];
          const auto a = std::size_t(t[0].index - cMin);
          const auto b = std::size_t(t[1].index - cMin);
          cbs[i] = t[0].weight * rowCb[a] + t[1].weight * rowCb[b];
          crs[i] = t[0].weight * rowCr[a] + t[1].weight * rowCr[b];
        }
        const CompT *luma = &lumaPlane[r][c0];
        for(std::size_t i = 0; i < n; ++i)
          ys[i] = (float(luma[i]) - C::yOffset) / C::yScale;
        PackedPixelT *out = &result[r][c0];
        auto code = [](float v) {
          if constexpr(std::is_integral_v<OutT>) {
            // Rounded, then clamped as an integer: the same result as clamping first, but conditional moves rather
            // than branches, which mispredict on real images (9.5 ms instead of 3.3 at 720p).
            int i = int(roundSmall(v * outMax));
            i = i < 0 ? 0 : i;
            i = i > int(outMax) ? int(outMax) : i;
            return OutT(i);
          } else {
            return OutT(std::min(std::max(v, 0.0f), 1.0f));
          }
        };
        for(std::size_t i = 0; i < n; ++i) {
          const float y = ys[i];
          out[i].template set<ImageChannel::Red>(code(y + m[2] * crs[i]));
          out[i].template set<ImageChannel::Green>(code(y + m[4] * cbs[i] + m[5] * crs[i]));
          out[i].template set<ImageChannel::Blue>(code(y + m[7] * cbs[i]));
          if constexpr(PackedPixelT::template hasChannel<ImageChannel::Alpha>())
            out[i].template set<ImageChannel::Alpha>(PixelTypeTraits<OutT, ImageChannel::Alpha>::defaultValue);
        }
      }
      return result;
    }
  }// namespace detail

  //! Byte order of packed 4:2:2 YCbCr, two pixels in four bytes.
  enum class Packed422Order
  {
    YUYV,//!< Y0 Cb Y1 Cr (V4L2 YUYV, FFmpeg yuyv422, PixelYUYV8)
    UYVY //!< Cb Y0 Cr Y1 (FFmpeg uyvy422, PixelUYVY8)
  };

  //! @brief Packed 4:2:2 YCbCr bytes to packed RGB (PixelRGB8, PixelBGR8, PixelRGBA8, ...) in 'family's matrix and
  //! range. 'dst' must already have the image's range: rows of 'data' are 'stride' bytes apart, each starting with
  //! (width + 1) / 2 pairs. Each pixel's chroma is interpolated from where the samples are: in line with the left
  //! pixel of each pair ('chromaLeft', video's way) or centred between them (JPEG's); the default is the family's
  //! (chromaCositedLeft()). The steps each run over whole rows, which the compiler vectorises: about 1.4 ms for
  //! 1280x720 on x86-64 at -O3, against 3 ms per pixel through PixelYUV8, which also gave odd pixels their left
  //! neighbour's chroma.
  template <YCbCrFamily family, typename PackedPixelT>
  void packed422ToRgb(Array<PackedPixelT, 2> &dst, std::span<const uint8_t> data, std::ptrdiff_t stride, Packed422Order order,
                      bool chromaLeft = chromaCositedLeft(family))
  {
    using OutT = typename PackedPixelT::value_type;
    static_assert(std::is_same_v<OutT, uint8_t>, "packed422ToRgb: 8 bit output");
    using C = detail::YCbCrCoding<uint8_t, family>;
    constexpr auto m = detail::ycbcrToRgbMatrix<family>();
    const auto range = dst.range();
    if(range.empty())
      return;
    const auto width = std::size_t(range.size(1));
    const auto pairs = (width + 1) / 2;
    const auto rows = std::size_t(range.size(0));
    if(stride < std::ptrdiff_t(pairs * 4) || data.size() < (rows - 1) * std::size_t(stride) + pairs * 4)
      throw std::invalid_argument("packed422ToRgb: data too small for the image");
    const std::size_t yAt = order == Packed422Order::YUYV ? 0 : 1;
    const std::size_t cbAt = order == Packed422Order::YUYV ? 1 : 0;
    // Normalised to 0..255 output codes, with the rounding offset folded into luma.
    constexpr float yScale = 255.0f / C::yScale;
    constexpr float cScale = 255.0f / C::cScale;
    constexpr float rCr = m[2] * cScale, gCb = m[4] * cScale, gCr = m[5] * cScale, bCb = m[7] * cScale;
    // The weight of the pair's own chroma sample for the left and right pixels of each pair; the rest comes from the
    // previous pair's (left) or the next pair's (right).
    const float leftOwn = chromaLeft ? 1.0f : 0.75f;
    const float rightOwn = chromaLeft ? 0.5f : 0.75f;
    std::vector<float> ys(width), cbs(width), crs(width), pairCb(pairs), pairCr(pairs);
    std::vector<uint8_t> red(width), green(width), blue(width);
    auto code = [](float v) {
      int i = int(v);// v >= 0 rounds, as 0.5 is in it; below 0 clamps
      i = i < 0 ? 0 : i;
      i = i > 255 ? 255 : i;
      return uint8_t(i);
    };
    std::size_t row = 0;
    for(int r : range[0]) {
      const uint8_t *src = data.data() + row++ * std::size_t(stride);
      for(std::size_t i = 0; i < width; ++i)
        ys[i] = (float(src[2 * i + yAt]) - C::yOffset) * yScale + 0.5f;
      for(std::size_t k = 0; k < pairs; ++k) {
        pairCb[k] = float(src[4 * k + cbAt]) - C::chromaZero;
        pairCr[k] = float(src[4 * k + cbAt + 2]) - C::chromaZero;
      }
      for(std::size_t k = 0; k < pairs; ++k) {
        const std::size_t prev = k > 0 ? k - 1 : 0;
        const std::size_t next = k + 1 < pairs ? k + 1 : k;
        cbs[2 * k] = leftOwn * pairCb[k] + (1.0f - leftOwn) * pairCb[prev];
        crs[2 * k] = leftOwn * pairCr[k] + (1.0f - leftOwn) * pairCr[prev];
        if(2 * k + 1 < width) {
          cbs[2 * k + 1] = rightOwn * pairCb[k] + (1.0f - rightOwn) * pairCb[next];
          crs[2 * k + 1] = rightOwn * pairCr[k] + (1.0f - rightOwn) * pairCr[next];
        }
      }
      for(std::size_t i = 0; i < width; ++i) {
        const float y = ys[i], cb = cbs[i], cr = crs[i];
        red[i] = code(y + rCr * cr);
        green[i] = code(y + gCb * cb + gCr * cr);
        blue[i] = code(y + bCb * cb);
      }
      PackedPixelT *out = &dst[r][range.min(1)];
      for(std::size_t i = 0; i < width; ++i) {
        out[i].template set<ImageChannel::Red>(red[i]);
        out[i].template set<ImageChannel::Green>(green[i]);
        out[i].template set<ImageChannel::Blue>(blue[i]);
        if constexpr(PackedPixelT::template hasChannel<ImageChannel::Alpha>())
          out[i].template set<ImageChannel::Alpha>(PixelTypeTraits<OutT, ImageChannel::Alpha>::defaultValue);
      }
    }
  }

  namespace detail
  {
    //! moveOrigin() and moveChromaSamples(): every plane's samples interpolated at their positions in the image
    //! moved by 'shift', from where they are ('actual', as moveChromaSamples(), or where the type puts them).
    template <typename PlanarT>
    PlanarT relocatedPlanes(const PlanarT &image, const Index<2> &shift, const std::optional<std::array<float, 2>> &actual)
    {
    const auto range = image.range();
    PlanarT result(range + shift);
    if(range.empty())
      return result;
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      auto one = [&]<std::size_t I>() {
        using PlaneT = std::remove_cvref_t<decltype(image.template plane<I>())>;
        const auto &src = image.template plane<I>().data();
        auto &dst = result.template plane<I>().data();
        std::array<std::vector<std::array<detail::SampleTap, 2>>, 2> taps;
        for(unsigned d = 0; d < 2; ++d)
          for(int p : dst.range(d)) {
            // Where sample p is in the new image, in the old one's coordinates, and where the old samples are.
            const float at = float(p * PlaneT::getScale(d)) + PlaneT::sampleOffset(d) - float(shift[d]);
            const float from = actual.has_value() ? (*actual)[d] * float(PlaneT::getScale(d) - 1) : PlaneT::sampleOffset(d);
            taps[d].push_back(detail::interpolationTaps(at, PlaneT::getScale(d), from, src.range(d).min(), src.range(d).max()));
          }
        using ValueT = typename PlaneT::value_type;
        // Samples that don't move (luma always; chroma where it already is): copied, or shared when the range is the
        // same. A 4K frame's luma was interpolated sample by sample.
        std::array<int, 2> offset {0, 0};
        auto unmoved = [&](unsigned d) {
          std::size_t k = 0;
          for(int p : dst.range(d)) {
            const auto &t = taps[d][k++];
            const int at = t[0].weight == 1.0f && t[1].weight == 0.0f ? t[0].index : (t[1].weight == 1.0f && t[0].weight == 0.0f ? t[1].index : INT_MIN);
            if(at == INT_MIN || (k > 1 && at - p != offset[d]))
              return false;
            offset[d] = at - p;
          }
          return true;
        };
        if(unmoved(0) && unmoved(1)) {
          if(offset[0] == 0 && offset[1] == 0 && dst.range() == src.range()) {
            dst = src;
            return;
          }
          for(int r : dst.range(0))
            std::copy_n(&src[r + offset[0]][dst.range(1).min() + offset[1]], dst.range(1).size(), &dst[r][dst.range(1).min()]);
          return;
        }
        // Separable: each output row from its (up to two) source rows, then along the row.
        const int srcMin = src.range(1).min();
        std::vector<float> row(std::size_t(src.range(1).size()));
        std::size_t i = 0;
        for(int r : dst.range(0)) {
          const auto &rt = taps[0][i++];
          std::fill(row.begin(), row.end(), 0.0f);
          for(const auto &a : rt) {
            if(a.weight == 0.0f)
              continue;
            const ValueT *in = &src[a.index][srcMin];
            for(std::size_t x = 0; x < row.size(); ++x)
              row[x] += a.weight * float(in[x]);
          }
          std::size_t j = 0;
          ValueT *out = &dst[r][dst.range(1).min()];
          for(int c = dst.range(1).min(); c <= dst.range(1).max(); ++c) {
            const auto &ct = taps[1][j++];
            const float sum = ct[0].weight * row[std::size_t(ct[0].index - srcMin)] + ct[1].weight * row[std::size_t(ct[1].index - srcMin)];
            if constexpr(std::is_integral_v<ValueT>)
              out[c - dst.range(1).min()] = ValueT(std::clamp(std::floor(sum + 0.5f), float(std::numeric_limits<ValueT>::lowest()), float(std::numeric_limits<ValueT>::max())));
            else
              out[c - dst.range(1).min()] = ValueT(sum);
          }
        }
      };
      (one.template operator()<Is>(), ...);
    }(std::make_index_sequence<PlanarT::planeCount()>{});
    return result;
  }
  }// namespace detail

  //! @brief The same image with its range starting at 'origin': every plane's samples where the type puts them
  //! for the new range. Moved by an amount the subsampling divides (an even one for 4:2:0), the samples are copied;
  //! otherwise subsampled planes are interpolated at their new positions (the chroma grid moves with the origin).
  //! For writers whose frames start at (0, 0), and the like.
  template <typename PlanarT>
  PlanarT moveOrigin(const PlanarT &image, const Index<2> &origin)
  {
    return detail::relocatedPlanes(image, origin - image.range().min(), std::nullopt);
  }

  //! @brief An image whose subsampled planes' samples are somewhere other than where its type puts them (a video
  //! file tagged with another chroma location), with the samples interpolated to where the type puts them.
  //! 'actual' says where they are, along each dimension, as a fraction of the space between the first pixel a
  //! sample covers and the last: 0 for co-sited (left, top), 0.5 for centred, 1 for the last (bottom).
  template <typename PlanarT>
  PlanarT moveChromaSamples(const PlanarT &image, const std::array<float, 2> &actual)
  {
    return detail::relocatedPlanes(image, Index<2>(0, 0), actual);
  }


  //! @brief Convert a planar YCbCr image between families (matrix and/or range), plane by plane.
  //! Much faster than the general per-pixel conversion: a range change is one multiply-add per sample, and a
  //! matrix change converts chroma at chroma resolution (new chroma depends only on the old chroma) and luma
  //! from each pixel's luma and its chroma interpolated there. Between families whose chroma samples are in
  //! different places (JPEG's and video's), the samples are moved as the general conversion would.
  //! Both images must have the same subsampling and component type.
  template <typename CompT, YCbCrFamily dstFamily, YCbCrFamily srcFamily, typename DstPlanarT, typename SrcPlanarT>
  void convertYCbCrFamily(DstPlanarT &dst, const SrcPlanarT &src)
  {
    using S = detail::YCbCrCoding<CompT, srcFamily>;
    using D = detail::YCbCrCoding<CompT, dstFamily>;
    using SrcChromaT = std::remove_cvref_t<decltype(src.template plane<1>())>;
    using DstChromaT = std::remove_cvref_t<decltype(dst.template plane<1>())>;
    static_assert(SrcChromaT::getScale(0) == DstChromaT::getScale(0) && SrcChromaT::getScale(1) == DstChromaT::getScale(1),
                  "convertYCbCrFamily: both images must have the same subsampling");
    // Normalised source to normalised destination; the first column is (1, 0, 0) (grey stays grey).
    constexpr auto m = detail::multiply(detail::rgbToYcbcrMatrix<dstFamily>(), detail::ycbcrToRgbMatrix<srcFamily>());
    const auto master = src.range();
    dst = DstPlanarT(master);
    if(master.empty())
      return;
    const auto &srcY = src.template plane<0>().data();
    const auto &srcCb = src.template plane<1>().data();
    const auto &srcCr = src.template plane<2>().data();
    auto &dstY = dst.template plane<0>().data();
    auto &dstCb = dst.template plane<1>().data();
    auto &dstCr = dst.template plane<2>().data();
    const int cMin = srcCb.range(1).min();
    const int cMax = srcCb.range(1).max();
    const int cCount = srcCb.range(1).size();
    // Where the chroma samples are can differ (JPEG's centred, video's in line with the left pixel): each
    // destination sample from the source's, as the general conversion filters them (0.75/0.25 one way,
    // 0.3125/0.625/0.0625 the other). Rows are in the same place in every family.
    std::vector<std::vector<detail::SampleTap>> colTaps;
    colTaps.reserve(std::size_t(cCount));
    for(int j = cMin; j <= cMax; ++j)
      colTaps.push_back(detail::resampleTaps(j, DstChromaT::getScale(1), DstChromaT::sampleOffset(1), SrcChromaT::getScale(1),
                                             SrcChromaT::sampleOffset(1), cMin, cMax, master.min(1), master.max(1)));
    std::vector<float> rowCb(static_cast<std::size_t>(cCount));
    std::vector<float> rowCr(static_cast<std::size_t>(cCount));
    for(int r : srcCb.range(0)) {
      const CompT *sCb = &srcCb[r][cMin];
      const CompT *sCr = &srcCr[r][cMin];
      CompT *dCb = &dstCb[r][cMin];
      CompT *dCr = &dstCr[r][cMin];
      for(int i = 0; i < cCount; ++i) {
        float cbCode = 0.0f;
        float crCode = 0.0f;
        for(const auto &t : colTaps[std::size_t(i)]) {
          cbCode += t.weight * float(sCb[t.index - cMin]);
          crCode += t.weight * float(sCr[t.index - cMin]);
        }
        const float cb = (cbCode - S::chromaZero) / S::cScale;
        const float cr = (crCode - S::chromaZero) / S::cScale;
        dCb[i] = detail::clampCode<CompT>(D::chromaZero + D::cScale * (m[4] * cb + m[5] * cr));
        dCr[i] = detail::clampCode<CompT>(D::chromaZero + D::cScale * (m[7] * cb + m[8] * cr));
      }
    }
    // Luma: a matrix change mixes in the chroma at each pixel, interpolated from where the source's samples are.
    const bool sameMatrix = m[1] == 0.0f && m[2] == 0.0f;
    const int yMin = srcY.range(1).min();
    const int yCount = srcY.range(1).size();
    std::vector<std::array<detail::SampleTap, 2>> pixelTaps;
    if(!sameMatrix) {
      pixelTaps.reserve(std::size_t(yCount));
      for(int i = 0; i < yCount; ++i)
        pixelTaps.push_back(detail::interpolationTaps(float(yMin + i), SrcChromaT::getScale(1), SrcChromaT::sampleOffset(1), cMin, cMax));
    }
    const auto &cRows = srcCb.range(0);
    for(int r : srcY.range(0)) {
      const CompT *sY = &srcY[r][yMin];
      CompT *dY = &dstY[r][yMin];
      if(sameMatrix) {
        for(int i = 0; i < yCount; ++i)
          dY[i] = detail::clampCode<CompT>(D::yOffset + D::yScale * ((float(sY[i]) - S::yOffset) / S::yScale));
        continue;
      }
      // This row's chroma, interpolated between chroma rows.
      const auto rt = detail::interpolationTaps(float(r), SrcChromaT::getScale(0), SrcChromaT::sampleOffset(0), cRows.min(), cRows.max());
      const CompT *cbA = &srcCb[rt[0].index][cMin];
      const CompT *cbB = &srcCb[rt[1].index][cMin];
      const CompT *crA = &srcCr[rt[0].index][cMin];
      const CompT *crB = &srcCr[rt[1].index][cMin];
      for(int j = 0; j < cCount; ++j) {
        rowCb[std::size_t(j)] = rt[0].weight * float(cbA[j]) + rt[1].weight * float(cbB[j]);
        rowCr[std::size_t(j)] = rt[0].weight * float(crA[j]) + rt[1].weight * float(crB[j]);
      }
      for(int i = 0; i < yCount; ++i) {
        const auto &ct = pixelTaps[std::size_t(i)];
        const auto a = std::size_t(ct[0].index - cMin);
        const auto b = std::size_t(ct[1].index - cMin);
        const float cb = (ct[0].weight * rowCb[a] + ct[1].weight * rowCb[b] - S::chromaZero) / S::cScale;
        const float cr = (ct[0].weight * rowCr[a] + ct[1].weight * rowCr[b] - S::chromaZero) / S::cScale;
        const float y = (float(sY[i]) - S::yOffset) / S::yScale + m[1] * cb + m[2] * cr;
        dY[i] = detail::clampCode<CompT>(D::yOffset + D::yScale * y);
      }
    }
  }

  //! YUV 4:4:4 planar image: full range BT.601 YCbCr, RAVL2's default YUV (as JPEG).
  template <typename ComponentT>
  using YUV444Image = YCbCr444Image<ComponentT, YCbCrFamily::BT601>;

  //! YUV 4:2:2 planar image: full range BT.601 YCbCr.
  template <typename ComponentT>
  using YUV422Image = YCbCr422Image<ComponentT, YCbCrFamily::BT601>;

  //! YUV 4:2:0 planar image: full range BT.601 YCbCr.
  template <typename ComponentT>
  using YUV420Image = YCbCr420Image<ComponentT, YCbCrFamily::BT601>;

  //! Helper type for creating RGB planar images
  template <typename ComponentT>
  using RGBPlanarImage = PlanarImage2D<
    PixelPlane<ComponentT, 2, ImageChannel::Red>,  // R plane
    PixelPlane<ComponentT, 2, ImageChannel::Green>,// G plane
    PixelPlane<ComponentT, 2, ImageChannel::Blue>  // B plane
    >;

  //! Helper type for creating RGBA planar images
  template <typename ComponentT>
  using RGBAPlanarImage = PlanarImage2D<
    PixelPlane<ComponentT, 2, ImageChannel::Red>,  // R plane
    PixelPlane<ComponentT, 2, ImageChannel::Green>,// G plane
    PixelPlane<ComponentT, 2, ImageChannel::Blue>, // B plane
    PixelPlane<ComponentT, 2, ImageChannel::Alpha> // A plane
    >;

  //! Example for a 3D volume with planar color channels
  template <typename ComponentT>
  using RGBVolumeImage = PlanarImage<3,
                                     PixelPlane<ComponentT, 3, ImageChannel::Red>,  // R volume
                                     PixelPlane<ComponentT, 3, ImageChannel::Green>,// G volume
                                     PixelPlane<ComponentT, 3, ImageChannel::Blue>  // B volume
                                     >;

  //! Clone a PlanarImage by deep-copying all planes
  //! This is useful for releasing references to capture device buffers
  //! @tparam Dims The number of dimensions
  //! @tparam PlaneTypes The types of planes in the image
  //! @param img The planar image to clone
  //! @return A new PlanarImage with all planes deep-copied
  template <unsigned Dims, typename... PlaneTypes>
  [[nodiscard]] auto clone(const PlanarImage<Dims, PlaneTypes...> &img)
  {
    PlanarImage<Dims, PlaneTypes...> result;

    // Clone each plane individually using a fold expression
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      ((result.template plane<Is>().data() = clone(img.template plane<Is>().data())), ...);
    }(std::make_index_sequence<sizeof...(PlaneTypes)>{});

    return result;
  }

  //! Convert a planar image to a packed one.
  template <typename DestPixelT, unsigned Dims, typename... PlaneTypes>
  void convert(Array<DestPixelT,Dims> &dest,const PlanarImage<Dims, PlaneTypes...> &src)
  {
    dest = convertToPacked<DestPixelT, Dims, PlaneTypes...>(src);
  }

  //! Convert a packed image to a planar one.
  //! This doesn't deal with colour and type conversions yet.
  template <typename SrcPixelT, unsigned Dims, typename... PlaneTypes>
  void convert(PlanarImage<Dims, PlaneTypes...> &dest, const Array<SrcPixelT,Dims> &src)
  {
    constexpr auto family = detail::planarYCbCrFamily<PlaneTypes...>();
    if constexpr(Dims == 2 && family.has_value()
                 && SrcPixelT::template hasChannels<ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>()) {
      // RGB to a YCbCr family directly (4:2:0 from RGB8: chroma averaged where its samples are).
      const int c0 = src.range(1).min();
      detail::rgbToYCbCrRows<*family>(dest, src.range(), [&src, c0](int r, float *red, float *green, float *blue) {
        const SrcPixelT *row = &src[r][c0];
        const auto n = std::size_t(src.range(1).size());
        for(std::size_t i = 0; i < n; ++i) {
          red[i] = ColorConversion::channelAsFloat<ImageChannel::Red>(row[i]);
          green[i] = ColorConversion::channelAsFloat<ImageChannel::Green>(row[i]);
          blue[i] = ColorConversion::channelAsFloat<ImageChannel::Blue>(row[i]);
        }
      });
    } else if constexpr(std::is_same_v<decltype(convertToPlanar(src)), PlanarImage<Dims, PlaneTypes...>>) {
      dest = convertToPlanar(src);
    } else {
      convert(dest, convertToPlanar(src));
    }
  }

  //! Convert between planar images with potentially different component types.
  //! Channels missing in the source are filled with channel defaults.
  template <unsigned Dims, typename... DestPlaneTypes, typename... SrcPlaneTypes>
  void convert(PlanarImage<Dims, DestPlaneTypes...> &dest, const PlanarImage<Dims, SrcPlaneTypes...> &src)
  {
    constexpr auto dstFamily = detail::planarYCbCrFamily<DestPlaneTypes...>();
    constexpr auto srcFamily = detail::planarYCbCrFamily<SrcPlaneTypes...>();
    using DstCompT = typename std::tuple_element_t<0, std::tuple<DestPlaneTypes...>>::value_type;
    using SrcCompT = typename std::tuple_element_t<0, std::tuple<SrcPlaneTypes...>>::value_type;
    if constexpr(Dims == 2 && dstFamily.has_value() && srcFamily.has_value() && std::is_same_v<DstCompT, SrcCompT>
                 && std::is_integral_v<DstCompT>) {
      using DstChromaT = std::tuple_element_t<1, std::tuple<DestPlaneTypes...>>;
      using SrcChromaT = std::tuple_element_t<1, std::tuple<SrcPlaneTypes...>>;
      if constexpr(DstChromaT::getScale(0) == SrcChromaT::getScale(0) && DstChromaT::getScale(1) == SrcChromaT::getScale(1)) {
        // Between YCbCr families with the same subsampling: plane by plane.
        convertYCbCrFamily<DstCompT, *dstFamily, *srcFamily>(dest, src);
        return;
      }
    }
    if constexpr(Dims == 2 && dstFamily.has_value() && detail::isFullResolutionRgb<SrcPlaneTypes...>()) {
      const int c0 = src.range().min(1);
      const auto &rp = src.template planeByChannel<ImageChannel::Red>().data();
      const auto &gp = src.template planeByChannel<ImageChannel::Green>().data();
      const auto &bp = src.template planeByChannel<ImageChannel::Blue>().data();
      detail::rgbToYCbCrRows<*dstFamily>(dest, src.range(), [&, c0](int r, float *red, float *green, float *blue) {
        const auto n = std::size_t(src.range().size(1));
        auto load = [n]<ImageChannel ch>(const auto *in, float *out) {
          for(std::size_t i = 0; i < n; ++i) {
            if constexpr(std::is_same_v<std::remove_cvref_t<decltype(in[0])>, uint8_t>)
              out[i] = ColorConversion::byteAsFloat<ch>[in[i]];
            else
              out[i] = get<ch, float>(in[i]);
          }
        };
        load.template operator()<ImageChannel::Red>(&rp[r][c0], red);
        load.template operator()<ImageChannel::Green>(&gp[r][c0], green);
        load.template operator()<ImageChannel::Blue>(&bp[r][c0], blue);
      });
      return;
    }
    dest = PlanarImage<Dims, DestPlaneTypes...>(src.range());
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      (detail::convertSinglePlane<Is>(dest, src), ...);
    }(std::make_index_sequence<sizeof...(DestPlaneTypes)>{});
  }

 }// namespace Ravl2
