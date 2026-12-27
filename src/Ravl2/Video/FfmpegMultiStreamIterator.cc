// filepath: /home/charles/src/Ravl2/src/Ravl2/Video/FfmpegMultiStreamIterator.cc
//
// Created on September 12, 2025
//

#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/JpegFrameDecoder.hh"
#include <limits>
#include <utility>
#include <cstring>
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/Colour.hh"
#include <iostream>
#include <cmath>
#include <algorithm>
#include <thread>
#include <chrono>
#include <cerrno>
#ifdef __linux__
#include <poll.h>
#endif
#include <stdexcept>
#include <spdlog/spdlog.h>
extern "C" {
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}
#include <fmt/format.h>

// Optional GoPro GPMF support
#ifdef WITH_GPMF
#include "Ravl2/GoPro/GpmfParser.hh"
#endif

#pragma GCC diagnostic ignored "-Wold-style-cast"

namespace Ravl2::Video
{
  namespace
  {
    std::string fourCC2str(uint32_t fourCC)
    {
      // Interpret FourCC as four bytes in little-endian order (FFmpeg stores codec_tag this way).
      char cc[5];
      cc[0] = static_cast<char>((fourCC      ) & 0xFF);
      cc[1] = static_cast<char>((fourCC >>  8) & 0xFF);
      cc[2] = static_cast<char>((fourCC >> 16) & 0xFF);
      cc[3] = static_cast<char>((fourCC >> 24) & 0xFF);
      cc[4] = '\0';

      // If all characters are printable ASCII, return the 4-char string
      bool printable = true;
      for (int i = 0; i < 4; ++i)
      {
        unsigned char ch = static_cast<unsigned char>(cc[i]);
        if (ch < 0x20 || ch > 0x7E) { printable = false; break; }
      }

      if (printable)
      {
        return std::string(cc);
      }

      // Otherwise return a hex representation so callers can still see the value
      return fmt::format("0x{:08x}", fourCC);
    }

    template<typename SampleT>
    bool copyPlanarAudioSamples(const AVFrame* frame, Array<SampleT, 2>& audioData, int channels)
    {
      auto* dest = audioData.origin_address();
      const std::ptrdiff_t sampleStride = audioData.stride(0);
      const std::ptrdiff_t channelStride = audioData.stride(1);

      for (int channel = 0; channel < channels; ++channel)
      {
        const auto* channelSrc = reinterpret_cast<const SampleT*>(frame->extended_data[channel]);
        if (!channelSrc)
        {
          SPDLOG_ERROR("Missing planar audio data for channel {}", channel);
          return false;
        }
        for (int sample = 0; sample < frame->nb_samples; ++sample)
        {
          dest[sample * sampleStride + channel * channelStride] = channelSrc[sample];
        }
      }
      return true;
    }

    template<typename SampleT>
    bool copyInterleavedAudioSamples(const AVFrame* frame, Array<SampleT, 2>& audioData, int channels)
    {
      auto* dest = audioData.origin_address();
      const std::ptrdiff_t sampleStride = audioData.stride(0);
      const std::ptrdiff_t channelStride = audioData.stride(1);
      const auto* src = reinterpret_cast<const SampleT*>(frame->extended_data[0]);
      if (!src)
      {
        SPDLOG_ERROR("Missing interleaved audio data");
        return false;
      }

      for (int sample = 0; sample < frame->nb_samples; ++sample)
      {
        const int baseIndex = sample * channels;
        for (int channel = 0; channel < channels; ++channel)
        {
          dest[sample * sampleStride + channel * channelStride] = src[baseIndex + channel];
        }
      }
      return true;
    }

    template<typename SampleT>
    bool copyAudioSamples(const AVFrame* frame, Array<SampleT, 2>& audioData, int channels, AVSampleFormat fmt)
    {
      const bool isPlanar = av_sample_fmt_is_planar(fmt) != 0;
      if (isPlanar)
      {
        return copyPlanarAudioSamples(frame, audioData, channels);
      }
      return copyInterleavedAudioSamples(frame, audioData, channels);
    }
  }

  namespace
  {
    //! Image types the iterator delivers for video.
    enum class VideoDelivery
    {
      RGB8,     //!< Array<PixelRGB8, 2>
      RGBA8,    //!< Array<PixelRGBA8, 2>
      YUV420_8, //!< YCbCr420Image<uint8_t, family>
      YUV420_16,//!< YCbCr420Image<uint16_t, family>, samples scaled to 16 bits like other RAVL2 uint16 pixels
      YUV422_8, //!< YCbCr422Image<uint8_t, family>
      YUV444_8, //!< YCbCr444Image<uint8_t, family>
      YUYV,     //!< Array<PixelYUYV8, 2>
      UYVY,     //!< Array<PixelUYVY8, 2>
      Gray8,    //!< Array<PixelI8, 2>
      Gray16    //!< Array<uint16_t, 2>: 16-bit grey (e.g. depth in mm) exactly as stored; 9-15 bit grey is scaled
    };

    //! The pixel format frames are converted to (if they aren't in it already) for each delivered type.
    AVPixelFormat deliveryFormat(VideoDelivery delivery)
    {
      switch(delivery) {
        case VideoDelivery::RGB8: return AV_PIX_FMT_RGB24;
        case VideoDelivery::RGBA8: return AV_PIX_FMT_RGBA;
        case VideoDelivery::YUV420_8: return AV_PIX_FMT_YUV420P;
        case VideoDelivery::YUV420_16: return AV_PIX_FMT_YUV420P16LE;// 10/12-bit sources are rescaled by sws_scale
        case VideoDelivery::YUV422_8: return AV_PIX_FMT_YUV422P;
        case VideoDelivery::YUV444_8: return AV_PIX_FMT_YUV444P;
        case VideoDelivery::YUYV: return AV_PIX_FMT_YUYV422;
        case VideoDelivery::UYVY: return AV_PIX_FMT_UYVY422;
        case VideoDelivery::Gray8: return AV_PIX_FMT_GRAY8;
        case VideoDelivery::Gray16: return AV_PIX_FMT_GRAY16;// native byte order
      }
      return AV_PIX_FMT_YUV420P;
    }

    //! Choose what to deliver for a decoder's pixel format. Formats without a direct type are converted with
    //! sws_scale: alpha to RGBA, grey to 8 or (above 8 bits) 16-bit grey, other RGB/palette to RGB, YUV above 8 bits to 10-bit 4:2:0,
    //! other YUV to 8-bit 4:2:0. (Unlisted formats used to throw, and dataType() asserted.)
    VideoDelivery planVideo(AVPixelFormat format)
    {
      switch(format) {
        case AV_PIX_FMT_RGB24: return VideoDelivery::RGB8;
        case AV_PIX_FMT_RGBA: return VideoDelivery::RGBA8;
        case AV_PIX_FMT_YUV420P:
        case AV_PIX_FMT_YUVJ420P:
        case AV_PIX_FMT_NV12: return VideoDelivery::YUV420_8;
        case AV_PIX_FMT_YUV420P10LE:
        case AV_PIX_FMT_P010LE: return VideoDelivery::YUV420_16;
        case AV_PIX_FMT_YUV422P:
        case AV_PIX_FMT_YUVJ422P: return VideoDelivery::YUV422_8;
        case AV_PIX_FMT_YUV444P:
        case AV_PIX_FMT_YUVJ444P: return VideoDelivery::YUV444_8;
        case AV_PIX_FMT_YUYV422: return VideoDelivery::YUYV;
        case AV_PIX_FMT_UYVY422: return VideoDelivery::UYVY;
        case AV_PIX_FMT_GRAY8: return VideoDelivery::Gray8;
        case AV_PIX_FMT_GRAY16LE:
        case AV_PIX_FMT_GRAY16BE: return VideoDelivery::Gray16;
        default: break;
      }
      const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
      if(desc == nullptr)
        return VideoDelivery::RGB8;
      const bool rgb = (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
      if((desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0)
        return VideoDelivery::RGBA8;
      if(!rgb && desc->nb_components <= 2)
        return desc->comp[0].depth > 8 ? VideoDelivery::Gray16 : VideoDelivery::Gray8;
      if(rgb)
        return VideoDelivery::RGB8;
      if(desc->comp[0].depth > 8)
        return VideoDelivery::YUV420_16;
      return VideoDelivery::YUV420_8;
    }

    //! A decoded frame's presentation time in its stream's time base: FFmpeg's best_effort_timestamp, which it
    //! reconstructs from packet times when the frame's pts is missing or out of order (some AVI, raw H.264 and
    //! capture streams), else pts.
    int64_t decodedTimestamp(const AVFrame *frame)
    {
      return frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : frame->pts;
    }

    //! True for YUV formats (luma plus chroma), as opposed to RGB, palette and grey.
    bool isYuvFormat(AVPixelFormat format)
    {
      const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
      return desc != nullptr && (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) == 0 && desc->nb_components >= 3;
    }

    //! Where an FFmpeg chroma location puts samples (rows, columns), as moveChromaSamples() takes it.
    std::optional<std::array<float, 2>> chromaFraction(AVChromaLocation location)
    {
      switch (location) {
        case AVCHROMA_LOC_LEFT: return std::array<float, 2> {0.5f, 0.0f};
        case AVCHROMA_LOC_CENTER: return std::array<float, 2> {0.5f, 0.5f};
        case AVCHROMA_LOC_TOPLEFT: return std::array<float, 2> {0.0f, 0.0f};
        case AVCHROMA_LOC_TOP: return std::array<float, 2> {0.0f, 0.5f};
        case AVCHROMA_LOC_BOTTOMLEFT: return std::array<float, 2> {1.0f, 0.0f};
        case AVCHROMA_LOC_BOTTOM: return std::array<float, 2> {1.0f, 0.5f};
        default: return std::nullopt;
      }
    }

    //! True for YUV formats whose chroma is subsampled (4:2:0, 4:2:2, NV12, P010, YUYV, ...).
    bool hasSubsampledChroma(AVPixelFormat format)
    {
      const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
      return isYuvFormat(format) && (desc->log2_chroma_w > 0 || desc->log2_chroma_h > 0);
    }

    //! True if a YUV frame uses the limited (16-235) range: tagged MPEG, or untagged and not a JPEG (yuvj) format,
    //! since untagged video is limited range by convention.
    bool isLimitedRange(const AVFrame *frame)
    {
      const auto format = static_cast<AVPixelFormat>(frame->format);
      if(!isYuvFormat(format))
        return false;
      if(frame->color_range == AVCOL_RANGE_JPEG)
        return false;
      if(frame->color_range == AVCOL_RANGE_MPEG)
        return true;
      return format != AV_PIX_FMT_YUVJ420P && format != AV_PIX_FMT_YUVJ422P && format != AV_PIX_FMT_YUVJ444P;
    }

    //! swscale's coefficient table for a frame's YUV matrix (untagged: BT.709 from 720 lines, else BT.601).
    const int *swsCoefficients(const AVFrame *frame)
    {
      if(frame->colorspace == AVCOL_SPC_UNSPECIFIED || frame->colorspace == AVCOL_SPC_RESERVED)
        return sws_getCoefficients(frame->height >= 720 ? SWS_CS_ITU709 : SWS_CS_DEFAULT);
      switch(frame->colorspace) {
        case AVCOL_SPC_BT709: return sws_getCoefficients(SWS_CS_ITU709);
        case AVCOL_SPC_FCC: return sws_getCoefficients(SWS_CS_FCC);
        case AVCOL_SPC_SMPTE240M: return sws_getCoefficients(SWS_CS_SMPTE240M);
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL: return sws_getCoefficients(SWS_CS_BT2020);
        default: return sws_getCoefficients(SWS_CS_DEFAULT);
      }
    }

    //! Is a YCbCr matrix BT.709? Untagged video is taken to be BT.709 from 720 lines up and BT.601 below, as
    //! players do. std::nullopt for matrices RAVL2 has no YCbCr family for (BT.2020, SMPTE 240M, ...).
    std::optional<bool> isBT709Matrix(AVColorSpace colorspace, int height)
    {
      switch(colorspace) {
        case AVCOL_SPC_BT709: return true;
        case AVCOL_SPC_BT470BG:
        case AVCOL_SPC_SMPTE170M:
        case AVCOL_SPC_FCC: return false;
        case AVCOL_SPC_UNSPECIFIED:
        case AVCOL_SPC_RESERVED: return height >= 720;
        default: return std::nullopt;
      }
    }

    //! What a video stream is delivered as: the image layout and, for planar YCbCr, the family (matrix and
    //! range) the file uses, so frames arrive as decoded without a colour pass.
    struct VideoPlan {
      VideoDelivery layout = VideoDelivery::RGB8;
      YCbCrFamily family = YCbCrFamily::BT601;
    };

    bool isLimitedFamily(YCbCrFamily family)
    {
      return family == YCbCrFamily::BT601Limited || family == YCbCrFamily::BT709Limited;
    }

    bool isPlanarYCbCr(VideoDelivery layout)
    {
      return layout == VideoDelivery::YUV420_8 || layout == VideoDelivery::YUV420_16 || layout == VideoDelivery::YUV422_8
             || layout == VideoDelivery::YUV444_8;
    }

    bool isJpegYuvFormat(AVPixelFormat format)
    {
      return format == AV_PIX_FMT_YUVJ420P || format == AV_PIX_FMT_YUVJ422P || format == AV_PIX_FMT_YUVJ444P;
    }

    VideoPlan planVideoStream(const AVCodecContext *codec)
    {
      VideoPlan plan;
      plan.layout = planVideo(codec->pix_fmt);
      if(!isPlanarYCbCr(plan.layout))
        return plan;
      const auto bt709 = isBT709Matrix(codec->colorspace, codec->height);
      if(!bt709) {
        // No RAVL2 family for this matrix: deliver RGB, which swscale converts correctly.
        plan.layout = VideoDelivery::RGB8;
        return plan;
      }
      const bool limited = codec->color_range == AVCOL_RANGE_MPEG
                           || (codec->color_range != AVCOL_RANGE_JPEG && !isJpegYuvFormat(codec->pix_fmt));
      plan.family = *bt709 ? (limited ? YCbCrFamily::BT709Limited : YCbCrFamily::BT709)
                           : (limited ? YCbCrFamily::BT601Limited : YCbCrFamily::BT601);
      return plan;
    }

    //! typeid of a planar YCbCr image template for a family.
    template <template <typename, YCbCrFamily> class ImageT, typename CompT>
    const std::type_info &ycbcrType(YCbCrFamily family)
    {
      switch(family) {
        case YCbCrFamily::BT601: return typeid(ImageT<CompT, YCbCrFamily::BT601>);
        case YCbCrFamily::BT709: return typeid(ImageT<CompT, YCbCrFamily::BT709>);
        case YCbCrFamily::BT601Limited: return typeid(ImageT<CompT, YCbCrFamily::BT601Limited>);
        case YCbCrFamily::BT709Limited: return typeid(ImageT<CompT, YCbCrFamily::BT709Limited>);
      }
      return typeid(void);
    }

    const std::type_info &deliveredType(const VideoPlan &plan)
    {
      switch(plan.layout) {
        case VideoDelivery::RGB8: return typeid(Array<PixelRGB8, 2>);
        case VideoDelivery::RGBA8: return typeid(Array<PixelRGBA8, 2>);
        case VideoDelivery::YUV420_8: return ycbcrType<YCbCr420Image, uint8_t>(plan.family);
        case VideoDelivery::YUV420_16: return ycbcrType<YCbCr420Image, uint16_t>(plan.family);
        case VideoDelivery::YUV422_8: return ycbcrType<YCbCr422Image, uint8_t>(plan.family);
        case VideoDelivery::YUV444_8: return ycbcrType<YCbCr444Image, uint8_t>(plan.family);
        case VideoDelivery::YUYV: return typeid(Array<PixelYUYV8, 2>);
        case VideoDelivery::UYVY: return typeid(Array<PixelUYVY8, 2>);
        case VideoDelivery::Gray8: return typeid(Array<PixelI8, 2>);
        case VideoDelivery::Gray16: return typeid(Array<uint16_t, 2>);
      }
      return typeid(void);
    }
  }// namespace

  FfmpegMultiStreamIterator::FfmpegMultiStreamIterator(std::shared_ptr<FfmpegMediaContainer> container,
                                                       const std::vector<std::size_t>&streamIndices)
    : StreamIterator(container, 0) // Temporary stream index, will be updated when we get the first frame
      , m_ffmpegContainer(std::move(container))
      , m_activeIterator(m_ffmpegContainer)
      , m_packetQueue() // Initialize the packet queue
  {
    Ravl2::initPixel();

    // Track active iterators - multiple concurrent iterators on the same container
    // are not thread-safe because they share the demuxer and codec contexts.
    const int previousCount = m_activeIterator.mPreviousCount;
    if (previousCount > 0)
    {
      SPDLOG_WARN("Creating iterator #{} on the same FfmpegMediaContainer. "
                   "Multiple concurrent iterators share the FFmpeg format context and codec contexts, "
                   "which is not thread-safe. For parallel processing, open a separate container per thread.",
                   previousCount + 1);
      RavlAssertMsg(previousCount == 0, "Multiple concurrent iterators on the same FfmpegMediaContainer are not thread-safe");
    }

    // If no stream indices provided, include all available streams
    if (streamIndices.empty())
    {
      for (std::size_t i = 0; i < m_ffmpegContainer->streamCount(); ++i)
      {
        m_streamIndices.push_back(i);
      }
    }
    else
    {
      // Verify each provided stream index is valid
      for (auto index : streamIndices)
      {
        if (index < m_ffmpegContainer->streamCount())
        {
          m_streamIndices.push_back(index);
        }
        else
        {
          SPDLOG_WARN("Stream index {} is out of range (max: {})",
                      index,
                      m_ffmpegContainer->streamCount() - 1
          );
        }
      }
    }

    if (m_streamIndices.empty())
    {
      throw std::runtime_error("No valid streams available for multi-stream iterator");
    }

    {
      // Calculate how many bits we need for the stream index
      // Number of bits = ceil(log2(number of streams))
      const std::size_t numStreams = m_streamIndices.size();
      m_streamBits = 0;
      for (std::size_t temp = numStreams; temp > 0; temp >>= 1)
      {
        m_streamBits++;
      }

      // Ensure we have at least 4 bits for stream index (up to 16 streams)
      // and at most 16 bits (supporting up to 65536 streams)
      m_streamBits = std::max(std::size_t(4), m_streamBits);
      m_streamBits = std::min(std::size_t(16), m_streamBits);

      SPDLOG_DEBUG("Using {} bits for stream index in frame IDs", m_streamBits);
    }

    // Allocate FFmpeg resources
    m_packet.reset(av_packet_alloc());
    if (!m_packet)
    {
      throw std::runtime_error("Failed to allocate packet");
    }

    // Set up resources for each stream
    for (auto streamIndex : m_streamIndices)
    {
      // Get the FFmpeg stream
      AVStream* stream = m_ffmpegContainer->m_formatContext->streams[streamIndex];
      m_streams.push_back(stream);

      // Get the codec context
      AVCodecContext* codecContext = m_ffmpegContainer->m_codecContexts[streamIndex];

      // DATA streams (like GPMF) may not have a codec context - that's okay
      bool isDataStream = stream && stream->codecpar->codec_type == AVMEDIA_TYPE_DATA;

      if (!codecContext && !isDataStream)
      {
        SPDLOG_WARN("No codec context available for stream {} (type: {} '{}')", streamIndex, static_cast<int>(stream->codecpar->codec_type),fourCC2str(stream->codecpar->codec_tag));
        throw std::runtime_error("No codec context available for stream");
      }
      m_codecContexts.push_back(codecContext);  // May be nullptr for DATA streams

      // Allocate a frame for this stream (not needed for DATA streams, but keep consistent)
      AVFramePtr frame;
      if (!isDataStream)
      {
        frame.reset(av_frame_alloc());
        if (!frame)
        {
          SPDLOG_WARN("Failed to allocate frame for stream {}", streamIndex);
          throw std::runtime_error("Failed to allocate frame");
        }
      }
      m_frames.push_back(std::move(frame));  // Maybe null for DATA streams

      // Initialise frame ID counter for this stream
      m_nextFrameIds.push_back(0);
      m_nextFrameTime.push_back(0);
      m_packetTime.push_back(0);
      m_resyncTime.push_back(false);
    }

    // Update StreamIterator's stream index to the first stream
    mStreamIndex = m_streamIndices[0];

    // Detect if we need to clone frames immediately to avoid buffer pool exhaustion
    // This is required for capture devices with limited buffer pools
    if (m_ffmpegContainer->m_formatContext && m_ffmpegContainer->m_formatContext->iformat)
    {
      const char* formatName = m_ffmpegContainer->m_formatContext->iformat->name;
      if (formatName)
      {
        std::string format(formatName);
        // Check if this is a device input format with limited buffer pools
        // AVFoundation on macOS is known to have buffer pool exhaustion issues
        // Other capture formats (V4L2, DirectShow) may work without cloning
        if (format.find("avfoundation") != std::string::npos)
        {
          m_needsFrameClone = true;
          SPDLOG_DEBUG("Detected AVFoundation input - enabling frame cloning to avoid buffer exhaustion");
        }
        else if (format.find("v4l2") != std::string::npos ||
                 format.find("video4linux") != std::string::npos ||
                 format.find("dshow") != std::string::npos)
        {
          // These formats don't seem to require cloning in practice, but log for awareness
          SPDLOG_DEBUG("Detected device input format '{}' - frame cloning disabled (not required)", format);
        }
      }
    }

#ifdef WITH_GPMF
    // Initialize GPMF parser BEFORE filling packet queue or reading frames
    // because fillPacketQueue() and next() may call decodePacket() which needs the parser
    m_gpmfParser.reset(new GoPro::GpmfParser());
    SPDLOG_DEBUG("GPMF parser initialized");
#endif

    // Start from the beginning: an earlier iterator on this container may have moved the shared demuxer.
    // Live inputs can't seek; they just continue.
    auto *formatContext = m_ffmpegContainer->m_formatContext;
    if (m_ffmpegContainer->m_demuxerUsed && formatContext && formatContext->pb && formatContext->pb->seekable)
    {
      if (av_seek_frame(formatContext, -1, 0, AVSEEK_FLAG_BACKWARD) >= 0)
        flushAllCodecs();
      else
        SPDLOG_WARN("Could not rewind the container for a new iterator");
    }
    m_ffmpegContainer->m_demuxerUsed = true;

    // Live devices read no frames ahead, from the start (see calculateQueueSize()).
    if (m_ffmpegContainer->isLiveDevice())
    {
      m_minQueueSize = 1;
      if (const float rate = m_ffmpegContainer->deliverFrameRate(); rate > 0)
        m_rateLimiter = FrameRateLimiter(static_cast<int64_t>(std::llround(AV_TIME_BASE / double(rate))));
    }

    // Pre-fill the packet queue before reading the first frame
    auto queueResult = fillPacketQueue();
    if (!queueResult.isSuccess() && queueResult.error() != VideoErrorCode::EndOfStream)
    {
      SPDLOG_WARN("Failed to pre-fill packet queue: {}", toString(queueResult.error()));
    }

    // Calculate appropriate queue size based on stream properties
    calculateQueueSize();

    // Read the first frame
    auto result = next();
    if (!result.isSuccess() && result.error() != VideoErrorCode::EndOfStream)
    {
      SPDLOG_WARN("Failed to read first frame: {}", toString(result.error()));
      throw std::runtime_error("Failed to read first frame");
    }
  }

  void FfmpegMultiStreamIterator::calculateQueueSize()
  {
    // Live capture: deliver each frame as soon as it's decoded. Reading ahead here put every frame 32 behind
    // the camera (about 1.1 s at 30 fps), even through LatestFrameReader. Capture streams have no B-frames.
    if (ffmpegContainer().isLiveDevice())
    {
      m_minQueueSize = 1;
      SPDLOG_DEBUG("Live capture device: packet queue size 1 on iter {}", static_cast<void *>(this));
      return;
    }

    // Start with a reasonable minimum
    m_minQueueSize = 32;

    // Check each video stream for B-frame reordering requirements
    for (size_t i = 0; i < m_streamIndices.size(); ++i)
    {
      if (i >= m_streams.size() || i >= m_codecContexts.size())
        continue;

      auto* stream = m_streams[i];
      if (!stream || stream->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
        continue;

      auto* codecContext = m_codecContexts[i];
      if (!codecContext)
        continue;

      // Get actual B-frame reordering distance (NOT GOP size!)
      // GOP size is the keyframe interval and is irrelevant for frame ordering
      int maxReorder = 0;

      // Check max_b_frames - this is the actual reordering distance
      if (codecContext->max_b_frames > 0)
      {
        // Need buffer for B-frames plus reference frames
        maxReorder = codecContext->max_b_frames + 2;
        SPDLOG_DEBUG("Video stream {} has max_b_frames: {} (reorder distance: {})",
                     i, codecContext->max_b_frames, maxReorder);
      }
      else if (codecContext->has_b_frames)
      {
        // Codec reports it has B-frames but doesn't specify count
        // Use conservative default
        maxReorder = 16;
        SPDLOG_DEBUG("Video stream {} has B-frames but unknown count, using default: {}",
                     i, maxReorder);
      }
      else
      {
        // No B-frames (e.g., baseline H.264, MJPEG, most webcams)
        // Minimal buffering needed
        maxReorder = 2;
        SPDLOG_DEBUG("Video stream {} has no B-frames, minimal buffering: {}", i, maxReorder);
      }

      // Calculate required size: reordering distance × safety factor
      // Safety factor accounts for multi-frame packets and decoder delays
      std::size_t requiredSize = static_cast<std::size_t>(maxReorder * 4);

      // Multi-stream: add extra buffer for interleaving different streams
      if (m_streamIndices.size() > 1)
      {
        requiredSize += 32;
      }

      m_minQueueSize = std::max(m_minQueueSize, requiredSize);
    }

    // Cap at a reasonable maximum (128 frames = ~4s at 30fps, ~600MB for 4K)
    m_minQueueSize = std::min(m_minQueueSize, static_cast<std::size_t>(128));

    SPDLOG_DEBUG("Set packet queue size to: {} (based on B-frame reordering, not GOP size) on iter {} ",
                m_minQueueSize,static_cast<void *>(this));
  }

  void FfmpegMultiStreamIterator::GpmfParserDeleter::operator()([[maybe_unused]] GoPro::GpmfParser *parser) const
  {
#ifdef WITH_GPMF
    delete parser;
#endif
  }

  FfmpegMultiStreamIterator::~FfmpegMultiStreamIterator()
  {
    // Clear the packet queue first to release all Frame shared_ptrs
    // This ensures Frame objects (which may hold references to FFmpeg data)
    // are destroyed before we free the underlying FFmpeg resources
    {
      clearPacketQueue();
    }

    // m_frames and m_packet release themselves; they're destroyed after the queue cleared above.

    // We don't free m_streams or m_codecContexts as they're owned by the container.
    // m_activeIterator releases the active iterator count.
  }

  FfmpegMultiStreamIterator::ActiveIteratorGuard::ActiveIteratorGuard(const std::shared_ptr<FfmpegMediaContainer> &container)
    : mContainer(container.get())
  {
    if(mContainer)
      mPreviousCount = mContainer->m_activeIteratorCount.fetch_add(1);
  }

  FfmpegMultiStreamIterator::ActiveIteratorGuard::~ActiveIteratorGuard()
  {
    if(mContainer)
      mContainer->m_activeIteratorCount.fetch_sub(1);
  }

  bool FfmpegMultiStreamIterator::isAtEnd() const
  {
    // m_isAtEnd means the demuxer has reached end of file; decoded frames may still be queued for delivery, and
    // the current frame is still valid until next() moves past it (StreamIterator's end of stream contract). This
    // was true while still on the last frame, so "while(!isAtEnd())" loops skipped it.
    return m_isAtEnd && m_packetQueue.empty() && !currentFrame();
  }

  VideoResult<void> FfmpegMultiStreamIterator::next()
  {
    // Reset the last seek operation flag
    m_wasSeekOperation = false;

    // The frame being left joins the kept frames when they run up to it (stepping forward after previous()).
    KeptFrame leaving;
    if (m_keptBefore && currentFrame() && currentFrame()->timestamp() == *m_keptBefore)
      leaving = {currentFrame(), m_currentStreamIndex};
    else
      clearKept();

    try
    {
      // Read until the earliest frame queued is known to come next (see frontIsReady()), not until the queue is
      // full: reading ahead doesn't hold back a frame. The queue is topped up a packet a call, below.
      if (!frontIsReady())
      {
        auto fillResult = fillPacketQueue();

        // If filling failed with something other than EndOfStream, return the error
        if (!fillResult.isSuccess() && fillResult.error() != VideoErrorCode::EndOfStream)
        {
          return fillResult;
        }
      }

      // If the queue is empty, we've reached the end
      if (m_packetQueue.empty())
      {
        // End of stream contract (StreamIterator::next): no current frame from here on.
        m_isAtEnd = true;
        clearKept();
        setCurrentFrame(nullptr);
        return VideoResult<void>(VideoErrorCode::EndOfStream);
      }

      // Pop the next frame in temporal (PTS) order from the priority queue
      PacketInfo nextPacket = m_packetQueue.top();
      m_packetQueue.pop();
      if (m_streamDelivered.size() <= nextPacket.streamIndex)
        m_streamDelivered.resize(nextPacket.streamIndex + 1, std::numeric_limits<int64_t>::min());
      m_streamDelivered[nextPacket.streamIndex] = std::max(m_streamDelivered[nextPacket.streamIndex], nextPacket.pts);

      SPDLOG_TRACE("Popped frame from queue: PTS={} us, streamIndex={}, queue size now={}",
                   nextPacket.pts, nextPacket.streamIndex, m_packetQueue.size());

#ifndef NDEBUG
      // Validate timestamp ordering in debug builds
      if (m_lastDeliveredPts >= 0 && nextPacket.pts < m_lastDeliveredPts)
      {
        SPDLOG_WARN("Non-monotonic PTS detected: current={} < previous={}, delta={} us (stream {})",
                    nextPacket.pts, m_lastDeliveredPts,
                    nextPacket.pts - m_lastDeliveredPts, nextPacket.streamIndex);
      }
      m_lastDeliveredPts = nextPacket.pts;
#endif

      // Video from a file is converted as it becomes the current frame, not as it's decoded: frames read ahead
      // that are never delivered (a seek's, the queue's) cost no conversion. A seek passing over frames before its
      // target only needs their times, so it leaves them unconverted.
      if (auto *pending = dynamic_cast<PendingVideoFrame *>(nextPacket.frame.get());
          pending && !(m_passOverBefore && pending->timestamp() < *m_passOverBefore))
      {
        nextPacket.frame = convertPending(*pending);
        if (!nextPacket.frame)
        {
          setCurrentFrame(nullptr);
          return VideoResult<void>(VideoErrorCode::DecodingError);
        }
      }

      // Update the current frame and stream index
      setCurrentFrame(nextPacket.frame);
      if (nextPacket.frame)
        m_lastFrameTime = nextPacket.frame->timestamp();
      if (leaving.frame && nextPacket.frame)
      {
        m_kept.push_back(std::move(leaving));
        while (m_kept.size() > ffmpegContainer().stepBackFrames())
          m_kept.pop_front();
        m_keptBefore = nextPacket.frame->timestamp();
        if (m_kept.empty())
          clearKept();
      }
      m_currentStreamIndex = nextPacket.streamIndex;

      // Update the global stream index from the local index
      if (m_currentStreamIndex < m_streamIndices.size())
      {
        mStreamIndex = m_streamIndices[m_currentStreamIndex];
      }

      // Increment frame counter
      m_frameCounter++;

      // Read ahead a packet, so frames are decoded and waiting, up to the queue's depth.
      if (!m_isAtEnd && m_packetQueue.size() < m_minQueueSize)
      {
        auto topUp = fillPacketQueue(true);
        if (!topUp.isSuccess() && topUp.error() != VideoErrorCode::EndOfStream)
          SPDLOG_DEBUG("Reading ahead: {}", toString(topUp.error()));
      }

      return VideoResult<void>();
    }
    catch (std::exception&e)
    {
      SPDLOG_ERROR("Exception caught in next(): {}", e.what());
      return VideoResult<void>(VideoErrorCode::DecodingError);
    }
  }

  VideoResult<void> FfmpegMultiStreamIterator::previous()
  {
    // Compressed video can only be decoded forwards, so: seek to the keyframe before the current frame and decode
    // forward to the last frame before it, which becomes the current frame. Costs up to a GOP of decoding.
    auto &container = ffmpegContainer();
    if (!container.isOpen() || container.isLiveDevice())
      return VideoResult<void>(VideoErrorCode::InvalidOperation);
    MediaTime current(0);
    if (currentFrame())
      current = currentFrame()->timestamp();
    else if (m_lastFrameTime)
      current = *m_lastFrameTime + MediaTime(1);// past the end: step back to the last frame
    else
      return VideoResult<void>(VideoErrorCode::InvalidOperation);

    // The frame before is one kept from the last time: no decoding. The current frame goes back on the queue, to
    // come next.
    if (!m_kept.empty() && currentFrame() && m_keptBefore && current == *m_keptBefore)
    {
      KeptFrame kept = std::move(m_kept.back());
      m_kept.pop_back();
      if (auto *pending = dynamic_cast<PendingVideoFrame *>(kept.frame.get()))
        kept.frame = convertPending(*pending);
      if (!kept.frame)
      {
        clearKept();
        return VideoResult<void>(VideoErrorCode::DecodingError);
      }
      m_packetQueue.push(PacketInfo {currentFrame(), m_currentStreamIndex, current.count(), 0});
      setCurrentFrame(kept.frame);
      m_frameCounter--;
      m_lastFrameTime = kept.frame->timestamp();
      m_keptBefore = kept.frame->timestamp();
      m_currentStreamIndex = kept.streamIndex;
      if (m_currentStreamIndex < m_streamIndices.size())
        mStreamIndex = m_streamIndices[m_currentStreamIndex];
      m_isAtEnd = false;
      return VideoResult<void>();
    }

    std::shared_ptr<Frame> before;// the last frame before 'current' (unconverted)
    std::size_t beforeStream = 0;
    std::vector<KeptFrame> passed;// the frames before it from the keyframe on, in order (unconverted)
    // Normally the first keyframe at or before current - 1 us has frames before 'current' after it. Not when
    // 'current' is a keyframe in a file with B-frames: the demuxer seeks by decoding time, a little before the
    // presentation time, so a target just before a keyframe finds that keyframe again. Then go back 0.1 s, and
    // further back by 4 each time; and from a frame found after a keyframe last time, start 0.1 s back (each
    // wasted search decodes as many frames as the decoder has threads). The frames before 'current' are passed
    // over unconverted.
    std::optional<PassOver> passOver;
    passOver.emplace(*this, current);
    const MediaTime stepBack(AV_TIME_BASE / 10);
    for (MediaTime window = (m_keyframeTime == current) ? stepBack : MediaTime(1);; window = std::max(stepBack, window * 4))
    {
      const MediaTime target = std::max(MediaTime(0), current - window);
      if (!seek(target, SeekFlags::Keyframe).isSuccess())
        break;
      passed.clear();
      while (currentFrame() && currentFrame()->timestamp() < current)
      {
        if (before)
          passed.push_back({before, beforeStream});
        before = currentFrame();
        beforeStream = m_currentStreamIndex;
        if (!next().isSuccess())
          break;
      }
      if (before || target == MediaTime(0))
        break;
    }
    if (!before)
    {
      passOver.reset();
      // Already on the first frame: stay there.
      (void)seek(current, SeekFlags::Precise);
      return VideoResult<void>(VideoErrorCode::InvalidOperation);
    }
    // The scan stopped on the frame after 'before' (or ran off the end): that goes back on the queue, to come next.
    if (auto after = currentFrame())
      m_packetQueue.push(PacketInfo {after, m_currentStreamIndex, after->timestamp().count(), 0});
    if (auto *pending = dynamic_cast<PendingVideoFrame *>(before.get()))
      before = convertPending(*pending);
    passOver.reset();
    if (!before)
    {
      setCurrentFrame(nullptr);
      return VideoResult<void>(VideoErrorCode::DecodingError);
    }
    setCurrentFrame(before);
    m_lastFrameTime = before->timestamp();
    m_currentStreamIndex = beforeStream;
    // Keep the frames before it (the latest, as many as allowed) for the next step back.
    clearKept();
    const std::size_t keep = std::min(passed.size(), ffmpegContainer().stepBackFrames());
    for (std::size_t i = passed.size() - keep; i < passed.size(); ++i)
      m_kept.push_back(std::move(passed[i]));
    if (!m_kept.empty() || ffmpegContainer().stepBackFrames() > 0)
      m_keptBefore = before->timestamp();
    if (m_currentStreamIndex < m_streamIndices.size())
      mStreamIndex = m_streamIndices[m_currentStreamIndex];
    m_isAtEnd = false;
    return VideoResult<void>();
  }

  FfmpegMultiStreamIterator::PassOver::PassOver(FfmpegMultiStreamIterator &iterator, MediaTime before)
      : mIterator(iterator), mPrevious(iterator.m_passOverBefore)
  {
    iterator.m_passOverBefore = before;
  }

  FfmpegMultiStreamIterator::PassOver::~PassOver()
  {
    mIterator.m_passOverBefore = mPrevious;
    if (mPrevious)
      return;
    // An unconverted frame never reaches the caller: convert one left current (a seek that ended on a frame before
    // its target, which a failed one can).
    if (auto *pending = dynamic_cast<PendingVideoFrame *>(mIterator.currentFrame().get()))
      mIterator.setCurrentFrame(mIterator.convertPending(*pending));
  }

  VideoResult<void> FfmpegMultiStreamIterator::seek(MediaTime timestamp, SeekFlags flags)
  {
    auto &container = ffmpegContainer();
    if (!container.isOpen())
    {
      SPDLOG_ERROR("Failed to seek: container is not open");
      return VideoResult<void>(VideoErrorCode::InvalidOperation);
    }
    const int64_t target = timestamp.count();
    if (flags != SeekFlags::Precise)
      return seekAndRead(target, flags);
    // Frames before the target are passed over unconverted (a 4K frame's conversion cost more than its decoding).
    const PassOver passOver(*this, timestamp);
    auto result = seekAndRead(target, flags);
    if (!result.isSuccess())
      return result;

    // Precise. The first frame out can be later than the target when the target is one of the frames an open GOP
    // shows before its keyframe (x264's open-gop, x265's default): the demuxer starts at that keyframe, and the
    // frames before it can't be decoded without the previous GOP. Start further back until the first frame is at or
    // before the target (or the start of the file is reached: the target is before the first frame).
    const int64_t start = container.m_formatContext->start_time != AV_NOPTS_VALUE ? container.m_formatContext->start_time : 0;
    int64_t seekPoint = target;
    for (int64_t back = AV_TIME_BASE / 10; currentFrame()->timestamp() > timestamp && seekPoint > start; back *= 4)
    {
      seekPoint = std::max(start, target - back);
      result = seekAndRead(seekPoint, SeekFlags::Keyframe);
      if (!result.isSuccess())
        return result;
    }
    // Decode forward from the keyframe to the first frame at or after the target.
    while (currentFrame() && currentFrame()->timestamp() < timestamp)
    {
      result = next();
      if (!result.isSuccess())
        return result;
    }
    return VideoResult<void>();
  }

  VideoResult<void> FfmpegMultiStreamIterator::seekAndRead(int64_t target, SeekFlags flags)
  {
    auto &container = ffmpegContainer();
    // Let the demuxer find a keyframe: at or after the target for Next, otherwise at or before it. (A byte seek on
    // the IO context behind the demuxer's back did nothing for mov/mkv, and AVSEEK_FLAG_ANY decoded from
    // non-keyframes.) MediaTime is in AV_TIME_BASE units, which is what stream index -1 expects.
    int result = (flags == SeekFlags::Next)
                   ? avformat_seek_file(container.m_formatContext, -1, target, target, INT64_MAX, 0)
                   : avformat_seek_file(container.m_formatContext, -1, INT64_MIN, target, target, 0);
    if (result < 0 && flags != SeekFlags::Next)
      result = av_seek_frame(container.m_formatContext, -1, target, AVSEEK_FLAG_BACKWARD);
    if (result < 0)
    {
      SPDLOG_WARN("Seek to {} us failed: {}", target, toString(FfmpegMediaContainer::convertFfmpegError(result)));
      return VideoResult<void>(FfmpegMediaContainer::convertFfmpegError(result));
    }

    flushAllCodecs();
    m_wasSeekOperation = true;
    m_isAtEnd = false;
    {
      clearPacketQueue();
    }
#ifndef NDEBUG
    m_lastDeliveredPts = -1;
#endif

    // Estimate counters for frames without a PTS from the target position.
    for (size_t i = 0; i < m_nextFrameIds.size(); ++i)
    {
      auto *stream = m_streams[i];
      if (stream && stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
      {
        const double seconds = static_cast<double>(target) / AV_TIME_BASE;
        const double fps = static_cast<double>(stream->avg_frame_rate.num) / stream->avg_frame_rate.den;
        m_nextFrameIds[i] = static_cast<StreamItemId>(seconds * fps);
      }
      else if (target <= 0)
      {
        m_nextFrameIds[i] = 0;
      }
      // Frames without a timestamp follow on from the seek target (an estimate: such files have no times to go by).
      if (stream)
        m_nextFrameTime[i] = av_rescale_q(std::max<int64_t>(target, 0), AVRational {1, AV_TIME_BASE}, stream->time_base);
      m_packetTime[i] = m_nextFrameTime[i];
      m_resyncTime[i] = false;
    }

    // Read the first frame at the new position. Running off the end is a failure, not a successful seek.
    auto nextResult = next();
    if (!nextResult.isSuccess())
      return nextResult;
    if (!currentFrame())
      return VideoResult<void>(VideoErrorCode::EndOfStream);
    m_keyframeTime = currentFrame()->timestamp();
    return VideoResult<void>();
  }

  const std::vector<MediaTime> *FfmpegMultiStreamIterator::indexedFrameTimes(std::size_t &localIndex) const
  {
    for (std::size_t i = 0; i < m_streamIndices.size(); ++i)
      if (const auto *times = ffmpegContainer().frameTimes(m_streamIndices[i]))
      {
        localIndex = i;
        return times;
      }
    return nullptr;
  }

  VideoResult<void> FfmpegMultiStreamIterator::seekToIndex(int64_t index)
  {
    // With a frame index (FileOptions::frameIndex): exactly frame 'index' of the first indexed video stream.
    std::size_t indexed = 0;
    if (const auto *times = indexedFrameTimes(indexed))
    {
      if (index < 0)
        return VideoResult<void>(VideoErrorCode::InvalidArgument);
      if (times->empty() || static_cast<std::size_t>(index) >= times->size())
      {
        // Past the last frame: at the end, as seeking past it by time leaves the iterator.
        if (!times->empty())
          (void)seek(times->back() + MediaTime(1), SeekFlags::Precise);
        return VideoResult<void>(VideoErrorCode::EndOfStream);
      }
      return seek((*times)[static_cast<std::size_t>(index)], SeekFlags::Precise);
    }

    // Try timestamp-based seeking if we know the frame rate (much faster than frame-by-frame)
    for (size_t i = 0; i < m_streams.size(); ++i)
    {
      auto* stream = m_streams[i];
      if (stream && stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
      {
        // An estimate: the stream's start plus the index at its average frame rate. Exact for constant-rate video
        // without gaps; a variable rate or a gap puts it on another frame. Aimed half a frame early, so times rounded
        // to the container's time base (Matroska's milliseconds) still land on the frame.
        double fps = static_cast<double>(stream->avg_frame_rate.num) / stream->avg_frame_rate.den;
        int64_t estimatedTime = static_cast<int64_t>((std::max(0.0, static_cast<double>(index) - 0.5) / fps) * static_cast<double>(AV_TIME_BASE));
        if (stream->start_time != AV_NOPTS_VALUE)
          estimatedTime += av_rescale_q(stream->start_time, stream->time_base, AVRational {1, AV_TIME_BASE});

        SPDLOG_DEBUG("Seeking to index {} using estimated timestamp {} us (fps: {})",
                     index, estimatedTime, fps);

        auto result = seek(MediaTime(estimatedTime), SeekFlags::Precise);
        if (result.isSuccess())
        {
          // May not be exactly at index, but close enough for most use cases
          return result;
        }

        SPDLOG_DEBUG("Timestamp-based seek failed, falling back to frame-by-frame");
        break;
      }
    }

    // Fallback to frame-by-frame if no frame rate available or timestamp seek failed
    SPDLOG_DEBUG("Using frame-by-frame seeking to index {}", index);

    auto result = reset();
    if (!result.isSuccess())
    {
      return result;
    }

    // Move forward index times
    for (int64_t i = 0; i < index && !isAtEnd(); ++i)
    {
      result = next();
      if (!result.isSuccess() && result.error() != VideoErrorCode::EndOfStream)
      {
        return result;
      }
    }

    return VideoResult<void>();
  }

  VideoResult<std::shared_ptr<Frame>> FfmpegMultiStreamIterator::getFrameById(StreamItemId id) const
  {
    // Extract stream local index and PTS from the ID
    // The lower m_streamBits bits contain the stream local index
    auto localIndex = static_cast<std::size_t>(id & ((1LL << m_streamBits) - 1));
    // The higher bits contain the PTS value
    int64_t pts = id >> m_streamBits;

    SPDLOG_DEBUG("Extracting frame with ID: {}, localIndex: {}, PTS: {}", id, localIndex, pts);

    // Verify that the local index is valid
    if (localIndex >= m_streamIndices.size())
    {
      SPDLOG_WARN("Invalid stream local index in frame ID: {}", localIndex);
      return VideoResult<std::shared_ptr<Frame>>(VideoErrorCode::InvalidArgument);
    }

    // Look the frame up through a second container opened on the same file. An iterator on this container would
    // share its demuxer and decoders, and seeking it would move this iterator's position too. Frame IDs depend only
    // on the PTS and the stream index list, so they mean the same thing in the second container.
    if (!m_ffmpegContainer->m_formatContext || !m_ffmpegContainer->m_formatContext->url)
      return VideoResult<std::shared_ptr<Frame>>(VideoErrorCode::NotImplemented);
    auto lookupResult = FfmpegMediaContainer::openFile(m_ffmpegContainer->m_formatContext->url);
    if (!lookupResult.isSuccess())
      return VideoResult<std::shared_ptr<Frame>>(lookupResult.error());
    auto lookupContainer = std::dynamic_pointer_cast<FfmpegMediaContainer>(lookupResult.value());
    if (!lookupContainer)
      return VideoResult<std::shared_ptr<Frame>>(VideoErrorCode::ResourceAllocationError);
    auto iteratorCopy = std::make_shared<FfmpegMultiStreamIterator>(lookupContainer, m_streamIndices);

    // Create a MediaTime from the PTS
    MediaTime targetTime(pts);

    // First try precise seeking to the timestamp
    auto seekResult = iteratorCopy->seek(targetTime, SeekFlags::Precise);
    if (!seekResult.isSuccess())
    {
      SPDLOG_WARN("Failed to seek to PTS {}: {}", pts, toString(seekResult.error()));
      return VideoResult<std::shared_ptr<Frame>>(seekResult.error());
    }

    // Search for the frame with the matching ID
    // We might need to read a few frames around the target position
    // since our seeking might not land exactly on the right frame

    // Start with the current frame
    if (iteratorCopy->currentFrame() && iteratorCopy->currentFrame()->id() == id)
    {
      return VideoResult<std::shared_ptr<Frame>>(iteratorCopy->currentFrame());
    }

    // Try reading a few frames forward and backward to find the exact match
    // First try reading forward (typically we'll be close but slightly before the target)
    for (int i = 0; i < MAX_FRAME_SEARCH && !iteratorCopy->isAtEnd(); i++)
    {
      auto nextResult = iteratorCopy->next();
      if (!nextResult.isSuccess() && nextResult.error() != VideoErrorCode::EndOfStream)
      {
        SPDLOG_WARN("Error while searching forward for frame ID {}: {}", id, toString(nextResult.error()));
        break;
      }

      if (iteratorCopy->currentFrame() && iteratorCopy->currentFrame()->id() == id)
      {
        return VideoResult<std::shared_ptr<Frame>>(iteratorCopy->currentFrame());
      }

      // If we've gone past the target PTS by a significant margin, stop searching
      if (iteratorCopy->currentFrame() &&
          iteratorCopy->currentFrame()->timestamp() > targetTime + MediaTime(AV_TIME_BASE / 2)) // 500ms past
      {
        break;
      }
    }

    // Not found going forward: the seek may have landed after it. Search back from the target.
    if (iteratorCopy->seek(targetTime, SeekFlags::Precise).isSuccess())
    {
      for (int i = 0; i < MAX_FRAME_SEARCH && iteratorCopy->previous().isSuccess(); i++)
      {
        if (iteratorCopy->currentFrame() && iteratorCopy->currentFrame()->id() == id)
          return VideoResult<std::shared_ptr<Frame>>(iteratorCopy->currentFrame());
      }
    }
    SPDLOG_WARN("Could not find frame with ID: {}", id);
    return VideoResult<std::shared_ptr<Frame>>(VideoErrorCode::NotFound);
  }

  VideoResult<void> FfmpegMultiStreamIterator::reset()
  {
    auto&container = ffmpegContainer();

    if (!container.isOpen())
    {
      return VideoResult<void>(VideoErrorCode::InvalidOperation);
    }

    // Seek to the beginning of the container
    int result = av_seek_frame(container.m_formatContext, -1, 0, AVSEEK_FLAG_BACKWARD);
    if (result < 0)
    {
      return VideoResult<void>(FfmpegMediaContainer::convertFfmpegError(result));
    }

    // Flush buffers for all codec contexts
    flushAllCodecs();

    // Reset state
    m_isAtEnd = false;
    m_frameCounter = 0;

    // Clear packet queue to discard stale frames from before reset
    {
      clearPacketQueue();
    }

    // Reset frame ID counters
    for (auto&id : m_nextFrameIds)
    {
      id = 0;
    }
    std::fill(m_nextFrameTime.begin(), m_nextFrameTime.end(), 0);
    std::fill(m_packetTime.begin(), m_packetTime.end(), 0);
    std::fill(m_resyncTime.begin(), m_resyncTime.end(), false);

#ifndef NDEBUG
    // Reset timestamp validation after reset
    m_lastDeliveredPts = -1;
#endif

    // Read the first frame
    return next();
  }

  MediaTime FfmpegMultiStreamIterator::duration() const
  {
    auto&container = ffmpegContainer();

    if (!container.isOpen())
    {
      return MediaTime(0);
    }

    // Find the longest duration among all our streams
    MediaTime maxDuration(0);

    for (size_t i = 0; i < m_streams.size(); ++i)
    {
      auto* stream = m_streams[i];

      if (stream->duration != AV_NOPTS_VALUE)
      {
        int64_t duration_us = av_rescale_q(stream->duration, stream->time_base, AVRational{1, AV_TIME_BASE});
        maxDuration = std::max(maxDuration, MediaTime(duration_us));
      }
    }

    // If we couldn't determine from streams, use container duration
    if (maxDuration.count() == 0)
    {
      maxDuration = container.duration();
    }

    return maxDuration;
  }

  bool FfmpegMultiStreamIterator::canSeek() const
  {
    auto&container = ffmpegContainer();

    if (!container.isOpen())
    {
      SPDLOG_DEBUG("Cannot seek: container is not open");
      return false;
    }

    if (!container.m_formatContext || !container.m_formatContext->iformat)
    {
      SPDLOG_DEBUG("Cannot seek: format context or input format is null");
      return false;
    }

    // Check if the format supports seeking
    bool formatSupportsSeek = false;
#ifdef AVFMT_UNSEEKABLE
    formatSupportsSeek = !(container.m_formatContext->iformat->flags & AVFMT_UNSEEKABLE);
#endif

    // Some formats might report they don't support seeking but actually do
    // Force seeking to be enabled for common container formats that should support it
    const char* formatName = container.m_formatContext->iformat->name;
    bool forceSeekable = false;
    SPDLOG_DEBUG("Format name: {}", formatName ? formatName : "null");

    if (formatName)
    {
      // Common seekable formats
      static const std::array<const char *, 5> seekableFormats = {
        "mp4", "mov", "matroska", "mkv", "avi"
      };

      for (const auto* format : seekableFormats)
      {
        // Check if format name contains any of our known seekable formats
        // This handles compound format names like "mov,mp4,m4a,3gp,3g2,mj2"
        if (std::strstr(formatName, format) != nullptr)
        {
          forceSeekable = true;
          SPDLOG_DEBUG("Forcing seeking to be enabled for format: {} (matched: {})", formatName, format);
          break;
        }
      }
    }

    return formatSupportsSeek || forceSeekable;
  }

  int64_t FfmpegMultiStreamIterator::positionIndex() const
  {
    // With a frame index: the current frame's number in its stream.
    std::size_t indexed = 0;
    if (const auto *times = indexedFrameTimes(indexed); times && currentFrame() && m_currentStreamIndex == indexed)
      return std::lower_bound(times->begin(), times->end(), currentFrame()->timestamp()) - times->begin();
    return m_frameCounter;
  }

  namespace
  {
    VideoPlan planFor(const AVCodecContext *codec, bool deliverRgb)
    {
      VideoPlan plan = planVideoStream(codec);
      // Asked for RGB: everything but alpha comes as RGB8, converted by swscale.
      if (deliverRgb && plan.layout != VideoDelivery::RGBA8)
        plan.layout = VideoDelivery::RGB8;
      return plan;
    }
  }// namespace

  std::type_info const& FfmpegMultiStreamIterator::dataType() const
  {
    // Return the data type based on the current stream type
    if (m_currentStreamIndex < m_codecContexts.size())
    {
      auto* codecContext = m_codecContexts[m_currentStreamIndex];
      auto streamType = ffmpegContainer().streamType(m_streamIndices[m_currentStreamIndex]);

      switch (streamType)
      {
        case StreamType::Video:
          {
            if (!codecContext) {
              // No codec context for this stream
              return typeid(void);
            }
            return deliveredType(planFor(codecContext, ffmpegContainer().deliverRgbFor(codecContext->codec_id, codecContext->pix_fmt)));
          }
        case StreamType::Audio:
          {
            if (!codecContext) {
              // No codec context for this stream
              return typeid(void);
            }
            // Frames hold AudioChunk<SampleT> (see createAudioChunk), so report that type.
            switch (codecContext->sample_fmt)
            {
              case AV_SAMPLE_FMT_U8:
              case AV_SAMPLE_FMT_U8P:
                return typeid(AudioChunk<uint8_t>);
              case AV_SAMPLE_FMT_S16:
              case AV_SAMPLE_FMT_S16P:
                return typeid(AudioChunk<int16_t>);
              case AV_SAMPLE_FMT_S32:
              case AV_SAMPLE_FMT_S32P:
                return typeid(AudioChunk<int32_t>);
              case AV_SAMPLE_FMT_FLT:
              case AV_SAMPLE_FMT_FLTP:
                return typeid(AudioChunk<float>);
              case AV_SAMPLE_FMT_DBL:
              case AV_SAMPLE_FMT_DBLP:
                return typeid(AudioChunk<double>);
              default:
                // Default to 16-bit PCM for other formats
                return typeid(AudioChunk<int16_t>);
            }
          }
        default:
          return typeid(std::vector<uint8_t>);
      }
    }

    return StreamIterator::dataType();
  }

  std::size_t FfmpegMultiStreamIterator::currentStreamIndex() const
  {
    if (m_currentStreamIndex < m_streamIndices.size())
    {
      return m_streamIndices[m_currentStreamIndex];
    }
    return 0;
  }


  VideoResult<std::vector<std::shared_ptr<Frame>>> FfmpegMultiStreamIterator::decodePacket(AVPacket* packet, std::size_t localIndex)
  {
    if (localIndex >= m_codecContexts.size() || localIndex >= m_frames.size())
    {
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::InvalidArgument);
    }

    auto* codecContext = m_codecContexts[localIndex];
    auto* frame = m_frames[localIndex].get();

    if (!packet)
    {
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::InvalidOperation);
    }

#ifdef WITH_GPMF
    // Handle DATA streams (e.g., GoPro GPMF metadata)
    // Check if this is a DATA stream first, regardless of codec context
    if (localIndex < m_streams.size())
    {
      auto* stream = m_streams[localIndex];
      if (stream && stream->codecpar->codec_type == AVMEDIA_TYPE_DATA)
      {
        // Check if this is a GPMF metadata stream (codec_tag should be 'gpmd')
        // In FFmpeg, codec_tag is stored as a FourCC: 'gpmd' = 0x646d7067
        constexpr uint32_t GPMD_TAG = (static_cast<uint32_t>('g') << 0) | (static_cast<uint32_t>('p') << 8) |
                                       (static_cast<uint32_t>('m') << 16) | (static_cast<uint32_t>('d') << 24);

        if (stream->codecpar->codec_tag != GPMD_TAG)
        {
          // Not a GPMF stream, skip it (might be timecode or other data)
          SPDLOG_DEBUG("Skipping non-GPMF DATA stream at localIndex={}, codec_tag=0x{:08x} '{}'",
                       localIndex, stream->codecpar->codec_tag,fourCC2str(stream->codecpar->codec_tag));
          return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::NeedMoreData);
        }

        if(mVerbose) {
          SPDLOG_DEBUG("Processing GPMF stream at localIndex={}, packet size={} bytes", localIndex, packet->size);
        }

        // Ensure parser is initialised
        if (!m_gpmfParser)
        {
          SPDLOG_ERROR("GPMF parser not initialized");
          return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::InvalidOperation);
        }

        // Calculate timestamp
        MediaTime timestamp(0);
        if (packet->pts != AV_NOPTS_VALUE)
        {
          int64_t pts_us = av_rescale_q(packet->pts, stream->time_base, AVRational{1, AV_TIME_BASE});
          timestamp = MediaTime(pts_us);
        }

        // Generate stream ID based on PTS
        int64_t pts = 0;
        if (packet->pts != AV_NOPTS_VALUE)
        {
          pts = av_rescale_q(packet->pts, stream->time_base, AVRational{1, AV_TIME_BASE});
        }
        else
        {
          pts = m_nextFrameIds[localIndex]++;
        }
        StreamItemId streamId = (pts << m_streamBits) | (static_cast<int64_t>(localIndex) & ((1LL << m_streamBits) - 1));

        // Parse GPMF data - this may return multiple frames (GPS, gyro, accel)
        auto frames = m_gpmfParser->parse(packet->data, static_cast<size_t>(packet->size), streamId, timestamp);
        if(mVerbose) {
          SPDLOG_DEBUG("Got {} frames from buffer {} bytes ",frames.size(), packet->size);
        }

        if (frames.empty())
        {
          // No frames parsed, need more data
          return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::NeedMoreData);
        }

        // Return all frames directly
        return VideoResult<std::vector<std::shared_ptr<Frame>>>(frames);
      }
    }
#endif

    if (!codecContext || !frame)
    {
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::InvalidOperation);
    }

    // The earliest packet this decoder has had since it was flushed: if it fails, what it held is decoded again.
    if (const int64_t sent = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts; sent != AV_NOPTS_VALUE)
    {
      if (m_sentFrom.size() <= localIndex)
        m_sentFrom.resize(localIndex + 1, std::numeric_limits<int64_t>::max());
      m_sentFrom[localIndex] = std::min(m_sentFrom[localIndex], av_rescale_q(sent, m_streams[localIndex]->time_base, AVRational {1, AV_TIME_BASE}));
    }

    // A video packet without a timestamp: its time in decoding order, for a replaced decoder to pass on to its frame
    // (see m_resyncTime). Others carry none.
    if (codecContext->codec_type == AVMEDIA_TYPE_VIDEO && localIndex < m_packetTime.size())
    {
      packet->opaque = nullptr;
      if (packet->pts == AV_NOPTS_VALUE && packet->dts == AV_NOPTS_VALUE)
      {
        const AVStream *stream = m_streams[localIndex];
        int64_t duration = packet->duration;
        if (duration <= 0 && stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
          duration = av_rescale_q(1, av_inv_q(stream->avg_frame_rate), stream->time_base);
        packet->opaque = reinterpret_cast<void *>(static_cast<uintptr_t>(m_packetTime[localIndex]) + 1);// 0 is none
        m_packetTime[localIndex] += std::max<int64_t>(duration, 0);
      }
    }

    // FfmpegMediaContainer::simulateDecoderFailure(): this video packet's decode fails.
    if (codecContext->codec_type == AVMEDIA_TYPE_VIDEO && ffmpegContainer().m_simulatedFailureAfter.load() >= 0
        && ffmpegContainer().m_simulatedFailureAfter.fetch_sub(1) == 0)
    {
      m_simulatedFailure = true;
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::DecodingError);
    }

    std::vector<std::shared_ptr<Frame>> decodedFrames;
    auto receiveAvailableFrames = [&]()
    {
      for (;;)
      {
        const int receiveResult = avcodec_receive_frame(codecContext, frame);
        if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF)
          return true;
        if (receiveResult < 0)
        {
          SPDLOG_WARN("Error receiving frame from decoder: {}",
                      toString(FfmpegMediaContainer::convertFfmpegError(receiveResult)));
          return false;
        }

        // A device running faster than asked: drop frames to the rate asked for, before converting them.
        if (codecContext->codec_type == AVMEDIA_TYPE_VIDEO && ffmpegContainer().deliverFrameRate() > 0)
        {
          if (const int64_t pts = decodedTimestamp(frame); pts != AV_NOPTS_VALUE
              && !m_rateLimiter.keep(av_rescale_q(pts, m_streams[localIndex]->time_base, AVRational {1, AV_TIME_BASE})))
          {
            av_frame_unref(frame);
            continue;
          }
        }

        const StreamItemId id = generateUniqueFrameId(frame, localIndex);
        auto decodedFrame = decodedFrameFor(frame, localIndex, id);
        av_frame_unref(frame);
        if (!decodedFrame)
        {
          SPDLOG_WARN("Failed to convert frame to Frame");
          return false;
        }
        decodedFrames.push_back(std::move(decodedFrame));
      }
    };

    // MJPEG from a device whose reader wants RGB: libjpeg decodes it straight to RGB (several times cheaper than
    // FFmpeg's decoder and a conversion). A frame libjpeg can't decode goes through FFmpeg as before.
    if (codecContext->codec_id == AV_CODEC_ID_MJPEG && ffmpegContainer().jpegToRgb() && packet != nullptr && packet->size > 0)
    {
      if (auto rgb = decodeJpegToRgb(std::span<const uint8_t>(packet->data, static_cast<std::size_t>(packet->size))))
      {
        auto *stream = m_streams[localIndex];
        const int64_t pts = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
        int64_t time = 0;
        if (pts != AV_NOPTS_VALUE)
          time = av_rescale_q(pts, stream->time_base, AVRational {1, AV_TIME_BASE});
        if (ffmpegContainer().deliverFrameRate() > 0 && !m_rateLimiter.keep(time))
          return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::NeedMoreData);
        const StreamItemId id = ((pts != AV_NOPTS_VALUE ? time : m_nextFrameIds[localIndex]++) << m_streamBits)
                                | (static_cast<int64_t>(localIndex) & ((1LL << m_streamBits) - 1));
        decodedFrames.push_back(std::make_shared<FrameData<Array<PixelRGB8, 2>>>(std::move(*rgb), id, MediaTime(time), StreamType::Video));
        return VideoResult<std::vector<std::shared_ptr<Frame>>>(std::move(decodedFrames));
      }
    }

    // A decoder can produce multiple frames from a packet. Drain them all before
    // submitting another packet, retrying the send if the decoder first reports EAGAIN.
    int result = avcodec_send_packet(codecContext, packet);
    if (result == AVERROR(EAGAIN))
    {
      if (!receiveAvailableFrames())
        return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::DecodingError);
      result = avcodec_send_packet(codecContext, packet);
    }
    if (result < 0)
    {
      if (!decodedFrames.empty())
        return VideoResult<std::vector<std::shared_ptr<Frame>>>(std::move(decodedFrames));
      SPDLOG_WARN("Error sending packet to decoder: {}", toString(FfmpegMediaContainer::convertFfmpegError(result)));
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(FfmpegMediaContainer::convertFfmpegError(result));
    }
    if (!receiveAvailableFrames())
    {
      if (!decodedFrames.empty())
        return VideoResult<std::vector<std::shared_ptr<Frame>>>(std::move(decodedFrames));
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::DecodingError);
    }
    if (decodedFrames.empty())
      return VideoResult<std::vector<std::shared_ptr<Frame>>>(VideoErrorCode::NeedMoreData);
    return VideoResult<std::vector<std::shared_ptr<Frame>>>(std::move(decodedFrames));
  }


  std::shared_ptr<Frame> FfmpegMultiStreamIterator::decodedFrameFor(AVFrame *frame, std::size_t localIndex, StreamItemId id)
  {
    // Live devices convert at once (they read no frames ahead, and their buffers go back to the device).
    if (ffmpegContainer().isLiveDevice() || localIndex >= m_streamIndices.size()
        || ffmpegContainer().streamType(m_streamIndices[localIndex]) != StreamType::Video)
      return convertFrameToFrame(frame, localIndex, id);
    AVFramePtr reference(av_frame_clone(frame));// a reference to the decoder's buffers, not a copy
    if (!reference)
      return nullptr;
    // What frameTime() goes on from, for convertPending() to time the frame the same way again: for a frame without a
    // timestamp, the time it was given (which may not follow on from the previous frame's, after lost frames).
    int64_t following = m_nextFrameTime[localIndex];
    const MediaTime time = frameTime(frame, localIndex);
    if (decodedTimestamp(frame) == AV_NOPTS_VALUE)
      following = m_frameTimeGiven;
    return std::make_shared<PendingVideoFrame>(id, time, localIndex, following,
                                               std::shared_ptr<AVFrame>(reference.release(), [](AVFrame *f) { av_frame_free(&f); }));
  }

  std::shared_ptr<Frame> FfmpegMultiStreamIterator::convertPending(const PendingVideoFrame &pending)
  {
    const std::size_t localIndex = pending.localIndex();
    // convertFrameToFrame() works the time out again (the frame's own, else following on from the previous one):
    // as it was when decoded.
    const int64_t now = m_nextFrameTime[localIndex];
    m_nextFrameTime[localIndex] = pending.following();
    auto frame = convertFrameToFrame(pending.frame().get(), localIndex, pending.id());
    m_nextFrameTime[localIndex] = now;
    if (!frame)
      SPDLOG_WARN("Failed to convert frame to Frame");
    return frame;
  }

  MediaTime FfmpegMultiStreamIterator::frameTime(const AVFrame *frame, std::size_t localIndex)
  {
    const auto *stream = m_streams[localIndex];
    // How long the frame lasts, in the stream's time base (so the times don't gather rounding errors): its own
    // duration, else the stream's frame rate (video) or its samples (audio).
    int64_t duration = 0;
    if(frame->duration > 0)
      duration = frame->duration;
    else if(stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0)
      duration = av_rescale_q(1, av_inv_q(stream->avg_frame_rate), stream->time_base);
    else if(frame->sample_rate > 0)
      duration = av_rescale_q(frame->nb_samples, AVRational {1, frame->sample_rate}, stream->time_base);
    int64_t time = m_nextFrameTime[localIndex];
    if(const int64_t framePts = decodedTimestamp(frame); framePts != AV_NOPTS_VALUE)
      time = framePts;
    else if(localIndex < m_resyncTime.size() && m_resyncTime[localIndex] && frame->opaque != nullptr)
    {
      // The first frame after frames were lost: its packet's time. A replaced decoder starts at a keyframe, and in
      // a closed group of pictures nothing decoded after it is shown before it, so its decoding time is its own.
      time = static_cast<int64_t>(reinterpret_cast<uintptr_t>(frame->opaque) - 1);
      m_resyncTime[localIndex] = false;
    }
    m_frameTimeGiven = time;
    m_nextFrameTime[localIndex] = time + duration;
    return MediaTime(av_rescale_q(time, stream->time_base, AVRational {1, AV_TIME_BASE}));
  }

  StreamItemId FfmpegMultiStreamIterator::generateUniqueFrameId(AVFrame* frame, std::size_t localIndex)
  {
    // Get the pts value
    int64_t pts = 0;
    if (const int64_t framePts = decodedTimestamp(frame); framePts != AV_NOPTS_VALUE)
    {
      auto* stream = m_streams[localIndex];
      pts = av_rescale_q(framePts, stream->time_base, AVRational{1, AV_TIME_BASE});
    }
    else
    {
      // If no PTS available, use the counter as a fallback
      pts = m_nextFrameIds[localIndex]++;
    }

    // Check for overflow - ensure PTS fits in the available bits
    const int64_t maxPts = (INT64_MAX >> m_streamBits);
    if (pts > maxPts)
    {
      SPDLOG_WARN("PTS {} exceeds maximum {} for frame ID encoding with {} stream bits - clamping to max",
                  pts, maxPts, m_streamBits);
      pts = maxPts;  // Clamp to maximum representable value
    }

    // Create a unique ID by combining the pts and stream index
    // Format: [pts value in higher bits] | [stream index in lower bits]
    StreamItemId id = (pts << m_streamBits) | (static_cast<int64_t>(localIndex) & ((1LL << m_streamBits) - 1));

    SPDLOG_DEBUG("Generated frame ID: {} from PTS: {}, stream index: {}, using {} bits for stream index",
                 id, pts, localIndex, m_streamBits);

    return id;
  }

  std::shared_ptr<Frame> FfmpegMultiStreamIterator::convertFrameToFrame(
    AVFrame* frame,
    std::size_t localIndex,
    StreamItemId id)
  {
    // Ensure localIndex is valid
    if (localIndex >= m_streamIndices.size() || localIndex >= m_codecContexts.size())
    {
      SPDLOG_ERROR("Invalid local index: {}", localIndex);
      return nullptr;
    }

    auto streamIndex = m_streamIndices[localIndex];
    auto* codecContext = m_codecContexts[localIndex];
    auto streamType = ffmpegContainer().streamType(streamIndex);

    // Create the appropriate frame type based on the stream type
    switch (streamType)
    {
      case StreamType::Video:
        {
          if (!codecContext) {
            SPDLOG_ERROR("No codec context for video stream");
            return nullptr;
          }
          // Deliver the type dataType() reports. Planar YCbCr is delivered in the file's own family (matrix and
          // range), so frames already in the delivered pixel format and range are passed on as decoded. Others
          // are converted with sws_scale; that includes NVDEC's semi-planar NV12/P010 (P010 samples are in the
          // high bits, which the old hand-written de-interleave copied unchanged, making 10-bit frames 64x too
          // bright). Packed 4:2:2 (YUYV/UYVY) is RAVL2's full range BT.601, so limited-range frames are expanded.
          const VideoPlan plan = planFor(codecContext, ffmpegContainer().deliverRgbFor(codecContext->codec_id, codecContext->pix_fmt));
          const AVPixelFormat want = deliveryFormat(plan.layout);
          const bool wantLimited = isPlanarYCbCr(plan.layout) && isLimitedFamily(plan.family);
          AVFrame *source = frame;
          AVFramePtr converted;
          // Where the chroma samples are: the frame's tag, else the stream's (Matroska stores it there), else the
          // range's convention (video's left co-sited, JPEG's centred).
          if (frame->chroma_location == AVCHROMA_LOC_UNSPECIFIED)
            frame->chroma_location = codecContext->chroma_sample_location;
          if (frame->chroma_location == AVCHROMA_LOC_UNSPECIFIED && hasSubsampledChroma(static_cast<AVPixelFormat>(frame->format)))
            frame->chroma_location = isLimitedRange(frame) ? AVCHROMA_LOC_LEFT : AVCHROMA_LOC_CENTER;
          // Packed 4:2:2 (raw camera YUYV, UYVY) to RGB: converted here, a row at a time, in the frame's own range and
          // matrix with its chroma interpolated from where it is, instead of swscale's range pass, a copy and a
          // per-pixel conversion. Untagged, a camera's matrix is BT.601 (UVC's default); a file's goes by its height.
          if (plan.layout == VideoDelivery::RGB8
              && (frame->format == AV_PIX_FMT_YUYV422 || frame->format == AV_PIX_FMT_UYVY422))
            return createPacked422RgbFrame(frame, localIndex, id);
          const bool rangeDiffers = isYuvFormat(want) && isLimitedRange(frame) != wantLimited;
          if (isPlanarYCbCr(plan.layout)) {
            // swscale can change a YCbCr image's range but not its matrix; a frame tagged differently from the
            // stream (rare) is delivered unchanged in matrix, with a warning.
            const auto frameBt709 = isBT709Matrix(frame->colorspace, frame->height);
            const bool wantBt709 = plan.family == YCbCrFamily::BT709 || plan.family == YCbCrFamily::BT709Limited;
            if (frameBt709 != std::optional<bool>(wantBt709)) {
              if (m_warnedMatrix.size() <= localIndex)
                m_warnedMatrix.resize(localIndex + 1, false);
              if (!m_warnedMatrix[localIndex]) {
                SPDLOG_WARN("Video frames use YCbCr matrix '{}', not the stream's; their colours will be off",
                            av_color_space_name(frame->colorspace));
                m_warnedMatrix[localIndex] = true;
              }
            }
          }
          if (static_cast<AVPixelFormat>(frame->format) != want || rangeDiffers)
          {
            converted = convertVideoFrame(frame, want, wantLimited, localIndex);
            if (!converted)
              return nullptr;
            source = converted.get();
          }
          switch (plan.layout)
          {
            case VideoDelivery::RGB8: return createVideoFrame<Array<PixelRGB8, 2>>(source, localIndex, id);
            case VideoDelivery::RGBA8: return createVideoFrame<Array<PixelRGBA8, 2>>(source, localIndex, id);
            case VideoDelivery::YUV420_8: return createYCbCrFrame<YCbCr420Image, uint8_t>(plan.family, source, localIndex, id);
            case VideoDelivery::YUV420_16: return createYCbCrFrame<YCbCr420Image, uint16_t>(plan.family, source, localIndex, id);
            case VideoDelivery::YUV422_8: return createYCbCrFrame<YCbCr422Image, uint8_t>(plan.family, source, localIndex, id);
            case VideoDelivery::YUV444_8: return createYCbCrFrame<YCbCr444Image, uint8_t>(plan.family, source, localIndex, id);
            case VideoDelivery::YUYV: return createVideoFrame<Array<PixelYUYV8, 2>>(source, localIndex, id);
            case VideoDelivery::UYVY: return createVideoFrame<Array<PixelUYVY8, 2>>(source, localIndex, id);
            case VideoDelivery::Gray8: return createVideoFrame<Array<PixelI8, 2>>(source, localIndex, id);
            case VideoDelivery::Gray16: return createVideoFrame<Array<uint16_t, 2>>(source, localIndex, id);
          }
          return nullptr;
        }
      case StreamType::Audio:
        {
          if (!codecContext) {
            SPDLOG_ERROR("No codec context for audio stream");
            return nullptr;
          }
          // Determine the sample format to convert to based on FFmpeg's format
          switch (codecContext->sample_fmt)
          {
            case AV_SAMPLE_FMT_U8:
            case AV_SAMPLE_FMT_U8P:
              return createAudioChunk<uint8_t>(frame, localIndex, id);
            case AV_SAMPLE_FMT_S16:
            case AV_SAMPLE_FMT_S16P:
              return createAudioChunk<int16_t>(frame, localIndex, id);
            case AV_SAMPLE_FMT_S32:
            case AV_SAMPLE_FMT_S32P:
              return createAudioChunk<int32_t>(frame, localIndex, id);
            case AV_SAMPLE_FMT_FLT:
            case AV_SAMPLE_FMT_FLTP:
              return createAudioChunk<float>(frame, localIndex, id);
            case AV_SAMPLE_FMT_DBL:
            case AV_SAMPLE_FMT_DBLP:
              return createAudioChunk<double>(frame, localIndex, id);
            default:
              // Default to 16-bit PCM for other formats
              return createAudioChunk<int16_t>(frame, localIndex, id);
          }
        }
      case StreamType::Data:
        {
          // For metadata frames, use a binary blob
          return createMetadataFrame<std::vector<std::byte>>(frame, localIndex, id);
        }
      default:
        SPDLOG_WARN("Unknown stream type: {}", toString(streamType));
        return nullptr;
    }
  }

  template<template<typename, YCbCrFamily> class ImageT, typename CompT>
  std::shared_ptr<Frame> FfmpegMultiStreamIterator::createYCbCrFrame(YCbCrFamily family, AVFrame *frame, std::size_t localIndex, StreamItemId id)
  {
    switch (family)
    {
      case YCbCrFamily::BT601: return createVideoFrame<ImageT<CompT, YCbCrFamily::BT601>>(frame, localIndex, id);
      case YCbCrFamily::BT709: return createVideoFrame<ImageT<CompT, YCbCrFamily::BT709>>(frame, localIndex, id);
      case YCbCrFamily::BT601Limited: return createVideoFrame<ImageT<CompT, YCbCrFamily::BT601Limited>>(frame, localIndex, id);
      case YCbCrFamily::BT709Limited: return createVideoFrame<ImageT<CompT, YCbCrFamily::BT709Limited>>(frame, localIndex, id);
    }
    return nullptr;
  }

  AVFramePtr FfmpegMultiStreamIterator::convertVideoFrame(const AVFrame *frame, int targetFormat, bool targetLimitedRange, std::size_t localIndex)
  {
    if (localIndex >= m_scalers.size())
      m_scalers.resize(localIndex + 1);
    const auto target = static_cast<AVPixelFormat>(targetFormat);
    const auto sourceFormat = static_cast<AVPixelFormat>(frame->format);
    const bool limited = isLimitedRange(frame);
    // The output range is the delivered type's (full, except for limited-range YCbCr families), and the source
    // range and matrix come from the frame (swscale otherwise guesses the range from the format name and uses
    // BT.601 for everything). The ranges must be set when the converter is made (see makeSwsConverter).
    auto &scaler = m_scalers[localIndex];
    const ScalerKey key {frame->width, frame->height, int(sourceFormat), targetFormat, limited, int(frame->colorspace), targetLimitedRange,
                         int(frame->chroma_location)};
    if (!scaler.context || scaler.key != key)
    {
      const int *coefficients = swsCoefficients(frame);
      // Where the chroma samples are, so RGB is converted from the right places. YUV to YUV keeps them where they
      // are (swscale moves them only on some paths: not when only the range changes, say); createVideoFrame()
      // moves them to the delivered type's positions.
      const SwsChromaPosition sourceChroma = hasSubsampledChroma(sourceFormat) ? chromaPosition(frame->chroma_location, limited) : SwsChromaPosition {};
      const SwsChromaPosition targetChroma = hasSubsampledChroma(target) ? sourceChroma : SwsChromaPosition {};
      scaler.context = makeSwsConverter(frame->width, frame->height, sourceFormat, target, !limited, !targetLimitedRange,
                                        coefficients, coefficients, sourceChroma, targetChroma);
      if (!scaler.context)
      {
        SPDLOG_ERROR("No conversion from pixel format '{}' to '{}'", av_get_pix_fmt_name(sourceFormat), av_get_pix_fmt_name(target));
        return nullptr;
      }
      scaler.key = key;
    }
    AVFramePtr converted(av_frame_alloc());
    if (!converted)
      return nullptr;
    converted->format = target;
    converted->width = frame->width;
    converted->height = frame->height;
    if (av_frame_get_buffer(converted.get(), 32) < 0 || av_frame_copy_props(converted.get(), frame) < 0)
      return nullptr;
    converted->color_range = targetLimitedRange ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
    converted->chroma_location = hasSubsampledChroma(target) ? frame->chroma_location : AVCHROMA_LOC_UNSPECIFIED;
    const int rows = sws_scale(scaler.context.get(), frame->data, frame->linesize, 0, frame->height,
                               converted->data, converted->linesize);
    if (rows != frame->height)
    {
      SPDLOG_ERROR("Pixel format conversion produced {} of {} rows", rows, frame->height);
      return nullptr;
    }
    return converted;
  }

  template<typename ImageT>
  std::shared_ptr<FrameData<ImageT>> FfmpegMultiStreamIterator::createVideoFrame(
    AVFrame* frame,
    std::size_t localIndex,
    StreamItemId id)
  {
    if (!frame || frame->width <= 0 || frame->height <= 0 || localIndex >= m_streams.size())
    {
      return nullptr;
    }

    // Clone frame if needed for device captures to prevent buffer pool exhaustion
    // We clone all frames from device captures because:
    // 1. Frames may be held by user code during multi-threaded processing
    // 2. We can't track when user code releases frames
    // 3. Device buffer pools are very small (3-8 buffers)
    AVFrame* frameToUse = frame;
    AVFramePtr clonedFrame;
    if (m_needsFrameClone)
    {
      // Copy the pixels into new buffers: av_frame_clone() would only add a reference to the device's pooled
      // buffers, which frames held by user code would then keep from being reused.
      clonedFrame.reset(av_frame_alloc());
      if (clonedFrame)
      {
        clonedFrame->format = frame->format;
        clonedFrame->width = frame->width;
        clonedFrame->height = frame->height;
        if (av_frame_get_buffer(clonedFrame.get(), 0) < 0 || av_frame_copy(clonedFrame.get(), frame) < 0
            || av_frame_copy_props(clonedFrame.get(), frame) < 0)
          clonedFrame.reset();
      }
      if (!clonedFrame)
      {
        SPDLOG_ERROR("Failed to copy frame for device input");
        return nullptr;
      }
      frameToUse = clonedFrame.get();
      SPDLOG_TRACE("Copied video frame for device capture");
    }

    // The frame's presentation time; frames without one follow on from the previous frame.
    const MediaTime timestamp = frameTime(frameToUse, localIndex);

    // Create the image data from the frame
    ImageT frameData;
    bool success = makeImage(frameData, frameToUse);

    // makeImage() takes its own reference to the frame's buffers, so our reference to a copy can go now.
    // (Keeping it leaked every copied frame.)
    clonedFrame.reset();

    if (!success)
    {
      SPDLOG_ERROR("Failed to create image from frame");
      return nullptr;
    }

    if constexpr (requires { frameData.template plane<1>(); })
    {
      // Chroma samples tagged somewhere other than where the delivered type has them (limited range video tagged
      // centred, as MPEG-1 and some cameras are; 4K HEVC's top-left; ...): moved there.
      if (const auto actual = chromaFraction(frameToUse->chroma_location))
      {
        using ChromaT = std::remove_cvref_t<decltype(frameData.template plane<1>())>;
        bool differs = false;
        for (unsigned d = 0; d < 2; ++d)
          if (ChromaT::getScale(d) > 1 && (*actual)[d] * float(ChromaT::getScale(d) - 1) != ChromaT::sampleOffset(d))
            differs = true;
        if (differs)
          frameData = moveChromaSamples(frameData, *actual);
      }
    }

    // Set keyframe flag
     //videoFrame->setKeyFrame(frameToUse->pict_type == AV_PICTURE_TYPE_I);

    return std::make_shared<FrameData<ImageT>>(frameData, id, timestamp,StreamType::Video);
  }

  std::shared_ptr<Frame> FfmpegMultiStreamIterator::createPacked422RgbFrame(AVFrame *frame, std::size_t localIndex, StreamItemId id)
  {
    if (!frame || frame->width <= 0 || frame->height <= 0 || frame->data[0] == nullptr || frame->linesize[0] <= 0)
      return nullptr;
    const bool limited = isLimitedRange(frame);
    const bool bt709 = frame->colorspace == AVCOL_SPC_UNSPECIFIED && ffmpegContainer().isLiveDevice()
                         ? false
                         : isBT709Matrix(frame->colorspace, frame->height).value_or(frame->height >= 720);
    // Where chroma is (set from the tags or the range's convention by convertFrameToFrame()).
    const bool chromaLeft = frame->chroma_location == AVCHROMA_LOC_LEFT || frame->chroma_location == AVCHROMA_LOC_TOPLEFT
                            || frame->chroma_location == AVCHROMA_LOC_BOTTOMLEFT;
    const auto order = frame->format == AV_PIX_FMT_YUYV422 ? Packed422Order::YUYV : Packed422Order::UYVY;
    const auto stride = std::ptrdiff_t(frame->linesize[0]);
    const std::span<const uint8_t> data(frame->data[0], std::size_t(frame->height - 1) * std::size_t(stride)
                                                          + std::size_t((frame->width + 1) / 2) * 4);
    Array<PixelRGB8, 2> image(IndexRange<2>({{0, frame->height - 1}, {0, frame->width - 1}}));
    if (bt709)
      limited ? packed422ToRgb<YCbCrFamily::BT709Limited>(image, data, stride, order, chromaLeft)
              : packed422ToRgb<YCbCrFamily::BT709>(image, data, stride, order, chromaLeft);
    else
      limited ? packed422ToRgb<YCbCrFamily::BT601Limited>(image, data, stride, order, chromaLeft)
              : packed422ToRgb<YCbCrFamily::BT601>(image, data, stride, order, chromaLeft);
    return std::make_shared<FrameData<Array<PixelRGB8, 2>>>(std::move(image), id, frameTime(frame, localIndex), StreamType::Video);
  }

  template<typename SampleT>
  std::shared_ptr<FrameData<AudioChunk<SampleT>>> FfmpegMultiStreamIterator::createAudioChunk(
    AVFrame *frame,
    std::size_t localIndex,
    StreamItemId id)
  {
    if (!frame || frame->nb_samples <= 0 || localIndex >= m_streams.size() || localIndex >= m_codecContexts.size())
    {
      return nullptr;
    }

    auto* codecContext = m_codecContexts[localIndex];

    // Clone frame if needed for device captures to prevent buffer pool exhaustion
    // We clone all frames from device captures because frames may be held by user code
    AVFrame* frameToUse = frame;
    AVFramePtr clonedFrame;
    if (m_needsFrameClone)
    {
      clonedFrame.reset(av_frame_clone(frame));
      if (!clonedFrame)
      {
        SPDLOG_ERROR("Failed to clone frame for device input");
        return nullptr;
      }
      frameToUse = clonedFrame.get();
      SPDLOG_TRACE("Cloned audio frame for device capture");
    }

    // Get number of channels from codec context
    int channels = codecContext->ch_layout.nb_channels;
    if (channels <= 0)
    {
      return nullptr;
    }

    // The frame's presentation time; frames without one follow on from the previous frame.
    const MediaTime timestamp = frameTime(frameToUse, localIndex);

    // Create a 2D array for the audio data (samples x channels)
    Array<SampleT, 2> audioData({static_cast<size_t>(frameToUse->nb_samples), static_cast<size_t>(channels)});

    // Copy audio data from frame to audioData
    if (!copyAudioSamples(frameToUse, audioData, channels, codecContext->sample_fmt))
    {
      SPDLOG_ERROR("Failed to copy audio samples for frame");
      return nullptr;
    }

    // Note: Audio data is copied into audioData, so we CAN safely free the cloned frame
    // (unlike video frames where makeImage() creates references to the frame data)
    clonedFrame.reset();

    // Create a new audio chunk
    return std::make_shared<FrameData<AudioChunk<SampleT>>>(AudioChunk<SampleT>(audioData, codecContext->sample_rate, timestamp), id,
                                                            timestamp, StreamType::Audio);
  }

  template<typename DataT>
  std::shared_ptr<FrameData<DataT>> FfmpegMultiStreamIterator::createMetadataFrame(
    AVFrame *frame,
    std::size_t localIndex,
    StreamItemId id)
  {
    if (!frame || localIndex >= m_streams.size())
    {
      return nullptr;
    }


    // The frame's presentation time; frames without one follow on from the previous frame.
    const MediaTime timestamp = frameTime(frame, localIndex);

    // Create metadata container (implementation will vary depending on data type)
    DataT data;

    // Create a new metadata frame
    return std::make_shared<FrameData<DataT>>(data, id, timestamp, StreamType::Data);
  }

  template<typename... PlaneTypes> bool FfmpegMultiStreamIterator::makeImage(
    PlanarImage<2, PlaneTypes...>&img,
    const AVFrame* frame) const
  {
    int width = frame->width;
    int height = frame->height;
    IndexRange<2> range({{0, height-1}, {0, width-1}});

    // Make a new handle to the frame
    AVFrame* newFrame = av_frame_alloc();
    if (!newFrame)
    {
      SPDLOG_ERROR("Failed to allocate new frame");
      return false;
    }
    if (av_frame_ref(newFrame, frame) != 0) {
      SPDLOG_ERROR("Failed to reference frame");
      av_frame_free(&newFrame);
      return false;
    }

    // Create a shared_ptr for the frame with custom deleter
    // Use AVFrame* as the managed type for clarity
    std::shared_ptr<AVFrame> frameHandle(newFrame, [](AVFrame* f) {
      av_frame_free(&f);
    });

    // Set up each plane in the PlanarImage
    int planeIndex = 0;
    img.forEachPlane([frameHandle, range, &planeIndex]<typename PlaneArgT>(PlaneArgT& plane)
      {
        using PlaneT = std::decay_t<PlaneArgT>;
        auto localRange = PlaneT::scale_type::calculateRange(range);
        using PixelTypeT = typename PlaneT::value_type;

        AVFrame* avFrame = frameHandle.get();
        assert(avFrame->data[planeIndex] != nullptr);

        PixelTypeT* pixelData = reinterpret_cast<PixelTypeT*>(avFrame->data[planeIndex]);
        int stride = avFrame->linesize[planeIndex] / static_cast<int>(sizeof(PixelTypeT));
        RavlAlwaysAssert(avFrame->linesize[planeIndex] % static_cast<int>(sizeof(PixelTypeT)) == 0);

        // Use aliasing constructor: shares ownership with frameHandle but stores pixelData pointer
        std::shared_ptr<PixelTypeT[]> planeHandle(frameHandle, pixelData);

        plane.data() = Array<PixelTypeT, 2>(pixelData,
                                             localRange,
                                             {stride, 1},
                                             planeHandle
        );
        planeIndex++;
      }
    );

    return true;
  }

  template<typename PixelT>
  bool FfmpegMultiStreamIterator::makeImage(Array<PixelT,2>&img,const AVFrame* frame) const
  {
    int width = frame->width;
    int height = frame->height;
    IndexRange<2> range;
    if constexpr (pixelHasChannel<PixelT, ImageChannel::Luminance2>::value) {
      // Two pixels packed into 1.
      range = IndexRange<2>({{0, height-1}, {0, width/2-1}});
    } else {
      range = IndexRange<2>({{0, height-1}, {0, width-1}});
    }

    // Make a new handle to the frame
    AVFrame* newFrame = av_frame_alloc();
    if (!newFrame)
    {
      SPDLOG_ERROR("Failed to allocate new frame");
      return false;
    }
    if (av_frame_ref(newFrame, frame) != 0) {
      SPDLOG_ERROR("Failed to reference frame");
      av_frame_free(&newFrame);
      return false;
    }

    // Create a shared_ptr for the frame with custom deleter
    std::shared_ptr<AVFrame> frameHandle(newFrame, [](AVFrame* f) {
      av_frame_free(&f);
    });

    auto* pixelPtr = reinterpret_cast<PixelT*>(newFrame->data[0]);
    int stride = newFrame->linesize[0] / static_cast<int>(sizeof(PixelT));
    RavlAssert((newFrame->linesize[0] % static_cast<int>(sizeof(PixelT))) == 0);

    SPDLOG_DEBUG("Setting up packed pixel plane ({}) with range {} Data:{} LineSize:{}",
                 typeName(typeid(PixelT)), range,
                 static_cast<void*>(newFrame->data[0]), newFrame->linesize[0]);

    // Use aliasing constructor: shares ownership with frameHandle but stores pixelPtr
    std::shared_ptr<PixelT[]> pixelHandle(frameHandle, pixelPtr);

    img = Ravl2::Array<PixelT, 2>(pixelPtr,
                                   range,
                                   {stride, 1},
                                   pixelHandle
    );

    return true;
  }

  FfmpegMediaContainer& FfmpegMultiStreamIterator::ffmpegContainer() const
  {
    // Cast the container to FfmpegMediaContainer
    return *m_ffmpegContainer;
  }

  void FfmpegMultiStreamIterator::flushAllCodecs()
  {
    // Flush buffers for all codec contexts (skip nullptr for DATA streams)
    for (auto* codecContext : m_codecContexts)
    {
      if (codecContext)
      {
        avcodec_flush_buffers(codecContext);
      }
    }
    m_sentFrom.clear();
  }

  bool FfmpegMultiStreamIterator::canDeferDecode() const
  {
    if (!ffmpegContainer().isLiveDevice() || m_streamIndices.size() != 1 || m_codecContexts.empty() || m_codecContexts[0] == nullptr
        || m_streams.empty() || m_streams[0]->codecpar->codec_type != AVMEDIA_TYPE_VIDEO)
      return false;
    const AVCodecDescriptor *descriptor = avcodec_descriptor_get(m_codecContexts[0]->codec_id);
    return descriptor != nullptr && (descriptor->props & AV_CODEC_PROP_INTRA_ONLY) != 0;
  }

  VideoResult<FfmpegMultiStreamIterator::PendingFrameT> FfmpegMultiStreamIterator::readPending(const std::shared_ptr<FfmpegMultiStreamIterator> &self)
  {
    assert(self && self->canDeferDecode());
    AVPacketPtr packet(av_packet_alloc());
    if (!packet)
      return VideoResult<PendingFrameT>(VideoErrorCode::ResourceUnavailable);
    for (;;)
    {
      av_packet_unref(packet.get());
      self->ffmpegContainer().armReadDeadline();// Network streams: the read fails after the read timeout.
      const int result = self->readPacket(packet.get());
      if (result == StalledDevice)
        return VideoResult<PendingFrameT>(VideoErrorCode::ResourceUnavailable);
      if (result == AVERROR_EOF)
        return VideoResult<PendingFrameT>(VideoErrorCode::EndOfStream);
      if (result < 0)
        return VideoResult<PendingFrameT>(FfmpegMediaContainer::convertFfmpegError(result));
      if (packet->stream_index >= 0 && static_cast<std::size_t>(packet->stream_index) == self->m_streamIndices[0])
        break;
    }
    // Our own copy of the data: a device's packet can be its capture buffer, which it needs back.
    std::shared_ptr<AVPacket> copy(av_packet_alloc(), [](AVPacket *p) { av_packet_free(&p); });
    if (!copy || av_new_packet(copy.get(), packet->size) < 0 || av_packet_copy_props(copy.get(), packet.get()) < 0)
      return VideoResult<PendingFrameT>(VideoErrorCode::ResourceUnavailable);
    if (packet->size > 0)
      std::memcpy(copy->data, packet->data, static_cast<std::size_t>(packet->size));
    return VideoResult<PendingFrameT>(PendingFrameT([self, copy]() -> std::shared_ptr<Frame> {
      std::lock_guard lock(self->m_decodeMutex);
      auto frames = self->decodePacket(copy.get(), 0);
      if (!frames.isSuccess() || frames.value().empty())
      {
        if (!frames.isSuccess() && frames.error() != VideoErrorCode::NeedMoreData)
          SPDLOG_WARN("Error decoding a captured frame: {}", toString(frames.error()));
        return nullptr;
      }
      return frames.value().front();
    }));
  }

  int FfmpegMultiStreamIterator::readPacket(AVPacket *packet)
  {
    auto &container = ffmpegContainer();
    int result = av_read_frame(container.m_formatContext, packet);
    if (result == AVERROR(EAGAIN) && container.isLiveDevice())
    {
      if (container.m_deviceStalled)
        return StalledDevice;
      // Non-blocking capture device with no frame ready: wait for one, up to its read timeout, so a camera that
      // stops delivering (e.g. after corrupted buffers) ends the stream with an error instead of stalling.
      // Waiting is on the device's descriptor, so the thread sleeps until a frame is ready; it used to retry
      // every 0.5 ms, 2000 wake-ups and device calls a second (7.8% of a core reading 5 fps).
      const auto start = std::chrono::steady_clock::now();
      const auto timeout = std::chrono::duration<float>(container.readTimeout());
      while (result == AVERROR(EAGAIN))
      {
        const auto waited = std::chrono::steady_clock::now() - start;
        if (container.readTimeout() > 0 && waited > timeout)
        {
          SPDLOG_ERROR("Capture device delivered no frame for {} s; giving up", container.readTimeout());
          container.m_deviceStalled = true;
          return StalledDevice;
        }
        bool waitedOnDevice = false;
#ifdef __linux__
        if (container.m_deviceFd >= 0)
        {
          // Up to the time left (at most 100 ms at a time; forever when there's no timeout).
          int waitMs = 100;
          if (container.readTimeout() > 0)
          {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(timeout - waited).count();
            waitMs = static_cast<int>(std::clamp<long long>(static_cast<long long>(left) + 1, 1, 100));
          }
          pollfd device {container.m_deviceFd, POLLIN, 0};
          const int ready = ::poll(&device, 1, waitMs);
          if (ready >= 0 || errno == EINTR)
            waitedOnDevice = (device.revents & (POLLERR | POLLNVAL)) == 0;
          if (!waitedOnDevice)
          {
            SPDLOG_DEBUG("Capture device descriptor can't be waited on; polling instead");
            container.m_deviceFd = -1;
          }
        }
#endif
        if (!waitedOnDevice)
          std::this_thread::sleep_for(std::chrono::microseconds(500));
        av_packet_unref(packet);
        result = av_read_frame(container.m_formatContext, packet);
      }
    }
    return result;
  }

  bool FfmpegMultiStreamIterator::frontIsReady() const
  {
    if (m_packetQueue.empty())
      return false;
    if (m_isAtEnd || m_packetQueue.size() >= m_minQueueSize)
      return true;
    // Each decoder gives its stream's frames in order, so the earliest queued frame comes next once every other
    // stream that delivers frames has reached its time. (The queue's depth bounds the wait for a sparse stream.)
    const PacketInfo &front = m_packetQueue.top();
    for (std::size_t i = 0; i < m_streamIndices.size(); ++i)
    {
      if (i == front.streamIndex || !deliversFrames(i))
        continue;
      if (i >= m_streamReached.size() || m_streamReached[i] < front.pts)
        return false;
    }
    return true;
  }

  bool FfmpegMultiStreamIterator::deliversFrames(std::size_t localIndex) const
  {
    if (localIndex < m_codecContexts.size() && m_codecContexts[localIndex] != nullptr)
      return true;
#ifdef WITH_GPMF
    if (localIndex < m_streams.size() && m_streams[localIndex] && m_streams[localIndex]->codecpar->codec_type == AVMEDIA_TYPE_DATA)
      return m_streams[localIndex]->codecpar->codec_tag == MKTAG('g', 'p', 'm', 'd');
#endif
    return false;
  }

  bool FfmpegMultiStreamIterator::queueFrame(const PacketInfo &info)
  {
    if (m_recovery && m_recovery->localIndex == info.streamIndex)
    {
      // The first frame decoded again: if it is after the one it must start from, the frames between were lost with
      // the old decoder and the new one started too late (in a file's index keyframes go by decoding time, and an
      // open GOP's leading frames can't be decoded from its own keyframe). Go further back, as seek() does.
      Recovery &recovery = *m_recovery;
      const AVStream *stream = m_streams[recovery.localIndex];
      const int64_t start = stream->start_time != AV_NOPTS_VALUE ? stream->start_time : 0;
      if (info.pts > recovery.from && recovery.seekPoint > start)
      {
        recovery.seekPoint = std::max(start, recovery.seekPoint - recovery.back);
        recovery.back *= 4;
        // Other streams' frames queued since the last seek will be decoded again too: don't queue them twice.
        if (m_dropUpTo.size() < m_streamReached.size())
          m_dropUpTo.resize(m_streamReached.size(), std::numeric_limits<int64_t>::min());
        for (std::size_t i = 0; i < m_streamReached.size(); i++)
          if (i != recovery.localIndex)
            m_dropUpTo[i] = std::max(m_dropUpTo[i], m_streamReached[i]);
        if (seekForRecovery(recovery.localIndex, recovery.seekPoint))
          return false;
      }
      m_recovery.reset();
    }
    if (info.streamIndex < m_dropUpTo.size() && info.pts <= m_dropUpTo[info.streamIndex])
      return true;// queued before the decoder was replaced
    if (m_streamReached.size() <= info.streamIndex)
      m_streamReached.resize(info.streamIndex + 1, std::numeric_limits<int64_t>::min());
    m_streamReached[info.streamIndex] = std::max(m_streamReached[info.streamIndex], info.pts);
    m_packetQueue.push(info);
    return true;
  }

  void FfmpegMultiStreamIterator::clearPacketQueue()
  {
    std::priority_queue<PacketInfo, std::vector<PacketInfo>, PacketInfoComparator> empty;
    m_packetQueue.swap(empty);
    m_streamReached.clear();
    m_streamDelivered.clear();
    m_dropUpTo.clear();
    m_recovery.reset();
    clearKept();// the kept frames were before a current frame that is going
  }

  bool FfmpegMultiStreamIterator::recoverDecoder(std::size_t localIndex, const AVPacket &packet)
  {
    const bool simulated = std::exchange(m_simulatedFailure, false);
    auto &container = ffmpegContainer();
    AVCodecContext *failed = m_codecContexts[localIndex];
    AVCodecContext *replacement = container.softwareDecoderFor(m_streamIndices[localIndex], failed, simulated);
    if (replacement == nullptr || replacement == failed)
      return false;
    m_codecContexts[localIndex] = replacement;
    if (container.isLiveDevice() || !canSeek())
    {
      // Goes on from the next keyframe; frames without timestamps after the gap take their packets' times.
      if (localIndex < m_resyncTime.size())
        m_resyncTime[localIndex] = true;
      return true;
    }

    // Decode this stream again from a keyframe at or before the last frame delivered from it, or if none has been
    // since the queue was cleared, its earliest frame queued or sent to the decoder (or failing that the failed
    // packet). Its frames
    // queued but not delivered are dropped and decoded again: frames come out of one decoder in order, which the
    // queue relies on, and a B-frame due before a queued frame may not have been decoded yet. Other streams'
    // frames already queued aren't queued again.
    AVStream *stream = m_streams[localIndex];
    const auto none = std::numeric_limits<int64_t>::min();
    const int64_t delivered = localIndex < m_streamDelivered.size() ? m_streamDelivered[localIndex] : none;
    // The earliest frame the failed decoder could still have given: queued, or held as a packet it was sent.
    int64_t earliestQueued = localIndex < m_sentFrom.size() ? m_sentFrom[localIndex] : std::numeric_limits<int64_t>::max();
    std::priority_queue<PacketInfo, std::vector<PacketInfo>, PacketInfoComparator> kept;
    for (auto queue = m_packetQueue; !queue.empty(); queue.pop())
    {
      if (queue.top().streamIndex != localIndex)
        kept.push(queue.top());
      else
        earliestQueued = std::min(earliestQueued, queue.top().pts);
    }
    // The first frame decoded again must be at or before 'from' (us); frames up to 'dropUpTo' aren't queued again.
    int64_t from = none;
    int64_t dropUpTo = none;
    if (delivered != none)
      from = dropUpTo = delivered;
    else if (earliestQueued != std::numeric_limits<int64_t>::max())
      from = earliestQueued;
    int64_t target = AV_NOPTS_VALUE;
    if (from != none)
      target = av_rescale_q(from, AVRational {1, AV_TIME_BASE}, stream->time_base);
    else if (packet.pts != AV_NOPTS_VALUE)
      target = packet.pts;
    else if (packet.dts != AV_NOPTS_VALUE)
      target = packet.dts;
    if (target == AV_NOPTS_VALUE || !seekForRecovery(localIndex, target))
      return true;
    m_packetQueue.swap(kept);
    m_dropUpTo = m_streamReached;
    if (m_dropUpTo.size() <= localIndex)
      m_dropUpTo.resize(localIndex + 1, none);
    m_dropUpTo[localIndex] = dropUpTo;
    if (localIndex < m_streamReached.size())
      m_streamReached[localIndex] = dropUpTo;
    m_recovery.reset();
    if (from != none)
    {
      const int64_t second = av_rescale_q(AV_TIME_BASE, AVRational {1, AV_TIME_BASE}, stream->time_base);
      m_recovery = Recovery {localIndex, from, target, std::max<int64_t>(second / 10, 1)};
    }
    return true;
  }

  bool FfmpegMultiStreamIterator::seekForRecovery(std::size_t localIndex, int64_t target)
  {
    auto &container = ffmpegContainer();
    const int result = avformat_seek_file(container.m_formatContext, static_cast<int>(m_streamIndices[localIndex]), INT64_MIN, target, target, 0);
    if (result < 0)
    {
      SPDLOG_WARN("Couldn't go back to decode stream {} again after its decoder failed: {}; frames up to its next keyframe are lost",
                  m_streamIndices[localIndex], toString(FfmpegMediaContainer::convertFfmpegError(result)));
      return false;
    }
    flushAllCodecs();
    // Frames without a timestamp follow on from where decoding starts again.
    if (localIndex < m_nextFrameTime.size())
    {
      m_nextFrameTime[localIndex] = target;
      m_packetTime[localIndex] = target;
    }
    return true;
  }

  VideoResult<void> FfmpegMultiStreamIterator::fillPacketQueue(bool topUp)
  {
    // Clear any existing items in the queue if we just did a seek operation
    if (m_wasSeekOperation)
    {
      // Empty the queue after a seek operation
      clearPacketQueue();

      // Reset the seek flag after handling it
      m_wasSeekOperation = false;
    }

    // If we're at the end of all streams, don't try to read more
    // (buffered GPMF frames were already drained when we hit EOF)
    if (m_isAtEnd)
    {
      return VideoResult<void>(VideoErrorCode::EndOfStream);
    }

    // Read until the earliest frame can be delivered or, topping up, one packet.
    for (bool first = true; topUp ? (first && m_packetQueue.size() < m_minQueueSize) : !frontIsReady(); first = false)
    {
      // Clear any previous packet data
      av_packet_unref(m_packet.get());

      // Read a packet (a capture device is waited for, up to its read timeout)
      int result = readPacket(m_packet.get());
      if (result == StalledDevice)
        return VideoResult<void>(VideoErrorCode::ResourceUnavailable);

      if (result < 0)
      {
        // Check if we've reached the end of the stream
        if (result == AVERROR_EOF)
        {
          // Drain delayed decoder output (e.g. H.264 B-frames) before declaring end-of-stream.
          bool wentBack = false;// a replaced decoder's frames showed it must decode again from further back
          for (std::size_t localIndex = 0; localIndex < m_codecContexts.size() && !wentBack; ++localIndex)
          {
            auto *codecContext = m_codecContexts[localIndex];
            if (!codecContext || localIndex >= m_frames.size())
              continue;

            auto drainFrames = [&]()
            {
              for (;;)
              {
                const int receiveResult = avcodec_receive_frame(codecContext, m_frames[localIndex].get());
                if (receiveResult == AVERROR(EAGAIN) || receiveResult == AVERROR_EOF)
                  return;
                if (receiveResult < 0)
                {
                  SPDLOG_WARN("Error draining decoder at end-of-stream: {}",
                              toString(FfmpegMediaContainer::convertFfmpegError(receiveResult)));
                  return;
                }

                const StreamItemId id = generateUniqueFrameId(m_frames[localIndex].get(), localIndex);
                auto decodedFrame = decodedFrameFor(m_frames[localIndex].get(), localIndex, id);
                if (decodedFrame)
                {
                  if (!queueFrame(PacketInfo {decodedFrame, localIndex, decodedFrame->timestamp().count(), m_queueSequence++}))
                  {
                    wentBack = true;
                    return;
                  }
                }
                else
                {
                  SPDLOG_WARN("Failed to convert a delayed decoder frame at end-of-stream");
                }
                av_frame_unref(m_frames[localIndex].get());
              }
            };

            int sendResult = avcodec_send_packet(codecContext, nullptr);
            if (sendResult == AVERROR(EAGAIN))
            {
              drainFrames();
              if (wentBack)
                break;
              sendResult = avcodec_send_packet(codecContext, nullptr);
            }
            if (sendResult < 0 && sendResult != AVERROR_EOF)
            {
              SPDLOG_WARN("Error flushing decoder at end-of-stream: {}",
                          toString(FfmpegMediaContainer::convertFfmpegError(sendResult)));
              continue;
            }
            drainFrames();
          }
          if (wentBack)
            continue;

          m_isAtEnd = true;

          // Return success if normal or delayed frames remain in the queue.
          return m_packetQueue.empty() ? VideoResult<void>(VideoErrorCode::EndOfStream) : VideoResult<void>();
        }
        else
        {
          // Only return an error if the queue is empty, otherwise we can still use what we have
          return m_packetQueue.empty()
                   ? VideoResult<void>(FfmpegMediaContainer::convertFfmpegError(result))
                   : VideoResult<void>();
        }
      }

      // Check if this packet belongs to one of our streams
      auto streamIndex = static_cast<size_t>(m_packet->stream_index);
      auto it = std::find(m_streamIndices.begin(), m_streamIndices.end(), streamIndex);

      if (it != m_streamIndices.end())
      {
        // This packet is for a stream we're interested in
        auto localIndex = static_cast<std::size_t>(std::distance(m_streamIndices.begin(), it));

        // Try to decode the packet
        auto frameResult = decodePacket(m_packet.get(), localIndex);

        if (frameResult.isSuccess())
        {
          auto* stream = m_streams[localIndex];

          // Add all frames to the queue (GPMF packets may produce multiple frames)
          for (const auto& frame : frameResult.value())
          {
            // Get the frame's presentation timestamp
            int64_t pts = 0;

            // Priority: frame PTS > packet PTS > packet DTS
            // Frame PTS is set correctly by the decoder and handles B-frames, multi-frame packets, etc.
            if (frame)
            {
              // Use frame timestamp (decoder sets this correctly for each frame)
              // Note: timestamp can legitimately be 0 for the first frame
              pts = frame->timestamp().count();
            }
            else if (m_packet->pts != AV_NOPTS_VALUE)
            {
              // Fallback to packet PTS if frame has no timestamp
              pts = av_rescale_q(m_packet->pts, stream->time_base, AVRational{1, AV_TIME_BASE});
            }
            else if (m_packet->dts != AV_NOPTS_VALUE)
            {
              // Last resort: use DTS (can be incorrect for B-frames, but better than nothing)
              pts = av_rescale_q(m_packet->dts, stream->time_base, AVRational{1, AV_TIME_BASE});
            }
            else
            {
              // Generate synthetic timestamp if nothing available
              SPDLOG_WARN("No timestamp available for frame in stream {}, using synthetic", localIndex);
              pts = m_nextFrameIds[localIndex]++;
            }

            // Add the frame to the queue
            PacketInfo packetInfo{
              frame, // The decoded frame
              localIndex, // Local stream index
              pts, // Presentation timestamp
              m_queueSequence++ // Arrival order, which breaks ties between equal timestamps
            };
            if (!queueFrame(packetInfo))
              break;// decoding went further back

          }
        }
        else if (frameResult.error() == VideoErrorCode::NeedMoreData)
        {
          // If we need more data, continue reading packets
          continue;
        }
        else if (recoverDecoder(localIndex, *m_packet))
        {
          continue;
        }
        else
        {
          // Log the error but continue with other packets
          SPDLOG_WARN("Error decoding packet: {}", toString(frameResult.error()));
        }
      }

      // Free the packet resources
      av_packet_unref(m_packet.get());
    }

    return VideoResult<void>();
  }

  FfmpegMultiStreamIterator::KeyframeInfo FfmpegMultiStreamIterator::findNearestKeyframe(
    MediaTime timestamp,
    SeekFlags flags)
  {
    // Initialise with invalid values
    KeyframeInfo nearestKeyframe{-1, -1, false, 0};

    // Build keyframe index if it hasn't been built yet
    if (!m_keyframeIndexBuilt)
    {
      auto result = buildKeyframeIndex();
      if (!result.isSuccess())
      {
        SPDLOG_WARN("Failed to build keyframe index: {}", toString(result.error()));
        return nearestKeyframe;
      }
    }

    // If the keyframe index is empty, return an invalid keyframe
    if (m_keyframeIndex.empty())
    {
      SPDLOG_DEBUG("Keyframe index is empty");
      return nearestKeyframe;
    }

    // Convert MediaTime to microseconds
    int64_t target_us = timestamp.count();

    // Find the appropriate keyframe based on seek flags
    if (flags == SeekFlags::Previous)
    {
      // Find the nearest keyframe before the target timestamp
      KeyframeInfo bestMatch{-1, -1, false, 0};

      // Check each stream's keyframes
      for (size_t streamIdx = 0; streamIdx < m_keyframeIndex.size(); ++streamIdx)
      {
        const auto&streamKeyframes = m_keyframeIndex[streamIdx];

        // Find the last keyframe with pts <= target_us
        for (const auto&keyframe : streamKeyframes)
        {
          if (keyframe.pts <= target_us && keyframe.pts > bestMatch.pts)
          {
            bestMatch = keyframe;
          }
        }
      }

      return bestMatch;
    }
    else if (flags == SeekFlags::Next)
    {
      // Find the nearest keyframe after the target timestamp
      KeyframeInfo bestMatch{INT64_MAX, -1, false, 0};

      // Check each stream's keyframes
      for (size_t streamIdx = 0; streamIdx < m_keyframeIndex.size(); ++streamIdx)
      {
        const auto&streamKeyframes = m_keyframeIndex[streamIdx];

        // Find the first keyframe with pts >= target_us
        for (const auto&keyframe : streamKeyframes)
        {
          if (keyframe.pts >= target_us && keyframe.pts < bestMatch.pts)
          {
            bestMatch = keyframe;
          }
        }
      }

      // If no keyframe found after the target, return invalid
      if (bestMatch.pts == INT64_MAX)
      {
        return nearestKeyframe;
      }

      return bestMatch;
    }
    else
    {
      // For precise or keyframe seeking, find the closest keyframe
      KeyframeInfo bestMatch{-1, -1, false, 0};
      int64_t minDistance = INT64_MAX;

      // Check each stream's keyframes
      for (size_t streamIdx = 0; streamIdx < m_keyframeIndex.size(); ++streamIdx)
      {
        const auto&streamKeyframes = m_keyframeIndex[streamIdx];

        for (const auto&keyframe : streamKeyframes)
        {
          int64_t distance = std::abs(keyframe.pts - target_us);

          // For precise seeking, prefer keyframes before the target time
          if (flags == SeekFlags::Precise && keyframe.pts > target_us)
          {
            // Add a penalty for keyframes after the target for precise seeking
            distance += AV_TIME_BASE / 4; // Add 250ms penalty
          }

          if (distance < minDistance)
          {
            minDistance = distance;
            bestMatch = keyframe;
          }
        }
      }

      return bestMatch;
    }
  }

  VideoResult<void> FfmpegMultiStreamIterator::buildKeyframeIndex()
  {
    // If index is already built, no need to rebuild
    if (m_keyframeIndexBuilt)
    {
      return VideoResult<void>();
    }

    SPDLOG_DEBUG("Building keyframe index");

    auto&container = ffmpegContainer();

    // Clear any existing index
    m_keyframeIndex.clear();
    m_keyframeIndex.resize(m_streamIndices.size());

    // Seek to the beginning
    int result = av_seek_frame(container.m_formatContext, -1, 0, AVSEEK_FLAG_BACKWARD);
    if (result < 0)
    {
      SPDLOG_WARN("Error seeking to beginning for keyframe indexing: {}",
                  toString(FfmpegMediaContainer::convertFfmpegError(result))
      );
      return VideoResult<void>(FfmpegMediaContainer::convertFfmpegError(result));
    }

    // Allocate a packet for reading
    AVPacket* packet = av_packet_alloc();
    if (!packet)
    {
      SPDLOG_ERROR("Failed to allocate packet for keyframe indexing");
      return VideoResult<void>(VideoErrorCode::MemoryError);
    }

    // Set for cleanup
    std::unique_ptr<AVPacket, void(*)(AVPacket*)> packetGuard(
      packet,
      [](AVPacket* p) { av_packet_free(&p); }
    );

    // Track the number of keyframes found
    size_t keyframesFound = 0;

    // Read all packets to build keyframe index
    while (av_read_frame(container.m_formatContext, packet) >= 0)
    {
      // Check if this packet is from one of our streams
      auto streamIndex = static_cast<size_t>(packet->stream_index);
      auto it = std::find(m_streamIndices.begin(), m_streamIndices.end(), streamIndex);

      if (it != m_streamIndices.end())
      {
        auto localIndex = static_cast<std::size_t>(std::distance(m_streamIndices.begin(), it));

        // Check if this is a keyframe
        if (packet->flags & AV_PKT_FLAG_KEY)
        {
          // Convert timestamp to microseconds
          int64_t pts_us;
          if (packet->pts != AV_NOPTS_VALUE)
          {
            auto* stream = m_streams[localIndex];
            pts_us = av_rescale_q(packet->pts, stream->time_base, AVRational{1, AV_TIME_BASE});
          }
          else if (packet->dts != AV_NOPTS_VALUE)
          {
            auto* stream = m_streams[localIndex];
            pts_us = av_rescale_q(packet->dts, stream->time_base, AVRational{1, AV_TIME_BASE});
          }
          else
          {
            // Skip packets without timestamp information
            av_packet_unref(packet);
            continue;
          }

          // Store keyframe information
          KeyframeInfo keyframe;
          keyframe.pts = pts_us;
          keyframe.pos = packet->pos;
          keyframe.isKeyframe = true;
          keyframe.streamIndex = localIndex;

          m_keyframeIndex[localIndex].push_back(keyframe);
          keyframesFound++;

          // Limit the number of keyframes to avoid excessive memory usage
          if (keyframesFound > MAX_KEYFRAME_INDEX)
          {
            SPDLOG_WARN("Keyframe index reached limit ({}), stopping early",MAX_KEYFRAME_INDEX);
            break;
          }
        }
      }

      av_packet_unref(packet);
    }

    // Sort keyframes by presentation timestamp for each stream
    for (auto&streamKeyframes : m_keyframeIndex)
    {
      std::sort(streamKeyframes.begin(), streamKeyframes.end());
    }

    // buildKeyframeIndex() is only called from within seek() (via findNearestKeyframe),
    // so we don't need to restore to the original position - seek() will immediately
    // seek to the target position. Just flush codecs and clear the stale packet queue
    // to leave the demuxer in a clean state for the upcoming seek.
    flushAllCodecs();

    // Clear the packet queue - it contains stale frames from before index building
    {
      clearPacketQueue();
    }

    SPDLOG_DEBUG("Keyframe index built with {} keyframes across {} streams",
                 keyframesFound,
                 m_keyframeIndex.size()
    );

    // Mark as built
    m_keyframeIndexBuilt = true;

    return VideoResult<void>();
  }

  namespace
  {
    [[maybe_unused]] bool reg1 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::RGBPlanarImage<uint8_t>>),"Ravl2::Video::FrameData<Ravl2::RGBPlanarImage<uint8_t>>");
    [[maybe_unused]] bool reg2 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::RGBAPlanarImage<uint8_t>>), "Ravl2::Video::FrameData<Ravl2::RGBAPlanarImage<uint8_t>>");
    [[maybe_unused]] bool reg3 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::YUV420Image<uint8_t>>), "Ravl2::Video::FrameData<Ravl2::YUV420Image<uint8_t>>");
    [[maybe_unused]] bool reg4 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::YUV420Image<uint16_t>>), "Ravl2::Video::FrameData<Ravl2::YUV420Image<uint16_t>>");
    [[maybe_unused]] bool reg5 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::YUV422Image<uint8_t>>), "Ravl2::Video::FrameData<Ravl2::YUV422Image<uint8_t>>");
    [[maybe_unused]] bool reg6 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::YUV444Image<uint8_t>>), "Ravl2::Video::FrameData<Ravl2::YUV444Image<uint8_t>>");
    [[maybe_unused]] bool reg7 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::Array<PixelYUYV8,2>>), "Ravl2::Video::FrameData<Ravl2::Array<Ravl2::PixelYUYV8,2>>");
    [[maybe_unused]] bool reg8 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::Array<PixelUYVY8,2>>), "Ravl2::Video::FrameData<Ravl2::Array<Ravl2::PixelUYVY8,2>>");
    [[maybe_unused]] bool reg9 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::Array<PixelI8,2>>), "Ravl2::Video::FrameData<Ravl2::Array<Ravl2::PixelI8,2>>");
    [[maybe_unused]] bool reg10 = registerTypeName(typeid(Ravl2::Video::FrameData<Ravl2::Array<uint16_t,2>>), "Ravl2::Video::FrameData<Ravl2::Array<uint16_t,2>>");
  }
} // namespace Ravl2::Video
