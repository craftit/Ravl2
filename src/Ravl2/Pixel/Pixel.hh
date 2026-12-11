//
// Created by charles galambos on 06/08/2024.
//

#pragma once

#include <optional>
#include <limits>
#include <numeric>
#include <array>
#include <cstdint>
#include <type_traits>
#include <spdlog/spdlog.h>
#include "Ravl2/Types.hh"
#include "Ravl2/Array.hh"

namespace Ravl2
{

  //! Image channel types.
  //! It would be possible to turn this into set of classes with static constexpr members specifying the behaviour for
  //! a channel.  So far this has not been necessary, and would make it even more complicated to use.
  //!
  //! Following is a table showing the pixel type, and channels that can be used with it, the range of values for each channel
  //! and the offset for the channel.  The offset is used to convert the channel value to the correct range.
  //!
  //! | Pixel Type | Channels                     | Range      | Offset | Default | Rescaled |
  //! |------------|------------------------------|------------|--------|---------|----------|
  //! | uint8_t    | Red,Green,Blue               | [0, 255]   | 0      | NA      | Yes      |
  //! | uint8_t    | Alpha                        | [0, 255]   | 0      | 255     | Yes      |
  //! | uint8_t    | Luminance                    | [0, 255]   | 0      | NA      | Yes      |
  //! | uint8_t    | ChrominanceU, ChrominanceV   | [0, 255]   | 128    | 128     | Yes      |
  //! | uint8_t    | Hue, Saturation, Value       | [0, 255]   | 0      | NA      | Yes      |
  //! | uint8_t    | Lightness                    | [0, 255]   | 0      | NA      | Yes      |
  //! | uint8_t    | Count, Label, Depth, Unused  | [0, 255]   | 0      | NA      | No       |
  //! | uint8_t    | Signal                       | [0, 255]   | 0      | NA      | Yes      |
  //! | uint16_t   | Red,Green,Blue               | [0, 65535] | 0      | NA      | Yes      |
  //! | uint16_t   | Red,Green,Blue               | [0, 65535] | 0      | NA      | Yes      |
  //! | uint16_t   | Alpha                        | [0, 65535] | 0      | 65535   | Yes      |
  //! | uint16_t   | Luminance                    | [0, 65535] | 0      | NA      | Yes      |
  //! | uint16_t   | ChrominanceU, ChrominanceV   | [0, 65535] | 32768  | 32768   | Yes      |
  //! | uint16_t   | Hue, Saturation, Value       | [0, 65535] | 0      | NA      | Yes      |
  //! | uint16_t   | Lightness                    | [0, 65535] | 0      | NA      | Yes      |
  //! | uint16_t   | Count, Label, Depth, Unused  | [0, 65535] | 0      | NA      | No       |
  //! | uint16_t   | Signal                       | [0, 65535] | 0      | NA      | Yes      |
  //! | float      | Red,Green,Blue               | [0, 1]     | 0      | NA      | Yes      |
  //! | float      | Alpha                        | [0, 1]     | 0      | 1       | Yes      |
  //! | float      | Luminance                    | [0, 1]     | 0      | NA      | Yes      |
  //! | float      | ChrominanceU, ChrominanceV   | [-0.5, 0.5]| 0      | 0       | Yes      |
  //! | float      | Hue, Saturation, Value       | [0, 1]     | 0      | NA      | Yes      |
  //! | float      | Lightness                    | [0, 1]     | 0      | NA      | Yes      |
  //! | float      | Count, Label, Depth, Unused  |  Undef     | 0      | NA      | No       |
  //! | float      | Signal                       | [0, 1]     | 0      | NA      | Yes      |
  //! |------------|------------------------------|------------|--------|---------|----------|
  //!
  //! The default value is the value used when the channel is not present in the pixel initialization.

  enum class ImageChannel
  {
    Intensity,
    Red,
    Green,
    Blue,
    Alpha,
    Luminance,   //!< Y' of full-range BT.601 YCbCr (JPEG/JFIF), the YCbCr family RAVL2's "YUV" types use
    ChrominanceU,//!< Cb of full-range BT.601 YCbCr: 0.564 (B' - Y'). For uint8_t images the value is +128
    ChrominanceV,//!< Cr of full-range BT.601 YCbCr: 0.713 (R' - Y'). For uint8_t images the value is +128
    Luminance2,  //!< In YUV 4:2:2, this is the second luma value
    Hue,
    Saturation,
    Value,
    Lightness,
    Count,
    Label,
    Depth,
    Signal,
    Unused,
    // Other YCbCr families (see YCbCrFamily). The values are stored as in the file: for the limited range
    // ones, uint8_t luma is 16-235 and chroma 16-240 (128 is zero); uint16_t holds the 8-bit codes times 256.
    // As float, every family uses the same scale as uint8_t / 255 (chroma centred on 0).
    LumaBT709,
    ChromaCbBT709,
    ChromaCrBT709,
    LumaBT601Limited,
    ChromaCbBT601Limited,
    ChromaCrBT601Limited,
    LumaBT709Limited,
    ChromaCbBT709Limited,
    ChromaCrBT709Limited
  };

  //! A YCbCr encoding: its matrix (BT.601 for SD and JPEG, BT.709 for HD) and range (full 0-255, or the
  //! limited 16-235 that video usually uses). The type of a pixel or image says which it is, so converting
  //! it to RGB is always done right, and video can be delivered as decoded without a colour pass.
  enum class YCbCrFamily
  {
    BT601,       //!< Full range BT.601 (JPEG/JFIF): Luminance, ChrominanceU, ChrominanceV
    BT709,       //!< Full range BT.709
    BT601Limited,//!< Limited range BT.601 (SD video)
    BT709Limited //!< Limited range BT.709 (HD video)
  };

  //! The channels and constants of a YCbCr family.
  template <YCbCrFamily family>
  struct YCbCrTraits;

  template <>
  struct YCbCrTraits<YCbCrFamily::BT601> {
    static constexpr ImageChannel luma = ImageChannel::Luminance, cb = ImageChannel::ChrominanceU, cr = ImageChannel::ChrominanceV;
    static constexpr float kr = 0.299f, kb = 0.114f;
    static constexpr bool limited = false;
  };
  template <>
  struct YCbCrTraits<YCbCrFamily::BT709> {
    static constexpr ImageChannel luma = ImageChannel::LumaBT709, cb = ImageChannel::ChromaCbBT709, cr = ImageChannel::ChromaCrBT709;
    static constexpr float kr = 0.2126f, kb = 0.0722f;
    static constexpr bool limited = false;
  };
  template <>
  struct YCbCrTraits<YCbCrFamily::BT601Limited> {
    static constexpr ImageChannel luma = ImageChannel::LumaBT601Limited, cb = ImageChannel::ChromaCbBT601Limited, cr = ImageChannel::ChromaCrBT601Limited;
    static constexpr float kr = 0.299f, kb = 0.114f;
    static constexpr bool limited = true;
  };
  template <>
  struct YCbCrTraits<YCbCrFamily::BT709Limited> {
    static constexpr ImageChannel luma = ImageChannel::LumaBT709Limited, cb = ImageChannel::ChromaCbBT709Limited, cr = ImageChannel::ChromaCrBT709Limited;
    static constexpr float kr = 0.2126f, kb = 0.0722f;
    static constexpr bool limited = true;
  };

  //! @brief Where a family's horizontally subsampled chroma (4:2:2, 4:2:0) sits.
  //! True for the limited range (video) families: each chroma sample is in line with the left pixel of its pair, as
  //! MPEG-2, H.264 and HEVC put it. False for the full range ones: centred between the pair, as JPEG puts it.
  //! Vertically, 4:2:0 chroma is centred between its two rows in both. (A file can say otherwise; most don't.)
  [[nodiscard]] constexpr bool chromaCositedLeft(YCbCrFamily family)
  {
    return family == YCbCrFamily::BT601Limited || family == YCbCrFamily::BT709Limited;
  }

  //! The YCbCr family a channel belongs to, if any.
  [[nodiscard]] constexpr std::optional<YCbCrFamily> ycbcrFamilyOf(ImageChannel channel)
  {
    switch(channel) {
      case ImageChannel::Luminance:
      case ImageChannel::ChrominanceU:
      case ImageChannel::ChrominanceV: return YCbCrFamily::BT601;
      case ImageChannel::LumaBT709:
      case ImageChannel::ChromaCbBT709:
      case ImageChannel::ChromaCrBT709: return YCbCrFamily::BT709;
      case ImageChannel::LumaBT601Limited:
      case ImageChannel::ChromaCbBT601Limited:
      case ImageChannel::ChromaCrBT601Limited: return YCbCrFamily::BT601Limited;
      case ImageChannel::LumaBT709Limited:
      case ImageChannel::ChromaCbBT709Limited:
      case ImageChannel::ChromaCrBT709Limited: return YCbCrFamily::BT709Limited;
      default: return std::nullopt;
    }
  }

  //! True for the chroma channels of every YCbCr family (stored offset by half the range in integers).
  [[nodiscard]] constexpr bool isChromaChannel(ImageChannel channel)
  {
    switch(channel) {
      case ImageChannel::ChrominanceU:
      case ImageChannel::ChrominanceV:
      case ImageChannel::ChromaCbBT709:
      case ImageChannel::ChromaCrBT709:
      case ImageChannel::ChromaCbBT601Limited:
      case ImageChannel::ChromaCrBT601Limited:
      case ImageChannel::ChromaCbBT709Limited:
      case ImageChannel::ChromaCrBT709Limited: return true;
      default: return false;
    }
  }

  void initPixel();

  //! Get name for a channel.
  std::string_view toString(ImageChannel channel);

  std::ostream &operator<<(std::ostream &strm, const ImageChannel &channel);
  std::istream &operator>>(std::istream &strm, ImageChannel &channel);

  //! Setup some traits for the ImageChannel enum types
  template <ImageChannel channel>
  struct PixelChannelTraits {
    static constexpr bool isRGB = (channel == ImageChannel::Red || channel == ImageChannel::Green || channel == ImageChannel::Blue || channel == ImageChannel::Alpha);
    static constexpr bool isYUV = ycbcrFamilyOf(channel).has_value();
    static constexpr bool isHSV = (channel == ImageChannel::Hue || channel == ImageChannel::Saturation || channel == ImageChannel::Value);
    static constexpr bool isHSL = (channel == ImageChannel::Hue || channel == ImageChannel::Saturation || channel == ImageChannel::Lightness);

    //! Check if channel is an absolute value or scaled from 0 to 1. For example in float images the values are usually in the range [0, 1].
    //! When converting the colour values from a byte to a float image the values are scaled to the range [0, 1].
    static constexpr bool isNormalized = !(channel == ImageChannel::Count || channel == ImageChannel::Label || channel == ImageChannel::Depth || channel == ImageChannel::Unused);
  };

  //! Some traits for channels with a pixel type
  template <typename DataT, ImageChannel channel>
  struct PixelTypeTraits {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<channel>::isNormalized;
    static constexpr DataT min = (std::is_integral_v<DataT> ? 0 : DataT(0));
    static constexpr DataT max = (std::is_integral_v<DataT> ? std::numeric_limits<DataT>::max() : DataT(1));
    static constexpr DataT offset = 0;
    static constexpr DataT defaultValue = 0;
  };

  //! Deal with floating point chroma types
  template <typename DataT, ImageChannel channel>
    requires(std::is_floating_point_v<DataT> && isChromaChannel(channel))
  struct PixelTypeTraits<DataT, channel> {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<channel>::isNormalized;
    static constexpr DataT min = DataT(-0.5);
    static constexpr DataT max = DataT(0.5);
    static constexpr DataT offset = 0;
    static constexpr DataT defaultValue = 0;
  };

  //! Some traits for channels with a pixel type
  template <typename DataT, ImageChannel channel>
    requires std::is_signed_v<DataT> && std::is_integral_v<DataT>
  struct PixelTypeTraits<DataT, channel> {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<channel>::isNormalized;
    static constexpr DataT min = 0;
    static constexpr DataT max = std::numeric_limits<DataT>::max();
    static constexpr DataT offset = 0;
    static constexpr DataT defaultValue = 0;
  };

  //! Deal with unsigned integer chroma types
  template <typename DataT, ImageChannel channel>
    requires(std::is_integral_v<DataT> && std::is_unsigned_v<DataT> && isChromaChannel(channel))
  struct PixelTypeTraits<DataT, channel> {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<channel>::isNormalized;
    static constexpr DataT min = std::numeric_limits<DataT>::min();
    static constexpr DataT max = std::numeric_limits<DataT>::max();
    //! Zero chroma sits at 2^(bits-1): 128 for 8 bits, 32768 for 16 bits (max/2 alone gives 127/32767).
    static constexpr DataT offset = DataT(std::numeric_limits<DataT>::max() / 2 + 1);
    static constexpr DataT defaultValue = offset;
  };

  //! Specialization for Alpha channel to set the default value to max (opaque)
  template <typename DataT>
    requires std::is_integral_v<DataT>
  struct PixelTypeTraits<DataT, ImageChannel::Alpha> {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<ImageChannel::Alpha>::isNormalized;
    static constexpr DataT min = std::numeric_limits<DataT>::min();
    static constexpr DataT max = std::numeric_limits<DataT>::max();
    static constexpr DataT offset = 0;
    static constexpr DataT defaultValue = max; // Fully opaque by default
  };

  //! Specialization for Alpha channel with floating point values
  template <typename DataT>
    requires std::is_floating_point_v<DataT>
  struct PixelTypeTraits<DataT, ImageChannel::Alpha> {
    using value_type = DataT;
    static constexpr bool isNormalized = PixelChannelTraits<ImageChannel::Alpha>::isNormalized;
    static constexpr DataT min = 0;
    static constexpr DataT max = 1;
    static constexpr DataT offset = 0;
    static constexpr DataT defaultValue = 1.0; // Fully opaque by default
  };

  //! Convert a pixel value to a different type follow the channel conversion rules.
  template <ImageChannel channel, typename CompT, typename PixelValueTypeT>
  constexpr CompT get(PixelValueTypeT pixel)
  {
    // The same type in the same channel: the same scale and offset, so the value itself. (Integers otherwise went
    // through (v * range) / range in 64 bits: reordering RGB8 channels took ten times a copy.)
    if constexpr(std::is_same_v<CompT, PixelValueTypeT>) {
      return pixel;
    }
    // If the channel is normalized then we need to scale the value to the correct range.
    if constexpr(PixelTypeTraits<CompT, channel>::isNormalized) {
// turn off warning about promotion to double.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdouble-promotion"
      //SPDLOG_INFO("Normalized channel {} -> {}  Type:{} <- {} ",toString(channel), (PixelTypeTraits<CompT, channel>::max - PixelTypeTraits<CompT, channel>::min) / (PixelTypeTraits<PixelValueTypeT, channel>::max - PixelTypeTraits<PixelValueTypeT, channel>::min), typeid(CompT).name(), typeid(PixelValueTypeT).name());
      // If the channel is normalized then we need to scale the value to the correct range.
      // Integer conversions are done in 64 bits: in int, 16-bit values times a 16-bit range overflow (e.g.
      // 32788 * 65535), which is undefined behaviour and gave wrong pixels.
      using WorkT = std::conditional_t<std::is_integral_v<PixelValueTypeT> && std::is_integral_v<CompT>, std::int64_t, std::common_type_t<PixelValueTypeT, CompT>>;
      auto raw = (WorkT(pixel) - WorkT(PixelTypeTraits<PixelValueTypeT, channel>::offset)) * WorkT(PixelTypeTraits<CompT, channel>::max - PixelTypeTraits<CompT, channel>::min) / WorkT(PixelTypeTraits<PixelValueTypeT, channel>::max - PixelTypeTraits<PixelValueTypeT, channel>::min) + WorkT(PixelTypeTraits<CompT, channel>::offset);
      // Check if we're converting to a floating point type.
      if constexpr(std::is_floating_point_v<CompT>) {
        return raw;
      }
      if constexpr(std::is_floating_point_v<PixelValueTypeT> && std::is_integral_v<CompT>) {
        // If we're converting to an integer type then we need to clamp the value.
        // Clamped to the integer type's range first. For types up to 16 bits that's well inside roundSmall()'s, so
        // it rounds inline (as lrint, which was a library call per pixel); wider ones go through intRound().
        // (Not std::clamp, which passed NaN through to an undefined conversion: this gives min.)
        const auto clamped = std::min(PixelValueTypeT(PixelTypeTraits<CompT, channel>::max), std::max(PixelValueTypeT(PixelTypeTraits<CompT, channel>::min), raw));
        if constexpr(sizeof(CompT) <= 2)
          return CompT(roundSmall(clamped));
        else
          return intRound< decltype(raw),CompT>(clamped);
      }
      // If we're converting to an integer type then we need to clamp the value.
      return CompT(std::clamp(raw, decltype(raw)(PixelTypeTraits<CompT, channel>::min), decltype(raw)(PixelTypeTraits<CompT, channel>::max)));
#pragma GCC diagnostic pop
    }
    // If the channel is not normalized then we can just return the value.
    return CompT(pixel);
  }

  //! Pixel type, it is formed by a data type and set of channels.
  //! By convention when a channel is floating point the values
  //! are in the range [0, 1], otherwise the values use the full
  //! range of the data type.

  template <typename CompT, ImageChannel... Channels>
  class Pixel : public Vector<CompT, IndexSizeT(sizeof...(Channels))>
  {
  public:
    using value_type = CompT;
    static constexpr std::size_t channel_count = sizeof...(Channels);

    //! Default constructor.
    // Creates an undefined value.
    Pixel() = default;

    //! Unpack from parameter pack.
    //! (Braced-initialising the base didn't compile for one channel, e.g. PixelY8(uint8_t), since Eigen's 1x1
    //! value constructor is explicit.)
    template <typename... Args>
      requires(sizeof...(Args) == sizeof...(Channels))
    explicit Pixel(Args... args)
    {
      Eigen::Index i = 0;
      ((this->coeffRef(i++) = CompT(args)), ...);
    }

    //! Construct from an initializer list
    Pixel(std::initializer_list<CompT> list)
    {
      if(list.size() != sizeof...(Channels)) {
	SPDLOG_ERROR("Pixel initializer list size mismatch: {} != {}", list.size(), sizeof...(Channels));
	throw std::runtime_error("Pixel initializer list size mismatch");
      }
      std::copy(list.begin(), list.end(), this->begin());
    }

    //! Construct from another pixel, mapping the channels.
    template <typename OCompT, ImageChannel... OChannels>
    explicit Pixel(const Pixel<OCompT, OChannels...> &other)
    {
      assign(*this,other);
    }

  private:
    template <ImageChannel channel, std::size_t... Is>
    static constexpr std::size_t getIndexImpl(std::index_sequence<Is...>)
    {
      return ((Channels == channel ? Is : 0) + ...);
    }

  public:
    //! Get the index of a channel.
    template <ImageChannel channel>
    [[nodiscard]] static constexpr std::size_t channelIndex()
    {
      return getIndexImpl<channel>(std::make_index_sequence<sizeof...(Channels)> {});
    }

    //! Check if a channel is present.
    template <ImageChannel channel>
    [[nodiscard]] static constexpr bool hasChannel()
    {
      return ((Channels == channel) || ...);
    }

    //! Check if a list of channels are present.
    template <ImageChannel... OChannels>
    [[nodiscard]] static constexpr bool hasChannels()
    {
      return ((hasChannel<OChannels>()) && ...);
    }

    //! Get the channel type at a specific index position
    template <std::size_t Index>
    [[nodiscard]] static constexpr ImageChannel getChannelAtIndex()
    {
      static_assert(Index < sizeof...(Channels), "Channel index out of range");
      constexpr std::array<ImageChannel, sizeof...(Channels)> channels = {Channels...};
      return channels[Index];
    }

    //! Set a single channel.
    template <ImageChannel channel>
    constexpr void set(const CompT &value)
    {
      static_assert(hasChannel<channel>(), "Channel not present");
      (*this)[channelIndex<channel>()] = value;
    }

    //! Get a single channel.
    template <ImageChannel channel, typename TargetTypeT = CompT>
    [[nodiscard]] constexpr TargetTypeT get() const
    {
      if constexpr(hasChannel<channel>()) {
        return Ravl2::get<channel, TargetTypeT>((*this)[channelIndex<channel>()]);
      } else if constexpr(channel == ImageChannel::Alpha) {
        // If we don't the alpha channel then return the default value.
        return PixelTypeTraits<TargetTypeT, channel>::max;
      } else if constexpr(isChromaChannel(channel)) {
        // Chroma channels have a default value of grey
        return PixelTypeTraits<TargetTypeT, channel>::defaultValue;
      } else {
        // Report an error if we don't have the channel.
        static_assert(hasChannel<channel>(), "Channel not present");
      }
      return TargetTypeT();
    }

    //! Assign from another pixel, mapping the channels.
    //! This will leave pixels with no matching channels unchanged.
    template <typename OCompT, ImageChannel... OChannels>
    constexpr void assign(const Pixel<OCompT, OChannels...> &other)
    {
      (set<OChannels>(other.template get<OChannels>()), ...);
    }

    //! Serialization support
    //! Just do the same thing as the vector.
//    template <typename ArchiveT>
//    void serialize(ArchiveT &archive)
//    {
//      archive(static_cast<Vector<CompT, sizeof...(Channels)> &>(*this));
//    }
  };

  //! Stream output
  template <class CompT, ImageChannel... Channels>
  std::ostream &operator<<(std::ostream &strm, const Pixel<CompT, Channels...> &val)
  {
    for(std::size_t i = 0; i < sizeof...(Channels); ++i) {
      if(i != 0) {
        strm << ' ';
      }
      // If we're working with int8_t or uint8_t make sure they are treated as numeric.
      if constexpr(std::is_same_v<CompT, int8_t> || std::is_same_v<CompT, uint8_t>) {
        strm << static_cast<int>(val[static_cast<int>(i)]);
      } else {
        strm << val[static_cast<int>(i)];
      }
    }
    return strm;
  }

  //! Stream input
  template <class CompT, ImageChannel... Channels>
  std::istream &operator>>(std::istream &strm, Pixel<CompT, Channels...> &val)
  {
    for(std::size_t i = 0; i < sizeof...(Channels); ++i) {
      CompT tmp;
      strm >> tmp;
      val[i] = tmp;
    }
    return strm;
  }

  //! Test if a pixel has a given channel
  template<typename T, ImageChannel Channel, typename = void>
  struct pixelHasChannel : std::false_type {};

  //! Test if a pixel has a given channel
  template<typename T, ImageChannel Channel>
  struct pixelHasChannel<T, Channel, std::void_t<decltype(T::template hasChannel<Channel>())>>
    : std::bool_constant<T::template hasChannel<Channel>()> {};


  //! Define some common formats to save typing
  using PixelY8 = Pixel<uint8_t, ImageChannel::Luminance>;
  using PixelI8 = Pixel<uint8_t, ImageChannel::Intensity>;
  using PixelYA8 = Pixel<uint8_t, ImageChannel::Luminance, ImageChannel::Alpha>;
  using PixelY16 = Pixel<uint16_t, ImageChannel::Luminance>;
  using PixelY32F = Pixel<float, ImageChannel::Luminance>;
  using PixelZ16 = Pixel<uint16_t, ImageChannel::Depth>;
  using PixelZ32F = Pixel<float, ImageChannel::Depth>;
  using PixelRGB8 = Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>;
  using PixelRGBA8 = Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  using PixelRGB16 = Pixel<uint16_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>;
  using PixelRGBA16 = Pixel<uint16_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  using PixelRGB32F = Pixel<float, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>;
  using PixelRGBA32F = Pixel<float, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  using PixelRGBA64F = Pixel<double, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  using PixelBGR8 = Pixel<uint8_t, ImageChannel::Blue, ImageChannel::Green, ImageChannel::Red>;
  using PixelBGR32F = Pixel<float, ImageChannel::Blue, ImageChannel::Green, ImageChannel::Red>;
  using PixelBGRA8 = Pixel<uint8_t, ImageChannel::Blue, ImageChannel::Green, ImageChannel::Red, ImageChannel::Alpha>;
  using PixelYUV8 = Pixel<uint8_t, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV>;
  using PixelYUV16 = Pixel<uint16_t, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV>;
  using PixelYUVA8 = Pixel<uint8_t, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV, ImageChannel::Alpha>;
  using PixelYUV32F = Pixel<float, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV>;
  using PixelYUYV8 = Pixel<uint8_t, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::Luminance2, ImageChannel::ChrominanceV>;
  using PixelUYVY8 = Pixel<uint8_t, ImageChannel::ChrominanceU, ImageChannel::Luminance, ImageChannel::ChrominanceV, ImageChannel::Luminance2>;

  //! A YCbCr pixel of a given family (PixelYUV8 is PixelYCbCr<uint8_t, YCbCrFamily::BT601>).
  template <typename CompT, YCbCrFamily family>
  using PixelYCbCr = Pixel<CompT, YCbCrTraits<family>::luma, YCbCrTraits<family>::cb, YCbCrTraits<family>::cr>;
  using PixelYCbCr709_8 = PixelYCbCr<uint8_t, YCbCrFamily::BT709>;
  using PixelYCbCr601L_8 = PixelYCbCr<uint8_t, YCbCrFamily::BT601Limited>;
  using PixelYCbCr709L_8 = PixelYCbCr<uint8_t, YCbCrFamily::BT709Limited>;
  using PixelYCbCr709_16 = PixelYCbCr<uint16_t, YCbCrFamily::BT709>;
  using PixelYCbCr601L_16 = PixelYCbCr<uint16_t, YCbCrFamily::BT601Limited>;
  using PixelYCbCr709L_16 = PixelYCbCr<uint16_t, YCbCrFamily::BT709Limited>;

  // Let the compiler know there's instantiations of the template
  extern template class Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>;
  extern template class Pixel<uint8_t, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  extern template class Pixel<float, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue>;
  extern template class Pixel<float, ImageChannel::Red, ImageChannel::Green, ImageChannel::Blue, ImageChannel::Alpha>;
  extern template class Pixel<uint8_t, ImageChannel::Blue, ImageChannel::Green, ImageChannel::Red>;
  extern template class Pixel<uint8_t, ImageChannel::Blue, ImageChannel::Green, ImageChannel::Red, ImageChannel::Alpha>;
  extern template class Pixel<uint8_t, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV>;
  extern template class Pixel<float, ImageChannel::Luminance, ImageChannel::ChrominanceU, ImageChannel::ChrominanceV>;

  // Also about arrays based on the pixel types
  extern template class Array<PixelI8,2>;
  extern template class Array<PixelY8,2>;
  extern template class Array<PixelY16,2>;
  extern template class Array<PixelZ16, 2>;
  extern template class Array<PixelZ32F, 2>;
  extern template class Array<PixelRGB8,2>;
  extern template class Array<PixelRGBA8,2>;
  extern template class Array<PixelRGB16,2>;
  extern template class Array<PixelRGBA16,2>;
  extern template class Array<PixelRGB32F,2>;
  extern template class Array<PixelRGBA32F,2>;
  extern template class Array<PixelBGR8,2>;
  extern template class Array<PixelBGRA8,2>;
  extern template class Array<PixelYUV8,2>;
  extern template class Array<PixelYUYV8,2>;
  extern template class Array<PixelYUV32F,2>;



}// namespace Ravl2

#if FMT_VERSION >= 90000
template <typename CompT, Ravl2::ImageChannel... Channels>
struct fmt::formatter<Ravl2::Pixel<CompT, Channels...>> : fmt::ostream_formatter {
};
template <>
struct fmt::formatter<Ravl2::ImageChannel> : fmt::ostream_formatter {
};
#endif
