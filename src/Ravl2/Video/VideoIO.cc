//
// Created by charles galambos on 12/09/2025.
//

#include <cmath>
#include <algorithm>
#include <spdlog/spdlog.h>
#include <limits>
#include <stdexcept>
#include "Ravl2/Video/AudioChunk.hh"
#include "Ravl2/IO/TypeConverter.hh"
#include "Ravl2/IO/InputFormat.hh"
#include "Ravl2/IO/OutputFormat.hh"
#include "Ravl2/IO/StreamInput.hh"            // For StreamInputCall
#include "Ravl2/Video/FfmpegMediaContainer.hh" // FFmpeg media container implementation
#include "Ravl2/Video/StreamIterator.hh"       // Generic stream iterator API
#include "Ravl2/Video/VideoTypes.hh"           // VideoErrorCode / MediaTime
#include "Ravl2/Video/VideoIO.hh"              // initIO()
#include "Ravl2/Pixel/PixelPlane.hh"           // Planar image types (YUV/RGB)
#include "Ravl2/Pixel/Colour.hh"               // Colour conversions & registration
#if defined(HAVE_FFMPEG)
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/LatestFrameReader.hh"
#include "Ravl2/Video/ReadAheadIterator.hh"
#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/NetworkStream.hh"
#include "Ravl2/Video/TimedImage.hh"
#include "Ravl2/IO/Attributes.hh"
#include "Ravl2/Video/V4L2Controls.hh"
#include "Ravl2/Video/V4L2RawCapture.hh"
#include "Ravl2/Video/AVFoundationCapture.hh"
#include <fmt/format.h>
#endif

namespace Ravl2::Video
{
  void initIO()
  {
    Ravl2::initColourConversion();
    Ravl2::initPlaneConversion();
  }

  namespace
  {
    //! Frames from a file's iterator at RavlIO stream positions: a position is a frame index, so a stream can be
    //! read again from the start (begin()) or from any frame. (Positions were ignored: a second pass carried on
    //! from wherever the first stopped.) Live devices can't seek and ignore positions.
    detail::PositionedFrameSourceT positionedFrameSource(std::shared_ptr<StreamIterator> iterator)
    {
      struct State {
        std::shared_ptr<StreamIterator> iterator;
        std::int64_t index = 0;// index of the iterator's current frame
        bool ended = false;
      };
      auto state = std::make_shared<State>(State {std::move(iterator)});
      return [state](std::streampos &pos) -> std::shared_ptr<Frame> {
        if (pos != streamPosEnd())
        {
          const auto want = static_cast<std::int64_t>(pos);
          if (want != state->index)
          {
            const auto result = want == 0 ? state->iterator->reset() : state->iterator->seekToIndex(want);
            state->index = want;
            state->ended = !result.isSuccess();
            if (!result.isSuccess() && result.error() != VideoErrorCode::EndOfStream)
              SPDLOG_WARN("Video: can't go to frame {}: {}", want, toString(result.error()));
          }
        }
        if (state->ended || !state->iterator->currentFrame())
          return nullptr;
        std::shared_ptr<Frame> frame = state->iterator->currentFrame();
        const auto result = state->iterator->next();
        if (!result.isSuccess())
        {
          state->ended = true;
          if (result.error() != VideoErrorCode::EndOfStream)
            SPDLOG_WARN("Video: stream ended with error {}", toString(result.error()));
        }
        ++state->index;
        if (pos != streamPosEnd())
          pos = std::streampos(state->index);
        return frame;
      };
    }

    //! Build a plan delivering ImageT frames from 'makeNextFrame()' (called once, when the plan is certain) as
    //! the requested target: ImageT itself, an image type ImageT converts to, or TimedImage<X>.
    template <typename ImageT>
    std::optional<StreamInputPlan> makePlanFromSource(const ProbeInputContext &ctx,
                                                      const std::function<detail::PositionedFrameSourceT()> &makeNextFrame)
    {
      // Timestamped target, TimedImage<X>: convert the image to X and keep each frame's time and id.
      if (const auto *timed = findTimedImageType(ctx.mTargetType))
      {
        std::function<std::any(std::any)> convertImage;
        float loss = 1.0f;
        if (*timed->image != typeid(ImageT))
        {
          auto chain = typeConverterMap().find(*timed->image, typeid(ImageT));
          if (!chain) {
            if (ctx.mVerbose)
              SPDLOG_INFO("FFmpeg: No conversion from {} for timed target {}", typeName(typeid(ImageT)), typeName(ctx.mTargetType));
            return std::nullopt;
          }
          loss = chain->conversionLoss();
          convertImage = *chain;
        }
        return StreamInputPlan{timed->makeStream(makeNextFrame(), std::move(convertImage)), {}, loss};
      }

      // Find conversion chain only if the caller requested a different target type.
      std::optional<ConversionChain> convChain;
      if (ctx.mTargetType != typeid(ImageT))
      {
        convChain = typeConverterMap().find(ctx.mTargetType, typeid(ImageT));
        if (!convChain)
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: No conversion from {} to requested {}", typeName(typeid(ImageT)), typeName(ctx.mTargetType));
          }
          return std::nullopt; // Can't satisfy requested type with this base.
        }
      }

      // Yield frames' images as ImageT, at the stream position asked for.
      auto stream = std::make_shared<StreamInputCall<ImageT>>(
        [frames = makeNextFrame()](std::streampos &pos) -> std::optional<ImageT>
        {
          auto vf = std::dynamic_pointer_cast<FrameData<ImageT>>(frames(pos));
          if (!vf)
            return std::nullopt;
          return vf->data();
        });

      if (ctx.mVerbose)
      {
        SPDLOG_INFO("FFmpeg: Plan created underlying {} -> target {} (loss {})",
                    typeName(typeid(ImageT)), typeName(ctx.mTargetType),
                    convChain ? convChain->conversionLoss() : 1.0f);
      }

      if (convChain)
        return StreamInputPlan{stream, *convChain, convChain->conversionLoss()};
      return StreamInputPlan{stream, {}, 1.0f};
    }

    // ---- Audio: AudioChunk<T> through RavlIO ----

    bool isAudioChunkType(const std::type_info &type)
    {
      return type == typeid(AudioChunk<float>) || type == typeid(AudioChunk<int16_t>) || type == typeid(AudioChunk<int32_t>)
             || type == typeid(AudioChunk<uint8_t>) || type == typeid(AudioChunk<double>);
    }

    //! A sample as float in [-1, 1).
    template <typename SampleT>
    float sampleToFloat(SampleT v)
    {
      if constexpr(std::is_same_v<SampleT, uint8_t>)
        return (float(v) - 128.0f) / 128.0f;
      else if constexpr(std::is_same_v<SampleT, int16_t>)
        return float(v) / 32768.0f;
      else if constexpr(std::is_same_v<SampleT, int32_t>)
        return float(double(v) / 2147483648.0);
      else
        return float(v);
    }

    //! Change an audio chunk's sample type, keeping its rate and time.
    template <typename ToT, typename FromT>
    AudioChunk<ToT> convertAudioChunk(AudioChunk<FromT> in)
    {
      const auto &src = in.data();
      Array<ToT, 2> out(src.range(), uninitialised);
      for (int s : src.range(0))
        for (int c : src.range(1)) {
          const float v = sampleToFloat(src(s, c));
          if constexpr(std::is_same_v<ToT, float>)
            out(s, c) = v;
          else
            out(s, c) = ToT(std::lround(std::clamp(v, -1.0f, 32767.0f / 32768.0f) * 32768.0f));
        }
      return AudioChunk<ToT>(std::move(out), in.sampleRate(), in.startTime());
    }

    [[maybe_unused]] bool g_regAudio1 = registerConversion(convertAudioChunk<float, int16_t>, 1.0f);
    [[maybe_unused]] bool g_regAudio2 = registerConversion(convertAudioChunk<float, int32_t>, 0.9f);
    [[maybe_unused]] bool g_regAudio3 = registerConversion(convertAudioChunk<float, uint8_t>, 1.0f);
    [[maybe_unused]] bool g_regAudio4 = registerConversion(convertAudioChunk<float, double>, 0.95f);
    [[maybe_unused]] bool g_regAudio5 = registerConversion(convertAudioChunk<int16_t, float>, 0.9f);

    //! Audio chunks from an audio stream's iterator, as the requested AudioChunk type.
    template <typename SampleT>
    std::optional<StreamInputPlan> makeAudioPlanForType(const ProbeInputContext &ctx, const std::shared_ptr<StreamIterator> &iterator)
    {
      using ChunkT = AudioChunk<SampleT>;
      if (iterator->dataType() != typeid(ChunkT))
        return std::nullopt;
      std::optional<ConversionChain> convChain;
      if (ctx.mTargetType != typeid(ChunkT)) {
        convChain = typeConverterMap().find(ctx.mTargetType, typeid(ChunkT));
        if (!convChain)
          return std::nullopt;
      }
      auto stream = std::make_shared<StreamInputCall<ChunkT>>(
        [frames = positionedFrameSource(iterator)](std::streampos &pos) -> std::optional<ChunkT> {
          auto chunk = std::dynamic_pointer_cast<FrameData<ChunkT>>(frames(pos));
          if (!chunk)
            return std::nullopt;
          return chunk->data();
        });
      if (convChain)
        return StreamInputPlan {stream, *convChain, convChain->conversionLoss()};
      return StreamInputPlan {stream, {}, 1.0f};
    }

    std::optional<StreamInputPlan> buildFfmpegAudioPlan(const ProbeInputContext &ctx, const std::shared_ptr<StreamIterator> &iterator)
    {
      if (auto p = makeAudioPlanForType<float>(ctx, iterator)) return p;
      if (auto p = makeAudioPlanForType<int16_t>(ctx, iterator)) return p;
      if (auto p = makeAudioPlanForType<int32_t>(ctx, iterator)) return p;
      if (auto p = makeAudioPlanForType<uint8_t>(ctx, iterator)) return p;
      if (auto p = makeAudioPlanForType<double>(ctx, iterator)) return p;
      return std::nullopt;
    }

    // A plan for frames of 'type' (every type the FFmpeg iterator can deliver; see planVideo() in
    // FfmpegMultiStreamIterator.cc) from 'makeNextFrame()'. Planar YCbCr comes in the source's family.
    std::optional<StreamInputPlan> buildVideoPlanFromSource(const ProbeInputContext &ctx, const std::type_info &type,
                                                            const std::function<detail::PositionedFrameSourceT()> &makeNextFrame)
    {
      std::optional<StreamInputPlan> plan;
      bool known = false;
      auto tryType = [&]<typename ImageT>() {
        if (!known && type == typeid(ImageT)) {
          known = true;
          plan = makePlanFromSource<ImageT>(ctx, makeNextFrame);
        }
      };
      tryType.template operator()<YUV420Image<uint8_t>>();
      tryType.template operator()<YCbCr420Image<uint8_t, YCbCrFamily::BT709>>();
      tryType.template operator()<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>();
      tryType.template operator()<YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>>();
      tryType.template operator()<YUV420Image<uint16_t>>();
      tryType.template operator()<YCbCr420Image<uint16_t, YCbCrFamily::BT709>>();
      tryType.template operator()<YCbCr420Image<uint16_t, YCbCrFamily::BT601Limited>>();
      tryType.template operator()<YCbCr420Image<uint16_t, YCbCrFamily::BT709Limited>>();
      tryType.template operator()<YUV422Image<uint8_t>>();
      tryType.template operator()<YCbCr422Image<uint8_t, YCbCrFamily::BT709>>();
      tryType.template operator()<YCbCr422Image<uint8_t, YCbCrFamily::BT601Limited>>();
      tryType.template operator()<YCbCr422Image<uint8_t, YCbCrFamily::BT709Limited>>();
      tryType.template operator()<YUV444Image<uint8_t>>();
      tryType.template operator()<YCbCr444Image<uint8_t, YCbCrFamily::BT709>>();
      tryType.template operator()<YCbCr444Image<uint8_t, YCbCrFamily::BT601Limited>>();
      tryType.template operator()<YCbCr444Image<uint8_t, YCbCrFamily::BT709Limited>>();
      tryType.template operator()<Array<PixelRGB8,2>>();
      tryType.template operator()<Array<PixelRGBA8,2>>();
      tryType.template operator()<Array<PixelYUYV8,2>>();
      tryType.template operator()<Array<PixelUYVY8,2>>();
      tryType.template operator()<Array<PixelI8,2>>();
      tryType.template operator()<Array<uint16_t,2>>();
      if (!known && ctx.mVerbose)
        SPDLOG_WARN("FFmpeg: Unhandled base frame type '{}'", typeName(type));
      return plan;
    }

    // Try a list of known planar / packed image representations.
    std::optional<StreamInputPlan> buildFfmpegVideoPlan(const ProbeInputContext &ctx,
                                                        const std::shared_ptr<MediaContainer> &/*container*/,
                                                        const std::shared_ptr<StreamIterator> &iterator,
                                                        bool latestOnly = false)
    {
      if(ctx.mVerbose) {
        SPDLOG_INFO("FFmpeg: Building video plan for iterator type {} ",Ravl2::typeName(iterator->dataType()));
      }
      // Load hint "readAhead": frames read ahead on a background thread (ReadAheadIterator); 0, the default, reads
      // on the caller's thread.
      std::size_t readAhead = 0;
      if (ctx.mFormatHint.contains("readAhead")) {
        const auto &value = ctx.mFormatHint["readAhead"];
        if (!value.is_number_integer() || value.get<int64_t>() < 0)
          throw std::invalid_argument("Load hint 'readAhead' must be a whole number, 0 or more");
        readAhead = value.get<std::size_t>();
      }
      // The source of frames, made only once the plan is certain (latest and read-ahead modes start a thread).
      auto makeNextFrame = [&iterator, latestOnly, readAhead]() -> detail::PositionedFrameSourceT {
        if (latestOnly) {
          // Live capture: a background thread keeps only the newest frame, so a slow reader gets the latest
          // image rather than a backlog. The reader (and its thread) lives as long as the stream.
          // Intra-only video (MJPEG, raw YUYV): the thread only reads, and next() decodes the frame it takes,
          // so a camera at 30 fps read 4 times a second costs 4 decodes a second, not 30.
          if (auto ffmpeg = std::dynamic_pointer_cast<FfmpegMultiStreamIterator>(iterator); ffmpeg && ffmpeg->canDeferDecode()) {
            LatestFrameReader::PendingSourceT source = [ffmpeg, first = ffmpeg->currentFrame(), ended = false]() mutable -> LatestFrameReader::PendingFrameT {
              if (first)// Decoded when the iterator was made.
                return [frame = std::exchange(first, nullptr)]() { return frame; };
              if (ended)
                return {};
              auto pending = FfmpegMultiStreamIterator::readPending(ffmpeg);
              if (!pending.isSuccess()) {
                ended = true;
                if (pending.error() != VideoErrorCode::EndOfStream)
                  SPDLOG_WARN("Capture ended with error {}", toString(pending.error()));
                return {};
              }
              return pending.value();
            };
            auto reader = std::make_shared<LatestFrameReader>(LatestFrameReader::DecodeWhenTaken {}, std::move(source));
            return [reader](std::streampos &) { return reader->next(); };
          }
          auto reader = std::make_shared<LatestFrameReader>(iterator);
          return [reader](std::streampos &) { return reader->next(); };
        }
        if (readAhead > 0)
          return positionedFrameSource(std::make_shared<ReadAheadIterator>(iterator, readAhead));
        return positionedFrameSource(iterator);
      };
      return buildVideoPlanFromSource(ctx, iterator->dataType(), makeNextFrame);
    }

    // Register FFmpeg-based video input loader (similar style to OpenCV/ImageIO.cc video handlers).
    // Priority kept modest (-2) so that specialised handlers can override if needed.
    [[maybe_unused]] bool g_regFfmpegVideo = inputFormatMap().add(std::make_shared<InputFormatCall>(
      "FFmpeg",
      "mp4,mov,m4v,avi,mkv,webm,nut,flv,ts,mpg,mpeg,h264,264,h265,265,hevc,y4m,wav,mp3,m4a,aac,flac,ogg,opus",
      "file",
      -2,
      [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan>
      {
        if (ctx.mVerbose) {
          SPDLOG_INFO("FFmpeg: probing '{}' target {}", ctx.mFilename, typeName(ctx.mTargetType));
        }

        // Attempt open.
        // Load hint "hwDecode": "auto" (default: NVDEC where available) or "none" (software only).
        FfmpegMediaContainer::FileOptions fileOptions;
        if (ctx.mFormatHint.contains("hwDecode")) {
          const auto &value = ctx.mFormatHint["hwDecode"];
          if (value.is_boolean())
            fileOptions.hardwareDecode = value.get<bool>();
          else if (value.is_string() && (value.get<std::string>() == "auto" || value.get<std::string>() == "none"))
            fileOptions.hardwareDecode = value.get<std::string>() == "auto";
          else
            throw std::invalid_argument("Load hint 'hwDecode' must be \"auto\" or \"none\"");
        }
        // Load hint "decodeThreads": threads per software decoder (0, the default: FFmpeg's choice, one per core).
        if (ctx.mFormatHint.contains("decodeThreads")) {
          const auto &value = ctx.mFormatHint["decodeThreads"];
          if (!value.is_number_integer() || value.get<int>() < 0)
            throw std::invalid_argument("Load hint 'decodeThreads' must be a whole number, 0 or more");
          fileOptions.decodeThreads = value.get<int>();
        }
        // Load hint "stepBackFrames": the most decoded frames previous() keeps (see FileOptions).
        if (ctx.mFormatHint.contains("stepBackFrames")) {
          const auto &value = ctx.mFormatHint["stepBackFrames"];
          if (!value.is_number_integer() || value.get<int64_t>() < 0)
            throw std::invalid_argument("Load hint 'stepBackFrames' must be a whole number, 0 or more");
          fileOptions.stepBackFrames = value.get<std::size_t>();
        }
        // Load hint "frameIndex": true indexes every frame's time, so seeking to frame n is exact (see FileOptions).
        if (ctx.mFormatHint.contains("frameIndex")) {
          const auto &value = ctx.mFormatHint["frameIndex"];
          if (!value.is_boolean())
            throw std::invalid_argument("Load hint 'frameIndex' must be true or false");
          fileOptions.frameIndex = value.get<bool>();
        }
        // Asked for RGB8 (or timestamped RGB8): let swscale convert, in one SIMD pass with the file's matrix,
        // rather than delivering YCbCr for RAVL2 to convert pixel by pixel.
        {
          const auto *timed = findTimedImageType(ctx.mTargetType);
          const std::type_info &image = timed ? *timed->image : ctx.mTargetType;
          fileOptions.deliverRgb = image == typeid(Array<PixelRGB8, 2>);
        }
        auto openRes = FfmpegMediaContainer::openFile(ctx.mFilename, fileOptions);
        if (!openRes.isSuccess())
        {
          if (ctx.mVerbose) {
            SPDLOG_DEBUG("FFmpeg: openFile failed code {}", static_cast<int>(openRes.error()));
          }
          return std::nullopt; // Allow other formats to try.
        }
        auto container = std::static_pointer_cast<MediaContainer>(openRes.value());

        // Frames asked for: every video and audio stream, in time order, each frame as decoded.
        if (ctx.mTargetType == typeid(std::shared_ptr<Frame>))
        {
          std::vector<std::size_t> streams;
          for (std::size_t i = 0; i < container->streamCount(); ++i)
            if (container->streamType(i) == StreamType::Video || container->streamType(i) == StreamType::Audio)
              streams.push_back(i);
          if (streams.empty())
            return std::nullopt;
          auto iterRes = container->createIterator(streams);
          if (!iterRes.isSuccess())
            return std::nullopt;
          auto stream = std::make_shared<StreamInputCall<std::shared_ptr<Frame>>>(
            [frames = positionedFrameSource(iterRes.value())](std::streampos &pos) -> std::optional<std::shared_ptr<Frame>> {
              auto frame = frames(pos);
              if (!frame)
                return std::nullopt;
              return frame;
            });
          return StreamInputPlan {stream, {}, 1.0f};
        }

        // Audio asked for (AudioChunk<T>): the first audio stream. Otherwise the first video stream.
        const bool wantAudio = isAudioChunkType(ctx.mTargetType);
        const StreamType wantType = wantAudio ? StreamType::Audio : StreamType::Video;
        std::size_t vIndex = container->streamCount();
        for (std::size_t i = 0; i < container->streamCount(); ++i)
        {
          if (container->streamType(i) == wantType) { vIndex = i; break; }
        }
        if (vIndex == container->streamCount())
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: no {} stream in '{}'", wantAudio ? "audio" : "video", ctx.mFilename);
          }
          return std::nullopt; // Not our case.
        }

        auto iterRes = container->createIterator(vIndex);
        if (!iterRes.isSuccess())
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: createIterator failed code {}", static_cast<int>(iterRes.error()));
          }
          return std::nullopt;
        }
        auto iterator = iterRes.value();

        // Build plan around iterator & initial frame.
        auto plan = wantAudio ? buildFfmpegAudioPlan(ctx, iterator) : buildFfmpegVideoPlan(ctx, container, iterator);
        if (!plan)
        {
          if (ctx.mVerbose)
            SPDLOG_INFO("FFmpeg: unable to build plan for '{}' (frame type {})", ctx.mFilename, typeName(iterator->dataType()));
          return std::nullopt;
        }
        if (ctx.mVerbose)
          SPDLOG_INFO("FFmpeg: plan ready for '{}'", ctx.mFilename);
        return plan;
      }
    ));


    //! True if a reader of 'target' wants colour pixels (RGB, BGR, with or without alpha, or timestamped ones), so
    //! a live source should deliver RGB where that's cheaper than its own format.
    bool readerWantsRgb(const std::type_info &target)
    {
      const auto *timed = findTimedImageType(target);
      const std::type_index image = timed != nullptr ? std::type_index(*timed->image) : std::type_index(target);
      return image == typeid(Array<PixelRGB8, 2>) || image == typeid(Array<PixelBGR8, 2>) || image == typeid(Array<PixelRGBA8, 2>)
             || image == typeid(Array<PixelBGRA8, 2>);
    }

        // Live capture: camera://<device>[?size=WxH&fps=N&format=NAME&latest=1]; see CaptureDevices.md.
    // Priority 0, above OpenCV's camera handler (-1), so device paths, indices and options all come here first;
    // OpenCV remains the fallback for a bare index when FFmpeg can't open the device.
    [[maybe_unused]] bool g_regFfmpegCapture = inputFormatMap().add(std::make_shared<InputFormatCall>(
      "FFmpegCapture",
      "",
      "camera",
      0,
      [](const ProbeInputContext &ctx) -> std::optional<StreamInputPlan>
      {
        if (ctx.mVerbose) {
          SPDLOG_INFO("FFmpeg: probing '{}' target {}", ctx.mFilename, typeName(ctx.mTargetType));
        }

        // Malformed options throw std::invalid_argument naming the option.
        CaptureRequest request = parseCaptureUrl(ctx.mFilename);
        // camera://serial=...: choose the camera by identity (throws, listing the attached cameras, unless
        // exactly one matches).
        if (!request.selector.empty())
          request.device.devicePath = resolveCaptureDevice(request.selector, listCaptureDevices());
        // A depth node (role=depth) without a format: its raw depth (Z16).
        if (request.selector.role == CaptureRole::Depth && request.device.pixelFormat.empty())
          request.device.pixelFormat = "z16";
        // A reader wanting colour pixels (RGB, BGR, with or without alpha, or timestamped ones): MJPEG is decoded
        // straight to RGB, and macOS cameras hand over BGRA, which is cheaper than converting their 4:2:0.
        request.device.preferRgb = readerWantsRgb(ctx.mTargetType);
        const DeviceParameters &params = request.device;
        const bool requested = params.width > 0 || params.frameRate > 0 || !params.pixelFormat.empty();

        // Check the request against what the device offers before opening, so a refusal names the option.
        const auto modes = listCaptureModes(params.devicePath);
        if (requested) {
          if (auto refusal = checkCaptureRequest(modes, params))
            throw std::invalid_argument(*refusal);
        }

        // Device controls (V4L2, on Linux): set those the URL gives before streaming starts, and keep them on
        // the stream, where stream.attributes() reaches them.
        std::shared_ptr<Attributes> controls;
        try {
          controls = openV4L2Attributes(params.devicePath);
        } catch (const std::exception &e) {
          if (!request.settings.empty())
            throw std::invalid_argument(fmt::format("Capture device '{}': can't set '{}': {}", params.devicePath, request.settings.front().first, e.what()));
          if (ctx.mVerbose)
            SPDLOG_INFO("FFmpeg: no controls for '{}': {}", params.devicePath, e.what());
        }
        if (!request.settings.empty())
        {
          if (!controls)
            throw std::invalid_argument(fmt::format("Unknown capture URL option '{}' (expected size, fps, format, latest or timeout; "
                                                    "device controls are only available on Linux)", request.settings.front().first));
          try {
            applyAttributeText(*controls, request.settings);
          } catch (const AttributeError &e) {
            if (e.reason() != AttributeError::Reason::Unknown)
              throw;
            throw std::invalid_argument(fmt::format("Unknown capture URL option '{}': not size, fps, format, latest or timeout, nor a control of '{}'. "
                                                    "It has:\n{}", e.name(), params.devicePath, describeAttributes(*controls)));
          }
        }
        // The capture mode, read-only, alongside the controls.
        auto withMode = [&controls](int width, int height, float frameRate, const std::string &format) {
          auto mode = std::make_shared<AttributeSet>();
          mode->add("width", {{"type", "integer"}, {"readOnly", true}, {"default", width}});
          mode->add("height", {{"type", "integer"}, {"readOnly", true}, {"default", height}});
          mode->add("frame_rate", {{"type", "number"}, {"readOnly", true}, {"default", frameRate}, {"x-unit", "Hz"}});
          mode->add("pixel_format", {{"type", "string"}, {"readOnly", true}, {"default", format}});
          return chainAttributes(mode, controls);
        };

        // Raw formats FFmpeg doesn't decode (RealSense Z16 depth, Y8I infrared): read the device directly.
        if (isRawCaptureFormat(params.pixelFormat))
        {
          auto raw = std::make_shared<V4L2RawCapture>(params);
          const bool latest = request.latestOnly;
          // A live device: positions are ignored.
          auto makeNextFrame = [raw, latest]() -> detail::PositionedFrameSourceT {
            if (!latest)
              return [raw](std::streampos &) { return raw->next(); };
            auto reader = std::make_shared<LatestFrameReader>(LatestFrameReader::FrameSourceT([raw]() { return raw->next(); }));
            return [reader](std::streampos &) { return reader->next(); };
          };
          std::optional<StreamInputPlan> plan = raw->dataType() == typeid(Array<uint16_t, 2>)
                                                  ? makePlanFromSource<Array<uint16_t, 2>>(ctx, makeNextFrame)
                                                  : makePlanFromSource<Array<uint8_t, 2>>(ctx, makeNextFrame);
          if (!plan)
            throw std::invalid_argument(fmt::format("Capture format {} gives {}, which doesn't convert to {}", params.pixelFormat,
                                                    typeName(raw->dataType()), typeName(ctx.mTargetType)));
          plan->mStream->setAttributes(withMode(raw->width(), raw->height(), params.frameRate, params.pixelFormat));
          return plan;
        }

        // macOS: AVFoundation directly, for the camera's own 4:2:0 output (FFmpeg can't set rates inside a
        // camera's range). RAVL2_MACOS_CAPTURE=ffmpeg uses FFmpeg's avfoundation input instead.
        if (useNativeMacCapture() && (params.pixelFormat.empty() || params.pixelFormat == "nv12" || params.pixelFormat == "bgra"))
        {
          auto camera = std::make_shared<AVFoundationCapture>(params);
          const bool latest = request.latestOnly;
          auto makeNextFrame = [camera, latest]() -> detail::PositionedFrameSourceT {
            if (!latest)
              return [camera](std::streampos &) { return camera->next(); };
            auto reader = std::make_shared<LatestFrameReader>(LatestFrameReader::FrameSourceT([camera]() { return camera->next(); }));
            return [reader](std::streampos &) { return reader->next(); };
          };
          std::optional<StreamInputPlan> plan;
          const auto &type = camera->dataType();
          if (type == typeid(Array<PixelRGB8, 2>))
            plan = makePlanFromSource<Array<PixelRGB8, 2>>(ctx, makeNextFrame);
          else if (type == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>))
            plan = makePlanFromSource<YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>>(ctx, makeNextFrame);
          else if (type == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>))
            plan = makePlanFromSource<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>(ctx, makeNextFrame);
          else if (type == typeid(YCbCr420Image<uint8_t, YCbCrFamily::BT709>))
            plan = makePlanFromSource<YCbCr420Image<uint8_t, YCbCrFamily::BT709>>(ctx, makeNextFrame);
          else
            plan = makePlanFromSource<YCbCr420Image<uint8_t, YCbCrFamily::BT601>>(ctx, makeNextFrame);
          if (!plan)
            throw std::invalid_argument(fmt::format("Camera gives {}, which doesn't convert to {}", typeName(type), typeName(ctx.mTargetType)));
          plan->mStream->setAttributes(withMode(camera->width(), camera->height(), camera->frameRate(),
                                                type == typeid(Array<PixelRGB8, 2>) ? "bgra" : "nv12"));
          return plan;
        }

        auto openRes = FfmpegMediaContainer::openDevice(params);
        if (!openRes.isSuccess())
        {
          if (requested) {
            // The device exists but didn't give what was asked for; don't let another handler silently ignore it.
            throw std::invalid_argument(fmt::format("Capture device '{}' couldn't be opened as requested ({}).{}", params.devicePath,
                                                    toString(openRes.error()),
                                                    modes.empty() ? std::string() : "\nIt offers:\n" + describeCaptureModes(modes)));
          }
          if (ctx.mVerbose)
            SPDLOG_INFO("FFmpeg: could not open capture device '{}': {}", params.devicePath, toString(openRes.error()));
          return std::nullopt; // Allow other handlers (OpenCV for an index) to try.
        }
        auto container = std::static_pointer_cast<MediaContainer>(openRes.value());

        // Find the first video stream.
        std::size_t vIndex = container->streamCount();
        for (std::size_t i = 0; i < container->streamCount(); ++i)
        {
          if (container->streamType(i) == StreamType::Video)
            { vIndex = i; break; }
        }
        if (vIndex == container->streamCount())
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: no video stream in '{}'", ctx.mFilename);
          }
          return std::nullopt; // Not our case.
        }

        auto iterRes = container->createIterator(vIndex);
        if (!iterRes.isSuccess())
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: createIterator failed code {}", static_cast<int>(iterRes.error()));
          }
          return std::nullopt;
        }
        auto iterator = iterRes.value();

        // Build plan around iterator & initial frame.
        auto plan = buildFfmpegVideoPlan(ctx, container, iterator, request.latestOnly);
        if (!plan)
        {
          if (ctx.mVerbose) {
            SPDLOG_INFO("FFmpeg: unable to build plan for '{}' (frame type {})", ctx.mFilename, typeName(iterator->dataType()));
          }
          return std::nullopt;
        }
        if (auto props = container->videoProperties(vIndex); props.isSuccess())
          plan->mStream->setAttributes(withMode(props.value().width, props.value().height, props.value().frameRate,
                                                props.value().pixelFormat));
        else
          plan->mStream->setAttributes(controls);
        if (ctx.mVerbose)
          SPDLOG_INFO("FFmpeg: plan ready for '{}'", ctx.mFilename);
        return plan;
      }
    ));

    // Live network streams: rtsp://, rtsps://, srt://, udp://, rtp://, rtmp://, rtmps://, with RAVL2's options after
    // '#' (see parseNetworkStreamUrl() and "Network streams" in CaptureDevices.md). Read as a camera is: no seeking,
    // no end but a failure, reconnecting when the stream drops.
    std::optional<StreamInputPlan> probeNetworkStream(const ProbeInputContext &ctx)
    {
      NetworkStreamRequest request = parseNetworkStreamUrl(ctx.mUrl);// throws std::invalid_argument for bad options
      request.stream.preferRgb = readerWantsRgb(ctx.mTargetType);
      if (ctx.mVerbose)
        SPDLOG_INFO("FFmpeg: opening network stream '{}'", ctx.mUrl.substr(0, ctx.mUrl.find('#')));
      auto reader = std::make_shared<NetworkStreamReader>(request);// throws std::runtime_error if it can't open
      const bool latest = request.latestOnly;
      auto makeNextFrame = [reader, latest]() -> detail::PositionedFrameSourceT {
        if (!latest)
          return [reader](std::streampos &) { return reader->next(); };
        // The reader thread may be waiting on the network: destroying the stream cancels the read.
        auto newest = std::make_shared<LatestFrameReader>(LatestFrameReader::FrameSourceT([reader]() { return reader->next(); }),
                                                          [reader]() { reader->cancel(); });
        return [newest](std::streampos &) { return newest->next(); };
      };
      auto plan = buildVideoPlanFromSource(ctx, reader->dataType(), makeNextFrame);
      if (!plan)
        throw std::invalid_argument(fmt::format("Network stream '{}' gives {}, which doesn't convert to {}", reader->name(),
                                                typeName(reader->dataType()), typeName(ctx.mTargetType)));
      const auto &properties = reader->videoProperties();
      auto attributes = std::make_shared<AttributeSet>();
      attributes->add("width", {{"type", "integer"}, {"readOnly", true}, {"default", properties.width}});
      attributes->add("height", {{"type", "integer"}, {"readOnly", true}, {"default", properties.height}});
      attributes->add("frame_rate", {{"type", "number"}, {"readOnly", true}, {"default", properties.frameRate}, {"x-unit", "Hz"}});
      attributes->add("pixel_format", {{"type", "string"}, {"readOnly", true}, {"default", properties.pixelFormat}});
      attributes->add("url", {{"type", "string"}, {"readOnly", true}, {"default", reader->name()}});
      plan->mStream->setAttributes(attributes);
      return plan;
    }

    [[maybe_unused]] bool g_regFfmpegNetwork = [] {
      for (const char *protocol : {"rtsp", "rtsps", "srt", "udp", "rtp", "rtmp", "rtmps"})
        inputFormatMap().add(std::make_shared<InputFormatCall>("FFmpegNetwork", "", protocol, 0, probeNetworkStream));
      return true;
    }();

#if defined(HAVE_FFMPEG)
    template <typename ObjectT, typename WriteFn>
    std::shared_ptr<StreamOutput<ObjectT>> makeFfmpegOutput(const ProbeOutputContext &ctx, WriteFn write)
    {
      auto writerResult = FfmpegMediaWriter::open(ctx.mFilename, ctx.mFormatHint);
      if(!writerResult.isSuccess())
        return {};
      auto writer = writerResult.value();
      return std::make_shared<StreamOutputCall<ObjectT>>(
        [writer, write = std::move(write)](const ObjectT &object, std::streampos pos) -> std::streampos {
          if(!write(*writer, object))
            throw std::runtime_error("FFmpeg media writer failed while encoding an object");
          return pos;
        },
        0, streamPosEnd(), [writer]() { return writer->close(); });
    }

    [[maybe_unused]] bool g_regFfmpegOutput = outputFormatMap().add(std::make_shared<OutputFormatCall>(
      "FFmpeg", "mp4,mov,m4v,mkv,avi,webm,nut", "file", -2,
      [](const ProbeOutputContext &ctx) -> std::optional<StreamOutputPlan> {
        if(ctx.mSourceType == typeid(std::shared_ptr<Frame>)) {
          auto stream = makeFfmpegOutput<std::shared_ptr<Frame>>(ctx,
            [](FfmpegMediaWriter &writer, const std::shared_ptr<Frame> &frame) {
              return frame && writer.writeFrame(*frame);
            });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }
        if(ctx.mSourceType == typeid(YUV420Image<uint8_t>)) {
          auto stream = makeFfmpegOutput<YUV420Image<uint8_t>>(ctx,
            [](FfmpegMediaWriter &writer, const YUV420Image<uint8_t> &image) { return writer.writeVideo(image); });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }
        if(ctx.mSourceType == typeid(Array<PixelRGB8, 2>)) {
          auto stream = makeFfmpegOutput<Array<PixelRGB8, 2>>(ctx,
            [](FfmpegMediaWriter &writer, const Array<PixelRGB8, 2> &image) { return writer.writeVideo(image); });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }
        if(ctx.mSourceType == typeid(Array<PixelBGR8, 2>)) {
          auto stream = makeFfmpegOutput<Array<PixelBGR8, 2>>(ctx,
            [](FfmpegMediaWriter &writer, const Array<PixelBGR8, 2> &image) { return writer.writeVideo(image); });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }
        // Grey (depth, IR) is written losslessly as it is (FFV1 by default), not through RGB.
        if(ctx.mSourceType == typeid(Array<uint16_t, 2>)) {
          auto stream = makeFfmpegOutput<Array<uint16_t, 2>>(ctx,
            [](FfmpegMediaWriter &writer, const Array<uint16_t, 2> &image) { return writer.writeVideo(image); });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }
        if(ctx.mSourceType == typeid(Array<uint8_t, 2>)) {
          auto stream = makeFfmpegOutput<Array<uint8_t, 2>>(ctx,
            [](FfmpegMediaWriter &writer, const Array<uint8_t, 2> &image) { return writer.writeVideo(image); });
          if(stream)
            return StreamOutputPlan {stream, {}, 1.0f};
          return std::nullopt;
        }

        auto conversion = typeConverterMap().find(typeid(Array<PixelRGB8, 2>), ctx.mSourceType);
        if(!conversion)
          return std::nullopt;
        auto stream = makeFfmpegOutput<Array<PixelRGB8, 2>>(ctx,
          [](FfmpegMediaWriter &writer, const Array<PixelRGB8, 2> &image) { return writer.writeVideo(image); });
        if(!stream)
          return std::nullopt;
        return StreamOutputPlan {stream, *conversion, conversion->conversionLoss()};
      }
    ));
#endif

  } // namespace
}