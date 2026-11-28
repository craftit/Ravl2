//
// Registry of TimedImage types for RavlIO.
//

#include "Ravl2/Video/TimedImage.hh"

#include <mutex>
#include <unordered_map>

#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/PixelPlane.hh"

namespace Ravl2::Video
{
  namespace
  {
    struct Registry {
      std::mutex mutex;
      std::unordered_map<std::type_index, detail::TimedImageType> types;
    };
    Registry &registry()
    {
      static Registry r;
      return r;
    }
  }// namespace

  bool detail::addTimedImageType(std::type_index timedType, TimedImageType entry)
  {
    auto &r = registry();
    std::lock_guard lock(r.mutex);
    return r.types.emplace(timedType, std::move(entry)).second;
  }

  const detail::TimedImageType *findTimedImageType(std::type_index type)
  {
    auto &r = registry();
    std::lock_guard lock(r.mutex);
    auto it = r.types.find(type);
    // Entries are never removed, and unordered_map keeps element addresses stable.
    return it == r.types.end() ? nullptr : &it->second;
  }

  namespace
  {
    // The common image types. (In this file, which VideoIO.cc uses, so a static link keeps them.)
    [[maybe_unused]] bool g_timed1 = registerTimedImageType<Array<PixelRGB8, 2>>();
    [[maybe_unused]] bool g_timed2 = registerTimedImageType<Array<PixelRGBA8, 2>>();
    [[maybe_unused]] bool g_timed3 = registerTimedImageType<Array<PixelBGR8, 2>>();
    [[maybe_unused]] bool g_timed4 = registerTimedImageType<Array<uint8_t, 2>>();
    [[maybe_unused]] bool g_timed5 = registerTimedImageType<Array<PixelY8, 2>>();
    [[maybe_unused]] bool g_timed6 = registerTimedImageType<Array<PixelI8, 2>>();
    [[maybe_unused]] bool g_timed7 = registerTimedImageType<YUV420Image<uint8_t>>();
    [[maybe_unused]] bool g_timed8 = registerTimedImageType<Array<uint16_t, 2>>();// depth (Z16) and 16-bit grey
  }// namespace

}// namespace Ravl2::Video
