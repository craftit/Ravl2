//
// Created by charles galambos on 12/09/2025.
//

#include <spdlog/spdlog.h>
#include <limits>
#include <stdexcept>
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
#include "Ravl2/Video/TimedImage.hh"
#include "Ravl2/Video/V4L2RawCapture.hh"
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
    //! Build a plan delivering ImageT frames from 'makeNextFrame()' (called once, when the plan is certain) as
    //! the requested target: ImageT itself, an image type ImageT converts to, or TimedImage<X>.
    template <typename ImageT>
    std::optional<StreamInputPlan> makePlanFromSource(const ProbeInputContext &ctx,
                                                      const std::function<std::function<std::shared_ptr<Frame>()>()> &makeNextFrame)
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

      // Yield successive frames' images as ImageT.
      auto stream = std::make_shared<StreamInputCall<ImageT>>(
        [nextFrame = makeNextFrame()](std::streampos &pos) -> std::optional<ImageT>
        {
          (void)pos; // Seeking not supported in this streaming adapter.
          auto vf = std::dynamic_pointer_cast<FrameData<ImageT>>(nextFrame());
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

    // Helper: Build a StreamInputPlan for a concrete underlying frame image type.
    // Mirroring the OpenCV loader pattern we attempt the exact underlying type first,
    // then optionally attach a conversion chain to the requested target.
    template <typename ImageT>
    std::optional<StreamInputPlan> makePlanForType(const ProbeInputContext &ctx,
                                                   const std::shared_ptr<MediaContainer> &/*container*/, // reserved for future use
                                                   const std::shared_ptr<StreamIterator> &iterator,
                                                   bool latestOnly)
    {
      if (iterator->dataType() != typeid(ImageT)) {
        return std::nullopt; // Not this underlying type.
      }
      SPDLOG_DEBUG("Got type match {} ",Ravl2::typeName(typeid(ImageT)));

      // The source of frames, made only once the plan is certain (latest mode starts a thread).
      auto makeNextFrame = [&iterator, latestOnly]() -> std::function<std::shared_ptr<Frame>()> {
        if (latestOnly) {
          // Live capture: a background thread keeps only the newest frame, so a slow reader gets the latest
          // image rather than a backlog. The reader (and its thread) lives as long as the stream.
          auto reader = std::make_shared<LatestFrameReader>(iterator);
          return [reader]() { return reader->next(); };
        }
        return LatestFrameReader::frameSource(iterator);
      };
      return makePlanFromSource<ImageT>(ctx, makeNextFrame);
    }

    // Try a list of known planar / packed image representations.
    std::optional<StreamInputPlan> buildFfmpegVideoPlan(const ProbeInputContext &ctx,
                                                        const std::shared_ptr<MediaContainer> &container,
                                                        const std::shared_ptr<StreamIterator> &iterator,
                                                        bool latestOnly = false)
    {
      if(ctx.mVerbose) {
        SPDLOG_INFO("FFmpeg: Building video plan for iterator type {} ",Ravl2::typeName(iterator->dataType()));
      }
      // Every type the FFmpeg iterator can deliver (see planVideo() in FfmpegMultiStreamIterator.cc).
      // Planar YCbCr comes in the file's family (matrix and range).
      if (auto p = makePlanForType<YUV420Image<uint8_t>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint8_t, YCbCrFamily::BT709>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YUV420Image<uint16_t>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint16_t, YCbCrFamily::BT709>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint16_t, YCbCrFamily::BT601Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr420Image<uint16_t, YCbCrFamily::BT709Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YUV422Image<uint8_t>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr422Image<uint8_t, YCbCrFamily::BT709>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr422Image<uint8_t, YCbCrFamily::BT601Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr422Image<uint8_t, YCbCrFamily::BT709Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YUV444Image<uint8_t>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr444Image<uint8_t, YCbCrFamily::BT709>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr444Image<uint8_t, YCbCrFamily::BT601Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<YCbCr444Image<uint8_t, YCbCrFamily::BT709Limited>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<Array<PixelRGB8,2>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<Array<PixelRGBA8,2>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<Array<PixelYUYV8,2>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<Array<PixelUYVY8,2>>(ctx, container, iterator, latestOnly)) return p;
      if (auto p = makePlanForType<Array<PixelI8,2>>(ctx, container, iterator, latestOnly)) return p;

      // Fallback: not a type we currently adapt explicitly.
      if(ctx.mVerbose) {
        SPDLOG_WARN("FFmpeg: Unhandled base frame type '{}'", typeName(iterator->dataType()));
      }
      return std::nullopt;
    }

    // Register FFmpeg-based video input loader (similar style to OpenCV/ImageIO.cc video handlers).
    // Priority kept modest (-2) so that specialised handlers can override if needed.
    [[maybe_unused]] bool g_regFfmpegVideo = inputFormatMap().add(std::make_shared<InputFormatCall>(
      "FFmpeg",
      "mp4,mov,m4v,avi,mkv,webm,flv,ts,mpg,mpeg",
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

        // Find the first video stream.
        std::size_t vIndex = container->streamCount();
        for (std::size_t i = 0; i < container->streamCount(); ++i)
        {
          if (container->streamType(i) == StreamType::Video) { vIndex = i; break; }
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
        auto plan = buildFfmpegVideoPlan(ctx, container, iterator);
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
        const DeviceParameters &params = request.device;
        const bool requested = params.width > 0 || params.frameRate > 0 || !params.pixelFormat.empty();

        // Check the request against what the device offers before opening, so a refusal names the option.
        const auto modes = listCaptureModes(params.devicePath);
        if (requested) {
          if (auto refusal = checkCaptureRequest(modes, params))
            throw std::invalid_argument(*refusal);
        }

        // Raw formats FFmpeg doesn't decode (RealSense Z16 depth, Y8I infrared): read the device directly.
        if (isRawCaptureFormat(params.pixelFormat))
        {
          auto raw = std::make_shared<V4L2RawCapture>(params);
          const bool latest = request.latestOnly;
          auto makeNextFrame = [raw, latest]() -> std::function<std::shared_ptr<Frame>()> {
            LatestFrameReader::FrameSourceT source = [raw]() { return raw->next(); };
            if (!latest)
              return source;
            auto reader = std::make_shared<LatestFrameReader>(std::move(source));
            return [reader]() { return reader->next(); };
          };
          std::optional<StreamInputPlan> plan = raw->dataType() == typeid(Array<uint16_t, 2>)
                                                  ? makePlanFromSource<Array<uint16_t, 2>>(ctx, makeNextFrame)
                                                  : makePlanFromSource<Array<uint8_t, 2>>(ctx, makeNextFrame);
          if (!plan)
            throw std::invalid_argument(fmt::format("Capture format {} gives {}, which doesn't convert to {}", params.pixelFormat,
                                                    typeName(raw->dataType()), typeName(ctx.mTargetType)));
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
        if (ctx.mVerbose)
          SPDLOG_INFO("FFmpeg: plan ready for '{}'", ctx.mFilename);
        return plan;
      }
    ));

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
      "FFmpeg", "mp4,mov,m4v,mkv,avi,webm", "file", -2,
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