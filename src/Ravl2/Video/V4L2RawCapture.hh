//
// Native V4L2 capture for raw formats FFmpeg doesn't decode: RealSense-style Z16 depth and Y8I stereo infrared.
//

#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::Video
{
  //! Z16 (16-bit little-endian depth units, 0 = no depth) to an array. 'stride' is bytes per row.
  [[nodiscard]] Array<uint16_t, 2> unpackZ16(std::span<const uint8_t> data, int width, int height, std::size_t stride);

  //! Y8I (interleaved 8-bit left/right infrared, two bytes per pixel: left then right) to two arrays.
  [[nodiscard]] std::pair<Array<uint8_t, 2>, Array<uint8_t, 2>> unpackY8I(std::span<const uint8_t> data, int width, int height, std::size_t stride);

  //! True for the formats V4L2RawCapture reads: "z16", "y8i".
  [[nodiscard]] bool isRawCaptureFormat(const std::string &format);

  //! @brief Streams a V4L2 device in a raw format, with memory-mapped buffers. Linux only.
  //!
  //! Used by camera:// for format=z16 (giving Array<uint16_t, 2> depth units) and format=y8i (giving the left
  //! infrared image as Array<uint8_t, 2>). Frames carry the kernel's capture timestamp (CLOCK_MONOTONIC,
  //! microseconds) and its frame sequence number as id. Opening never blocks; next() waits up to the read timeout.
  //! Not thread-safe; one reader at a time.
  class V4L2RawCapture
  {
  public:
    //! Open 'params.devicePath' in 'params.pixelFormat' (z16 or y8i) at its size and rate, and start streaming.
    //! @throws std::invalid_argument if the device refuses the format or size; std::runtime_error for other failures.
    explicit V4L2RawCapture(const DeviceParameters &params);
    ~V4L2RawCapture();

    V4L2RawCapture(const V4L2RawCapture &) = delete;
    V4L2RawCapture &operator=(const V4L2RawCapture &) = delete;

    //! The next frame: FrameData<Array<uint16_t, 2>> for z16, FrameData<Array<uint8_t, 2>> (left image) for y8i.
    //! Null if the device delivers nothing within the read timeout (logged), or on error.
    [[nodiscard]] std::shared_ptr<Frame> next();

    //! The type next() delivers.
    [[nodiscard]] const std::type_info &dataType() const;

    [[nodiscard]] int width() const { return mWidth; }
    [[nodiscard]] int height() const { return mHeight; }

  private:
    void close() noexcept;

    int mWidth = 0;
    int mHeight = 0;
#ifdef __linux__// the rest is used only by the Linux implementation (elsewhere the constructor throws)
    struct Buffer {
      void *start = nullptr;
      std::size_t length = 0;
    };
    int mFd = -1;
    std::string mPath;
    std::string mFormat;
    std::size_t mStride = 0;
    float mTimeout = 5.0f;
    bool mStreaming = false;
    bool mStalled = false;
    std::vector<Buffer> mBuffers;
#endif
  };

}// namespace Ravl2::Video
