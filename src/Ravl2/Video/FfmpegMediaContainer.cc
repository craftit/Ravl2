//
// Created on September 6, 2025
//

#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/JpegFrameDecoder.hh"
#include "Ravl2/Video/AVFoundationCapture.hh"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <future>
#include <iostream>
#include <optional>
#include <fmt/format.h>
extern "C" {
#include <libavutil/pixdesc.h>
}

#ifdef __linux__
#include <filesystem>
#include <set>
#include <sys/ioctl.h>
#include <linux/videodev2.h>
#include <fcntl.h>
#include <unistd.h>
#endif


#pragma GCC diagnostic ignored "-Wold-style-cast"

namespace Ravl2::Video
{
  namespace
  {
    //! A software decoder for 'stream', open, with 'threads' threads (0: FFmpeg chooses). Null if there is none.
    AVCodecContext *openSoftwareDecoder(const AVStream *stream, int threads)
    {
      const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
      if (!codec || (codec->capabilities & AV_CODEC_CAP_HARDWARE) != 0)
        return nullptr;
      AVCodecContext *codecContext = avcodec_alloc_context3(codec);
      if (!codecContext)
        return nullptr;
      codecContext->thread_count = std::max(0, threads);
#ifdef AV_CODEC_FLAG_COPY_OPAQUE
      // Each frame carries its packet's opaque value: for frames without timestamps, the time the iterator gave the
      // packet, which places the first frame after the frames lost with the failed decoder.
      codecContext->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
#endif
      if (avcodec_parameters_to_context(codecContext, stream->codecpar) < 0 || avcodec_open2(codecContext, codec, nullptr) < 0)
      {
        avcodec_free_context(&codecContext);
        return nullptr;
      }
      codecContext->pkt_timebase = stream->time_base;
      return codecContext;
    }
  }// namespace

#ifdef __linux__
  namespace
  {
    //! This process's file descriptors open on the device at 'path' (symlinks followed).
    std::set<int> descriptorsOpenOn(const std::string &path)
    {
      namespace fs = std::filesystem;
      std::set<int> fds;
      std::error_code ec;
      const auto target = fs::canonical(path, ec);
      if(ec)
        return fds;
      for(const auto &entry : fs::directory_iterator("/proc/self/fd", ec)) {
        std::error_code linkError;
        const auto link = fs::read_symlink(entry.path(), linkError);
        if(!linkError && link == target) {
          try {
            fds.insert(std::stoi(entry.path().filename().string()));
          } catch(const std::exception &) {
          }
        }
      }
      return fds;
    }
  }// namespace
#endif

  // Static member initialisation
  bool FfmpegMediaContainer::s_ffmpegInitialized = false;

  FfmpegMediaContainer::FfmpegMediaContainer()
    : m_formatContext(nullptr)
  {
    // Initialize FFmpeg libraries
    initializeFfmpeg();
  }

  FfmpegMediaContainer::~FfmpegMediaContainer()
  {
    // Ensure we clean up resources even if close() wasn't called explicitly
    close();
  }

  void FfmpegMediaContainer::initializeFfmpeg()
  {
    // Initialize FFmpeg libraries once
    if (!s_ffmpegInitialized)
    {
      // Register all codecs, demuxers and protocols
#if LIBAVFORMAT_VERSION_INT < AV_VERSION_INT(58, 9, 100)
      av_register_all();
#endif

      // Register all device input/output handlers
      avdevice_register_all();

      avformat_network_init();
      s_ffmpegInitialized = true;
    }
  }

  bool FfmpegMediaContainer::deliverRgbFor(int codecId, int pixelFormat) const
  {
    if (m_deliverRgb || (m_jpegToRgb && codecId == AV_CODEC_ID_MJPEG))
      return true;
    return m_preferRgb && codecId == AV_CODEC_ID_RAWVIDEO && (pixelFormat == AV_PIX_FMT_YUYV422 || pixelFormat == AV_PIX_FMT_UYVY422);
  }

  namespace
  {
    //! Each stream's frame times (none for streams not indexed).
    using FrameTimesT = std::vector<std::optional<std::vector<MediaTime>>>;
  }// namespace

  //! The frame times, built by a background task.
  struct FfmpegMediaContainer::FrameIndex
  {
    using TimesT = FrameTimesT;
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    std::shared_future<TimesT> times;

    ~FrameIndex()
    {
      cancel->store(true);
      if(times.valid())
        times.wait();
    }
  };

  namespace
  {
    //! Read 'path' once, without decoding, and list the presentation time of every packet of its video streams.
    //! A stream with a packet without a time isn't indexed.
    FrameTimesT buildFrameIndex(const std::string &path, std::size_t streams, const std::atomic<bool> &cancel)
    {
      FrameTimesT times(streams);
      [[maybe_unused]] const auto start = std::chrono::steady_clock::now();
      AVFormatContext *format = nullptr;
      if(avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0)
        return times;
      const std::unique_ptr<AVFormatContext *, void (*)(AVFormatContext **)> closer(&format, avformat_close_input);
      if(avformat_find_stream_info(format, nullptr) < 0 || format->nb_streams != streams)
        return times;
      for(std::size_t i = 0; i < streams; ++i) {
        AVStream *stream = format->streams[i];
        if(stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) == 0)
          times[i].emplace();
        else
          stream->discard = AVDISCARD_ALL;// not read
      }
      AVPacketPtr packet(av_packet_alloc());
      if(!packet)
        return FrameTimesT(streams);
      while(!cancel.load(std::memory_order_relaxed) && av_read_frame(format, packet.get()) >= 0) {
        const auto i = static_cast<std::size_t>(packet->stream_index);
        // Packets an edit list cuts are decoded but never delivered.
        if(i < streams && times[i] && (packet->flags & AV_PKT_FLAG_DISCARD) == 0) {
          if(packet->pts == AV_NOPTS_VALUE) {
            SPDLOG_WARN("Frame index of '{}': stream {} has frames without a time; not indexed", path, i);
            times[i].reset();
          } else {
            times[i]->push_back(MediaTime(av_rescale_q(packet->pts, format->streams[i]->time_base, AVRational {1, AV_TIME_BASE})));
          }
        }
        av_packet_unref(packet.get());
      }
      if(cancel.load())
        return FrameTimesT(streams);
      [[maybe_unused]] std::size_t frames = 0;
      for(auto &stream : times)
        if(stream) {
          std::sort(stream->begin(), stream->end());
          frames += stream->size();
        }
      SPDLOG_DEBUG("Frame index of '{}': {} frames in {:.2f} s", path, frames,
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
      return times;
    }
  }// namespace

  const std::vector<MediaTime> *FfmpegMediaContainer::frameTimes(std::size_t streamIndex) const
  {
    if(!m_frameIndex)
      return nullptr;
    const auto &times = m_frameIndex->times.get();
    if(streamIndex >= times.size() || !times[streamIndex])
      return nullptr;
    return &*times[streamIndex];
  }

  VideoResult<std::shared_ptr<MediaContainer>> FfmpegMediaContainer::openFile(const std::string&filePath)
  {
    return openFile(filePath, FileOptions {});
  }

  VideoResult<std::shared_ptr<MediaContainer>> FfmpegMediaContainer::openFile(const std::string&filePath, const FileOptions &options)
  {
    // Create a new instance of FfmpegMediaContainer
    auto container = std::make_shared<FfmpegMediaContainer>();
    container->m_deliverRgb = options.deliverRgb;
    container->m_decodeThreads = options.decodeThreads;
    container->m_stepBackFrames = options.stepBackFrames;

    // Open the input file
    AVFormatContext* formatContext = nullptr;
    int result = avformat_open_input(&formatContext, filePath.c_str(), nullptr, nullptr);

    if (result < 0)
    {
      char errorBuffer[AV_ERROR_MAX_STRING_SIZE];
      av_strerror(result, errorBuffer, AV_ERROR_MAX_STRING_SIZE);
      SPDLOG_ERROR("FFmpeg error: Could not open input file: {} - {}", filePath, errorBuffer);
      return VideoResult<std::shared_ptr<MediaContainer>>(convertFfmpegError(result));
    }

    // Store the format context
    container->m_formatContext = formatContext;

    // Read stream information
    result = avformat_find_stream_info(formatContext, nullptr);
    if (result < 0)
    {
      container->close();
      return VideoResult<std::shared_ptr<MediaContainer>>(convertFfmpegError(result));
    }

    // Initialize codec contexts for each stream
    container->m_codecContexts.resize(formatContext->nb_streams, nullptr);
    container->m_streamTypes.resize(formatContext->nb_streams, StreamType::Unknown);

    for (unsigned int i = 0; i < formatContext->nb_streams; ++i)
    {
      AVStream* stream = formatContext->streams[i];

      // Always map the stream type first (even if there's no codec)
      container->m_streamTypes[i] = mapFfmpegStreamType(stream->codecpar->codec_type);

      // Find the decoder; try NVDEC hardware path first for HEVC/H.264 video streams
      const AVCodec* codec = nullptr;
      if (options.hardwareDecode && container->m_streamTypes[i] == StreamType::Video) {
        if (stream->codecpar->codec_id == AV_CODEC_ID_HEVC)
          codec = avcodec_find_decoder_by_name("hevc_cuvid");
        else if (stream->codecpar->codec_id == AV_CODEC_ID_H264)
          codec = avcodec_find_decoder_by_name("h264_cuvid");
        if (codec) SPDLOG_DEBUG("FfmpegMediaContainer: using hw decoder {} for stream {}", codec->name, i);
      }
      if (!codec)
        codec = avcodec_find_decoder(stream->codecpar->codec_id);
      if (!codec)
      {
        // No codec available - this is normal for DATA streams
        continue;
      }

      // Create a new codec context
      AVCodecContext* codecContext = avcodec_alloc_context3(codec);
      if (!codecContext)
      {
        continue;
      }

      // Copy the codec parameters to the codec context
      if (avcodec_parameters_to_context(codecContext, stream->codecpar) < 0)
      {
        avcodec_free_context(&codecContext);
        continue;
      }

      // FFmpeg's default is one thread; 0 lets it use one per core (a 4K HEVC frame took 59 ms on one, 5.6 ms on all).
      codecContext->thread_count = std::max(0, options.decodeThreads);
      // Open the codec; fall back to software decoder if hw fails
      if (avcodec_open2(codecContext, codec, nullptr) < 0)
      {
        avcodec_free_context(&codecContext);
        const AVCodec* swCodec = avcodec_find_decoder(stream->codecpar->codec_id);
        if (swCodec && swCodec != codec) {
          SPDLOG_WARN("FfmpegMediaContainer: hw decoder failed, falling back to {}", swCodec->name);
          codecContext = openSoftwareDecoder(stream, options.decodeThreads);
        }
        if (!codecContext) continue;
      }

      // The decoder's frame durations and times are in the stream's time base (hardware decoders such as h264_cuvid
      // gave durations about 8x too long without it).
      codecContext->pkt_timebase = stream->time_base;

      // Store the codec context
      container->m_codecContexts[i] = codecContext;
    }

    // Extract metadata from the format context
    container->extractMetadata();

    if (options.frameIndex)
    {
      container->m_frameIndex = std::make_shared<FrameIndex>();
      container->m_frameIndex->times = std::async(std::launch::async, [path = filePath, streams = std::size_t(formatContext->nb_streams),
                                                                       cancel = container->m_frameIndex->cancel]() {
                                         return buildFrameIndex(path, streams, *cancel);
                                       }).share();
    }

    return VideoResult<std::shared_ptr<MediaContainer>>(std::static_pointer_cast<MediaContainer>(container));
  }

  VideoResult<std::shared_ptr<MediaContainer>> FfmpegMediaContainer::openDevice(const DeviceParameters& params)
  {
#ifdef __APPLE__
    // FFmpeg's avfoundation input matches a rate only against the top of each of the camera's ranges, so a camera
    // offering [15 30] fps refuses 15. Then open at the lowest common rate above the one asked for that the camera
    // takes, and drop frames down to it.
    if (params.frameRate > 0)
    {
      // The camera's modes say which range holds the rate: below its top, open at the top straight away (trying the
      // rate itself only fails, with an error logged).
      const auto modes = listMacCaptureModes(params.devicePath);
      for (const auto &mode : modes)
      {
        if (mode.format != "nv12" || (params.width > 0 && (mode.width != params.width || mode.height != params.height)))
          continue;
        const auto range = detail::rateRangeFor(mode.frameRateRanges, params.frameRate);
        if (!range)
          continue;
        const float top = mode.frameRateRanges[*range].second;
        if (params.frameRate >= top - 0.05f)
          break;// the top of its range: FFmpeg can set it
        DeviceParameters faster = params;
        faster.frameRate = top;
        auto opened = openDeviceAsGiven(faster);
        if (!opened.isSuccess())
          break;// try the slower way below
        SPDLOG_INFO("Capture device '{}' runs at {:g} fps through FFmpeg; keeping frames at {:g} fps", params.devicePath, top,
                    params.frameRate);
        std::static_pointer_cast<FfmpegMediaContainer>(opened.value())->m_deliverFrameRate = params.frameRate;
        return opened;
      }
      auto direct = openDeviceAsGiven(params);
      if (direct.isSuccess())
        return direct;
      for (const float faster : {24.0f, 25.0f, 30.0f, 50.0f, 60.0f, 120.0f, 240.0f})
      {
        if (faster <= params.frameRate + 0.01f)
          continue;
        DeviceParameters retry = params;
        retry.frameRate = faster;
        auto opened = openDeviceAsGiven(retry);
        if (!opened.isSuccess())
          continue;
        SPDLOG_INFO("Capture device '{}' can't be set to {:g} fps; running it at {:g} fps and keeping frames at {:g} fps",
                    params.devicePath, params.frameRate, faster, params.frameRate);
        std::static_pointer_cast<FfmpegMediaContainer>(opened.value())->m_deliverFrameRate = params.frameRate;
        return opened;
      }
      SPDLOG_ERROR("Capture device '{}' could not be opened at {:g} fps or any common rate above it (supported modes are logged above)",
                   params.devicePath, params.frameRate);
      return direct;
    }
#endif
    return openDeviceAsGiven(params);
  }

  namespace
  {
    //! The URL without "user:password@", for logs and metadata.
    std::string withoutCredentials(const std::string &url)
    {
      const auto scheme = url.find("://");
      if (scheme == std::string::npos)
        return url;
      const auto hostStart = scheme + 3;
      const auto at = url.find('@', hostStart);
      const auto slash = url.find('/', hostStart);
      if (at == std::string::npos || (slash != std::string::npos && at > slash))
        return url;
      return url.substr(0, hostStart) + url.substr(at + 1);
    }

    std::string ffmpegErrorString(int error)
    {
      char text[AV_ERROR_MAX_STRING_SIZE] = {};
      av_strerror(error, text, sizeof(text));
      return text;
    }

    int64_t steadyNanoseconds()
    {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    int64_t deadlineAfter(float seconds)
    {
      return seconds > 0 ? steadyNanoseconds() + int64_t(double(seconds) * 1e9) : 0;
    }
  }// namespace

  VideoResult<std::shared_ptr<MediaContainer>> FfmpegMediaContainer::openNetworkStream(const NetworkStreamParameters &params)
  {
    auto container = std::make_shared<FfmpegMediaContainer>();
    const std::string shown = withoutCredentials(params.url);
    const auto schemeEnd = params.url.find("://");
    std::string scheme = schemeEnd == std::string::npos ? std::string() : params.url.substr(0, schemeEnd);
    std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return char(std::tolower(c)); });

    AVDictionary *options = nullptr;
    if (scheme == "rtsp" || scheme == "rtsps")
    {
      av_dict_set(&options, "rtsp_transport", params.transport.empty() ? "tcp" : params.transport.c_str(), 0);
      if (params.listen)
      {
        av_dict_set(&options, "rtsp_flags", "listen", 0);
        // RTSP's default listen_timeout of -1 (no limit) is passed to TCP as -1000 ms, which some FFmpeg versions
        // (9.1) reject. Give whole seconds past our own deadline, which ends the wait (no deadline: ~24 days).
        const int listenSeconds = params.openTimeout > 0 ? int(std::ceil(params.openTimeout)) + 1 : 2000000;
        av_dict_set(&options, "listen_timeout", std::to_string(listenSeconds).c_str(), 0);
      }
    }
    else if (!params.transport.empty())
    {
      SPDLOG_ERROR("Network stream '{}': transport is for RTSP only", shown);
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::InvalidArgument);
    }
    if ((scheme == "rtmp" || scheme == "rtmps") && params.listen)
      av_dict_set(&options, "listen", "1", 0);
    else if (params.listen && scheme != "rtsp" && scheme != "rtsps")
    {
      SPDLOG_ERROR("Network stream '{}': listen is for RTSP and RTMP (SRT: mode=listener; UDP: udp://@:port)", shown);
      av_dict_free(&options);
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::InvalidArgument);
    }
    if (scheme == "udp")
      av_dict_set(&options, "overrun_nonfatal", "1", 0);// a slow reader loses packets rather than the stream
    // Packets as they come, not held back while the stream is identified.
    av_dict_set(&options, "fflags", "nobuffer", 0);

    // FFmpeg's blocking calls check this; opening is bounded by the open timeout, reads by armReadDeadline().
    container->m_interrupt = std::make_unique<Interrupt>();
    container->m_interrupt->external = params.cancel;
    container->m_interrupt->deadline = deadlineAfter(params.openTimeout);
    AVFormatContext *formatContext = avformat_alloc_context();
    if (formatContext == nullptr)
    {
      av_dict_free(&options);
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::MemoryError);
    }
    formatContext->interrupt_callback.callback = [](void *opaque) -> int {
      const auto *interrupt = static_cast<const Interrupt *>(opaque);
      if (interrupt->cancelled || (interrupt->external && *interrupt->external))
        return 1;
      const int64_t deadline = interrupt->deadline;
      return deadline != 0 && steadyNanoseconds() > deadline ? 1 : 0;
    };
    formatContext->interrupt_callback.opaque = container->m_interrupt.get();

    int result = avformat_open_input(&formatContext, params.url.c_str(), nullptr, &options);
    av_dict_free(&options);
    if (result < 0)
    {
      // avformat_open_input() frees the context on failure.
      if (result == AVERROR_EXIT)
        SPDLOG_WARN("Network stream '{}': {} within {} s", shown, params.listen ? "no sender connected" : "couldn't connect", params.openTimeout);
      else
        SPDLOG_WARN("Network stream '{}': can't open: {}", shown, ffmpegErrorString(result));
      return VideoResult<std::shared_ptr<MediaContainer>>(result == AVERROR_EXIT ? VideoErrorCode::ResourceUnavailable : convertFfmpegError(result));
    }
    container->m_formatContext = formatContext;
    result = avformat_find_stream_info(formatContext, nullptr);
    if (result < 0)
    {
      SPDLOG_WARN("Network stream '{}': {}", shown,
                  result == AVERROR_EXIT ? fmt::format("couldn't identify the stream within {} s", params.openTimeout) : ffmpegErrorString(result));
      container->close();
      return VideoResult<std::shared_ptr<MediaContainer>>(result == AVERROR_EXIT ? VideoErrorCode::ResourceUnavailable : convertFfmpegError(result));
    }
    container->m_interrupt->deadline = 0;// reads arm their own

    container->openLiveDecoders(false);
    container->extractMetadata();
    container->m_isLiveDevice = true;
    container->m_jpegToRgb = params.preferRgb && haveJpegToRgb();
    container->m_preferRgb = params.preferRgb;
    container->m_readTimeout = params.readTimeout;
    container->m_metadata["stream.url"] = shown;
    container->m_metadata["stream.protocol"] = scheme;
    return VideoResult<std::shared_ptr<MediaContainer>>(std::static_pointer_cast<MediaContainer>(container));
  }

  void FfmpegMediaContainer::armReadDeadline()
  {
    if (m_interrupt)
      m_interrupt->deadline = deadlineAfter(m_readTimeout);
  }

  void FfmpegMediaContainer::cancelReads()
  {
    if (m_interrupt)
      m_interrupt->cancelled = true;
  }

  AVCodecContext *FfmpegMediaContainer::softwareDecoderFor(std::size_t streamIndex, AVCodecContext *failed, bool simulated)
  {
    std::unique_lock lock(m_mutex);
    if (!m_formatContext || streamIndex >= m_codecContexts.size())
      return nullptr;
    AVCodecContext *current = m_codecContexts[streamIndex];
    if (current != failed)
      return current;// another iterator has replaced it
    const bool hardware = failed != nullptr && failed->codec != nullptr && (failed->codec->capabilities & AV_CODEC_CAP_HARDWARE) != 0;
    if (!hardware && !simulated)
      return nullptr;
    const char *failedName = failed != nullptr && failed->codec != nullptr ? failed->codec->name : "?";
    AVCodecContext *replacement = openSoftwareDecoder(m_formatContext->streams[streamIndex], m_decodeThreads);
    if (!replacement)
    {
      SPDLOG_WARN("FfmpegMediaContainer: no software decoder to take over stream {} from {}", streamIndex, failedName);
      return nullptr;
    }
    SPDLOG_WARN("FfmpegMediaContainer: decoder {} failed on stream {}; going on with {}", failedName, streamIndex, replacement->codec->name);
    m_retiredCodecContexts.push_back(failed);
    m_codecContexts[streamIndex] = replacement;
    return replacement;
  }

  void FfmpegMediaContainer::openLiveDecoders(bool lowDelay)
  {
    // Initialise codec contexts for each stream
    m_codecContexts.resize(m_formatContext->nb_streams, nullptr);
    m_streamTypes.resize(m_formatContext->nb_streams, StreamType::Unknown);

    for (unsigned int i = 0; i < m_formatContext->nb_streams; ++i)
    {
      AVStream* stream = m_formatContext->streams[i];

      // Always map the stream type first (even if there's no codec)
      m_streamTypes[i] = mapFfmpegStreamType(stream->codecpar->codec_type);

      // Find the decoder for this stream
      const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
      if (!codec)
      {
        // No codec available - this is normal for DATA streams
        continue;
      }

      // Create a new codec context
      AVCodecContext* codecContext = avcodec_alloc_context3(codec);
      if (!codecContext)
      {
        continue;
      }

      // Copy the codec parameters to the codec context
      if (avcodec_parameters_to_context(codecContext, stream->codecpar) < 0)
      {
        avcodec_free_context(&codecContext);
        continue;
      }

      // Capture devices: output each frame as soon as it's decoded (they send no B-frames, which this would put out
      // of order). Network streams may have B-frames (OBS's x264 does); decoders still give frames without delay
      // when there are none.
      if (lowDelay)
        codecContext->flags |= AV_CODEC_FLAG_LOW_DELAY;
      if (avcodec_open2(codecContext, codec, nullptr) < 0)
      {
        avcodec_free_context(&codecContext);
        continue;
      }

      // The decoder's frame durations and times are in the stream's time base (hardware decoders such as h264_cuvid
      // gave durations about 8x too long without it).
      codecContext->pkt_timebase = stream->time_base;

      // Store the codec context
      m_codecContexts[i] = codecContext;
    }
  }

  VideoResult<std::shared_ptr<MediaContainer>> FfmpegMediaContainer::openDeviceAsGiven(const DeviceParameters& params)
  {
    SPDLOG_DEBUG("openDevice called");

    // Create a new instance of FfmpegMediaContainer
    auto container = std::make_shared<FfmpegMediaContainer>();

    SPDLOG_DEBUG("Container created");

    // Determine the device path and input format based on platform
    // Device path formats:
    //   Linux: "/dev/videoN" (e.g., "/dev/video0")
    //   macOS: "N" where N is device index (e.g., "0" for first camera)
    //   Windows: "video=Device Name" (e.g., "video=Integrated Camera")
    std::string devicePath = params.devicePath;
    const AVInputFormat* inputFormat = nullptr;

#ifdef __linux__
    // Linux: Use V4L2
    if (devicePath.empty())
    {
      devicePath = "/dev/video0";
    }

    SPDLOG_DEBUG("Device path (Linux): {}", devicePath);

    // Find the v4l2 input format (try both names)
    inputFormat = av_find_input_format("v4l2");
    if (!inputFormat)
    {
      inputFormat = av_find_input_format("video4linux2");
    }
    if (!inputFormat)
    {
      SPDLOG_ERROR("V4L2 input format not found. Make sure FFmpeg was compiled with V4L2 support.");
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::UnsupportedFormat);
    }
#elif defined(__APPLE__)
    // macOS: Use AVFoundation
    if (devicePath.empty())
    {
      devicePath = "0"; // Default to first camera
    }

    SPDLOG_DEBUG("Device path (macOS): {}", devicePath);

    inputFormat = av_find_input_format("avfoundation");
    if (!inputFormat)
    {
      SPDLOG_ERROR("AVFoundation input format not found. Make sure FFmpeg was compiled with AVFoundation support.");
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::UnsupportedFormat);
    }
#elif defined(_WIN32)
    // Windows: Use DirectShow
    if (devicePath.empty())
    {
      devicePath = "video=Integrated Camera"; // Common default
    }

    SPDLOG_DEBUG("Device path (Windows): {}", devicePath);

    inputFormat = av_find_input_format("dshow");
    if (!inputFormat)
    {
      SPDLOG_ERROR("DirectShow input format not found. Make sure FFmpeg was compiled with DirectShow support.");
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::UnsupportedFormat);
    }
#else
    SPDLOG_ERROR("Video capture not supported on this platform");
    return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::NotImplemented);
#endif

    // Set up device options
    AVDictionary* options = nullptr;

    // Set resolution if specified
    if (params.width > 0 && params.height > 0)
    {
      std::string videoSize = std::to_string(params.width) + "x" + std::to_string(params.height);
      av_dict_set(&options, "video_size", videoSize.c_str(), 0);
    }

    // Set frame rate if specified
    if (params.frameRate > 0.0f)
    {
      // Round to nearest integer for better compatibility with device constraints
      // AVFoundation and other capture APIs typically support exact integer frame rates
      int roundedFrameRate = static_cast<int>(params.frameRate + 0.5f);
      std::string frameRate = std::to_string(roundedFrameRate);
      av_dict_set(&options, "framerate", frameRate.c_str(), 0);

      SPDLOG_DEBUG("Setting frame rate: {} (rounded from {})", frameRate, params.frameRate);
    }
#ifdef __APPLE__
    else
    {
      // On macOS, explicitly set a common default frame rate to avoid issues
      // Most webcams support 30 fps as a safe default
      av_dict_set(&options, "framerate", "30", 0);
      SPDLOG_DEBUG("Using default frame rate of 30 fps for AVFoundation");
    }
#endif

    // Set pixel format if specified
    if (!params.pixelFormat.empty())
    {
#ifdef __linux__
      // V4L2 takes compressed formats (mjpeg, h264) and raw ones (yuyv422) through input_format; its
      // pixel_format option is for raw formats only, so "mjpeg" there was ignored.
      av_dict_set(&options, "input_format", params.pixelFormat.c_str(), 0);
#else
      av_dict_set(&options, "pixel_format", params.pixelFormat.c_str(), 0);
#endif
    }
#ifdef __APPLE__
    else
    {
      // FFmpeg's avfoundation input defaults to yuv420p, which Mac cameras don't offer, so it warned on every
      // open before falling back to another format. Ask for nv12, the cameras' own format (FFmpeg still falls
      // back if a device lacks it).
      av_dict_set(&options, "pixel_format", "nv12", 0);
    }
#endif

#ifdef __APPLE__
    // macOS-specific options for better device initialization
    // Increase probesize to properly detect stream parameters
    av_dict_set(&options, "probesize", "10M", 0);
    // Allow more time for stream analysis
    av_dict_set(&options, "analyzeduration", "2000000", 0);
#endif

    // Open the device
    AVFormatContext* formatContext = nullptr;
#ifdef __linux__
    // Non-blocking reads, so a device that stops delivering frames is reported after readTimeout instead of
    // blocking forever (V4L2 opens the device O_NONBLOCK when the flag is set before opening).
    formatContext = avformat_alloc_context();
    if (formatContext == nullptr)
    {
      av_dict_free(&options);
      return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::MemoryError);
    }
    formatContext->flags |= AVFMT_FLAG_NONBLOCK;
#endif
    // Bound opening and probing by the read timeout too: with no frames, probing a non-blocking device retries
    // until interrupted. (A camera giving nothing took 35 s to fail.)
    struct OpenDeadline {
      std::chrono::steady_clock::time_point at;
    };
    OpenDeadline deadline {std::chrono::steady_clock::now()
                           + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(params.readTimeout))};
    if (params.readTimeout > 0)
    {
      if (formatContext == nullptr)
        formatContext = avformat_alloc_context();
      if (formatContext != nullptr)
      {
        formatContext->interrupt_callback.callback = [](void *opaque) -> int {
          return std::chrono::steady_clock::now() > static_cast<OpenDeadline *>(opaque)->at ? 1 : 0;
        };
        formatContext->interrupt_callback.opaque = &deadline;
      }
    }
#ifdef __linux__
    // The descriptor FFmpeg's V4L2 input opens on the device is the one not open before, so reads can wait on it.
    const std::set<int> openBefore = descriptorsOpenOn(devicePath);
#endif
    int result = avformat_open_input(&formatContext, devicePath.c_str(), inputFormat, &options);
#ifdef __linux__
    if (result >= 0)
    {
      std::set<int> opened = descriptorsOpenOn(devicePath);
      for (int fd : openBefore)
        opened.erase(fd);
      if (opened.size() == 1)
        container->m_deviceFd = *opened.begin();
      else
        SPDLOG_DEBUG("Capture device '{}': can't tell FFmpeg's descriptor ({} new); reads will poll", devicePath, opened.size());
    }
#endif

    // Free the option dictionary
    av_dict_free(&options);

    if (result < 0)
    {
      char errorBuffer[AV_ERROR_MAX_STRING_SIZE];
      av_strerror(result, errorBuffer, AV_ERROR_MAX_STRING_SIZE);
      SPDLOG_ERROR("FFmpeg error: Could not open capture device: {} - {}", devicePath, errorBuffer);
      return VideoResult<std::shared_ptr<MediaContainer>>(convertFfmpegError(result));
    }

    // Store the format context
    container->m_formatContext = formatContext;

    // Read stream information
    result = avformat_find_stream_info(formatContext, nullptr);
    // The deadline only covers opening; reads have their own timeout.
    formatContext->interrupt_callback = AVIOInterruptCB {nullptr, nullptr};
    if (result < 0)
    {
      if (result == AVERROR_EXIT)
        SPDLOG_ERROR("Capture device '{}' delivered nothing to identify its stream within {} s", devicePath, params.readTimeout);
      container->close();
      return VideoResult<std::shared_ptr<MediaContainer>>(convertFfmpegError(result));
    }

    // Devices may adjust a request they can't meet (FFmpeg's V4L2 input only logs that the driver changed the
    // size), so check the stream is what was asked for rather than silently delivering something else.
    for (unsigned int i = 0; i < formatContext->nb_streams; ++i)
    {
      const AVStream *stream = formatContext->streams[i];
      if (stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
        continue;
      std::string mismatch;
      if (params.width > 0 && (stream->codecpar->width != params.width || stream->codecpar->height != params.height))
        mismatch = fmt::format("size {}x{} (asked for {}x{})", stream->codecpar->width, stream->codecpar->height, params.width, params.height);
      const AVRational rate = stream->avg_frame_rate.num > 0 ? stream->avg_frame_rate : stream->r_frame_rate;
      if (mismatch.empty() && params.frameRate > 0 && rate.num > 0 && rate.den > 0
          && std::abs(av_q2d(rate) - double(params.frameRate)) > 0.05 * std::max(1.0, double(params.frameRate) / 30.0))
        mismatch = fmt::format("{:g} fps (asked for {:g})", av_q2d(rate), params.frameRate);
      if (mismatch.empty() && !params.pixelFormat.empty())
      {
        const AVCodecDescriptor *codec = avcodec_descriptor_get(stream->codecpar->codec_id);
        const char *pixFmt = av_get_pix_fmt_name(static_cast<AVPixelFormat>(stream->codecpar->format));
        const bool raw = stream->codecpar->codec_id == AV_CODEC_ID_RAWVIDEO;
        const std::string actual = raw ? (pixFmt ? pixFmt : "?") : (codec ? codec->name : "?");
        if (actual != params.pixelFormat)
          mismatch = fmt::format("format {} (asked for {})", actual, params.pixelFormat);
      }
      if (!mismatch.empty())
      {
        SPDLOG_ERROR("Capture device '{}' opened with {}", devicePath, mismatch);
        container->close();
        return VideoResult<std::shared_ptr<MediaContainer>>(VideoErrorCode::UnsupportedFormat);
      }
      break;
    }

    container->openLiveDecoders(true);

    // Extract metadata from the format context
    container->extractMetadata();

    container->m_isLiveDevice = true;
    container->m_jpegToRgb = params.preferRgb && haveJpegToRgb();
    container->m_preferRgb = params.preferRgb;
    container->m_readTimeout = params.readTimeout;

    // Which physical camera this is (see CaptureDeviceIdentity), as "capture.*" metadata.
    if (auto identity = captureDeviceIdentity(devicePath))
    {
      container->m_metadata["capture.device"] = identity->devicePath;
      container->m_metadata["capture.name"] = identity->name;
      container->m_metadata["capture.driver"] = identity->driver;
      container->m_metadata["capture.busInfo"] = identity->busInfo;
      container->m_metadata["capture.usb"] = identity->vendorId.empty() ? std::string() : identity->vendorId + ":" + identity->productId;
      container->m_metadata["capture.serial"] = identity->serial;
      container->m_metadata["capture.port"] = identity->usbPort;
    }

    return VideoResult<std::shared_ptr<MediaContainer>>(std::static_pointer_cast<MediaContainer>(container));
  }

  VideoResult<std::vector<DeviceInfo>> FfmpegMediaContainer::enumerateDevices()
  {
    std::vector<DeviceInfo> devices;

#ifdef __linux__
    // On Linux, enumerate V4L2 devices
    // Try to open video devices from /dev/video0 to /dev/video31
    for (int i = 0; i < 32; ++i)
    {
      std::string devicePath = "/dev/video" + std::to_string(i);

      // Try to open the device
      int fd = ::open(devicePath.c_str(), O_RDONLY);
      if (fd < 0)
      {
        continue;
      }

      // Query device capabilities
      struct v4l2_capability cap;
      if (::ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0)
      {
        // Check if this is a video capture device
        if (cap.device_caps & V4L2_CAP_VIDEO_CAPTURE || cap.capabilities & V4L2_CAP_VIDEO_CAPTURE)
        {
          DeviceInfo info;
          info.path = devicePath;
          info.name = reinterpret_cast<const char*>(cap.card);
          info.driver = reinterpret_cast<const char*>(cap.driver);
          info.busInfo = reinterpret_cast<const char*>(cap.bus_info);

          // Query supported formats
          struct v4l2_fmtdesc fmtDesc;
          fmtDesc.index = 0;
          fmtDesc.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

          while (::ioctl(fd, VIDIOC_ENUM_FMT, &fmtDesc) == 0)
          {
            info.supportedFormats.push_back(reinterpret_cast<const char*>(fmtDesc.description));
            fmtDesc.index++;
          }

          devices.push_back(info);
        }
      }

      ::close(fd);
    }
#elif defined(__APPLE__)
    // On macOS, enumerate AVFoundation devices using FFmpeg's avdevice API
    const AVInputFormat* inputFormat = av_find_input_format("avfoundation");
    if (!inputFormat)
    {
      SPDLOG_ERROR("AVFoundation input format not found");
      return VideoResult<std::vector<DeviceInfo>>(VideoErrorCode::UnsupportedFormat);
    }

    // Use FFmpeg's device enumeration
    AVDeviceInfoList* deviceList = nullptr;
    AVDictionary* options = nullptr;

    int result = avdevice_list_input_sources(inputFormat, nullptr, options, &deviceList);
    if (result >= 0 && deviceList)
    {
      for (int i = 0; i < deviceList->nb_devices; ++i)
      {
        AVDeviceInfo* devInfo = deviceList->devices[i];

        DeviceInfo info;
        info.path = std::to_string(i);
        info.name = devInfo->device_description ? devInfo->device_description : devInfo->device_name;
        info.driver = "AVFoundation";
        info.busInfo = devInfo->device_name;

        // List common formats supported by AVFoundation
        info.supportedFormats.push_back("YUV 4:2:2");
        info.supportedFormats.push_back("BGRA");

        devices.push_back(info);
      }

      avdevice_free_list_devices(&deviceList);
    }
    else
    {
      SPDLOG_WARN("Failed to enumerate AVFoundation devices");
    }
#elif defined(_WIN32)
    // On Windows, enumerate DirectShow devices using FFmpeg's avdevice API
    const AVInputFormat* inputFormat = av_find_input_format("dshow");
    if (!inputFormat)
    {
      SPDLOG_ERROR("DirectShow input format not found");
      return VideoResult<std::vector<DeviceInfo>>(VideoErrorCode::UnsupportedFormat);
    }

    // Use FFmpeg's device enumeration
    AVDeviceInfoList* deviceList = nullptr;
    AVDictionary* options = nullptr;

    int result = avdevice_list_input_sources(inputFormat, nullptr, options, &deviceList);
    if (result >= 0 && deviceList)
    {
      for (int i = 0; i < deviceList->nb_devices; ++i)
      {
        AVDeviceInfo* devInfo = deviceList->devices[i];

        DeviceInfo info;
        info.path = std::string("video=") + devInfo->device_name;
        info.name = devInfo->device_description ? devInfo->device_description : devInfo->device_name;
        info.driver = "DirectShow";
        info.busInfo = "";

        devices.push_back(info);
      }

      avdevice_free_list_devices(&deviceList);
    }
    else
    {
      SPDLOG_WARN("Failed to enumerate DirectShow devices");
    }
#else
    SPDLOG_WARN("Device enumeration is not supported on this platform");
    return VideoResult<std::vector<DeviceInfo>>(VideoErrorCode::NotImplemented);
#endif

    return VideoResult<std::vector<DeviceInfo>>(devices);
  }

  bool FfmpegMediaContainer::isOpen() const
  {
    return m_formatContext != nullptr;
  }

  VideoResult<void> FfmpegMediaContainer::close()
  {
    std::unique_lock lock(m_mutex);

    // Free all codec contexts
    for (auto codecContext : m_codecContexts)
    {
      if (codecContext)
      {
        avcodec_free_context(&codecContext);
      }
    }
    m_codecContexts.clear();
    for (auto codecContext : m_retiredCodecContexts)
      avcodec_free_context(&codecContext);
    m_retiredCodecContexts.clear();

    // Close the format context
    if (m_formatContext)
    {
      avformat_close_input(&m_formatContext);
      m_formatContext = nullptr;
    }

    // Clear metadata
    m_metadata.clear();
    m_streamTypes.clear();
    m_frameIndex.reset();// stops building it

    return VideoResult<void>(VideoErrorCode::Success);
  }

  std::size_t FfmpegMediaContainer::streamCount() const
  {
    std::shared_lock lock(m_mutex);
    return m_formatContext ? m_formatContext->nb_streams : 0;
  }

  StreamType FfmpegMediaContainer::streamType(std::size_t streamIndex) const
  {
    if (!m_formatContext || streamIndex >= m_streamTypes.size())
    {
      return StreamType::Unknown;
    }

    return m_streamTypes[streamIndex];
  }

  uint32_t FfmpegMediaContainer::streamCodecTag(std::size_t streamIndex) const
  {
    if (!m_formatContext || streamIndex >= m_formatContext->nb_streams)
      return 0;
    return m_formatContext->streams[streamIndex]->codecpar->codec_tag;
  }

  VideoResult<VideoProperties> FfmpegMediaContainer::videoProperties(std::size_t streamIndex) const
  {
    std::shared_lock lock(m_mutex);

    if (!m_formatContext || streamIndex >= m_formatContext->nb_streams)
    {
      return VideoResult<VideoProperties>(VideoErrorCode::InvalidOperation);
    }

    if (m_streamTypes[streamIndex] != StreamType::Video)
    {
      return VideoResult<VideoProperties>(VideoErrorCode::InvalidOperation);
    }

    AVStream* stream = m_formatContext->streams[streamIndex];
    AVCodecContext* codecContext = m_codecContexts[streamIndex];

    if (!stream || !codecContext)
    {
      return VideoResult<VideoProperties>(VideoErrorCode::ResourceUnavailable);
    }

    VideoProperties props;
    props.width = codecContext->width;
    props.height = codecContext->height;

    // Calculate frame rate (can be variable)
    if (stream->avg_frame_rate.num && stream->avg_frame_rate.den)
    {
      props.frameRate = static_cast<float>(stream->avg_frame_rate.num) / static_cast<float>(stream->avg_frame_rate.den);
    }
    else if (stream->r_frame_rate.num && stream->r_frame_rate.den)
    {
      props.frameRate = static_cast<float>(stream->r_frame_rate.num) / static_cast<float>(stream->r_frame_rate.den);
    }
    else
    {
      props.frameRate = 0.0f;
    }

    props.isVariableFrameRate = (stream->avg_frame_rate.num != stream->r_frame_rate.num ||
      stream->avg_frame_rate.den != stream->r_frame_rate.den);

    // Set codec information
    props.codec = getCodecInfo(codecContext);

    // Duration
    if (stream->duration != AV_NOPTS_VALUE)
    {
      int64_t duration_us = av_rescale_q(stream->duration, stream->time_base, AVRational{1, AV_TIME_BASE});
      props.duration = MediaTime(duration_us);
    }
    else if (m_formatContext->duration != AV_NOPTS_VALUE)
    {
      props.duration = MediaTime(m_formatContext->duration);
    }
    else
    {
      props.duration = MediaTime(0);
    }

    // Estimate total frames if not available
    if (stream->nb_frames > 0)
    {
      props.totalFrames = stream->nb_frames;
    }
    else if (props.duration.count() > 0 && props.frameRate > 0)
    {
      props.totalFrames = static_cast<int64_t>(static_cast<double>(props.duration.count()) * static_cast<double>(props.
        frameRate) / 1000000.0);
    }
    else
    {
      props.totalFrames = 0;
    }

    // Pixel format
    props.pixelFormat = av_get_pix_fmt_name(codecContext->pix_fmt)
                          ? av_get_pix_fmt_name(codecContext->pix_fmt)
                          : "unknown";

    return VideoResult<VideoProperties>(props);
  }

  VideoResult<AudioProperties> FfmpegMediaContainer::audioProperties(std::size_t streamIndex) const
  {
    std::shared_lock lock(m_mutex);

    if (!m_formatContext || streamIndex >= m_formatContext->nb_streams)
    {
      return VideoResult<AudioProperties>(VideoErrorCode::InvalidOperation);
    }

    if (m_streamTypes[streamIndex] != StreamType::Audio)
    {
      return VideoResult<AudioProperties>(VideoErrorCode::InvalidOperation);
    }

    AVStream* stream = m_formatContext->streams[streamIndex];
    AVCodecContext* codecContext = m_codecContexts[streamIndex];

    if (!stream || !codecContext)
    {
      return VideoResult<AudioProperties>(VideoErrorCode::ResourceUnavailable);
    }

    AudioProperties props;
    props.sampleRate = codecContext->sample_rate;
    props.channels = codecContext->ch_layout.nb_channels;

    // Get bits per sample
    switch (codecContext->sample_fmt)
    {
      case AV_SAMPLE_FMT_U8:
      case AV_SAMPLE_FMT_U8P:
        props.bitsPerSample = 8;
        break;
      case AV_SAMPLE_FMT_S16:
      case AV_SAMPLE_FMT_S16P:
        props.bitsPerSample = 16;
        break;
      case AV_SAMPLE_FMT_S32:
      case AV_SAMPLE_FMT_S32P:
      case AV_SAMPLE_FMT_FLT:
      case AV_SAMPLE_FMT_FLTP:
        props.bitsPerSample = 32;
        break;
      case AV_SAMPLE_FMT_DBL:
      case AV_SAMPLE_FMT_DBLP:
        props.bitsPerSample = 64;
        break;
      default:
        props.bitsPerSample = 0;
        break;
    }

    // Set codec information
    props.codec = getCodecInfo(codecContext);

    // Duration
    if (stream->duration != AV_NOPTS_VALUE)
    {
      int64_t duration_us = av_rescale_q(stream->duration, stream->time_base, AVRational{1, AV_TIME_BASE});
      props.duration = MediaTime(duration_us);
    }
    else if (m_formatContext->duration != AV_NOPTS_VALUE)
    {
      props.duration = MediaTime(m_formatContext->duration);
    }
    else
    {
      props.duration = MediaTime(0);
    }

    // Estimate total samples
    if (props.duration.count() > 0 && props.sampleRate > 0)
    {
      props.totalSamples = static_cast<int64_t>(static_cast<double>(props.duration.count() * props.sampleRate) /
        1000000.0);
    }
    else
    {
      props.totalSamples = 0;
    }

    return VideoResult<AudioProperties>(props);
  }

  VideoResult<DataProperties> FfmpegMediaContainer::dataProperties(std::size_t streamIndex) const
  {
    std::shared_lock lock(m_mutex);

    if (!m_formatContext || streamIndex >= m_formatContext->nb_streams)
    {
      return VideoResult<DataProperties>(VideoErrorCode::InvalidOperation);
    }

    if (m_streamTypes[streamIndex] != StreamType::Data)
    {
      return VideoResult<DataProperties>(VideoErrorCode::InvalidOperation);
    }

    AVStream* stream = m_formatContext->streams[streamIndex];

    if (!stream)
    {
      return VideoResult<DataProperties>(VideoErrorCode::ResourceUnavailable);
    }

    DataProperties props;

    // Try to identify the metadata format
    props.format = "UNKNOWN";
    props.dataTypeName = "BINARY";

    // Duration
    if (stream->duration != AV_NOPTS_VALUE)
    {
      int64_t duration_us = av_rescale_q(stream->duration, stream->time_base, AVRational{1, AV_TIME_BASE});
      props.duration = MediaTime(duration_us);
    }
    else if (m_formatContext->duration != AV_NOPTS_VALUE)
    {
      props.duration = MediaTime(m_formatContext->duration);
    }
    else
    {
      props.duration = MediaTime(0);
    }

    // We can't easily determine the total number of metadata items or the sample rate
    props.totalItems = 0;
    props.sampleRate = 0.0f;

    return VideoResult<DataProperties>(props);
  }

  MediaTime FfmpegMediaContainer::duration() const
  {
    std::shared_lock lock(m_mutex);

    if (!m_formatContext)
    {
      return MediaTime(0);
    }

    // Use the container duration if available
    if (m_formatContext->duration != AV_NOPTS_VALUE)
    {
      return MediaTime(m_formatContext->duration);
    }

    // Otherwise, find the longest stream
    MediaTime maxDuration(0);

    for (unsigned int i = 0; i < m_formatContext->nb_streams; ++i)
    {
      AVStream* stream = m_formatContext->streams[i];

      if (stream->duration != AV_NOPTS_VALUE)
      {
        int64_t duration_us = av_rescale_q(stream->duration, stream->time_base, AVRational{1, AV_TIME_BASE});
        maxDuration = std::max(maxDuration, MediaTime(duration_us));
      }
    }

    return maxDuration;
  }

  VideoResult<std::shared_ptr<StreamIterator>> FfmpegMediaContainer::createIterator(std::size_t streamIndex)
  {
    {
      std::shared_lock lock(m_mutex);
      if (!m_formatContext || streamIndex >= m_formatContext->nb_streams)
      {
        return VideoResult<std::shared_ptr<StreamIterator>>(VideoErrorCode::InvalidOperation);
      }
    }
    // The lock is released before constructing the iterator: its constructor calls back into this container,
    // which takes m_mutex again, and a second shared lock on the same thread is undefined (it deadlocks if a
    // writer is waiting between the two).

    // Create a new iterator for the specified stream
    try
    {
      std::vector<std::size_t> streamsIndexList = { streamIndex };
      auto iterator = std::make_shared<FfmpegMultiStreamIterator>(
        std::static_pointer_cast<FfmpegMediaContainer>(shared_from_this()),
        streamsIndexList
      );

      return VideoResult<std::shared_ptr<StreamIterator>>(
        std::static_pointer_cast<StreamIterator>(iterator)
      );
    }
    catch (const std::exception&e)
    {
      SPDLOG_ERROR("Exception creating stream iterator: {}", e.what());
      return VideoResult<std::shared_ptr<StreamIterator>>(VideoErrorCode::ResourceAllocationError);
    }
  }

  //! Create an iterator for a set of streams.
  [[nodiscard]] VideoResult<std::shared_ptr<StreamIterator>> FfmpegMediaContainer::createIterator(std::vector<std::size_t> streams)
  {
    {
      std::shared_lock lock(m_mutex);
      if (!m_formatContext)
      {
        return VideoResult<std::shared_ptr<StreamIterator>>(VideoErrorCode::InvalidOperation);
      }
    }
    // Lock released before constructing the iterator; see createIterator(std::size_t).

    // Create a new iterator for the specified stream
    try
    {
      auto iterator = std::make_shared<FfmpegMultiStreamIterator>(
        std::static_pointer_cast<FfmpegMediaContainer>(shared_from_this()),
        streams
      );

      return VideoResult<std::shared_ptr<StreamIterator>>(
        std::static_pointer_cast<StreamIterator>(iterator)
      );
    }
    catch (const std::exception&e)
    {
      SPDLOG_ERROR("Exception creating stream iterator: {}", e.what());
      return VideoResult<std::shared_ptr<StreamIterator>>(VideoErrorCode::ResourceAllocationError);
    }
  }


  std::map<std::string, std::string> FfmpegMediaContainer::metadata() const
  {
    std::shared_lock lock(m_mutex);
    return m_metadata;
  }

  namespace
  {
    //! A metadata entry by key, ignoring case as FFmpeg's av_dict_get does: Matroska stores tag names in upper case
    //! (a "camera_serial" tag reads back as "CAMERA_SERIAL").
    const std::string *findMetadata(const std::map<std::string, std::string> &metadata, const std::string &key)
    {
      if (auto it = metadata.find(key); it != metadata.end())
        return &it->second;
      for (const auto &[name, value] : metadata)
        if (name.size() == key.size()
            && std::equal(name.begin(), name.end(), key.begin(), [](char a, char b) {
                 return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
               }))
          return &value;
      return nullptr;
    }
  }

  std::string FfmpegMediaContainer::metadata(const std::string&key) const
  {
    std::shared_lock lock(m_mutex);
    const std::string *value = findMetadata(m_metadata, key);
    return value != nullptr ? *value : std::string();
  }

  bool FfmpegMediaContainer::hasMetadata(const std::string&key) const
  {
    std::shared_lock lock(m_mutex);
    return findMetadata(m_metadata, key) != nullptr;
  }

  std::vector<FfmpegMediaContainer::Attachment> FfmpegMediaContainer::attachments() const
  {
    std::vector<Attachment> result;
    if (!m_formatContext)
      return result;
    for (unsigned int i = 0; i < m_formatContext->nb_streams; ++i)
    {
      const AVStream* stream = m_formatContext->streams[i];
      if (!stream || stream->codecpar->codec_type != AVMEDIA_TYPE_ATTACHMENT)
        continue;
      Attachment attachment;
      if (const AVDictionaryEntry* name = av_dict_get(stream->metadata, "filename", nullptr, 0))
        attachment.name = name->value;
      if (const AVDictionaryEntry* mime = av_dict_get(stream->metadata, "mimetype", nullptr, 0))
        attachment.mimeType = mime->value;
      if (stream->codecpar->extradata != nullptr && stream->codecpar->extradata_size > 0)
        attachment.data.assign(reinterpret_cast<const char*>(stream->codecpar->extradata),
                               static_cast<std::size_t>(stream->codecpar->extradata_size));
      result.push_back(std::move(attachment));
    }
    return result;
  }

  void FfmpegMediaContainer::extractMetadata()
  {
    if (!m_formatContext)
    {
      return;
    }

    // Extract metadata from the format context
    AVDictionaryEntry* tag = nullptr;
    while ((tag = av_dict_get(m_formatContext->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
    {
      m_metadata[tag->key] = tag->value;
    }

    // Extract metadata from each stream
    for (unsigned int i = 0; i < m_formatContext->nb_streams; ++i)
    {
      AVStream* stream = m_formatContext->streams[i];

      if (!stream)
      {
        continue;
      }

      tag = nullptr;
      while ((tag = av_dict_get(stream->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
      {
        // Prefix stream metadata with stream index to avoid collisions
        std::string key = fmt::format("stream_{}_{}", i, tag->key);
        m_metadata[key] = tag->value;
      }
    }
  }

  StreamType FfmpegMediaContainer::mapFfmpegStreamType(int ffmpegStreamType)
  {
    switch (ffmpegStreamType)
    {
      case AVMEDIA_TYPE_VIDEO:
        return StreamType::Video;
      case AVMEDIA_TYPE_AUDIO:
        return StreamType::Audio;
      case AVMEDIA_TYPE_SUBTITLE:
        return StreamType::Subtitle;
      case AVMEDIA_TYPE_DATA:
        return StreamType::Data;
      default:
        return StreamType::Unknown;
    }
  }

  CodecInfo FfmpegMediaContainer::getCodecInfo(const AVCodecContext* codecContext)
  {
    CodecInfo info;

    if (!codecContext || !codecContext->codec)
    {
      info.name = "unknown";
      info.longName = "Unknown Codec";
      info.isLossless = false;
      return info;
    }

    info.name = codecContext->codec->name;
    info.longName = codecContext->codec->long_name;

    // Determine if the codec is lossless (simplified check)
    // A more comprehensive check would involve specific codec properties
    info.isLossless = (
      strstr(codecContext->codec->name, "pcm") != nullptr ||
      strstr(codecContext->codec->name, "png") != nullptr ||
      strstr(codecContext->codec->name, "huffyuv") != nullptr ||
      strstr(codecContext->codec->name, "ffv1") != nullptr
    );

    return info;
  }

  VideoErrorCode FfmpegMediaContainer::convertFfmpegError(int ffmpegError)
  {
    // Use pragma to suppress old-style cast warnings from FFmpeg macros
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"

    switch (ffmpegError)
    {
      case AVERROR_EOF:
        return VideoErrorCode::EndOfStream;
      case AVERROR(ENOMEM):
        return VideoErrorCode::ResourceAllocationError;
      case AVERROR(EINVAL):
        return VideoErrorCode::InvalidOperation;
      case AVERROR_DECODER_NOT_FOUND:
      case AVERROR_DEMUXER_NOT_FOUND:
      case AVERROR_MUXER_NOT_FOUND:
      case AVERROR_ENCODER_NOT_FOUND:
      case AVERROR_PROTOCOL_NOT_FOUND:
        return VideoErrorCode::UnsupportedFormat;
      case AVERROR_STREAM_NOT_FOUND:
      case AVERROR_EXIT:// interrupted: a network stream's read timed out or was cancelled
      case AVERROR(ETIMEDOUT):
      case AVERROR(ECONNREFUSED):
      case AVERROR(ECONNRESET):
        return VideoErrorCode::ResourceUnavailable;
      case AVERROR(EIO):
        return VideoErrorCode::CorruptedData;
      default:
        break;
    }
#pragma GCC diagnostic pop
    return VideoErrorCode::DecodingError;
  }
} // namespace Ravl2::Video
