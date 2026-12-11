//
// Owning smart pointers for FFmpeg objects, so they're released on every path.
//

#pragma once

#include <memory>

extern "C" {
#include <libavutil/opt.h>
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace Ravl2::Video
{
  struct AVFrameDeleter {
    void operator()(AVFrame *frame) const noexcept { av_frame_free(&frame); }
  };
  struct AVPacketDeleter {
    void operator()(AVPacket *packet) const noexcept { av_packet_free(&packet); }
  };
  struct AVCodecContextDeleter {
    void operator()(AVCodecContext *context) const noexcept { avcodec_free_context(&context); }
  };
  struct SwsContextDeleter {
    void operator()(SwsContext *context) const noexcept { sws_freeContext(context); }
  };
  struct SwrContextDeleter {
    void operator()(SwrContext *context) const noexcept { swr_free(&context); }
  };
  struct AVAudioFifoDeleter {
    void operator()(AVAudioFifo *fifo) const noexcept { av_audio_fifo_free(fifo); }
  };

  using AVFramePtr = std::unique_ptr<AVFrame, AVFrameDeleter>;
  using AVPacketPtr = std::unique_ptr<AVPacket, AVPacketDeleter>;
  using AVCodecContextPtr = std::unique_ptr<AVCodecContext, AVCodecContextDeleter>;
  using SwsContextPtr = std::unique_ptr<SwsContext, SwsContextDeleter>;
  using SwrContextPtr = std::unique_ptr<SwrContext, SwrContextDeleter>;
  using AVAudioFifoPtr = std::unique_ptr<AVAudioFifo, AVAudioFifoDeleter>;

  //! Make a same-size pixel format converter with explicit colour ranges (full = 0-255, limited = 16-235),
  //! YUV matrices (sws_getCoefficients tables) and, optionally, chroma positions. The ranges are set before sws_init_context: for a same-format
  //! conversion swscale picks a plain copy that ignores ranges set afterwards with sws_setColorspaceDetails.
  //! @return null if FFmpeg has no such conversion.
  //! Where a YUV image's chroma samples are, as swscale takes it: (horizontal, vertical) in 1/256 of a luma pixel
  //! from the first luma sample. -513 leaves it to swscale.
  struct SwsChromaPosition {
    int horizontal = -513;
    int vertical = -513;
    bool operator==(const SwsChromaPosition &) const = default;
  };

  //! The chroma position of an FFmpeg chroma location. Unspecified is the range's convention: video's (limited)
  //! left co-sited, JPEG's (full) centred. (swscale takes unspecified as centred, which put limited video's colour
  //! half a pixel to the left when converted to RGB.)
  inline SwsChromaPosition chromaPosition(AVChromaLocation location, bool limitedRange)
  {
    switch(location) {
      case AVCHROMA_LOC_LEFT: return {0, 128};
      case AVCHROMA_LOC_CENTER: return {128, 128};
      case AVCHROMA_LOC_TOPLEFT: return {0, 0};
      case AVCHROMA_LOC_TOP: return {128, 0};
      case AVCHROMA_LOC_BOTTOMLEFT: return {0, 256};
      case AVCHROMA_LOC_BOTTOM: return {128, 256};
      default: return limitedRange ? SwsChromaPosition {0, 128} : SwsChromaPosition {128, 128};
    }
  }

  inline SwsContextPtr makeSwsConverter(int width, int height, AVPixelFormat source, AVPixelFormat target,
                                        bool sourceFullRange, bool targetFullRange,
                                        const int *sourceCoefficients, const int *targetCoefficients,
                                        SwsChromaPosition sourceChroma = {}, SwsChromaPosition targetChroma = {})
  {
    // The yuvj* formats are just full-range yuv*; swscale warns ("deprecated pixel format used") when given
    // them, and the range is set explicitly here anyway.
    auto plainFormat = [](AVPixelFormat format) {
      switch(format) {
        case AV_PIX_FMT_YUVJ420P: return AV_PIX_FMT_YUV420P;
        case AV_PIX_FMT_YUVJ422P: return AV_PIX_FMT_YUV422P;
        case AV_PIX_FMT_YUVJ444P: return AV_PIX_FMT_YUV444P;
        case AV_PIX_FMT_YUVJ440P: return AV_PIX_FMT_YUV440P;
        case AV_PIX_FMT_YUVJ411P: return AV_PIX_FMT_YUV411P;
        default: return format;
      }
    };
    source = plainFormat(source);
    target = plainFormat(target);
    SwsContextPtr context(sws_alloc_context());
    SwsContext *ctx = context.get();
    if(ctx == nullptr
       || av_opt_set_int(ctx, "srcw", width, 0) < 0 || av_opt_set_int(ctx, "srch", height, 0) < 0
       || av_opt_set_int(ctx, "src_format", source, 0) < 0
       || av_opt_set_int(ctx, "dstw", width, 0) < 0 || av_opt_set_int(ctx, "dsth", height, 0) < 0
       || av_opt_set_int(ctx, "dst_format", target, 0) < 0
       || av_opt_set_int(ctx, "sws_flags", SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, 0) < 0
       || av_opt_set_int(ctx, "src_range", sourceFullRange ? 1 : 0, 0) < 0
       || av_opt_set_int(ctx, "dst_range", targetFullRange ? 1 : 0, 0) < 0)
      return nullptr;
    auto setPosition = [ctx](const char *h, const char *v, SwsChromaPosition position) {
      if(position.horizontal != -513)
        (void)av_opt_set_int(ctx, h, position.horizontal, 0);
      if(position.vertical != -513)
        (void)av_opt_set_int(ctx, v, position.vertical, 0);
    };
    setPosition("src_h_chr_pos", "src_v_chr_pos", sourceChroma);
    setPosition("dst_h_chr_pos", "dst_v_chr_pos", targetChroma);
    if(sws_init_context(ctx, nullptr, nullptr) < 0)
      return nullptr;
    // Matrices only; this fails harmlessly (keeping the ranges above) for conversions without YUV<->RGB.
    (void)sws_setColorspaceDetails(ctx, sourceCoefficients, sourceFullRange ? 1 : 0, targetCoefficients,
                                   targetFullRange ? 1 : 0, 0, 1 << 16, 1 << 16);
    return context;
  }
}// namespace Ravl2::Video
