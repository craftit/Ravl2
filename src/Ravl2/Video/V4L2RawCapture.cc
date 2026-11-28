//
// Native V4L2 capture for raw formats FFmpeg doesn't decode: RealSense-style Z16 depth and Y8I stereo infrared.
//

#include "Ravl2/Video/V4L2RawCapture.hh"

#include <cerrno>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "Ravl2/Video/CaptureDevice.hh"

#ifdef __linux__
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace Ravl2::Video
{
  Array<uint16_t, 2> unpackZ16(std::span<const uint8_t> data, int width, int height, std::size_t stride)
  {
    if(width <= 0 || height <= 0 || stride < std::size_t(width) * 2 || data.size() < stride * std::size_t(height - 1) + std::size_t(width) * 2)
      throw std::invalid_argument("unpackZ16: buffer too small for the frame");
    Array<uint16_t, 2> depth({height, width});
    for(int r = 0; r < height; ++r) {
      const uint8_t *row = data.data() + std::size_t(r) * stride;
      for(int c = 0; c < width; ++c)
        depth[r][c] = uint16_t(row[2 * c] | (row[2 * c + 1] << 8));
    }
    return depth;
  }

  std::pair<Array<uint8_t, 2>, Array<uint8_t, 2>> unpackY8I(std::span<const uint8_t> data, int width, int height, std::size_t stride)
  {
    if(width <= 0 || height <= 0 || stride < std::size_t(width) * 2 || data.size() < stride * std::size_t(height - 1) + std::size_t(width) * 2)
      throw std::invalid_argument("unpackY8I: buffer too small for the frame");
    Array<uint8_t, 2> left({height, width});
    Array<uint8_t, 2> right({height, width});
    for(int r = 0; r < height; ++r) {
      const uint8_t *row = data.data() + std::size_t(r) * stride;
      for(int c = 0; c < width; ++c) {
        left[r][c] = row[2 * c];
        right[r][c] = row[2 * c + 1];
      }
    }
    return {std::move(left), std::move(right)};
  }

  bool isRawCaptureFormat(const std::string &format)
  {
    return format == "z16" || format == "y8i";
  }

#ifdef __linux__
  namespace
  {
    int xioctl(int fd, unsigned long request, void *arg)
    {
      int r;
      do {
        r = ::ioctl(fd, request, arg);
      } while(r < 0 && errno == EINTR);
      return r;
    }

    uint32_t fourccOf(const std::string &format)
    {
      if(format == "z16")
        return v4l2_fourcc('Z', '1', '6', ' ');
      if(format == "y8i")
        return v4l2_fourcc('Y', '8', 'I', ' ');
      throw std::invalid_argument(fmt::format("V4L2RawCapture: unsupported format '{}' (z16 or y8i)", format));
    }
  }// namespace

  V4L2RawCapture::V4L2RawCapture(const DeviceParameters &params)
      : mPath(params.devicePath),
        mFormat(params.pixelFormat),
        mTimeout(params.readTimeout)
  {
    const uint32_t fourcc = fourccOf(mFormat);
    mFd = ::open(mPath.c_str(), O_RDWR | O_NONBLOCK);
    if(mFd < 0)
      throw std::runtime_error(fmt::format("Can't open capture device '{}': {}", mPath, std::strerror(errno)));
    try {
      v4l2_format fmt {};
      fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if(xioctl(mFd, VIDIOC_G_FMT, &fmt) < 0)
        throw std::runtime_error(fmt::format("'{}': VIDIOC_G_FMT failed: {}", mPath, std::strerror(errno)));
      fmt.fmt.pix.pixelformat = fourcc;
      if(params.width > 0 && params.height > 0) {
        fmt.fmt.pix.width = unsigned(params.width);
        fmt.fmt.pix.height = unsigned(params.height);
      }
      fmt.fmt.pix.field = V4L2_FIELD_NONE;
      if(xioctl(mFd, VIDIOC_S_FMT, &fmt) < 0)
        throw std::runtime_error(fmt::format("'{}': VIDIOC_S_FMT failed: {}", mPath, std::strerror(errno)));
      // The driver adjusts what it can't do: refuse rather than deliver something else.
      if(fmt.fmt.pix.pixelformat != fourcc
         || (params.width > 0 && (int(fmt.fmt.pix.width) != params.width || int(fmt.fmt.pix.height) != params.height)))
        throw std::invalid_argument(fmt::format("Capture device '{}' doesn't support format={} at {}x{}. It offers:\n{}", mPath, mFormat,
                                                params.width, params.height, describeCaptureModes(listCaptureModes(mPath))));
      mWidth = int(fmt.fmt.pix.width);
      mHeight = int(fmt.fmt.pix.height);
      mStride = fmt.fmt.pix.bytesperline > 0 ? fmt.fmt.pix.bytesperline : std::size_t(mWidth) * 2;

      if(params.frameRate > 0) {
        v4l2_streamparm parm {};
        parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        parm.parm.capture.timeperframe.numerator = 1000;
        parm.parm.capture.timeperframe.denominator = unsigned(std::lround(params.frameRate * 1000.0f));
        if(xioctl(mFd, VIDIOC_S_PARM, &parm) < 0)
          SPDLOG_WARN("'{}': couldn't set {} fps: {}", mPath, params.frameRate, std::strerror(errno));
      }

      // A few memory-mapped buffers: enough to keep streaming while one is being copied, few enough to add
      // little latency.
      v4l2_requestbuffers request {};
      request.count = unsigned(std::max(2, params.bufferCount));
      request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      request.memory = V4L2_MEMORY_MMAP;
      if(xioctl(mFd, VIDIOC_REQBUFS, &request) < 0 || request.count < 2)
        throw std::runtime_error(fmt::format("'{}': couldn't allocate capture buffers: {}", mPath, std::strerror(errno)));
      for(unsigned i = 0; i < request.count; ++i) {
        v4l2_buffer buffer {};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if(xioctl(mFd, VIDIOC_QUERYBUF, &buffer) < 0)
          throw std::runtime_error(fmt::format("'{}': VIDIOC_QUERYBUF failed: {}", mPath, std::strerror(errno)));
        void *start = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, mFd, buffer.m.offset);
        if(start == MAP_FAILED)
          throw std::runtime_error(fmt::format("'{}': mmap failed: {}", mPath, std::strerror(errno)));
        mBuffers.push_back({start, buffer.length});
        if(xioctl(mFd, VIDIOC_QBUF, &buffer) < 0)
          throw std::runtime_error(fmt::format("'{}': VIDIOC_QBUF failed: {}", mPath, std::strerror(errno)));
      }
      v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      if(xioctl(mFd, VIDIOC_STREAMON, &type) < 0)
        throw std::runtime_error(fmt::format("'{}': VIDIOC_STREAMON failed: {}", mPath, std::strerror(errno)));
      mStreaming = true;
    } catch(...) {
      close();
      throw;
    }
  }

  V4L2RawCapture::~V4L2RawCapture()
  {
    close();
  }

  void V4L2RawCapture::close() noexcept
  {
    if(mFd < 0)
      return;
    if(mStreaming) {
      v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      (void)xioctl(mFd, VIDIOC_STREAMOFF, &type);
      mStreaming = false;
    }
    for(const auto &b : mBuffers)
      ::munmap(b.start, b.length);
    mBuffers.clear();
    ::close(mFd);
    mFd = -1;
  }

  const std::type_info &V4L2RawCapture::dataType() const
  {
    if(mFormat == "z16")
      return typeid(Array<uint16_t, 2>);
    return typeid(Array<uint8_t, 2>);
  }

  std::shared_ptr<Frame> V4L2RawCapture::next()
  {
    if(mFd < 0 || mStalled)
      return nullptr;
    pollfd pfd {mFd, POLLIN, 0};
    const int timeoutMs = mTimeout > 0 ? int(std::lround(mTimeout * 1000.0f)) : -1;
    int ready;
    do {
      ready = ::poll(&pfd, 1, timeoutMs);
    } while(ready < 0 && errno == EINTR);
    if(ready == 0) {
      SPDLOG_ERROR("Capture device '{}' delivered no frame for {} s; giving up", mPath, mTimeout);
      mStalled = true;
      return nullptr;
    }
    if(ready < 0) {
      SPDLOG_ERROR("'{}': poll failed: {}", mPath, std::strerror(errno));
      return nullptr;
    }
    v4l2_buffer buffer {};
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    if(xioctl(mFd, VIDIOC_DQBUF, &buffer) < 0) {
      if(errno == EAGAIN)
        return next();// spurious wake-up
      SPDLOG_ERROR("'{}': VIDIOC_DQBUF failed: {}", mPath, std::strerror(errno));
      return nullptr;
    }
    const MediaTime timestamp(int64_t(buffer.timestamp.tv_sec) * 1000000 + int64_t(buffer.timestamp.tv_usec));
    const auto id = StreamItemId(buffer.sequence);
    std::shared_ptr<Frame> frame;
    try {
      const std::span<const uint8_t> data(static_cast<const uint8_t *>(mBuffers.at(buffer.index).start), buffer.bytesused);
      if((buffer.flags & V4L2_BUF_FLAG_ERROR) != 0)
        SPDLOG_WARN("'{}': frame {} flagged as corrupted by the driver", mPath, buffer.sequence);
      if(mFormat == "z16")
        frame = std::make_shared<FrameData<Array<uint16_t, 2>>>(unpackZ16(data, mWidth, mHeight, mStride), id, timestamp, StreamType::Video);
      else
        frame = std::make_shared<FrameData<Array<uint8_t, 2>>>(unpackY8I(data, mWidth, mHeight, mStride).first, id, timestamp, StreamType::Video);
    } catch(const std::exception &e) {
      SPDLOG_ERROR("'{}': {}", mPath, e.what());
    }
    if(xioctl(mFd, VIDIOC_QBUF, &buffer) < 0)
      SPDLOG_ERROR("'{}': VIDIOC_QBUF failed: {}", mPath, std::strerror(errno));
    return frame;
  }
#else
  V4L2RawCapture::V4L2RawCapture(const DeviceParameters &)
  {
    throw std::runtime_error("V4L2RawCapture is only available on Linux");
  }
  V4L2RawCapture::~V4L2RawCapture() = default;
  void V4L2RawCapture::close() noexcept {}
  const std::type_info &V4L2RawCapture::dataType() const { return typeid(void); }
  std::shared_ptr<Frame> V4L2RawCapture::next() { return nullptr; }
#endif

}// namespace Ravl2::Video
