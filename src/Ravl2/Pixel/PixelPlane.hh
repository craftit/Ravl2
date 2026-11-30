//
// Created on 08/09/2025.
//

#pragma once

#include <optional>
#include <memory>
#include <tuple>
#include <utility>
#include <algorithm>
#include <array>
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

  private:
    array_type m_data;
  };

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

    //! Create a packed pixel of type PixelT at the given master coordinate
    //! @tparam PixelT The packed pixel type to create
    //! @tparam CompT The component type to use for the pixel
    //! @param masterIndex The master coordinate to sample from
    //! @return A packed pixel containing values from all planes at the given location
    template <template <typename, ImageChannel...> class PixelT, typename CompT, ImageChannel... Channels>
    [[nodiscard]] PixelT<CompT, Channels...> createPackedPixel(const Index<Dims> &masterIndex) const
    {
      // Create the pixel with default values
      PixelT<CompT, Channels...> result;
      if constexpr(std::is_floating_point_v<CompT>) {
        // Make sure we go via floating point for better interpolation.
        assign(result, cast<CompT>(masterIndex));
      } else {
        assign(result, at(masterIndex));
      }
      return result;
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

    //! Planar to packed, row by row: each plane's row and column positions are worked out once, not per pixel
    //! through bounds-checked lookups (a 1080p 4:2:0 frame took ~2 s that way in a debug build). Each pixel is
    //! assembled from the planes and assigned, so any channel conversion (YCbCr to RGB, ...) applies.
    template <typename PackedPixelT, typename... PlaneTypes>
    Array<PackedPixelT, 2> convertToPackedRows(const PlanarImage<2, PlaneTypes...> &planarImage)
    {
      using SrcCompT = typename std::tuple_element_t<0, std::tuple<PlaneTypes...>>::value_type;
      using SrcPixelT = Pixel<SrcCompT, PlaneTypes::getChannelType()...>;
      constexpr std::size_t numPlanes = sizeof...(PlaneTypes);
      const auto range = planarImage.range();
      Array<PackedPixelT, 2> result(range);
      if(range.empty())
        return result;
      const int c0 = range.min(1);
      const int n = range.size(1);
      return [&]<std::size_t... Ps>(std::index_sequence<Ps...>) {
        // Column offset into each plane's row, per master column.
        std::array<std::vector<int>, numPlanes> colMaps;
        auto makeColMap = [&](const auto &plane) {
          using PlaneT = std::remove_cvref_t<decltype(plane)>;
          std::vector<int> map(static_cast<std::size_t>(n));
          const int planeMin = plane.data().range(1).min();
          for(int i = 0; i < n; ++i)
            map[std::size_t(i)] = PlaneT::scale_type::masterToPlane(Index<2>(range.min(0), c0 + i))[1] - planeMin;
          return map;
        };
        ((colMaps[Ps] = makeColMap(planarImage.template plane<Ps>())), ...);
        for(int r : range[0]) {
          auto rowOf = [&](const auto &plane) {
            using PlaneT = std::remove_cvref_t<decltype(plane)>;
            const int pr = PlaneT::scale_type::masterToPlane(Index<2>(r, c0))[0];
            return &plane.data()[pr][plane.data().range(1).min()];
          };
          const std::array<const SrcCompT *, numPlanes> rows {rowOf(planarImage.template plane<Ps>())...};
          PackedPixelT *out = &result[r][c0];
          for(int i = 0; i < n; ++i) {
            const SrcPixelT src(rows[Ps][colMaps[Ps][std::size_t(i)]]...);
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
    void copyPlaneDataMatchingChannel(DestPlaneT &destPlane, const SrcPlaneT &srcPlane)
    {
      using DestValueT = typename DestPlaneT::value_type;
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
        copyPlaneDataMatchingChannel<channel>(destPlane, srcPlane);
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

  //! @brief Convert a planar YCbCr image between families (matrix and/or range), plane by plane.
  //! Much faster than the general per-pixel conversion: a range change is one multiply-add per sample, and a
  //! matrix change converts chroma at chroma resolution (new chroma depends only on the old chroma) and luma
  //! from each pixel's luma and its chroma sample.
  //! Both images must have the same subsampling and component type.
  template <typename CompT, YCbCrFamily dstFamily, YCbCrFamily srcFamily, typename DstPlanarT, typename SrcPlanarT>
  void convertYCbCrFamily(DstPlanarT &dst, const SrcPlanarT &src)
  {
    using S = detail::YCbCrCoding<CompT, srcFamily>;
    using D = detail::YCbCrCoding<CompT, dstFamily>;
    // Normalised source to normalised destination; the first column is (1, 0, 0) (grey stays grey).
    constexpr auto m = detail::multiply(detail::rgbToYcbcrMatrix<dstFamily>(), detail::ycbcrToRgbMatrix<srcFamily>());
    dst = DstPlanarT(src.range());
    const auto &srcY = src.template plane<0>().data();
    const auto &srcCb = src.template plane<1>().data();
    const auto &srcCr = src.template plane<2>().data();
    auto &dstY = dst.template plane<0>().data();
    auto &dstCb = dst.template plane<1>().data();
    auto &dstCr = dst.template plane<2>().data();
    using ChromaScale = typename std::remove_cvref_t<decltype(src.template plane<1>())>::scale_type;
    // Chroma (row pointers: per-element Array access is slow in debug builds).
    const int cMin = srcCb.range(1).min();
    const int cCount = srcCb.range(1).size();
    for(int r : srcCb.range(0)) {
      const CompT *sCb = &srcCb[r][cMin];
      const CompT *sCr = &srcCr[r][cMin];
      CompT *dCb = &dstCb[r][cMin];
      CompT *dCr = &dstCr[r][cMin];
      for(int i = 0; i < cCount; ++i) {
        const float cb = (float(sCb[i]) - S::chromaZero) / S::cScale;
        const float cr = (float(sCr[i]) - S::chromaZero) / S::cScale;
        dCb[i] = detail::clampCode<CompT>(D::chromaZero + D::cScale * (m[4] * cb + m[5] * cr));
        dCr[i] = detail::clampCode<CompT>(D::chromaZero + D::cScale * (m[7] * cb + m[8] * cr));
      }
    }
    // Luma.
    const bool sameMatrix = m[1] == 0.0f && m[2] == 0.0f;
    const int yMin = srcY.range(1).min();
    const int yCount = srcY.range(1).size();
    for(int r : srcY.range(0)) {
      const CompT *sY = &srcY[r][yMin];
      CompT *dY = &dstY[r][yMin];
      const int chromaRow = ChromaScale::masterToPlane(Index<2>(r, yMin))[0];
      const CompT *sCb = &srcCb[chromaRow][cMin];
      const CompT *sCr = &srcCr[chromaRow][cMin];
      for(int i = 0; i < yCount; ++i) {
        float y = (float(sY[i]) - S::yOffset) / S::yScale;
        if(!sameMatrix) {
          const int cc = ChromaScale::masterToPlane(Index<2>(r, yMin + i))[1] - cMin;
          const float cb = (float(sCb[cc]) - S::chromaZero) / S::cScale;
          const float cr = (float(sCr[cc]) - S::chromaZero) / S::cScale;
          y += m[1] * cb + m[2] * cr;
        }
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
    dest = convertToPlanar(src);
  }

  //! Convert between planar images with potentially different component types.
  //! Channels missing in the source are filled with channel defaults.
  template <unsigned Dims, typename... DestPlaneTypes, typename... SrcPlaneTypes>
  void convert(PlanarImage<Dims, DestPlaneTypes...> &dest, const PlanarImage<Dims, SrcPlaneTypes...> &src)
  {
    dest = PlanarImage<Dims, DestPlaneTypes...>(src.range());
    [&]<std::size_t... Is>(std::index_sequence<Is...>) {
      (detail::convertSinglePlane<Is>(dest, src), ...);
    }(std::make_index_sequence<sizeof...(DestPlaneTypes)>{});
  }

 }// namespace Ravl2
