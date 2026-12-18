//
// Compressed media output using FFmpeg.
//

#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/FfmpegResource.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wimplicit-int-conversion"
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#pragma GCC diagnostic pop

#pragma GCC diagnostic ignored "-Wold-style-cast"

namespace Ravl2::Video
{
  namespace
  {
    //! True for YUV formats (luma plus chroma), as opposed to RGB, palette and grey.
    bool outputIsYuv(AVPixelFormat format)
    {
      const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
      return desc != nullptr && (desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) == 0 && desc->nb_components >= 3;
    }

    //! True for YUV output stored in the limited (16-235) range: every YUV format except the full-range yuvj* ones
    //! (MJPEG/JPEG).
    bool outputIsLimitedRange(AVPixelFormat format)
    {
      switch(format) {
        case AV_PIX_FMT_YUVJ420P:
        case AV_PIX_FMT_YUVJ422P:
        case AV_PIX_FMT_YUVJ444P:
        case AV_PIX_FMT_YUVJ440P:
        case AV_PIX_FMT_YUVJ411P: return false;
        default: return outputIsYuv(format);
      }
    }

    //! Make the writer's converter from 'source' to the encoder's format, reusing it while nothing changes.
    //! The source is full range unless 'sourceFullRange' is false (a limited range YCbCr family), in
    //! 'sourceBt709' if YCbCr; YUV output is limited range (full for yuvj*) in the stream's matrix. (The range
    //! used to be left to swscale, so RAVL2 YUV was written as if already limited range.)
    //! True for YUV formats whose chroma is subsampled.
    bool hasSubsampledChroma(AVPixelFormat format)
    {
      const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(format);
      return outputIsYuv(format) && (desc->log2_chroma_w > 0 || desc->log2_chroma_h > 0);
    }

    //! The output's chroma position: its range's convention (limited: left co-sited, as video is; full: centred,
    //! as JPEG is), which the stream is tagged with.
    SwsChromaPosition outputChromaPosition(AVPixelFormat output)
    {
      return hasSubsampledChroma(output) ? chromaPosition(AVCHROMA_LOC_UNSPECIFIED, outputIsLimitedRange(output)) : SwsChromaPosition {};
    }

    template <typename ImplT>
    SwsContext *videoConverter(ImplT &impl, int width, int height, AVPixelFormat source, bool sourceFullRange = true,
                               bool sourceBt709 = false)
    {
      const AVPixelFormat output = impl.videoCodec->pix_fmt;
      const int sourceKey = int(sourceFullRange) | (int(sourceBt709) << 1);
      if(!impl.videoScaler || impl.videoScalerSource != source || impl.videoScalerSourceKey != sourceKey) {
        const int *sourceCoefficients = sws_getCoefficients(sourceBt709 ? SWS_CS_ITU709 : SWS_CS_DEFAULT);
        const int *outputCoefficients = sws_getCoefficients(impl.outputBt709 ? SWS_CS_ITU709 : SWS_CS_DEFAULT);
        // A subsampled YUV source is a RAVL2 YCbCr family, whose range says where its chroma is.
        const SwsChromaPosition sourceChroma = hasSubsampledChroma(source) ? chromaPosition(AVCHROMA_LOC_UNSPECIFIED, !sourceFullRange) : SwsChromaPosition {};
        impl.videoScaler = makeSwsConverter(width, height, source, output, sourceFullRange, !outputIsLimitedRange(output),
                                            sourceCoefficients, outputCoefficients, sourceChroma, outputChromaPosition(output));
        impl.videoScalerSource = impl.videoScaler ? source : AV_PIX_FMT_NONE;
        impl.videoScalerSourceKey = sourceKey;
      }
      return impl.videoScaler.get();
    }

    constexpr AVRational kVideoTimeBase {1, 90000};
    constexpr AVRational kMicrosecondTimeBase {1, 1000000};

    std::string ffmpegError(int error)
    {
      std::array<char, AV_ERROR_MAX_STRING_SIZE> buffer {};
      av_strerror(error, buffer.data(), buffer.size());
      return buffer.data();
    }

    // avcodec_get_supported_config() replaced AVCodec::pix_fmts / sample_fmts in FFmpeg 7.1
    // (libavcodec 61.13.100); the old fields are deprecated there. Use the new API when available.
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
#define RAVL2_HAVE_AVCODEC_GET_SUPPORTED_CONFIG 1
#endif

    //! Formats the encoder accepts; empty means unknown (the encoder accepts anything).
    std::span<const AVPixelFormat> supportedPixelFormats(const AVCodec *codec, const AVCodecContext *context)
    {
#ifdef RAVL2_HAVE_AVCODEC_GET_SUPPORTED_CONFIG
      const void *supported = nullptr;
      int count = 0;
      if(avcodec_get_supported_config(context, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &supported, &count) < 0 || !supported || count <= 0)
        return {};
      return {static_cast<const AVPixelFormat *>(supported), static_cast<std::size_t>(count)};
#else
      (void)context;
      const AVPixelFormat *formats = codec->pix_fmts;
      if(!formats)
        return {};
      std::size_t count = 0;
      while(formats[count] != AV_PIX_FMT_NONE)
        ++count;
      return {formats, count};
#endif
    }

    //! Sample formats the encoder accepts; empty means unknown (the encoder accepts anything).
    std::span<const AVSampleFormat> supportedSampleFormats(const AVCodec *codec, const AVCodecContext *context)
    {
#ifdef RAVL2_HAVE_AVCODEC_GET_SUPPORTED_CONFIG
      const void *supported = nullptr;
      int count = 0;
      if(avcodec_get_supported_config(context, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0, &supported, &count) < 0 || !supported || count <= 0)
        return {};
      return {static_cast<const AVSampleFormat *>(supported), static_cast<std::size_t>(count)};
#else
      (void)context;
      const AVSampleFormat *formats = codec->sample_fmts;
      if(!formats)
        return {};
      std::size_t count = 0;
      while(formats[count] != AV_SAMPLE_FMT_NONE)
        ++count;
      return {formats, count};
#endif
    }

    bool isPixelFormatSupported(const AVCodec *codec, const AVCodecContext *context, AVPixelFormat pixelFormat)
    {
      const auto formats = supportedPixelFormats(codec, context);
      return formats.empty() || std::ranges::find(formats, pixelFormat) != formats.end();
    }

    AVPixelFormat firstSupportedPixelFormat(const AVCodec *codec, const AVCodecContext *context)
    {
      const auto formats = supportedPixelFormats(codec, context);
      return formats.empty() ? AV_PIX_FMT_YUV420P : formats.front();
    }

    AVSampleFormat firstSupportedSampleFormat(const AVCodec *codec, const AVCodecContext *context)
    {
      const auto formats = supportedSampleFormats(codec, context);
      return formats.empty() ? AV_SAMPLE_FMT_FLTP : formats.front();
    }

    AVCodecID defaultVideoCodec(const AVOutputFormat *format, const char *path)
    {
      AVCodecID codecId = av_guess_codec(format, nullptr, path, nullptr, AVMEDIA_TYPE_VIDEO);
      if(codecId != AV_CODEC_ID_NONE)
        return codecId;
      if(format->video_codec != AV_CODEC_ID_NONE)
        return format->video_codec;
      return AV_CODEC_ID_H264;
    }

    //! Encoders whose time base must be the frame period (MPEG-1, -2 and -4 part 2 refuse a fine one such as 1/90000).
    bool needsFrameRateTimeBase(AVCodecID id)
    {
      return id == AV_CODEC_ID_MPEG4 || id == AV_CODEC_ID_MPEG2VIDEO || id == AV_CODEC_ID_MPEG1VIDEO;
    }

    const AVCodec *findVideoEncoder(const AVOutputFormat *format, const char *path,
                                    const nlohmann::json &options, std::string &codecName, bool &hardware)
    {
      const std::string explicitCodec = options.value("codec", std::string {});
      if(!explicitCodec.empty()) {
        const AVCodec *codec = avcodec_find_encoder_by_name(explicitCodec.c_str());
        if(codec) {
          codecName = codec->name;
          return codec;
        }
        SPDLOG_ERROR("FFmpeg video encoder '{}' was not found", explicitCodec);
        return nullptr;
      }

      const AVCodecID codecId = defaultVideoCodec(format, path);
      const std::string acceleration = options.value("hwAccel", std::string("none"));
      if(acceleration == "auto") {
        std::string family;
        switch(codecId) {
          case AV_CODEC_ID_H264: family = "h264"; break;
          case AV_CODEC_ID_HEVC: family = "hevc"; break;
          case AV_CODEC_ID_AV1: family = "av1"; break;
          default: break;
        }
        if(!family.empty()) {
          for(std::string_view suffix : {"_videotoolbox", "_nvenc", "_qsv", "_amf"}) {
            const std::string candidate = family + std::string(suffix);
            if(const AVCodec *codec = avcodec_find_encoder_by_name(candidate.c_str())) {
              codecName = codec->name;
              hardware = true;
              return codec;
            }
          }
        }
      } else if(acceleration != "none") {
        SPDLOG_WARN("Unknown FFmpeg hardware acceleration mode '{}'; using software encoding", acceleration);
      }

      const AVCodec *codec = nullptr;
      if(codecId == AV_CODEC_ID_H264)
        codec = avcodec_find_encoder_by_name("libx264");
      if(!codec)
        codec = avcodec_find_encoder(codecId);
      if(!codec && format->video_codec != AV_CODEC_ID_NONE)
        codec = avcodec_find_encoder(format->video_codec);
      if(!codec && codecId != AV_CODEC_ID_H264)
        codec = avcodec_find_encoder(AV_CODEC_ID_H264);
      if(!codec)
        codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
      if(codec)
        codecName = codec->name;
      return codec;
    }

    bool isAudioEnabled(const nlohmann::json &options)
    {
      if(!options.is_object() || !options.contains("audio"))
        return false;
      const auto &audio = options.at("audio");
      return audio.is_object() || (audio.is_boolean() && audio.get<bool>());
    }

    template <typename ArrayT>
    std::vector<uint8_t> packedPixels(const ArrayT &image, int &width, int &height)
    {
      const auto range = image.range();
      const auto dimensions = range.size();
      height = dimensions[0];
      width = dimensions[1];
      // Padded: sws_scale's SIMD paths read past the last pixel.
      std::vector<uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3 + AV_INPUT_BUFFER_PADDING_SIZE);
      std::size_t offset = 0;
      for(int y = range.min(0); y <= range.max(0); ++y) {
        for(int x = range.min(1); x <= range.max(1); ++x) {
          const auto &pixel = image(y, x);
          pixels[offset++] = pixel[0];
          pixels[offset++] = pixel[1];
          pixels[offset++] = pixel[2];
        }
      }
      return pixels;
    }

    //! Copy a JSON object of tags into an FFmpeg dictionary: strings as they are, other values as JSON text.
    bool setMetadata(AVDictionary *&dict, const nlohmann::json &tags, std::string_view option)
    {
      if(tags.is_null())
        return true;
      if(!tags.is_object()) {
        SPDLOG_ERROR("FFmpeg writer option '{}' must be an object of tags", option);
        return false;
      }
      for(const auto &[key, value] : tags.items()) {
        const std::string text = value.is_string() ? value.get<std::string>() : value.dump();
        av_dict_set(&dict, key.c_str(), text.c_str(), 0);
      }
      return true;
    }

    std::vector<uint8_t> planePixels(const Array<uint8_t, 2> &plane)
    {
      const auto range = plane.range();
      const auto dimensions = range.size();
      // Padded: sws_scale's SIMD paths read past the last pixel.
      std::vector<uint8_t> pixels(static_cast<std::size_t>(dimensions[0]) * static_cast<std::size_t>(dimensions[1]) + AV_INPUT_BUFFER_PADDING_SIZE);
      std::size_t offset = 0;
      for(int y = range.min(0); y <= range.max(0); ++y) {
        for(int x = range.min(1); x <= range.max(1); ++x)
          pixels[offset++] = plane(y, x);
      }
      return pixels;
    }
  }

  struct FfmpegMediaWriter::Impl
  {
    std::string path;
    nlohmann::json options;
    AVFormatContext *format = nullptr;
    const AVCodec *videoEncoder = nullptr;
    AVCodecContextPtr videoCodec;
    AVStream *videoStream = nullptr;
    AVFramePtr videoFrame;
    SwsContextPtr videoScaler;
    AVPixelFormat videoScalerSource = AV_PIX_FMT_NONE; //!< Input format videoScaler converts from.
    int videoScalerSourceKey = 0;                      //!< ... and its range and matrix (see videoConverter).
    std::optional<bool> requestedBt709;                //!< "colourMatrix" option; unset to follow the first frame
    bool explicitCodec = false;                        //!< "codec" option given
    bool explicitPixelFormat = false;                  //!< "pixelFormat" option given
    bool outputBt709 = false;                          //!< YCbCr output matrix: BT.709, else BT.601
    const AVCodec *audioEncoder = nullptr;
    AVCodecContextPtr audioCodec;
    AVStream *audioStream = nullptr;
    SwrContextPtr audioResampler;
    AVAudioFifoPtr audioFifo;
    std::vector<AVPacketPtr> pendingPackets;
    std::string videoCodecName;
    std::string pixelFormatName = "yuv420p";
    std::string preset = "medium";
    std::string audioCodecName = "aac";
    int videoWidth = 0;
    int videoHeight = 0;
    int audioRate = 48000;        //!< Output sample rate: the "audio.sampleRate" option, else the first chunk's rate
    int audioInputRate = 0;       //!< Rate the resampler takes input at
    bool audioRateFromOptions = false;
    int audioChannels = 2;
    int audioBitrate = 128000;
    int gopSize = 0;
    int64_t videoFrameCount = 0;
    int64_t lastVideoPts = std::numeric_limits<int64_t>::min();
    int64_t audioPts = 0;
    MediaTime mediaStartTime {};
    double fps = 30.0;
    int crf = 23;
    int64_t videoBitrate = 0;
    bool hardware = false;
    bool audioExpected = false;
    bool videoInitialized = false;
    bool audioInitialized = false;
    bool hasAudioStart = false;
    bool hasMediaStart = false;
    bool headerWritten = false;
    bool closed = false;
    AVDictionary *muxerOptions = nullptr;              //!< "muxerOptions", for avformat_write_header
    nlohmann::json audioMetadata;                      //!< "audioMetadata", for the audio stream when it's made

    ~Impl()
    {
      // Codec, frame, scaler, resampler, FIFO and packets are released by their smart pointers.
      av_dict_free(&muxerOptions);
      if(format) {
        if(format->pb && !(format->oformat->flags & AVFMT_NOFILE))
          avio_closep(&format->pb);
        avformat_free_context(format);
      }
    }
  };

  namespace
  {
    bool writeMuxPacket(FfmpegMediaWriter::Impl &impl, AVPacket *packet)
    {
      if(!impl.headerWritten)
        return false;
      AVStream *stream = impl.format->streams[packet->stream_index];
      const AVRational sourceTimeBase = packet->time_base;
      av_packet_rescale_ts(packet, sourceTimeBase, stream->time_base);
      packet->time_base = stream->time_base;
      const int result = av_interleaved_write_frame(impl.format, packet);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg failed writing a packet to '{}': {}", impl.path, ffmpegError(result));
        return false;
      }
      return true;
    }

    bool emitPacket(FfmpegMediaWriter::Impl &impl, AVPacket *packet, AVCodecContext *codec, AVStream *stream)
    {
      packet->stream_index = stream->index;
      packet->time_base = codec->time_base;
      if(stream == impl.videoStream && packet->duration <= 0)
        packet->duration = av_rescale_q(1, av_inv_q(codec->framerate), codec->time_base);
      if(!impl.headerWritten) {
        AVPacketPtr queued(av_packet_clone(packet));
        if(!queued) {
          SPDLOG_ERROR("FFmpeg could not queue a packet for '{}'", impl.path);
          return false;
        }
        impl.pendingPackets.push_back(std::move(queued));
        return true;
      }
      return writeMuxPacket(impl, packet);
    }

    //! avcodec_open2() for the video encoder, with the "encoderOptions" option (e.g. {"x264-params": "open-gop=1"}).
    int openVideoEncoder(FfmpegMediaWriter::Impl &impl)
    {
      AVDictionary *options = nullptr;
      if(impl.options.contains("encoderOptions") && !setMetadata(options, impl.options.at("encoderOptions"), "encoderOptions"))
        return AVERROR(EINVAL);
      const int result = avcodec_open2(impl.videoCodec.get(), impl.videoEncoder, &options);
      for(const AVDictionaryEntry *unused = av_dict_get(options, "", nullptr, AV_DICT_IGNORE_SUFFIX); unused != nullptr;
          unused = av_dict_get(options, "", unused, AV_DICT_IGNORE_SUFFIX))
        SPDLOG_WARN("Encoder '{}' has no option '{}'", impl.videoEncoder->name, unused->key);
      av_dict_free(&options);
      return result;
    }

    bool receivePackets(FfmpegMediaWriter::Impl &impl, AVCodecContext *codec, AVStream *stream)
    {
      AVPacketPtr packet(av_packet_alloc());
      if(!packet) {
        SPDLOG_ERROR("FFmpeg could not allocate an output packet");
        return false;
      }
      bool success = true;
      for(;;) {
        const int result = avcodec_receive_packet(codec, packet.get());
        if(result == AVERROR(EAGAIN) || result == AVERROR_EOF)
          break;
        if(result < 0) {
          SPDLOG_ERROR("FFmpeg encoder error for '{}': {}", impl.path, ffmpegError(result));
          success = false;
          break;
        }
        if(!emitPacket(impl, packet.get(), codec, stream))
          success = false;
        av_packet_unref(packet.get());
        if(!success)
          break;
      }
      return success;
    }

    bool encodeFrame(FfmpegMediaWriter::Impl &impl, AVCodecContext *codec, AVStream *stream, AVFrame *frame)
    {
      const int result = avcodec_send_frame(codec, frame);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not submit a frame for '{}': {}", impl.path, ffmpegError(result));
        return false;
      }
      return receivePackets(impl, codec, stream);
    }

    bool writeHeaderIfReady(FfmpegMediaWriter::Impl &impl)
    {
      if(impl.headerWritten || !impl.videoInitialized || (impl.audioExpected && !impl.audioInitialized))
        return true;
      const int result = avformat_write_header(impl.format, &impl.muxerOptions);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not write the header for '{}': {}", impl.path, ffmpegError(result));
        return false;
      }
      // avformat_write_header leaves the options it didn't use.
      for(const AVDictionaryEntry *unused = nullptr; (unused = av_dict_get(impl.muxerOptions, "", unused, AV_DICT_IGNORE_SUFFIX));)
        SPDLOG_WARN("FFmpeg muxer for '{}' didn't use option {}={}", impl.path, unused->key, unused->value);
      impl.headerWritten = true;
      // Queued packets are released whether or not they were written.
      bool ok = true;
      for(auto &packet : impl.pendingPackets) {
        if(ok && !writeMuxPacket(impl, packet.get()))
          ok = false;
      }
      impl.pendingPackets.clear();
      return ok;
    }

    //! 'sourceBt709': the first frame is YCbCr in BT.709, which the output then uses unless the "colourMatrix"
    //! option says otherwise (other input is written BT.601). 'sourceGrey': the first frame is grey in this
    //! format; without "codec" and "pixelFormat" options it's written losslessly, with FFV1 in that format.
    bool initializeVideo(FfmpegMediaWriter::Impl &impl, int width, int height, bool sourceBt709 = false,
                         AVPixelFormat sourceGrey = AV_PIX_FMT_NONE)
    {
      if(impl.videoInitialized)
        return width == impl.videoWidth && height == impl.videoHeight;
      impl.outputBt709 = impl.requestedBt709.value_or(sourceBt709);
      if(sourceGrey != AV_PIX_FMT_NONE) {
        if(!impl.explicitCodec) {
          if(const AVCodec *ffv1 = avcodec_find_encoder(AV_CODEC_ID_FFV1)) {
            impl.videoEncoder = ffv1;
            impl.hardware = false;
          } else {
            SPDLOG_WARN("FFmpeg has no FFV1 encoder; grey video for '{}' uses '{}'", impl.path, impl.videoEncoder->name);
          }
        }
        if(!impl.explicitPixelFormat)
          impl.pixelFormatName = av_get_pix_fmt_name(sourceGrey);
      }
      if(width <= 0 || height <= 0) {
        SPDLOG_ERROR("FFmpeg cannot encode invalid image dimensions {}x{}", width, height);
        return false;
      }
      impl.videoWidth = width;
      impl.videoHeight = height;
      // A previous attempt may have failed part way; start again from nothing.
      impl.videoFrame.reset();
      impl.videoCodec.reset(avcodec_alloc_context3(impl.videoEncoder));
      if(!impl.videoCodec) {
        SPDLOG_ERROR("FFmpeg could not allocate the video encoder context");
        return false;
      }
      impl.videoCodec->width = width;
      impl.videoCodec->height = height;
      impl.videoCodec->framerate = av_d2q(impl.fps, 100000);
      impl.videoCodec->time_base = needsFrameRateTimeBase(impl.videoEncoder->id) ? av_inv_q(impl.videoCodec->framerate) : kVideoTimeBase;
      impl.videoCodec->gop_size = impl.gopSize > 0 ? impl.gopSize : static_cast<int>(std::round(impl.fps * 2.0));
      impl.videoCodec->bit_rate = impl.videoBitrate;
      const AVPixelFormat requested = av_get_pix_fmt(impl.pixelFormatName.c_str());
      if(requested == AV_PIX_FMT_NONE) {
        SPDLOG_ERROR("Unknown FFmpeg pixel format '{}'", impl.pixelFormatName);
        return false;
      }
      impl.videoCodec->pix_fmt = isPixelFormatSupported(impl.videoEncoder, impl.videoCodec.get(), requested)
                                   ? requested
                                   : firstSupportedPixelFormat(impl.videoEncoder, impl.videoCodec.get());
      if(outputIsYuv(impl.videoCodec->pix_fmt)) {
        // Limited range (or full for yuvj*/MJPEG, which used to be written limited and read back as full) in the
        // output matrix, as videoConverter() produces, tagged so players don't guess.
        impl.videoCodec->color_range = outputIsLimitedRange(impl.videoCodec->pix_fmt) ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
        impl.videoCodec->colorspace = impl.outputBt709 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
        if(hasSubsampledChroma(impl.videoCodec->pix_fmt))
          impl.videoCodec->chroma_sample_location = outputIsLimitedRange(impl.videoCodec->pix_fmt) ? AVCHROMA_LOC_LEFT : AVCHROMA_LOC_CENTER;
        if(impl.outputBt709) {
          impl.videoCodec->color_primaries = AVCOL_PRI_BT709;
          impl.videoCodec->color_trc = AVCOL_TRC_BT709;
        }
      }
      if(sourceGrey != AV_PIX_FMT_NONE && av_pix_fmt_desc_get(sourceGrey)->comp[0].depth > 8
         && impl.videoCodec->pix_fmt != sourceGrey) {
        SPDLOG_ERROR("FFmpeg encoder '{}' can't store 16-bit grey exactly (it would be written as {}); use FFV1",
                     impl.videoEncoder->name, av_get_pix_fmt_name(impl.videoCodec->pix_fmt));
        return false;
      }
      if(impl.videoCodec->pix_fmt == AV_PIX_FMT_YUV420P && ((width & 1) != 0 || (height & 1) != 0)) {
        SPDLOG_ERROR("FFmpeg yuv420p encoding requires even dimensions; got {}x{}", width, height);
        return false;
      }
      if(impl.videoCodec->pix_fmt == AV_PIX_FMT_YUV422P && (width & 1) != 0) {
        SPDLOG_ERROR("FFmpeg yuv422p encoding requires an even width; got {}", width);
        return false;
      }
      if(impl.format->oformat->flags & AVFMT_GLOBALHEADER)
        impl.videoCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
      if(impl.videoBitrate == 0 && impl.hardware)
        impl.videoCodec->bit_rate = static_cast<int64_t>(width) * height * 4;
      if(impl.videoCodec->priv_data) {
        av_opt_set(impl.videoCodec->priv_data, "preset", impl.preset.c_str(), AV_OPT_SEARCH_CHILDREN);
        const std::string crf = std::to_string(impl.crf);
        av_opt_set(impl.videoCodec->priv_data, "crf", crf.c_str(), AV_OPT_SEARCH_CHILDREN);
        if(impl.videoEncoder->id == AV_CODEC_ID_FFV1) {
          // Version 3: slices encoded in parallel, each with a CRC. The range coder is the one that can code
          // more than 8 bits (FFmpeg switches to it anyway, with a notice).
          av_opt_set(impl.videoCodec->priv_data, "slicecrc", "1", 0);
          impl.videoCodec->level = 3;
          if(av_pix_fmt_desc_get(impl.videoCodec->pix_fmt)->comp[0].depth > 8)
            av_opt_set(impl.videoCodec->priv_data, "coder", "range_def", 0);
        }
        // MJPEG over RTP (RTSP) must use the standard Huffman tables (RFC 2435); FFmpeg's default is optimised ones.
        const std::string_view muxer = impl.format->oformat->name;
        if(impl.videoEncoder->id == AV_CODEC_ID_MJPEG && (muxer == "rtp" || muxer == "rtsp"))
          av_opt_set(impl.videoCodec->priv_data, "huffman", "default", 0);
      }
      int result = openVideoEncoder(impl);
      if(result < 0 && impl.hardware && impl.options.value("hwAccel", std::string("none")) == "auto") {
        SPDLOG_WARN("Hardware encoder '{}' failed to open; falling back to software: {}", impl.videoCodecName, ffmpegError(result));
        impl.videoCodec.reset();
        impl.videoEncoder = avcodec_find_encoder(defaultVideoCodec(impl.format->oformat, impl.path.c_str()));
        if(!impl.videoEncoder)
          impl.videoEncoder = avcodec_find_encoder(AV_CODEC_ID_H264);
        impl.hardware = false;
        if(!impl.videoEncoder)
          return false;
        impl.videoCodec.reset(avcodec_alloc_context3(impl.videoEncoder));
        if(!impl.videoCodec)
          return false;
        impl.videoCodec->width = width;
        impl.videoCodec->height = height;
        impl.videoCodec->framerate = av_d2q(impl.fps, 100000);
        impl.videoCodec->time_base = needsFrameRateTimeBase(impl.videoEncoder->id) ? av_inv_q(impl.videoCodec->framerate) : kVideoTimeBase;
        impl.videoCodec->gop_size = impl.gopSize > 0 ? impl.gopSize : static_cast<int>(std::round(impl.fps * 2.0));
        impl.videoCodec->bit_rate = impl.videoBitrate;
        impl.videoCodec->pix_fmt = isPixelFormatSupported(impl.videoEncoder, impl.videoCodec.get(), requested)
                                     ? requested
                                     : firstSupportedPixelFormat(impl.videoEncoder, impl.videoCodec.get());
        if(impl.format->oformat->flags & AVFMT_GLOBALHEADER)
          impl.videoCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        result = openVideoEncoder(impl);
      }
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not open video encoder '{}': {}", impl.videoEncoder->name, ffmpegError(result));
        return false;
      }
      impl.videoCodecName = impl.videoEncoder->name;
      impl.videoStream->time_base = impl.videoCodec->time_base;
      result = avcodec_parameters_from_context(impl.videoStream->codecpar, impl.videoCodec.get());
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not copy video stream parameters: {}", ffmpegError(result));
        return false;
      }
      impl.videoFrame.reset(av_frame_alloc());
      if(!impl.videoFrame)
        return false;
      impl.videoFrame->format = impl.videoCodec->pix_fmt;
      impl.videoFrame->width = width;
      impl.videoFrame->height = height;
      result = av_frame_get_buffer(impl.videoFrame.get(), 32);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not allocate the video frame: {}", ffmpegError(result));
        return false;
      }
      impl.videoInitialized = true;
      return writeHeaderIfReady(impl);
    }

    //! (Re)make the resampler from interleaved float at 'inputRate' to the encoder's format and rate.
    bool makeAudioResampler(FfmpegMediaWriter::Impl &impl, int inputRate)
    {
      AVChannelLayout inputLayout {};
      av_channel_layout_default(&inputLayout, impl.audioChannels);
      SwrContext *resampler = nullptr;
      int result = swr_alloc_set_opts2(&resampler, &impl.audioCodec->ch_layout, impl.audioCodec->sample_fmt,
                                       impl.audioCodec->sample_rate, &inputLayout, AV_SAMPLE_FMT_FLT, inputRate, 0, nullptr);
      impl.audioResampler.reset(resampler);
      av_channel_layout_uninit(&inputLayout);
      if(result < 0 || !impl.audioResampler) {
        SPDLOG_ERROR("FFmpeg could not create the audio resampler: {}", ffmpegError(result));
        return false;
      }
      result = swr_init(impl.audioResampler.get());
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not initialize the audio resampler: {}", ffmpegError(result));
        return false;
      }
      impl.audioInputRate = inputRate;
      return true;
    }

    bool initializeAudioEncoder(FfmpegMediaWriter::Impl &impl, int channels, int inputRate = 0)
    {
      if(impl.audioInitialized) {
        if(channels != impl.audioChannels) {
          SPDLOG_ERROR("Audio chunk has {} channels, but the encoder was set up for {}", channels, impl.audioChannels);
          return false;
        }
        return true;
      }
      if(impl.headerWritten) {
        SPDLOG_ERROR("Cannot add an audio stream after the FFmpeg container header was written");
        return false;
      }
      impl.audioChannels = channels;
      const auto audioOptions = impl.options.value("audio", nlohmann::json::object());
      if(audioOptions.is_object()) {
        impl.audioRateFromOptions = audioOptions.contains("sampleRate");
        impl.audioRate = audioOptions.value("sampleRate", impl.audioRate);
        impl.audioChannels = audioOptions.value("channels", channels);
        impl.audioBitrate = audioOptions.value("bitrate", impl.audioBitrate);
        impl.audioCodecName = audioOptions.value("codec", impl.audioCodecName);
      }
      // Without a "sampleRate" option, write at the rate of the audio given.
      if(!impl.audioRateFromOptions && inputRate > 0)
        impl.audioRate = inputRate;
      if(impl.audioChannels <= 0 || impl.audioChannels > 64 || impl.audioRate <= 0) {
        SPDLOG_ERROR("Invalid FFmpeg audio settings: {} channels at {} Hz", impl.audioChannels, impl.audioRate);
        return false;
      }
      if(impl.audioChannels != channels) {
        SPDLOG_ERROR("Audio chunk has {} channels, but the writer is configured for {}", channels, impl.audioChannels);
        return false;
      }
      if(!impl.audioCodecName.empty())
        impl.audioEncoder = avcodec_find_encoder_by_name(impl.audioCodecName.c_str());
      if(!impl.audioEncoder && impl.format->oformat->audio_codec != AV_CODEC_ID_NONE)
        impl.audioEncoder = avcodec_find_encoder(impl.format->oformat->audio_codec);
      if(!impl.audioEncoder)
        impl.audioEncoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
      if(!impl.audioEncoder) {
        SPDLOG_ERROR("No FFmpeg audio encoder is available for '{}'", impl.path);
        return false;
      }
      // A previous attempt may have failed part way; start again from nothing.
      impl.audioResampler.reset();
      impl.audioFifo.reset();
      impl.audioCodec.reset(avcodec_alloc_context3(impl.audioEncoder));
      if(!impl.audioCodec)
        return false;
      impl.audioCodec->sample_rate = impl.audioRate;
      impl.audioCodec->time_base = AVRational {1, impl.audioRate};
      impl.audioCodec->bit_rate = impl.audioBitrate;
      impl.audioCodec->sample_fmt = firstSupportedSampleFormat(impl.audioEncoder, impl.audioCodec.get());
      av_channel_layout_default(&impl.audioCodec->ch_layout, impl.audioChannels);
      if(impl.format->oformat->flags & AVFMT_GLOBALHEADER)
        impl.audioCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
      int result = avcodec_open2(impl.audioCodec.get(), impl.audioEncoder, nullptr);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not open audio encoder '{}': {}", impl.audioEncoder->name, ffmpegError(result));
        return false;
      }
      // Only one audio stream, even if an earlier attempt got this far.
      if(!impl.audioStream)
        impl.audioStream = avformat_new_stream(impl.format, nullptr);
      if(!impl.audioStream) {
        SPDLOG_ERROR("FFmpeg could not create an audio stream");
        return false;
      }
      impl.audioStream->time_base = impl.audioCodec->time_base;
      if(!setMetadata(impl.audioStream->metadata, impl.audioMetadata, "audioMetadata"))
        return false;
      result = avcodec_parameters_from_context(impl.audioStream->codecpar, impl.audioCodec.get());
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not copy audio stream parameters: {}", ffmpegError(result));
        return false;
      }
      if(!makeAudioResampler(impl, impl.audioRate))
        return false;
      impl.audioFifo.reset(av_audio_fifo_alloc(impl.audioCodec->sample_fmt, impl.audioChannels,
                                               std::max(impl.audioCodec->frame_size, 1)));
      if(!impl.audioFifo) {
        SPDLOG_ERROR("FFmpeg could not allocate an audio FIFO");
        return false;
      }
      impl.audioInitialized = true;
      impl.audioExpected = true;
      return writeHeaderIfReady(impl);
    }

    //! True for the MP4/QuickTime muxers, which write only standard tags unless told to write the others.
    bool isMovFamily(const AVOutputFormat *format)
    {
      const std::string_view name = format->name;
      return name.find("mp4") != std::string_view::npos || name.find("mov") != std::string_view::npos
             || name.find("ipod") != std::string_view::npos || name.find("3gp") != std::string_view::npos;
    }

    //! The "metadata", "videoMetadata", "audioMetadata", "attachments" and "muxerOptions" options.
    bool applyContainerOptions(FfmpegMediaWriter::Impl &impl)
    {
      const nlohmann::json &options = impl.options;
      const nlohmann::json none;
      const auto get = [&](const char *key) -> const nlohmann::json & { return options.contains(key) ? options.at(key) : none; };
      if(!setMetadata(impl.format->metadata, get("metadata"), "metadata")
         || !setMetadata(impl.videoStream->metadata, get("videoMetadata"), "videoMetadata"))
        return false;
      impl.audioMetadata = get("audioMetadata");
      if(!setMetadata(impl.muxerOptions, get("muxerOptions"), "muxerOptions"))
        return false;
      // MP4 keeps tags other than the standard ones (title, comment, creation_time, ...) only with this flag.
      const bool anyTags = get("metadata").is_object() || get("videoMetadata").is_object() || get("audioMetadata").is_object();
      if(anyTags && isMovFamily(impl.format->oformat)) {
        const AVDictionaryEntry *flags = av_dict_get(impl.muxerOptions, "movflags", nullptr, 0);
        const std::string current = flags != nullptr ? flags->value : "";
        if(current.find("use_metadata_tags") == std::string::npos)
          av_dict_set(&impl.muxerOptions, "movflags", (current + "+use_metadata_tags").c_str(), 0);
      }
      // Files stored in the container (Matroska only), e.g. a recording's sidecar JSON:
      // [{"name": "sidecar.json", "mimeType": "application/json", "data": "..."}].
      const nlohmann::json &attachments = get("attachments");
      if(attachments.is_null())
        return true;
      if(!attachments.is_array()) {
        SPDLOG_ERROR("FFmpeg writer option 'attachments' must be an array");
        return false;
      }
      if(std::string_view(impl.format->oformat->name) != "matroska") {
        SPDLOG_ERROR("Attachments need a Matroska (.mkv) file; '{}' is {}", impl.path, impl.format->oformat->name);
        return false;
      }
      for(const auto &attachment : attachments) {
        const std::string name = attachment.value("name", std::string());
        const std::string mimeType = attachment.value("mimeType", std::string("application/octet-stream"));
        const nlohmann::json &dataJson = attachment.contains("data") ? attachment.at("data") : none;
        const std::string data = dataJson.is_string() ? dataJson.get<std::string>() : dataJson.dump();
        if(name.empty() || dataJson.is_null()) {
          SPDLOG_ERROR("An attachment needs a 'name' and 'data'");
          return false;
        }
        AVStream *stream = avformat_new_stream(impl.format, nullptr);
        if(!stream)
          return false;
        stream->codecpar->codec_type = AVMEDIA_TYPE_ATTACHMENT;
        stream->codecpar->extradata = static_cast<uint8_t *>(av_mallocz(data.size() + AV_INPUT_BUFFER_PADDING_SIZE));
        if(!stream->codecpar->extradata)
          return false;
        std::memcpy(stream->codecpar->extradata, data.data(), data.size());
        stream->codecpar->extradata_size = static_cast<int>(data.size());
        av_dict_set(&stream->metadata, "filename", name.c_str(), 0);
        av_dict_set(&stream->metadata, "mimetype", mimeType.c_str(), 0);
      }
      return true;
    }

    int64_t videoPts(FfmpegMediaWriter::Impl &impl, std::optional<MediaTime> timestamp)
    {
      int64_t pts = 0;
      if(timestamp) {
        if(!impl.hasMediaStart) {
          impl.mediaStartTime = *timestamp;
          impl.hasMediaStart = true;
        }
        const auto relative = *timestamp - impl.mediaStartTime;
        pts = av_rescale_q(relative.count(), kMicrosecondTimeBase, impl.videoCodec->time_base);
      } else {
        const AVRational frameTimeBase = av_inv_q(impl.videoCodec->framerate);
        pts = av_rescale_q(impl.videoFrameCount, frameTimeBase, impl.videoCodec->time_base);
      }
      if(impl.lastVideoPts != std::numeric_limits<int64_t>::min() && pts <= impl.lastVideoPts)
        pts = impl.lastVideoPts + 1;
      impl.lastVideoPts = pts;
      ++impl.videoFrameCount;
      return pts;
    }

    bool encodeAudioSamples(FfmpegMediaWriter::Impl &impl, const uint8_t **input, int inputSamples,
                            std::optional<MediaTime> timestamp, int inputRate)
    {
      if(!impl.audioInitialized) {
        SPDLOG_ERROR("Audio encoder is not initialized");
        return false;
      }
      // Audio at another rate than the resampler expects (the output's, if the rate wasn't known): resample from it.
      if(inputRate > 0 && inputRate != impl.audioInputRate && !makeAudioResampler(impl, inputRate))
        return false;
      if(timestamp && !impl.hasAudioStart) {
        if(!impl.hasMediaStart) {
          impl.mediaStartTime = *timestamp;
          impl.hasMediaStart = true;
        }
        const auto relative = *timestamp - impl.mediaStartTime;
        impl.audioPts = av_rescale_q(relative.count(), kMicrosecondTimeBase, impl.audioCodec->time_base);
        impl.hasAudioStart = true;
      }
      const int outputSamples = swr_get_out_samples(impl.audioResampler.get(), inputSamples);
      AVFramePtr converted(av_frame_alloc());
      if(!converted)
        return false;
      converted->format = impl.audioCodec->sample_fmt;
      converted->sample_rate = impl.audioCodec->sample_rate;
      converted->nb_samples = std::max(outputSamples, 1);
      av_channel_layout_copy(&converted->ch_layout, &impl.audioCodec->ch_layout);
      int result = av_frame_get_buffer(converted.get(), 0);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not allocate converted audio samples: {}", ffmpegError(result));
        return false;
      }
      result = swr_convert(impl.audioResampler.get(), converted->extended_data, converted->nb_samples, input, inputSamples);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg audio resampling failed: {}", ffmpegError(result));
        return false;
      }
      if(result > 0 && av_audio_fifo_realloc(impl.audioFifo.get(), av_audio_fifo_size(impl.audioFifo.get()) + result) >= 0) {
        const int written = av_audio_fifo_write(impl.audioFifo.get(), reinterpret_cast<void **>(converted->extended_data), result);
        if(written != result) {
          SPDLOG_ERROR("FFmpeg wrote only {} of {} converted audio samples", written, result);
          return false;
        }
      }

      const int frameSize = impl.audioCodec->frame_size > 0 ? impl.audioCodec->frame_size : 1;
      while(av_audio_fifo_size(impl.audioFifo.get()) >= frameSize) {
        AVFramePtr frame(av_frame_alloc());
        if(!frame)
          return false;
        frame->format = impl.audioCodec->sample_fmt;
        frame->sample_rate = impl.audioCodec->sample_rate;
        frame->nb_samples = frameSize;
        av_channel_layout_copy(&frame->ch_layout, &impl.audioCodec->ch_layout);
        result = av_frame_get_buffer(frame.get(), 0);
        if(result < 0) {
          return false;
        }
        const int read = av_audio_fifo_read(impl.audioFifo.get(), reinterpret_cast<void **>(frame->extended_data), frameSize);
        if(read != frameSize) {
          return false;
        }
        frame->pts = impl.audioPts;
        impl.audioPts += frameSize;
        const bool ok = encodeFrame(impl, impl.audioCodec.get(), impl.audioStream, frame.get());
        if(!ok)
          return false;
      }
      return true;
    }
  }

  FfmpegMediaWriter::FfmpegMediaWriter(std::unique_ptr<Impl> impl)
      : mImpl(std::move(impl))
  {}

  FfmpegMediaWriter::~FfmpegMediaWriter()
  {
    static_cast<void>(close());
  }

  VideoResult<std::shared_ptr<FfmpegMediaWriter>> FfmpegMediaWriter::open(const std::string &path,
                                                                          const nlohmann::json &options)
  {
    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->options = options.is_object() ? options : nlohmann::json::object();
    try {
      impl->fps = impl->options.value("fps", 30.0);
      impl->crf = impl->options.value("crf", 23);
      impl->videoBitrate = impl->options.value("bitrate", int64_t {0});
      impl->preset = impl->options.value("preset", std::string("medium"));
      impl->pixelFormatName = impl->options.value("pixelFormat", std::string("yuv420p"));
      impl->explicitPixelFormat = impl->options.contains("pixelFormat");
      impl->explicitCodec = !impl->options.value("codec", std::string {}).empty();
      // MJPEG is full range: its encoder refuses limited-range yuv420p ("non full-range YUV is non-standard").
      if(!impl->explicitPixelFormat && impl->options.value("codec", std::string {}) == "mjpeg")
        impl->pixelFormatName = "yuvj420p";
      if(impl->options.contains("timeOrigin")) {
        // Timestamps are written relative to this time (microseconds, as MediaTime) instead of the first one
        // written, so files written with the same origin (e.g. colour and depth) line up.
        impl->mediaStartTime = MediaTime(impl->options.at("timeOrigin").get<int64_t>());
        impl->hasMediaStart = true;
      }
      if(impl->options.contains("colourMatrix")) {
        const std::string matrix = impl->options.value("colourMatrix", std::string());
        if(matrix == "bt709")
          impl->requestedBt709 = true;
        else if(matrix == "bt601")
          impl->requestedBt709 = false;
        else {
          SPDLOG_ERROR("Invalid colourMatrix '{}'; expected 'bt601' or 'bt709'", matrix);
          return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::InvalidArgument);
        }
      }
      impl->gopSize = impl->options.value("gop", 0);
      impl->audioExpected = isAudioEnabled(impl->options);
      if(!std::isfinite(impl->fps) || impl->fps <= 0.0 || impl->fps > 1000.0) {
        SPDLOG_ERROR("Invalid video frame rate {}", impl->fps);
        return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::InvalidArgument);
      }
      const std::string acceleration = impl->options.value("hwAccel", std::string("none"));
      if(acceleration != "none" && acceleration != "auto") {
        SPDLOG_ERROR("Invalid hwAccel mode '{}'; expected 'none' or 'auto'", acceleration);
        return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::InvalidArgument);
      }
    } catch(const std::exception &error) {
      SPDLOG_ERROR("Invalid FFmpeg writer options: {}", error.what());
      return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::InvalidArgument);
    }

    // The container format: "format" (an FFmpeg muxer name, e.g. mpegts, rtsp, flv), needed for network URLs,
    // else guessed from the path's extension.
    const std::string formatName = impl->options.value("format", std::string());
    int result = avformat_alloc_output_context2(&impl->format, nullptr, formatName.empty() ? nullptr : formatName.c_str(), path.c_str());
    if(result < 0 || !impl->format) {
      SPDLOG_ERROR("FFmpeg could not select an output format for '{}': {}", path, ffmpegError(result));
      return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::UnsupportedFormat);
    }
    impl->videoEncoder = findVideoEncoder(impl->format->oformat, path.c_str(), impl->options,
                                          impl->videoCodecName, impl->hardware);
    if(!impl->videoEncoder) {
      SPDLOG_ERROR("No FFmpeg video encoder is available for '{}'", path);
      return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::ResourceUnavailable);
    }
    impl->videoStream = avformat_new_stream(impl->format, nullptr);
    if(!impl->videoStream) {
      SPDLOG_ERROR("FFmpeg could not create a video stream for '{}'", path);
      return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::ResourceAllocationError);
    }
    if(!applyContainerOptions(*impl))
      return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::InvalidArgument);
    if(!(impl->format->oformat->flags & AVFMT_NOFILE)) {
      result = avio_open(&impl->format->pb, path.c_str(), AVIO_FLAG_WRITE);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not open '{}' for writing: {}", path, ffmpegError(result));
        return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::ResourceUnavailable);
      }
    }
    auto writer = std::shared_ptr<FfmpegMediaWriter>(new FfmpegMediaWriter(std::move(impl)));
    if(writer->mImpl->audioExpected) {
      // With a sample rate given, set the audio encoder up now, which checks the settings. Without one, wait for
      // the first audio chunk and use its rate (the header waits for the audio stream either way).
      const auto audioSettings = writer->mImpl->options.value("audio", nlohmann::json::object());
      if(audioSettings.is_object() && audioSettings.contains("sampleRate")) {
        const int channels = audioSettings.value("channels", 2);
        if(!writer->initializeAudio(channels))
          return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(VideoErrorCode::UnsupportedFormat);
      }
    }
    return VideoResult<std::shared_ptr<FfmpegMediaWriter>>(std::move(writer));
  }

  bool FfmpegMediaWriter::initializeAudio(int channels, int sampleRate)
  {
    return mImpl && initializeAudioEncoder(*mImpl, channels, sampleRate);
  }

  template <typename PixelT>
  std::optional<bool> FfmpegMediaWriter::writeRgbAs420(const Array<PixelT, 2> &image, std::optional<MediaTime> timestamp)
  {
    // To 4:2:0 output, converted in RAVL2 (chroma averaged where the output's samples are: swscale averages pairs
    // of pixels, centred, whatever the output's position), then written as YCbCr.
    // Otherwise std::nullopt: written through swscale.
    if(!mImpl || mImpl->closed)
      return false;
    const auto range = image.range();
    const int height = range.size(0);
    const int width = range.size(1);
    if((width & 1) != 0 || (height & 1) != 0)
      return std::nullopt;
    if(!initializeVideo(*mImpl, width, height))
      return false;
    const AVPixelFormat output = mImpl->videoCodec->pix_fmt;
    if(output != AV_PIX_FMT_YUV420P && output != AV_PIX_FMT_YUVJ420P)
      return std::nullopt;
    const bool limited = outputIsLimitedRange(output);
    auto via = [&]<YCbCrFamily to>() {
      YCbCr420Image<uint8_t, to> converted;
      convert(converted, image);
      return writePlanar420<to>(converted, timestamp);
    };
    if(mImpl->outputBt709)
      return limited ? via.template operator()<YCbCrFamily::BT709Limited>() : via.template operator()<YCbCrFamily::BT709>();
    return limited ? via.template operator()<YCbCrFamily::BT601Limited>() : via.template operator()<YCbCrFamily::BT601>();
  }

  bool FfmpegMediaWriter::writeVideo(const Array<PixelRGB8, 2> &image, std::optional<MediaTime> timestamp)
  {
    if(const auto written = writeRgbAs420(image, timestamp))
      return *written;
    int width = 0;
    int height = 0;
    auto pixels = packedPixels(image, width, height);
    return writePacked(pixels.data(), width, height, width * 3, AV_PIX_FMT_RGB24, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const Array<PixelBGR8, 2> &image, std::optional<MediaTime> timestamp)
  {
    if(const auto written = writeRgbAs420(image, timestamp))
      return *written;
    int width = 0;
    int height = 0;
    auto pixels = packedPixels(image, width, height);
    return writePacked(pixels.data(), width, height, width * 3, AV_PIX_FMT_BGR24, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const Array<uint16_t, 2> &image, std::optional<MediaTime> timestamp)
  {
    return writeGrey(image, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const Array<uint8_t, 2> &image, std::optional<MediaTime> timestamp)
  {
    return writeGrey(image, timestamp);
  }

  template <typename CompT>
  bool FfmpegMediaWriter::writeGrey(const Array<CompT, 2> &image, std::optional<MediaTime> timestamp)
  {
    static_assert(std::is_same_v<CompT, uint8_t> || std::is_same_v<CompT, uint16_t>);
    if(!mImpl || mImpl->closed)
      return false;
    const AVPixelFormat source = sizeof(CompT) == 1 ? AV_PIX_FMT_GRAY8 : AV_PIX_FMT_GRAY16;
    const auto range = image.range();
    const int height = range.size(0);
    const int width = range.size(1);
    if(!initializeVideo(*mImpl, width, height, false, source))
      return false;
    if(av_frame_make_writable(mImpl->videoFrame.get()) < 0)
      return false;
    if(mImpl->videoCodec->pix_fmt == source) {
      // Stored as given: copy the rows, no conversion.
      for(int r = 0; r < height; ++r)
        std::memcpy(mImpl->videoFrame->data[0] + static_cast<std::ptrdiff_t>(r) * mImpl->videoFrame->linesize[0],
                    &image[range.min(0) + r][range.min(1)], static_cast<std::size_t>(width) * sizeof(CompT));
    } else {
      // 8-bit grey into another format (e.g. yuv420p for H.264), through swscale.
      std::vector<uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * sizeof(CompT)
                                  + AV_INPUT_BUFFER_PADDING_SIZE);
      for(int r = 0; r < height; ++r)
        std::memcpy(pixels.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(width) * sizeof(CompT),
                    &image[range.min(0) + r][range.min(1)], static_cast<std::size_t>(width) * sizeof(CompT));
      if(videoConverter(*mImpl, width, height, source) == nullptr) {
        SPDLOG_ERROR("FFmpeg could not create a pixel format converter");
        return false;
      }
      const uint8_t *sourceData[4] {pixels.data(), nullptr, nullptr, nullptr};
      const int sourceStride[4] {width * static_cast<int>(sizeof(CompT)), 0, 0, 0};
      const int rows = sws_scale(mImpl->videoScaler.get(), sourceData, sourceStride, 0, height,
                                 mImpl->videoFrame->data, mImpl->videoFrame->linesize);
      if(rows != height)
        return false;
    }
    mImpl->videoFrame->pts = videoPts(*mImpl, timestamp);
    return encodeFrame(*mImpl, mImpl->videoCodec.get(), mImpl->videoStream, mImpl->videoFrame.get());
  }

  bool FfmpegMediaWriter::writePacked(const uint8_t *data, int width, int height, int lineSize, int pixelFormat,
                                      std::optional<MediaTime> timestamp)
  {
    if(!mImpl || mImpl->closed || !data)
      return false;
    if(!initializeVideo(*mImpl, width, height))
      return false;
    if(av_frame_make_writable(mImpl->videoFrame.get()) < 0)
      return false;
    if(videoConverter(*mImpl, width, height, static_cast<AVPixelFormat>(pixelFormat)) == nullptr) {
      SPDLOG_ERROR("FFmpeg could not create a pixel format converter");
      return false;
    }
    const uint8_t *sourceData[4] {data, nullptr, nullptr, nullptr};
    const int sourceStride[4] {lineSize, 0, 0, 0};
    const int rows = sws_scale(mImpl->videoScaler.get(), sourceData, sourceStride, 0, height,
                               mImpl->videoFrame->data, mImpl->videoFrame->linesize);
    if(rows != height) {
      SPDLOG_ERROR("FFmpeg converted {} of {} video rows", rows, height);
      return false;
    }
    mImpl->videoFrame->pts = videoPts(*mImpl, timestamp);
    return encodeFrame(*mImpl, mImpl->videoCodec.get(), mImpl->videoStream, mImpl->videoFrame.get());
  }

  template <YCbCrFamily family>
  bool FfmpegMediaWriter::writePlanar420(const YCbCr420Image<uint8_t, family> &image, std::optional<MediaTime> timestamp)
  {
    if(!mImpl || mImpl->closed)
      return false;
    constexpr bool bt709 = family == YCbCrFamily::BT709 || family == YCbCrFamily::BT709Limited;
    constexpr bool sourceFullRange = family == YCbCrFamily::BT601 || family == YCbCrFamily::BT709;
    const auto fullRange = image.range();
    const auto dimensions = fullRange.size();
    const int height = dimensions[0];
    const int width = dimensions[1];
    if((width & 1) != 0 || (height & 1) != 0) {
      SPDLOG_ERROR("YUV420 video dimensions must be even; got {}x{}", width, height);
      return false;
    }
    if(!initializeVideo(*mImpl, width, height, bt709))
      return false;
    if(fullRange.min(0) != 0 || fullRange.min(1) != 0) {
      // Frames start at (0, 0): an image starting elsewhere is moved there, its chroma resampled onto the frame's
      // grid if it starts on an odd row or column (copying the samples put colour a pixel off).
      return writePlanar420<family>(moveOrigin(image, Index<2>(0, 0)), timestamp);
    }
    const AVPixelFormat output = mImpl->videoCodec->pix_fmt;
    if(output == AV_PIX_FMT_YUV420P || output == AV_PIX_FMT_YUVJ420P) {
      // 4:2:0 output: converted to its family here (matrix, range and chroma positions), so swscale only copies.
      // (swscale moves chroma with a sharpening filter, and not at all from RGB.)
      const bool limited = outputIsLimitedRange(output);
      const bool out709 = mImpl->outputBt709;
      const YCbCrFamily target = out709 ? (limited ? YCbCrFamily::BT709Limited : YCbCrFamily::BT709)
                                        : (limited ? YCbCrFamily::BT601Limited : YCbCrFamily::BT601);
      if(target != family) {
        auto via = [&]<YCbCrFamily to>() {
          YCbCr420Image<uint8_t, to> converted;
          convertYCbCrFamily<uint8_t, to, family>(converted, image);
          return writePlanar420<to>(converted, timestamp);
        };
        switch(target) {
          case YCbCrFamily::BT601: return via.template operator()<YCbCrFamily::BT601>();
          case YCbCrFamily::BT709: return via.template operator()<YCbCrFamily::BT709>();
          case YCbCrFamily::BT601Limited: return via.template operator()<YCbCrFamily::BT601Limited>();
          case YCbCrFamily::BT709Limited: return via.template operator()<YCbCrFamily::BT709Limited>();
        }
      }
    } else if(mImpl->outputBt709 != bt709) {
      // swscale can't change a YCbCr image's matrix: convert to the output's in RAVL2, keeping the range.
      constexpr YCbCrFamily other = bt709 ? (sourceFullRange ? YCbCrFamily::BT601 : YCbCrFamily::BT601Limited)
                                          : (sourceFullRange ? YCbCrFamily::BT709 : YCbCrFamily::BT709Limited);
      YCbCr420Image<uint8_t, other> converted;
      convertYCbCrFamily<uint8_t, other, family>(converted, image);
      return writePlanar420<other>(converted, timestamp);
    }
    auto y = planePixels(image.template plane<0>().data());
    // Chroma as the encoder wants it: (height/2) x (width/2), sample (i, j) covering luma (2i, 2j). Taken through
    // the plane's own coordinate mapping, so an image whose range starts on an odd row or column (whose chroma
    // plane has an extra partial sample) isn't skewed, as packing the plane as it is did.
    auto chroma = [&image, width, height](const auto &plane) {
      using PlaneT = std::remove_cvref_t<decltype(plane)>;
      const auto minIndex = image.range().min();
      const int cw = width / 2;
      const int ch = height / 2;
      std::vector<uint8_t> out(static_cast<std::size_t>(cw) * static_cast<std::size_t>(ch) + AV_INPUT_BUFFER_PADDING_SIZE);
      for(int i = 0; i < ch; ++i)
        for(int j = 0; j < cw; ++j)
          out[static_cast<std::size_t>(i * cw + j)] = plane.data()[PlaneT::scale_type::masterToPlane(Index<2>(minIndex[0] + 2 * i, minIndex[1] + 2 * j))];
      return out;
    };
    auto u = chroma(image.template plane<1>());
    auto v = chroma(image.template plane<2>());
    if(av_frame_make_writable(mImpl->videoFrame.get()) < 0)
      return false;
    if(videoConverter(*mImpl, width, height, AV_PIX_FMT_YUV420P, sourceFullRange, bt709) == nullptr) {
      SPDLOG_ERROR("FFmpeg could not create a pixel format converter");
      return false;
    }
    const uint8_t *sourceData[4] {y.data(), u.data(), v.data(), nullptr};
    const int sourceStride[4] {width, width / 2, width / 2, 0};
    const int rows = sws_scale(mImpl->videoScaler.get(), sourceData, sourceStride, 0, height,
                               mImpl->videoFrame->data, mImpl->videoFrame->linesize);
    if(rows != height)
      return false;
    mImpl->videoFrame->pts = videoPts(*mImpl, timestamp);
    return encodeFrame(*mImpl, mImpl->videoCodec.get(), mImpl->videoStream, mImpl->videoFrame.get());
  }

  bool FfmpegMediaWriter::writeVideo(const YUV420Image<uint8_t> &image, std::optional<MediaTime> timestamp)
  {
    return writePlanar420<YCbCrFamily::BT601>(image, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT709> &image, std::optional<MediaTime> timestamp)
  {
    return writePlanar420<YCbCrFamily::BT709>(image, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited> &image, std::optional<MediaTime> timestamp)
  {
    return writePlanar420<YCbCrFamily::BT601Limited>(image, timestamp);
  }

  bool FfmpegMediaWriter::writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> &image, std::optional<MediaTime> timestamp)
  {
    return writePlanar420<YCbCrFamily::BT709Limited>(image, timestamp);
  }

  bool FfmpegMediaWriter::writeAudioFloat(const Array<float, 2> &audio, std::optional<MediaTime> timestamp, int sampleRate)
  {
    const auto range = audio.range();
    const auto dimensions = range.size();
    const int samples = dimensions[0];
    const int channels = dimensions[1];
    if(samples <= 0 || channels <= 0)
      return false;
    // Checks the channel count against the encoder on every chunk, not just the first.
    if(!initializeAudio(channels, sampleRate))
      return false;
    std::vector<float> packed(static_cast<std::size_t>(samples) * static_cast<std::size_t>(channels));
    std::size_t offset = 0;
    for(int sample = range.min(0); sample <= range.max(0); ++sample) {
      for(int channel = range.min(1); channel <= range.max(1); ++channel)
        packed[offset++] = audio(sample, channel);
    }
    const uint8_t *input[1] {reinterpret_cast<const uint8_t *>(packed.data())};
    return encodeAudioSamples(*mImpl, input, samples, timestamp, sampleRate);
  }

  bool FfmpegMediaWriter::writeAudioInt16(const Array<int16_t, 2> &audio, std::optional<MediaTime> timestamp, int sampleRate)
  {
    const auto range = audio.range();
    const auto dimensions = range.size();
    const int samples = dimensions[0];
    const int channels = dimensions[1];
    if(samples <= 0 || channels <= 0)
      return false;
    // Checks the channel count against the encoder on every chunk, not just the first.
    if(!initializeAudio(channels, sampleRate))
      return false;
    std::vector<float> packed(static_cast<std::size_t>(samples) * static_cast<std::size_t>(channels));
    std::size_t offset = 0;
    for(int sample = range.min(0); sample <= range.max(0); ++sample) {
      for(int channel = range.min(1); channel <= range.max(1); ++channel)
        packed[offset++] = static_cast<float>(audio(sample, channel)) / 32768.0f;
    }
    const uint8_t *input[1] {reinterpret_cast<const uint8_t *>(packed.data())};
    return encodeAudioSamples(*mImpl, input, samples, timestamp, sampleRate);
  }

  bool FfmpegMediaWriter::writeFrame(const Frame &frame)
  {
    if(!frame.isValid())
      return false;
    const auto timestamp = std::optional<MediaTime>(frame.timestamp());
    const std::any data = frame.frameData();
    if(frame.dataType() == typeid(Array<PixelRGB8, 2>))
      return writeVideo(std::any_cast<const Array<PixelRGB8, 2> &>(data), timestamp);
    if(frame.dataType() == typeid(Array<PixelBGR8, 2>))
      return writeVideo(std::any_cast<const Array<PixelBGR8, 2> &>(data), timestamp);
    if(frame.dataType() == typeid(YUV420Image<uint8_t>))
      return writeVideo(std::any_cast<const YUV420Image<uint8_t> &>(data), timestamp);
    if(frame.dataType() == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT709>))
      return writeVideo(std::any_cast<const YCbCr420Image<uint8_t, YCbCrFamily::BT709> &>(data), timestamp);
    if(frame.dataType() == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>))
      return writeVideo(std::any_cast<const YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited> &>(data), timestamp);
    if(frame.dataType() == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>))
      return writeVideo(std::any_cast<const YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> &>(data), timestamp);
    if(frame.dataType() == typeid(Array<uint16_t, 2>))
      return writeVideo(std::any_cast<const Array<uint16_t, 2> &>(data), timestamp);
    if(frame.dataType() == typeid(Array<uint8_t, 2>))
      return writeVideo(std::any_cast<const Array<uint8_t, 2> &>(data), timestamp);
    if(frame.dataType() == typeid(Array<PixelI8, 2>)) {
      // 8-bit grey as read back from a grey video.
      const auto &grey = std::any_cast<const Array<PixelI8, 2> &>(data);
      Array<uint8_t, 2> plain(grey.range());
      for(int r : grey.range(0))
        for(int c : grey.range(1))
          plain[r][c] = grey[r][c].template get<ImageChannel::Intensity>();
      return writeVideo(plain, timestamp);
    }
    if(frame.dataType() == typeid(AudioChunk<float>))
      return writeAudio(std::any_cast<const AudioChunk<float> &>(data), timestamp);
    if(frame.dataType() == typeid(AudioChunk<int16_t>))
      return writeAudio(std::any_cast<const AudioChunk<int16_t> &>(data), timestamp);
    if(auto converted = frame.castOpt<Array<PixelRGB8, 2>>())
      return writeVideo(*converted, timestamp);
    SPDLOG_ERROR("FFmpeg writer does not support frame data type {}", typeName(frame.dataType()));
    return false;
  }

  bool FfmpegMediaWriter::close() noexcept
  {
    if(!mImpl || mImpl->closed)
      return true;
    bool success = true;
    if(mImpl->videoInitialized) {
      if(!encodeFrame(*mImpl, mImpl->videoCodec.get(), mImpl->videoStream, nullptr))
        success = false;
    }
    if(mImpl->audioInitialized) {
      for(;;) {
        const int outSamples = swr_get_out_samples(mImpl->audioResampler.get(), 0);
        if(outSamples <= 0)
          break;
        AVFramePtr converted(av_frame_alloc());
        if(!converted) {
          success = false;
          break;
        }
        converted->format = mImpl->audioCodec->sample_fmt;
        converted->sample_rate = mImpl->audioCodec->sample_rate;
        converted->nb_samples = outSamples;
        av_channel_layout_copy(&converted->ch_layout, &mImpl->audioCodec->ch_layout);
        int result = av_frame_get_buffer(converted.get(), 0);
        if(result >= 0)
          result = swr_convert(mImpl->audioResampler.get(), converted->extended_data, outSamples, nullptr, 0);
        if(result < 0) {
          SPDLOG_ERROR("FFmpeg could not flush the audio resampler: {}", ffmpegError(result));
          success = false;
          break;
        }
        if(result == 0) {
          break;
        }
        if(av_audio_fifo_realloc(mImpl->audioFifo.get(), av_audio_fifo_size(mImpl->audioFifo.get()) + result) < 0
           || av_audio_fifo_write(mImpl->audioFifo.get(), reinterpret_cast<void **>(converted->extended_data), result) != result)
          success = false;
        if(!success)
          break;
      }
      const int frameSize = mImpl->audioCodec->frame_size > 0 ? mImpl->audioCodec->frame_size : av_audio_fifo_size(mImpl->audioFifo.get());
      const int remaining = av_audio_fifo_size(mImpl->audioFifo.get());
      if(remaining > 0) {
        AVFramePtr frame(av_frame_alloc());
        if(!frame) {
          success = false;
        } else {
          frame->format = mImpl->audioCodec->sample_fmt;
          frame->sample_rate = mImpl->audioCodec->sample_rate;
          // Codecs that take a short last frame get just the samples left; others are padded with silence.
          const bool smallLastFrame = (mImpl->audioEncoder->capabilities & (AV_CODEC_CAP_SMALL_LAST_FRAME | AV_CODEC_CAP_VARIABLE_FRAME_SIZE)) != 0;
          frame->nb_samples = smallLastFrame ? remaining : std::max(frameSize, remaining);
          av_channel_layout_copy(&frame->ch_layout, &mImpl->audioCodec->ch_layout);
          int result = av_frame_get_buffer(frame.get(), 0);
          if(result >= 0) {
            av_samples_set_silence(frame->extended_data, 0, frame->nb_samples, mImpl->audioChannels,
                                   mImpl->audioCodec->sample_fmt);
            const int read = av_audio_fifo_read(mImpl->audioFifo.get(), reinterpret_cast<void **>(frame->extended_data), remaining);
            frame->pts = mImpl->audioPts;
            mImpl->audioPts += frame->nb_samples;
            if(read != remaining || !encodeFrame(*mImpl, mImpl->audioCodec.get(), mImpl->audioStream, frame.get()))
              success = false;
          } else {
            success = false;
          }
        }
      }
      if(!encodeFrame(*mImpl, mImpl->audioCodec.get(), mImpl->audioStream, nullptr))
        success = false;
    }
    if(mImpl->audioExpected && !mImpl->audioInitialized) {
      // Audio was declared but none came (and no rate was given to set it up at open): write without it.
      SPDLOG_WARN("FFmpeg writer for '{}': no audio was written; the file has no audio stream", mImpl->path);
      mImpl->audioExpected = false;
    }
    if(mImpl->headerWritten) {
      const int result = av_write_trailer(mImpl->format);
      if(result < 0) {
        SPDLOG_ERROR("FFmpeg could not write the trailer for '{}': {}", mImpl->path, ffmpegError(result));
        success = false;
      }
    } else if(mImpl->videoInitialized) {
      if(!writeHeaderIfReady(*mImpl))
        success = false;
      if(mImpl->headerWritten && av_write_trailer(mImpl->format) < 0)
        success = false;
    } else {
      SPDLOG_WARN("FFmpeg writer for '{}' was closed before a video frame was written", mImpl->path);
      success = false;
    }
    mImpl->closed = true;
    return success;
  }

} // namespace Ravl2::Video