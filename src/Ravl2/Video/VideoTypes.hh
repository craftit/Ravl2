//
// Created on September 6, 2025
//

#pragma once
#include <atomic>
#include <memory>

#include <cstdint>
#include <string>
#include <vector>
#include <chrono>
#include "Ravl2/Types.hh"

namespace Ravl2::Video
{
  //! Stream types available in a media container
  enum class StreamType
  {
    Video, //!< Video stream containing visual frames
    Audio, //!< Audio stream containing audio samples
    Subtitle, //!< Subtitle/caption stream
    Data, //!< Data stream (may contain metadata or other auxiliary information)
    Unknown //!< Unrecognized stream type
  };

  std::string_view toString(StreamType type);

  //! Unique identifier for a frame/chunk within a stream
  using StreamItemId = int64_t;

  //! Error codes for video operations
  enum class VideoErrorCode
  {
    Success, //!< Operation completed successfully
    NeedMoreData, //!< More data is needed to complete the operation
    EndOfStream, //!< End of stream reached
    InvalidOperation, //!< Operation is not valid in the current state
    InvalidArgument, //!< Invalid argument
    NotImplemented, //!< Operation is not yet implemented
    ResourceUnavailable, //!< Required resource is not available
    DecodingError, //!< Error occurred during decoding
    SeekFailed, //!< Failed to seek to requested position
    CorruptedData, //!< Data is corrupted
    UnsupportedFormat, //!< Format is not supported
    ResourceAllocationError, //!< Failed to allocate required resources
    MemoryError, //!< Memory allocation failed
    NotFound, //!< Stream frame has not been found
  };

  std::string_view toString(VideoErrorCode error);

  //! Timestamp type for media time points
  using MediaTime = std::chrono::microseconds;

  //! Structure to represent codec information
  // Members have default values: copying a partly filled struct read uninitialised bools (UBSan).
  struct CodecInfo
  {
    std::string name; //!< Codec name
    std::string longName; //!< Long/descriptive name
    bool isLossless = false; //!< Whether the codec is lossless
  };

  //! Structure to represent video stream properties
  struct VideoProperties
  {
    int width = 0; //!< Frame width in pixels
    int height = 0; //!< Frame height in pixels
    float frameRate = 0; //!< Frames per second (can be variable)
    bool isVariableFrameRate = false; //!< Whether the frame rate is variable
    CodecInfo codec; //!< Codec information
    MediaTime duration {0}; //!< Total duration
    int64_t totalFrames = 0; //!< Total number of frames (may be estimated)
    std::string pixelFormat; //!< Pixel format string
  };

  //! Structure to represent audio stream properties
  struct AudioProperties
  {
    int sampleRate = 0; //!< Samples per second
    int channels = 0; //!< Number of audio channels
    int bitsPerSample = 0; //!< Bits per sample
    CodecInfo codec; //!< Codec information
    MediaTime duration {0}; //!< Total duration
    int64_t totalSamples = 0; //!< Total number of samples
  };

  //! Structure to represent metadata stream properties
  struct DataProperties
  {
    std::string format; //!< Format identifier (e.g., "GPS", "ACCELEROMETER")
    std::string dataTypeName; //!< Name of the data type for this metadata stream
    MediaTime duration {0}; //!< Total duration
    int64_t totalItems = 0; //!< Total number of metadata items (may be estimated)
    float sampleRate = 0; //!< Items per second (if applicable)
  };

  //! Structure to represent information about a capture device
  struct DeviceInfo
  {
    std::string path; //!< Device path (e.g., "/dev/video0")
    std::string name; //!< Human-readable device name
    std::string driver; //!< Driver name
    std::string busInfo; //!< Bus information
    std::vector<std::string> supportedFormats; //!< List of supported pixel formats
  };

  //! Parameters for opening a capture device
  struct DeviceParameters
  {
    std::string devicePath; //!< Device path (e.g., "/dev/video0", empty for default)
    int width = 0; //!< Requested width (0 for device default)
    int height = 0; //!< Requested height (0 for device default)
    float frameRate = 0.0f; //!< Requested frame rate (0 for device default)
    std::string pixelFormat; //!< Requested pixel format (empty for device default, e.g., "mjpeg", "yuyv422")
    int bufferCount = 4; //!< Number of capture buffers
    float readTimeout = 5.0f; //!< Seconds to wait for a frame before reporting the device stalled (0 = forever)
    bool preferRgb = false; //!< The reader wants RGB: MJPEG is decoded straight to it, macOS cameras deliver it
  };

  //! Parameters for reading a live network stream (FfmpegMediaContainer::openNetworkStream()).
  struct NetworkStreamParameters
  {
    std::string url;           //!< As FFmpeg takes it: rtsp://, rtsps://, srt://, udp://, rtp://, rtmp://, rtmps://
    float openTimeout = 10.0f; //!< Seconds to connect (or, listening, for a sender) and identify the stream; 0: forever
    float readTimeout = 5.0f;  //!< Seconds without a frame before a read fails; 0: forever
    std::string transport;     //!< RTSP: "tcp" (default: no frames smeared by lost packets) or "udp"
    bool listen = false;       //!< RTSP, RTMP: wait for a sender to connect, rather than connect to a server
    bool preferRgb = false;    //!< As DeviceParameters::preferRgb
    //! Set (from any thread) to end opening and reads at once; may be null.
    std::shared_ptr<const std::atomic<bool>> cancel;
  };

  //! Seeking behavior flags
  enum class SeekFlags
  {
    Precise, //!< Precise seeking (may be slower)
    Keyframe, //!< Seek to nearest keyframe (faster)
    Previous, //!< Seek to previous frame/chunk
    Next //!< Seek to next frame/chunk
  };

  //! Result type for operations that can fail
  template<typename T> class VideoResult
  {
  public:
    VideoResult() = default;

    //! Construct a successful result with a value
    explicit VideoResult(const T&value) : m_value(value), m_error(VideoErrorCode::Success)
    {
    }

    //! Construct a failed result with an error code
    explicit VideoResult(VideoErrorCode error) : m_error(error)
    {
    }

    //! Check if the operation was successful
    bool isSuccess() const { return m_error == VideoErrorCode::Success; }

    //! Get the error code
    VideoErrorCode error() const { return m_error; }

    //! Get the value (only valid if isSuccess() is true)
    const T& value() const { return m_value; }

  private:
    T m_value; //!< The result value
    VideoErrorCode m_error = VideoErrorCode::InvalidOperation; //!< The error code
  };

  // Specialization for void results
  template<>
  class VideoResult<void>
  {
  public:
    //! Construct a successful result
    VideoResult() : m_error(VideoErrorCode::Success)
    {
    }

    //! Construct a failed result with an error code
    explicit VideoResult(VideoErrorCode error) : m_error(error)
    {
    }

    //! Check if the operation was successful
    bool isSuccess() const { return m_error == VideoErrorCode::Success; }

    //! Get the error code
    VideoErrorCode error() const { return m_error; }

  private:
    VideoErrorCode m_error; //!< The error code
  };
} // namespace Ravl2::Video
