//
// Created on September 6, 2025
//

#pragma once

#include "Ravl2/Video/MediaContainer.hh"
#include <atomic>
#include <map>
#include <optional>
#include <string>
#include <memory>
#include <vector>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-conversion"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wimplicit-int-conversion"
#endif
#pragma GCC diagnostic ignored "-Wold-style-cast"
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/samplefmt.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavdevice/avdevice.h>
}
#pragma GCC diagnostic pop

namespace Ravl2::Video
{
  // Forward declaration
  class FfmpegStreamIterator;
  class FfmpegMultiStreamIterator;

  //! Implementation of MediaContainer using FFmpeg for media file access
  class FfmpegMediaContainer final : public MediaContainer
  {
  public:
    //! Constructor - use the factory method for normal creation
    explicit FfmpegMediaContainer();

    //! Destructor - ensures proper cleanup of FFmpeg resources
    ~FfmpegMediaContainer() override;

    //! Factory method to create an FFmpeg-based media container from a file
    [[nodiscard]] static VideoResult<std::shared_ptr<MediaContainer>> openFile(const std::string&filePath);

    //! Options for openFile().
    struct FileOptions
    {
      //! Try NVIDIA hardware decoding (NVDEC) for H.264 and HEVC, falling back to software if it can't open, or
      //! if it fails part way through (decoding again from the keyframe before; no frame is lost or repeated).
      //! Off gives software decoding only, e.g. to keep GPU decode sessions free or avoid the CUDA driver.
      bool hardwareDecode = true;
      //! Deliver video as Array<PixelRGB8, 2>, converted by swscale in the file's own matrix and range (one
      //! SIMD pass). RavlIO sets this when RGB8 is asked for. Off: video comes in its own layout and YCbCr family.
      bool deliverRgb = false;
      //! Threads each software decoder uses: 0 (default) lets FFmpeg choose (one per core, frame and slice
      //! threading), 1 decodes on the reading thread. Fewer suit many files decoded at once. Through RavlIO: the
      //! load hint "decodeThreads".
      int decodeThreads = 0;
      //! Build an index of every video frame's time, so seekToIndex() goes to exactly frame n and positionIndex()
      //! is the frame's number, whatever the frame rate or gaps. Built in the background as the file opens, on its
      //! own demuxer, by reading the file once without decoding (a large file takes as long as reading it); the
      //! first use waits for it. Through RavlIO: the load hint "frameIndex": true.
      bool frameIndex = false;
      //! The most decoded frames previous() keeps, so that stepping back again takes one from them instead of
      //! decoding forward from a keyframe once more. Each is a frame as decoded (4K 4:2:0 8-bit: about 12 MB), or
      //! converted for frames next() stepped forward over. Kept until a seek, or while stepping back and forth
      //! across them. 0 keeps none. Through RavlIO: the load hint "stepBackFrames".
      std::size_t stepBackFrames = 32;
    };

    //! Open a media file with options. Through RavlIO: the load hint "hwDecode": "auto" (default) or "none".
    [[nodiscard]] static VideoResult<std::shared_ptr<MediaContainer>> openFile(const std::string&filePath, const FileOptions &options);

    //! Factory method to create an FFmpeg-based media container from a capture device
    //!
    //! Platform-specific requirements:
    //! - Linux: Requires FFmpeg compiled with V4L2 support (--enable-v4l2 or --enable-indev=v4l2)
    //! - macOS: Requires FFmpeg compiled with AVFoundation support (--enable-avfoundation or --enable-indev=avfoundation)
    //! - Windows: Requires FFmpeg compiled with DirectShow support (--enable-dshow or --enable-indev=dshow)
    //!
    //! On macOS, FFmpeg can set a camera only to the top rate of each range it offers (a camera listing [15 30]
    //! fps runs at 30, never 15). A lower rate is met by opening at the lowest common rate above it that the camera
    //! takes and dropping frames to the rate asked for (deliverFrameRate()).
    //!
    //! @param params Device parameters including path, resolution, frame rate, etc.
    //! @return VideoResult containing the MediaContainer or an error code
    [[nodiscard]] static VideoResult<std::shared_ptr<MediaContainer>> openDevice(const DeviceParameters&params);

    //! @brief Open a live network stream: RTSP, SRT, UDP or RTP (MPEG-TS), RTMP. Read like a capture device: no
    //! read-ahead, no seeking, no end but a failure. Opening gives up after params.openTimeout and reads after
    //! params.readTimeout (cancelReads() ends a read at once). Reconnecting after a drop is NetworkStreamReader's.
    [[nodiscard]] static VideoResult<std::shared_ptr<MediaContainer>> openNetworkStream(const NetworkStreamParameters &params);

    //! Network streams: a read (av_read_frame) now fails after the read timeout; call before each frame.
    void armReadDeadline();

    //! Network streams: end the current and any later read at once (from any thread), e.g. to stop a reader.
    void cancelReads();

    //! Enumerate available capture devices
    //!
    //! Platform-specific requirements: Same as openDevice()
    //!
    //! @return VideoResult containing a vector of DeviceInfo or an error code
    [[nodiscard]] static VideoResult<std::vector<DeviceInfo>> enumerateDevices();

    //! Check if the container is open
    [[nodiscard]] bool isOpen() const override;

    //! Close the container and release resources
    VideoResult<void> close() override;

    //! Get the number of streams in the container
    [[nodiscard]] std::size_t streamCount() const override;

    //! Get the type of stream at the specified index
    [[nodiscard]] StreamType streamType(std::size_t streamIndex) const override;

    //! Return the FFmpeg codec_tag FourCC for the given stream (0 if out of range).
    //! Useful for distinguishing data sub-types such as 'gpmd' (GPMF) from 'tmcd' (timecode).
    [[nodiscard]] uint32_t streamCodecTag(std::size_t streamIndex) const;

    //! Get properties for a video stream
    [[nodiscard]] VideoResult<VideoProperties> videoProperties(std::size_t streamIndex) const override;

    //! Get properties for an audio stream
    [[nodiscard]] VideoResult<AudioProperties> audioProperties(std::size_t streamIndex) const override;

    //! Get properties for a data stream
    [[nodiscard]] VideoResult<DataProperties> dataProperties(std::size_t streamIndex) const override;

    //! Get the total duration of the container (the longest stream)
    [[nodiscard]] MediaTime duration() const override;

    using MediaContainer::createIterator;

    //! Create an iterator for a specific stream
    [[nodiscard]] VideoResult<std::shared_ptr<StreamIterator>> createIterator(std::size_t streamIndex) override;

    //! Create an iterator for a set of streams.
    [[nodiscard]] VideoResult<std::shared_ptr<StreamIterator>> createIterator(std::vector<std::size_t> streams) override;

    //! Get global container metadata
    [[nodiscard]] std::map<std::string, std::string> metadata() const override;

    //! Get specific metadata value; the key's case is ignored (Matroska stores tag names in upper case). Stream
    //! tags are "stream_<index>_<tag>".
    [[nodiscard]] std::string metadata(const std::string&key) const override;

    //! Check if a specific metadata key exists (ignoring case)
    [[nodiscard]] bool hasMetadata(const std::string&key) const override;

    //! A file stored in the container (Matroska attachments, e.g. a recording's sidecar JSON).
    struct Attachment {
      std::string name;     //!< its filename tag
      std::string mimeType; //!< its mimetype tag
      std::string data;     //!< its bytes
    };

    //! The container's attachments (FfmpegMediaWriter's "attachments" option writes them).
    [[nodiscard]] std::vector<Attachment> attachments() const;

  private:
    //! Initialise FFmpeg library (called once)
    static void initializeFfmpeg();

    //! Convert FFmpeg error code to VideoErrorCode
    [[nodiscard]] static VideoErrorCode convertFfmpegError(int ffmpegError);

    //! Extract metadata from FFmpeg context
    void extractMetadata();

    //! Map FFmpeg stream types to our StreamType enum
    [[nodiscard]] static StreamType mapFfmpegStreamType(int ffmpegStreamType);

    //! Get codec information from an AVCodecContext
    [[nodiscard]] static CodecInfo getCodecInfo(const AVCodecContext* codecContext);

    //! FFmpeg format context - main container for file information
    AVFormatContext* m_formatContext = nullptr;

    //! FFmpeg codec contexts for each stream
    std::vector<AVCodecContext *> m_codecContexts;

    //! Stream types, cached for faster access
    std::vector<StreamType> m_streamTypes;

    //! Metadata dictionary
    std::map<std::string, std::string> m_metadata;

    bool m_isLiveDevice = false;  //!< Opened with openDevice(): no read-ahead, non-blocking reads
    bool m_deliverRgb = false;    //!< FileOptions::deliverRgb
    std::size_t m_stepBackFrames = 32; //!< FileOptions::stepBackFrames
    bool m_jpegToRgb = false;     //!< Live devices: MJPEG decoded straight to RGB with libjpeg (DeviceParameters::preferRgb)
    int m_decodeThreads = 0;      //!< FileOptions::decodeThreads
    //! Decoders replaced by softwareDecoderFor(), freed on close(): other iterators may still hold them.
    std::vector<AVCodecContext *> m_retiredCodecContexts;
    //! simulateDecoderFailure(): video packets left before a decode fails (-1: none will).
    std::atomic<long> m_simulatedFailureAfter {-1};
    bool m_preferRgb = false;     //!< Live devices: DeviceParameters::preferRgb
    float m_readTimeout = 5.0f;   //!< Live devices: seconds without a frame before a read fails
    float m_deliverFrameRate = 0; //!< Live devices: frames are dropped to this rate (0: all are delivered)
    bool m_deviceStalled = false; //!< A read timed out: later reads fail at once rather than wait again
    int m_deviceFd = -1;          //!< Live V4L2 devices: FFmpeg's descriptor on the device, waited on for frames (-1: unknown)

    //! Network streams: when FFmpeg's blocking calls give up (its interrupt callback).
    struct Interrupt
    {
      std::atomic<int64_t> deadline {0};//!< steady_clock nanoseconds; 0: none
      std::atomic<bool> cancelled {false};
      std::shared_ptr<const std::atomic<bool>> external;//!< NetworkStreamParameters::cancel
    };
    std::unique_ptr<Interrupt> m_interrupt;

    //! FileOptions::frameIndex: the frame times, built in the background.
    struct FrameIndex;
    std::shared_ptr<FrameIndex> m_frameIndex;

  public:
    //! @brief For testing the fallback from a hardware decoder: the decode of the video packet after 'packets'
    //! more fails once, as a hardware decoder that has lost its GPU does, and the stream goes on with a software
    //! decoder even if it already had one.
    void simulateDecoderFailure(long packets) { m_simulatedFailureAfter = packets; }

    //! The times of video stream 'streamIndex''s frames in presentation order (the times its frames are delivered
    //! with), from the frame index, waiting for it if it's still being built. Null if no index was asked for
    //! (FileOptions::frameIndex), it couldn't be built (e.g. frames without timestamps), or the stream isn't video.
    //! Thread-safe.
    [[nodiscard]] const std::vector<MediaTime> *frameTimes(std::size_t streamIndex) const;

    //! True for a container opened from a capture device (openDevice()).
    [[nodiscard]] bool isLiveDevice() const { return m_isLiveDevice; }

    //! Video is delivered as RGB8 (FileOptions::deliverRgb).
    [[nodiscard]] bool deliverRgb() const { return m_deliverRgb; }
    //! FileOptions::stepBackFrames.
    [[nodiscard]] std::size_t stepBackFrames() const { return m_stepBackFrames; }
    //! Video of codec 'codecId' (an AVCodecID) and pixel format 'pixelFormat' (an AVPixelFormat) is delivered as
    //! RGB8: deliverRgb(), or from a device whose reader wants RGB, MJPEG (decoded with libjpeg) or packed 4:2:2
    //! (YUYV, UYVY: converted with packed422ToRgb()).
    [[nodiscard]] bool deliverRgbFor(int codecId, int pixelFormat) const;
    //! MJPEG from this device is decoded straight to RGB with libjpeg.
    [[nodiscard]] bool jpegToRgb() const { return m_jpegToRgb; }
    //! Live devices: seconds a read waits for a frame before failing (0 = forever).
    [[nodiscard]] float readTimeout() const { return m_readTimeout; }
    //! Live devices: the video frame rate delivered when the device runs faster than asked; 0 when every frame is.
    [[nodiscard]] float deliverFrameRate() const { return m_deliverFrameRate; }

  private:
    //! @brief The decoder stream 'streamIndex' should use after 'failed' gave an error: a software decoder in place
    //! of a hardware one (or of any, when the failure was simulated), opened here, or the one another iterator
    //! has already put in its place. Null when there's nothing to change to: 'failed' was a software decoder.
    [[nodiscard]] AVCodecContext *softwareDecoderFor(std::size_t streamIndex, AVCodecContext *failed, bool simulated);

    //! Decoders for each stream of a live source; 'lowDelay' sets AV_CODEC_FLAG_LOW_DELAY (no B-frames).
    void openLiveDecoders(bool lowDelay);

    //! openDevice() with the parameters as given.
    [[nodiscard]] static VideoResult<std::shared_ptr<MediaContainer>> openDeviceAsGiven(const DeviceParameters &params);

    //! Flag indicating if FFmpeg has been initialised
    static bool s_ffmpegInitialized;

    //! Count of active iterators sharing this container's format/codec contexts.
    //! Multiple concurrent iterators are not thread-safe because they share the
    //! demuxer (m_formatContext) and decoder (m_codecContexts) state.
    //! This counter is used to warn/assert if misused. It may be relaxed in the
    //! future if per-iterator codec contexts are implemented.
    std::atomic<int> m_activeIteratorCount {0};

    //! Set once an iterator has read from the demuxer. Later iterators rewind seekable inputs, so each starts at
    //! the beginning rather than wherever the shared demuxer was left.
    bool m_demuxerUsed = false;

    //! Friend class declaration to allow the iterator to access private members
    friend class FfmpegStreamIterator;
    friend class FfmpegMultiStreamIterator;
  };
} // namespace Ravl2::Video
