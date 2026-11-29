//
// Tests for FFmpeg video and audio output.
//

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/IO/OutputSequence.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Video/AudioChunk.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/Video/TimedImage.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoIO.hh"

namespace Ravl2::Video
{
  namespace
  {
    std::filesystem::path temporaryVideoPath(const std::string &extension)
    {
      const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
      return std::filesystem::temp_directory_path() / ("ravl2-video-writer-" + std::to_string(unique) + extension);
    }

    Array<PixelRGB8, 2> makeImage(int width, int height, int frameIndex)
    {
      Array<PixelRGB8, 2> image({height, width});
      for(int y = 0; y < height; ++y) {
        for(int x = 0; x < width; ++x) {
          image(y, x) = PixelRGB8(static_cast<uint8_t>((x + frameIndex) % 256),
                                  static_cast<uint8_t>((y + frameIndex * 3) % 256),
                                  static_cast<uint8_t>((x + y + frameIndex * 7) % 256));
        }
      }
      return image;
    }

    std::size_t countVideoFrames(const std::shared_ptr<MediaContainer> &container, std::size_t streamIndex)
    {
      auto iteratorResult = container->createIterator(streamIndex);
      if(!iteratorResult.isSuccess())
        return 0;
      auto iterator = iteratorResult.value();
      std::size_t count = 0;
      if(iterator->currentFrame())
        ++count;
      for(;;) {
        const auto result = iterator->next();
        if(result.isSuccess()) {
          if(iterator->currentFrame())
            ++count;
          continue;
        }
        if(result.error() == VideoErrorCode::NeedMoreData)
          continue;
        if(result.error() == VideoErrorCode::EndOfStream)
          break;
        break;
      }
      return count;
    }
  }

  TEST_CASE("VideoWriter RGB frames", "[Video][IO]")
  {
    initIO();
    const auto mp4Path = temporaryVideoPath(".mp4");
    {
      auto output = openOutputStream<Array<PixelRGB8, 2>>(mp4Path.string(), {{"fps", 30}});
      REQUIRE(output.valid());
      for(int frameIndex = 0; frameIndex < 30; ++frameIndex)
        output.put(makeImage(64, 48, frameIndex));
      REQUIRE(output.close());
    }

    auto mp4Result = FfmpegMediaContainer::openFile(mp4Path.string());
    REQUIRE(mp4Result.isSuccess());
    auto mp4 = mp4Result.value();
    std::size_t videoIndex = mp4->streamCount();
    for(std::size_t i = 0; i < mp4->streamCount(); ++i) {
      if(mp4->streamType(i) == StreamType::Video) {
        videoIndex = i;
        break;
      }
    }
    REQUIRE(videoIndex < mp4->streamCount());
    auto properties = mp4->videoProperties(videoIndex);
    REQUIRE(properties.isSuccess());
    CHECK(properties.value().width == 64);
    CHECK(properties.value().height == 48);
    CHECK(properties.value().totalFrames == 30);
    CHECK(countVideoFrames(mp4, videoIndex) == 30);
    mp4.reset();
    std::filesystem::remove(mp4Path);

    const auto aviPath = temporaryVideoPath(".avi");
    {
      auto output = openOutputStream<Array<PixelRGB8, 2>>(aviPath.string(), {{"fps", 25}, {"codec", "mpeg4"}});
      REQUIRE(output.valid());
      for(int frameIndex = 0; frameIndex < 6; ++frameIndex)
        output.put(makeImage(64, 48, frameIndex));
      REQUIRE(output.close());
    }
    auto aviResult = FfmpegMediaContainer::openFile(aviPath.string());
    REQUIRE(aviResult.isSuccess());
    auto avi = aviResult.value();
    videoIndex = avi->streamCount();
    for(std::size_t i = 0; i < avi->streamCount(); ++i) {
      if(avi->streamType(i) == StreamType::Video) {
        videoIndex = i;
        break;
      }
    }
    REQUIRE(videoIndex < avi->streamCount());
    CHECK(countVideoFrames(avi, videoIndex) == 6);
    avi.reset();
    std::filesystem::remove(aviPath);
  }

  TEST_CASE("VideoWriter timestamped video and audio", "[Video][IO]")
  {
    initIO();
    const auto path = temporaryVideoPath(".mp4");
    const nlohmann::json options {
      {"fps", 25},
      {"audio", {{"codec", "aac"}, {"sampleRate", 48000}, {"channels", 2}}}
    };
    {
      auto output = openOutputStream<std::shared_ptr<Frame>>(path.string(), options);
      REQUIRE(output.valid());
      constexpr int kFrames = 25;
      constexpr int kSamplesPerChunk = 48000 / kFrames;
      for(int frameIndex = 0; frameIndex < kFrames; ++frameIndex) {
        const MediaTime timestamp(frameIndex * 40000);
        auto image = makeImage(64, 48, frameIndex);
        output.put(std::make_shared<FrameData<Array<PixelRGB8, 2>>>(
          std::move(image), frameIndex, timestamp, StreamType::Video));

        Array<float, 2> samples({kSamplesPerChunk, 2});
        for(int sampleIndex = 0; sampleIndex < kSamplesPerChunk; ++sampleIndex) {
          const double time = static_cast<double>(frameIndex * kSamplesPerChunk + sampleIndex) / 48000.0;
          const float value = static_cast<float>(0.1 * std::sin(2.0 * 3.141592653589793 * 440.0 * time));
          samples(sampleIndex, 0) = value;
          samples(sampleIndex, 1) = value;
        }
        auto audio = AudioChunk<float>(std::move(samples));
        output.put(std::make_shared<FrameData<AudioChunk<float>>>(
          std::move(audio), frameIndex, timestamp, StreamType::Audio));
      }
      REQUIRE(output.close());
    }

    auto containerResult = FfmpegMediaContainer::openFile(path.string());
    REQUIRE(containerResult.isSuccess());
    auto container = containerResult.value();
    std::size_t videoIndex = container->streamCount();
    std::size_t audioIndex = container->streamCount();
    for(std::size_t i = 0; i < container->streamCount(); ++i) {
      if(container->streamType(i) == StreamType::Video)
        videoIndex = i;
      else if(container->streamType(i) == StreamType::Audio)
        audioIndex = i;
    }
    REQUIRE(videoIndex < container->streamCount());
    REQUIRE(audioIndex < container->streamCount());
    CHECK(countVideoFrames(container, videoIndex) == 25);
    CHECK(container->duration() >= MediaTime(900000));
    CHECK(container->duration() <= MediaTime(1200000));
    auto audioIterator = container->createIterator(audioIndex);
    REQUIRE(audioIterator.isSuccess());
    // Audio frames hold AudioChunk<SampleT>; dataType() used to report Array<SampleT, 2>, so typed access failed.
    CHECK(audioIterator.value()->dataType() == typeid(AudioChunk<float>));
    audioIterator = VideoResult<std::shared_ptr<StreamIterator>>(VideoErrorCode::NotFound);
    {
      auto typed = container->createIterator<AudioChunk<float>>(audioIndex);
      CHECK(typed.isValid());
      CHECK(typed.currentFrame().data().data().range().size(0) > 0);
    }
    CHECK(container->createIterator(typeid(AudioChunk<float>), audioIndex).isSuccess());
    container.reset();
    std::filesystem::remove(path);
  }

  TEST_CASE("VideoWriter rejects bad input and recovers", "[Video][IO]")
  {
    const auto path = temporaryVideoPath(".mp4");
    {
      auto writerResult = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"audio", {{"channels", 2}}}});
      REQUIRE(writerResult.isSuccess());
      auto writer = writerResult.value();

      // Odd dimensions can't be encoded as yuv420p; a later valid frame must still work (the failed attempt used
      // to leak its encoder and leave state behind).
      CHECK_FALSE(writer->writeVideo(makeImage(63, 47, 0)));
      CHECK(writer->writeVideo(makeImage(64, 48, 0)));

      // A mono chunk for a stereo encoder is rejected (it used to be accepted and read past the buffer).
      Array<float, 2> mono({100, 1}, 0.0f);
      CHECK_FALSE(writer->writeAudio(AudioChunk<float>(std::move(mono))));
      Array<float, 2> stereo({100, 2}, 0.0f);
      CHECK(writer->writeAudio(AudioChunk<float>(std::move(stereo))));
      CHECK(writer->close());
    }
    std::filesystem::remove(path);
  }

  TEST_CASE("Video in many pixel formats is readable", "[Video][IO]")
  {
    initIO();
    struct Case {
      const char *codec;
      const char *pixelFormat;
      const std::type_info &delivered;
    };
    // Native types first, then formats that used to be rejected and are now converted. Planar YCbCr arrives in
    // the file's family: the writer tags these files limited range BT.601; MJPEG (yuvj) is full range.
    using YCbCr420L = YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>;
    const Case cases[] = {
      {"ffv1", "gray", typeid(Array<PixelI8, 2>)},
      {"png", "rgb24", typeid(Array<PixelRGB8, 2>)},
      {"png", "rgba", typeid(Array<PixelRGBA8, 2>)},
      {"ffv1", "yuv420p", typeid(YCbCr420L)},
      {"mjpeg", "yuvj420p", typeid(YUV420Image<uint8_t>)},// webcam MJPEG: full-range yuvj
      {"ffv1", "yuv444p", typeid(YCbCr444Image<uint8_t, YCbCrFamily::BT601Limited>)},
      {"ffv1", "gray16le", typeid(Array<PixelI8, 2>)},
      {"ffv1", "gbrp10le", typeid(Array<PixelRGB8, 2>)},
      {"ffv1", "bgra", typeid(Array<PixelRGBA8, 2>)},
      {"ffv1", "yuva420p", typeid(Array<PixelRGBA8, 2>)},
      {"ffv1", "yuv422p10le", typeid(YCbCr420Image<uint16_t, YCbCrFamily::BT601Limited>)},
      {"ffv1", "yuv440p", typeid(YCbCr420L)},
    };
    // A grey ramp survives every format, including grey and alpha ones.
    Array<PixelRGB8, 2> grey({48, 64});
    for(int y = 0; y < 48; ++y)
      for(int x = 0; x < 64; ++x) {
        const auto v = static_cast<uint8_t>(40 + 2 * x + y);
        grey(y, x) = PixelRGB8(v, v, v);
      }
    for(const auto &tc : cases) {
      INFO("codec " << tc.codec << " pixel format " << tc.pixelFormat);
      const auto path = temporaryVideoPath(".mkv");
      {
        auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", tc.codec}, {"pixelFormat", tc.pixelFormat}});
        REQUIRE(writer.isSuccess());
        for(int i = 0; i < 3; ++i)
          REQUIRE(writer.value()->writeVideo(grey));
        REQUIRE(writer.value()->close());
      }
      {
        auto container = FfmpegMediaContainer::openFile(path.string()).value();
        auto iterator = container->createIterator(std::size_t(0));
        REQUIRE(iterator.isSuccess());
        CHECK(iterator.value()->dataType() == tc.delivered);
        REQUIRE(iterator.value()->currentFrame());
        CHECK(iterator.value()->currentFrame()->dataType() == tc.delivered);
      }
      {
        // Through RavlIO as RGB: video's limited-range YUV must be expanded to RAVL2's full range on the way.
        auto stream = openInputStream<Array<PixelRGB8, 2>>(path.string(), defaultLoadFormatHint(false));
        REQUIRE(stream.valid());
        auto image = stream.get();
        REQUIRE(image.range() == grey.range());
        double error = 0;
        for(int y = 0; y < 48; ++y)
          for(int x = 0; x < 64; ++x)
            error += std::abs(double(image(y, x).template get<ImageChannel::Green>()) - double(grey(y, x).template get<ImageChannel::Green>()));
        CHECK(error / (48 * 64) < 1.5);
      }
      std::filesystem::remove(path);
    }
  }

  TEST_CASE("RAVL2 YUV is full range in video files", "[Video][IO]")
  {
    // RAVL2's YUV is full range; video files are limited range. Writing then reading as RAVL2 YUV must give back
    // the values written (each direction used to skip the range conversion, so values came back compressed
    // towards grey). Read directly, frames come in the file's own family, limited range BT.601.
    YUV420Image<uint8_t> image(IndexRange<2>({32, 32}));
    fill(image.plane<0>().data(), uint8_t(10));
    fill(image.plane<1>().data(), uint8_t(128));
    fill(image.plane<2>().data(), uint8_t(128));
    const auto path = temporaryVideoPath(".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      REQUIRE(writer.value()->writeVideo(image));
      REQUIRE(writer.value()->close());
    }
    auto container = FfmpegMediaContainer::openFile(path.string()).value();
    auto iterator = container->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    auto frame = std::dynamic_pointer_cast<FrameData<YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited>>>(iterator.value()->currentFrame());
    REQUIRE(frame);
    CHECK(std::abs(int(frame->data().plane<0>().data()(5, 5)) - 25) <= 1);// 16 + 10 * 219 / 255
    CHECK(std::abs(int(frame->data().plane<1>().data()(5, 5)) - 128) <= 1);

    auto stream = openInputStream<YUV420Image<uint8_t>>(path.string(), defaultLoadFormatHint(false));
    REQUIRE(stream.valid());
    auto yuv = stream.get();
    CHECK(std::abs(int(yuv.plane<0>().data()(5, 5)) - 10) <= 1);
    CHECK(std::abs(int(yuv.plane<1>().data()(5, 5)) - 128) <= 1);
    std::filesystem::remove(path);
  }

  TEST_CASE("HD video round trips in BT.709 limited range without a colour pass", "[Video][IO]")
  {
    initIO();
    // An HD frame of one colour, as HD video holds it.
    PixelYCbCr709L_8 colour;
    assign(colour, PixelRGB8(200, 120, 30));
    using HdImage = YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>;
    HdImage image(IndexRange<2>({720, 1280}));
    fill(image.plane<0>().data(), colour[0]);
    fill(image.plane<1>().data(), colour[1]);
    fill(image.plane<2>().data(), colour[2]);
    for(const bool fromRavlYuv : {false, true}) {
      INFO("written as " << (fromRavlYuv ? "RAVL2 YUV with colourMatrix bt709" : "BT.709 limited YCbCr"));
      const auto path = temporaryVideoPath(".mkv");
      {
        nlohmann::json options {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}};
        if(fromRavlYuv)
          options["colourMatrix"] = "bt709";
        auto writer = FfmpegMediaWriter::open(path.string(), options);
        REQUIRE(writer.isSuccess());
        if(fromRavlYuv) {
          YUV420Image<uint8_t> yuv;
          convert(yuv, image);
          REQUIRE(writer.value()->writeVideo(yuv));
        } else {
          REQUIRE(writer.value()->writeVideo(image));
        }
        REQUIRE(writer.value()->close());
      }
      {
        // Read back in the file's own family: the values written, untouched.
        auto container = FfmpegMediaContainer::openFile(path.string()).value();
        auto iterator = container->createIterator(std::size_t(0));
        REQUIRE(iterator.isSuccess());
        CHECK(iterator.value()->dataType() == typeid(HdImage));
        auto frame = std::dynamic_pointer_cast<FrameData<HdImage>>(iterator.value()->currentFrame());
        REQUIRE(frame);
        for(int p = 0; p < 3; ++p) {
          const int value = p == 0 ? frame->data().plane<0>().data()(100, 100) : (p == 1 ? frame->data().plane<1>().data()(50, 50) : frame->data().plane<2>().data()(50, 50));
          CHECK(std::abs(value - int(colour[unsigned(p)])) <= (fromRavlYuv ? 1 : 0));
        }
      }
      {
        // As RGB, with the right matrix.
        auto stream = openInputStream<Array<PixelRGB8, 2>>(path.string(), defaultLoadFormatHint(false));
        REQUIRE(stream.valid());
        const auto rgb = stream.get()(360, 640);
        CHECK(std::abs(int(rgb[0]) - 200) <= 3);
        CHECK(std::abs(int(rgb[1]) - 120) <= 3);
        CHECK(std::abs(int(rgb[2]) - 30) <= 3);
      }
      std::filesystem::remove(path);
    }
  }

  TEST_CASE("FFmpeg iterators follow the end of stream contract", "[Video][IO]")
  {
    // StreamIterator::next(): EndOfStream when there's no next frame, then isAtEnd() and no current frame.
    const auto path = temporaryVideoPath(".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      for(int i = 0; i < 5; ++i)
        REQUIRE(writer.value()->writeVideo(makeImage(32, 16, i)));
      REQUIRE(writer.value()->close());
    }
    auto container = FfmpegMediaContainer::openFile(path.string()).value();
    auto iterator = container->createIterator(std::size_t(0)).value();
    int frames = 0;
    REQUIRE(iterator->currentFrame());
    while(true) {
      CHECK_FALSE(iterator->isAtEnd());
      REQUIRE(iterator->currentFrame());
      ++frames;
      auto result = iterator->next();
      if(!result.isSuccess()) {
        CHECK(result.error() == VideoErrorCode::EndOfStream);
        break;
      }
    }
    CHECK(frames == 5);
    CHECK(iterator->isAtEnd());
    CHECK_FALSE(iterator->currentFrame());
    auto again = iterator->next();
    REQUIRE_FALSE(again.isSuccess());
    CHECK(again.error() == VideoErrorCode::EndOfStream);
    iterator.reset();
    std::filesystem::remove(path);
  }

  TEST_CASE("RavlIO reads video with timestamps as TimedImage", "[Video][IO]")
  {
    initIO();
    const auto path = temporaryVideoPath(".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "ffv1"}, {"pixelFormat", "yuv420p"}});
      REQUIRE(writer.isSuccess());
      for(int i = 0; i < 5; ++i)
        REQUIRE(writer.value()->writeVideo(makeImage(32, 16, i)));
      REQUIRE(writer.value()->close());
    }
    // Converted (RGB) and native (YUV 4:2:0) images, each with its frame's time.
    {
      auto stream = openInputStream<TimedImage<Array<PixelRGB8, 2>>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      std::vector<TimedImage<Array<PixelRGB8, 2>>> frames;
      for(auto &frame : stream)
        frames.push_back(frame);
      REQUIRE(frames.size() == 5);
      for(size_t i = 0; i < frames.size(); ++i) {
        CHECK(frames[i].image.range() == IndexRange<2>({16, 32}));
        if(i > 0) {
          CHECK(frames[i].timestamp - frames[i - 1].timestamp == MediaTime(40000));// 25 fps
          CHECK(frames[i].id != frames[i - 1].id);
        }
      }
    }
    {
      // Software decoding only, via the load hint; an unknown value is an error.
      auto stream = openInputStream<Array<PixelRGB8, 2>>(path.string(), nlohmann::json {{"hwDecode", "none"}});
      REQUIRE(stream.valid());
      CHECK(stream.get().range() == IndexRange<2>({16, 32}));
      auto badHint = [&path]() { return openInputStream<Array<PixelRGB8, 2>>(path.string(), nlohmann::json {{"hwDecode", "fast"}}); };
      CHECK_THROWS_AS(badHint(), std::invalid_argument);
    }
    {
      auto stream = openInputStream<TimedImage<YUV420Image<uint8_t>>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      auto first = stream.get();
      CHECK(first.image.range() == IndexRange<2>({16, 32}));
      auto second = stream.get();
      CHECK(second.timestamp - first.timestamp == MediaTime(40000));
    }
    std::filesystem::remove(path);
  }

} // namespace Ravl2::Video