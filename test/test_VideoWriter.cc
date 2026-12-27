//
// Tests for FFmpeg video and audio output.
//

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <random>
#include <string>
#include <utility>

#include <catch2/generators/catch_generators.hpp>
#include "Ravl2/Catch2checks.hh"
#include "Ravl2/IO/OutputSequence.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Video/AudioChunk.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/ReadAheadIterator.hh"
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
      {"ffv1", "gray16le", typeid(Array<uint16_t, 2>)},// all 16 bits (e.g. depth)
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

  TEST_CASE("FFmpeg iterators step back with previous()", "[Video][IO]")
  {
    // MPEG-4 with a keyframe every 10 frames: stepping back from a frame after a keyframe means decoding forward
    // from an earlier one.
    const auto path = temporaryVideoPath(".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "mpeg4"}, {"gop", 10}});
      REQUIRE(writer.isSuccess());
      for(int i = 0; i < 30; ++i)
        REQUIRE(writer.value()->writeVideo(makeImage(32, 16, i)));
      REQUIRE(writer.value()->close());
    }
    auto container = FfmpegMediaContainer::openFile(path.string()).value();
    auto iterator = container->createIterator(std::size_t(0)).value();
    // Not before the first frame: stays put.
    REQUIRE(iterator->currentFrame());
    const auto first = iterator->currentFrame()->timestamp();
    CHECK(iterator->previous().error() == VideoErrorCode::InvalidOperation);
    REQUIRE(iterator->currentFrame());
    CHECK(iterator->currentFrame()->timestamp() == first);

    std::vector<MediaTime> times;
    while(iterator->currentFrame()) {
      times.push_back(iterator->currentFrame()->timestamp());
      if(!iterator->next().isSuccess())
        break;
    }
    REQUIRE(times.size() == 30);
    // From past the end to the last frame, then back across a keyframe boundary.
    REQUIRE(iterator->isAtEnd());
    for(int k = 29; k >= 8; --k) {
      REQUIRE(iterator->previous().isSuccess());
      REQUIRE(iterator->currentFrame());
      CHECK(iterator->currentFrame()->timestamp() == times[std::size_t(k)]);
    }
    // And forward again from there.
    REQUIRE(iterator->next().isSuccess());
    CHECK(iterator->currentFrame()->timestamp() == times[9]);
    std::filesystem::remove(path);
  }

  TEST_CASE("Raw H.264 without timestamps reads in order with times from the frame rate", "[Video]")
  {
    // data/brightness_ramp.h264: 40 frames of 32x16 at 25 fps, luma 16 + 5n, no timestamps (raw Annex B), made with
    //   ffmpeg -f lavfi -i "color=c=black:s=32x16:r=25,format=yuv420p,geq=lum='16+5*N':cb=128:cr=128"
    //     -frames:v 40 -c:v libx264 -g 10 -bf 0 -qp 0 -f h264 brightness_ramp.h264
    // Every frame used to read as time 0, and the reader's presentation queue (ordered by time) then mixed them up.
    const std::string path = std::string(RAVL_SOURCE_DIR) + "/../data/brightness_ramp.h264";
    FfmpegMediaContainer::FileOptions options;
    options.deliverRgb = true;
    auto container = FfmpegMediaContainer::openFile(path, options);
    REQUIRE(container.isSuccess());
    auto iterator = container.value()->createIterator(std::size_t(0));
    REQUIRE(iterator.isSuccess());
    std::vector<int> levels;
    std::vector<MediaTime> times;
    while(iterator.value()->currentFrame()) {
      auto frame = std::dynamic_pointer_cast<FrameData<Array<PixelRGB8, 2>>>(iterator.value()->currentFrame());
      REQUIRE(frame);
      const auto &image = frame->data();
      levels.push_back(int(image(image.range(0).min(), image.range(1).min()).get<ImageChannel::Green>()));
      times.push_back(frame->timestamp());
      if(!iterator.value()->next().isSuccess())
        break;
    }
    REQUIRE(levels.size() == 40);
    for(std::size_t i = 1; i < levels.size(); ++i) {
      CHECK(levels[i] > levels[i - 1]);
      CHECK(times[i] - times[0] == MediaTime(std::int64_t(i) * 40000));
    }

    // RavlIO opens raw streams by their own extension.
    initIO();
    auto stream = openInputStream<TimedImage<Array<PixelRGB8, 2>>>(path, defaultLoadFormatHint(false));
    REQUIRE(stream.valid());
    std::size_t count = 0;
    for([[maybe_unused]] const auto &frame : stream)
      ++count;
    CHECK(count == 40);
  }

  TEST_CASE("Raw H.264 without timestamps keeps its frames' times after its decoder fails", "[Video]")
  {
    // The file can't seek, so a failed decoder's frames, and those up to the next keyframe, are lost. The frames
    // after them used to be timed as though none were: frame n then came out at time n - (frames lost).
    const std::string path = std::string(RAVL_SOURCE_DIR) + "/../data/brightness_ramp.h264";
    auto open = [&]() {
      FfmpegMediaContainer::FileOptions options;
      options.hardwareDecode = false;
      options.deliverRgb = true;
      auto container = FfmpegMediaContainer::openFile(path, options);
      REQUIRE(container.isSuccess());
      return std::dynamic_pointer_cast<FfmpegMediaContainer>(container.value());
    };
    auto green = [](StreamIterator &it) {
      auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it.currentFrame().get());
      REQUIRE(rgb);
      return int(rgb->data()(rgb->data().range(0).min(), rgb->data().range(1).min()).get<ImageChannel::Green>());
    };
    // Each frame's picture and time, read plainly: the picture says which frame it is.
    std::vector<int> pictures;
    {
      auto it = open()->createIterator(std::size_t(0)).value();
      while(it->currentFrame()) {
        pictures.push_back(green(*it));
        if(!it->next().isSuccess())
          break;
      }
    }
    REQUIRE(pictures.size() == 40);
    for(const long after : {3L, 14L, 25L}) {
      INFO("fails after " << after << " packets");
      auto container = open();
      container->simulateDecoderFailure(after);
      auto it = container->createIterator(std::size_t(0)).value();
      std::size_t read = 0;
      while(it->currentFrame()) {
        const auto n = std::size_t(std::ranges::find(pictures, green(*it)) - pictures.begin());
        REQUIRE(n < pictures.size());
        CHECK(it->currentFrame()->timestamp() == MediaTime(std::int64_t(n) * 40000));
        ++read;
        if(!it->next().isSuccess())
          break;
      }
      CHECK(read > 20);
      CHECK(read < 40);// some were lost
    }
  }

  TEST_CASE("A RavlIO video stream can be read again from the start", "[Video][IO]")
  {
    initIO();
    const auto path = temporaryVideoPath(".mkv");
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "mpeg4"}, {"gop", 5}});
      REQUIRE(writer.isSuccess());
      for(int i = 0; i < 12; ++i)
        REQUIRE(writer.value()->writeVideo(makeImage(32, 16, i)));
      REQUIRE(writer.value()->close());
    }
    // Read on the caller's thread, and read ahead on a background one.
    const int readAhead = GENERATE(0, 3);
    INFO("readAhead " << readAhead);
    auto hint = defaultLoadFormatHint(false);
    if(readAhead > 0)
      hint["readAhead"] = readAhead;
    auto stream = openInputStream<TimedImage<Array<PixelRGB8, 2>>>(path.string(), hint);
    REQUIRE(stream.valid());
    auto pass = [&stream]() {
      std::vector<MediaTime> times;
      for(const auto &frame : stream)
        times.push_back(frame.timestamp);
      return times;
    };
    const auto first = pass();
    CHECK(first.size() == 12);
    // The second pass starts again at frame 0 (it used to carry on from the end, and so found nothing).
    CHECK(pass() == first);
    std::filesystem::remove(path);
  }

  TEST_CASE("ReadAheadIterator delivers every frame in order, and seeks like the iterator it reads", "[Video][IO]")
  {
    // Frame n is a flat grey of 20 + 8n, so the picture says which frame it is (MPEG-4 moves it by up to 3). A
    // keyframe every 10 frames.
    const auto path = temporaryVideoPath(".mkv");
    const int count = 30;
    {
      auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 25}, {"codec", "mpeg4"}, {"gop", 10}});
      REQUIRE(writer.isSuccess());
      for(int n = 0; n < count; ++n) {
        Array<PixelRGB8, 2> image({16, 32});
        const auto grey = static_cast<uint8_t>(20 + 8 * n);
        fill(image, PixelRGB8(grey, grey, grey));
        REQUIRE(writer.value()->writeVideo(image));
      }
      REQUIRE(writer.value()->close());
    }
    FfmpegMediaContainer::FileOptions options;
    options.hardwareDecode = false;
    options.deliverRgb = true;
    options.frameIndex = true;// positionIndex() is then the frame's number
    auto container = FfmpegMediaContainer::openFile(path.string(), options);
    REQUIRE(container.isSuccess());
    const std::size_t depth = GENERATE(as<std::size_t> {}, 1, 4, 64);
    INFO("depth " << depth);
    ReadAheadIterator it(container.value()->createIterator(0), depth);
    const auto frameNumber = [&it]() {
      auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it.currentFrame().get());
      REQUIRE(rgb);
      return int(std::lround((double(rgb->data()[8][16].get<ImageChannel::Green>()) - 20.0) / 8.0));
    };

    // Every frame, in order, then the end of stream contract.
    std::vector<MediaTime> times;
    REQUIRE(it.currentFrame());
    while(it.currentFrame()) {
      CHECK(frameNumber() == int(times.size()));
      CHECK(it.position() == it.currentFrame()->timestamp());
      times.push_back(it.currentFrame()->timestamp());
      const auto result = it.next();
      if(!result.isSuccess()) {
        CHECK(result.error() == VideoErrorCode::EndOfStream);
        break;
      }
    }
    REQUIRE(times.size() == std::size_t(count));
    CHECK(it.isAtEnd());
    CHECK_FALSE(it.currentFrame());
    CHECK(it.next().error() == VideoErrorCode::EndOfStream);
    CHECK(it.framesWaiting() + it.framesWaitedFor() == std::uint64_t(count + 1));

    // Back from past the end to the last frame.
    REQUIRE(it.previous().isSuccess());
    CHECK(frameNumber() == count - 1);
    // Seeks, and steps either way from where they land (with frames read ahead by then).
    REQUIRE(it.seek(times[17], SeekFlags::Precise).isSuccess());
    CHECK(frameNumber() == 17);
    REQUIRE(it.next().isSuccess());
    REQUIRE(it.next().isSuccess());
    CHECK(frameNumber() == 19);
    REQUIRE(it.previous().isSuccess());
    CHECK(frameNumber() == 18);
    REQUIRE(it.previous().isSuccess());
    REQUIRE(it.previous().isSuccess());
    CHECK(frameNumber() == 16);
    REQUIRE(it.next().isSuccess());
    CHECK(frameNumber() == 17);
    REQUIRE(it.seekToIndex(5).isSuccess());
    CHECK(frameNumber() == 5);
    CHECK(it.positionIndex() == 5);
    REQUIRE(it.next().isSuccess());
    CHECK(frameNumber() == 6);
    REQUIRE(it.reset().isSuccess());
    CHECK(frameNumber() == 0);
    // Not before the first frame: stays put.
    CHECK(it.previous().error() == VideoErrorCode::InvalidOperation);
    CHECK(frameNumber() == 0);
    REQUIRE(it.next().isSuccess());
    CHECK(frameNumber() == 1);
    // A seek past the end leaves it at the end.
    CHECK_FALSE(it.seek(times.back() + MediaTime(100000), SeekFlags::Precise).isSuccess());
    CHECK(it.next().error() == VideoErrorCode::EndOfStream);
    REQUIRE(it.seek(times[2], SeekFlags::Precise).isSuccess());
    CHECK(frameNumber() == 2);
    // Destroyed with frames read ahead (and the thread waiting for room).
    std::filesystem::remove(path);
  }

  TEST_CASE("Audio keeps its sample rate through the writer and reads back through RavlIO", "[Video][IO]")
  {
    initIO();
    // One second of 44.1 kHz audio with video. Without a sampleRate option the file is 44.1 kHz; with one, the
    // audio is resampled to it (the writer used to assume its input was already at the output rate).
    for(const int outputRate : {0, 48000}) {
      INFO("output rate option " << outputRate);
      const auto path = temporaryVideoPath(".mkv");
      nlohmann::json audioOptions {{"codec", "flac"}, {"channels", 1}};
      if(outputRate > 0)
        audioOptions["sampleRate"] = outputRate;
      {
        auto writer = FfmpegMediaWriter::open(path.string(), nlohmann::json {{"fps", 10}, {"codec", "ffv1"}, {"audio", audioOptions}});
        REQUIRE(writer.isSuccess());
        for(int chunk = 0; chunk < 10; ++chunk) {
          const MediaTime time(chunk * 100000);
          REQUIRE(writer.value()->writeVideo(makeImage(32, 16, chunk), time));
          Array<float, 2> samples({4410, 1});
          for(int i = 0; i < 4410; ++i)
            samples(i, 0) = 0.2f * float(std::sin(2.0 * 3.141592653589793 * 441.0 * double(chunk * 4410 + i) / 44100.0));
          REQUIRE(writer.value()->writeAudio(AudioChunk<float>(std::move(samples), 44100), time));
        }
        REQUIRE(writer.value()->close());
      }
      auto stream = openInputStream<AudioChunk<float>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      std::size_t total = 0;
      int rate = 0;
      for(const auto &chunk : stream) {
        rate = chunk.sampleRate();
        total += std::size_t(chunk.data().range(0).size());
      }
      const int expectedRate = outputRate > 0 ? outputRate : 44100;
      CHECK(rate == expectedRate);
      // One second of audio at the file's rate (allowing for the resampler's delay).
      CHECK(std::abs(double(total) - double(expectedRate)) < 0.02 * expectedRate);
      // Every stream's frames, interleaved in time order.
      auto frameStream = openInputStream<std::shared_ptr<Frame>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(frameStream.valid());
      int videoFrames = 0;
      int audioFrames = 0;
      MediaTime last(-1);
      bool ordered = true;
      for(const auto &frame : frameStream) {
        REQUIRE(frame);
        (frame->streamType() == StreamType::Video ? videoFrames : audioFrames)++;
        ordered = ordered && frame->timestamp() >= last;
        last = frame->timestamp();
      }
      CHECK(videoFrames == 10);
      CHECK(audioFrames > 0);
      CHECK(ordered);
      // As int16 too, through a sample type conversion.
      auto int16Stream = openInputStream<AudioChunk<int16_t>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(int16Stream.valid());
      CHECK(int16Stream.get().sampleRate() == expectedRate);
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


  TEST_CASE("Depth and IR video round trip exactly with their timestamps", "[Video][IO]")
  {
    initIO();
    auto depthImage = [](int frame) {
      Array<uint16_t, 2> image({24, 40});
      for(int r = 0; r < 24; ++r)
        for(int c = 0; c < 40; ++c)
          image[r][c] = static_cast<uint16_t>((r * 40 + c) * 61 + frame * 977);
      image[0][0] = 0;     // no depth
      image[1][1] = 65535; // the largest value
      return image;
    };
    auto irImage = [](int frame) {
      Array<uint8_t, 2> image({24, 40});
      for(int r = 0; r < 24; ++r)
        for(int c = 0; c < 40; ++c)
          image[r][c] = static_cast<uint8_t>(r * 7 + c * 3 + frame * 11);
      return image;
    };
    // Capture times (microseconds) a long way from 0, at an uneven rate; matroska stores milliseconds.
    const MediaTime origin(5'000'000'000);
    const std::vector<MediaTime> times {origin + MediaTime(12'000), origin + MediaTime(45'000), origin + MediaTime(79'000),
                                        origin + MediaTime(111'000)};
    const auto depthPath = temporaryVideoPath("-depth.mkv");
    const auto irPath = temporaryVideoPath("-ir.mkv");
    {
      // Both files measure time from the same origin, so they line up.
      const nlohmann::json options {{"timeOrigin", origin.count()}};
      auto depth = FfmpegMediaWriter::open(depthPath.string(), options);
      auto ir = FfmpegMediaWriter::open(irPath.string(), options);
      REQUIRE(depth.isSuccess());
      REQUIRE(ir.isSuccess());
      for(std::size_t i = 0; i < times.size(); ++i) {
        REQUIRE(depth.value()->writeVideo(depthImage(int(i)), times[i]));
        REQUIRE(ir.value()->writeVideo(irImage(int(i)), times[i]));
      }
      REQUIRE(depth.value()->close());
      REQUIRE(ir.value()->close());
    }
    {
      auto stream = openInputStream<TimedImage<Array<uint16_t, 2>>>(depthPath.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      std::size_t i = 0;
      for(const auto &frame : stream) {
        REQUIRE(i < times.size());
        CHECK(frame.timestamp == times[i] - origin);
        const auto expected = depthImage(int(i));
        REQUIRE(frame.image.range() == expected.range());
        int differences = 0;
        for(int r : expected.range(0))
          for(int c : expected.range(1))
            differences += frame.image[r][c] != expected[r][c] ? 1 : 0;
        CHECK(differences == 0);
        ++i;
      }
      CHECK(i == times.size());
    }
    {
      auto stream = openInputStream<TimedImage<Array<uint8_t, 2>>>(irPath.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      std::size_t i = 0;
      for(const auto &frame : stream) {
        REQUIRE(i < times.size());
        CHECK(frame.timestamp == times[i] - origin);
        const auto expected = irImage(int(i));
        REQUIRE(frame.image.range() == expected.range());
        int differences = 0;
        for(int r : expected.range(0))
          for(int c : expected.range(1))
            differences += frame.image[r][c] != expected[r][c] ? 1 : 0;
        CHECK(differences == 0);
        ++i;
      }
      CHECK(i == times.size());
    }
    // Through RavlIO too (into .nut), without a detour through RGB.
    {
      const auto nutPath = temporaryVideoPath("-depth.nut");
      {
        auto output = openOutputStream<Array<uint16_t, 2>>(nutPath.string(), {{"fps", 30}});
        output.put(depthImage(3));
        REQUIRE(output.close());
      }
      auto stream = openInputStream<Array<uint16_t, 2>>(nutPath.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      const auto image = stream.get();
      const auto expected = depthImage(3);
      REQUIRE(image.range() == expected.range());
      int differences = 0;
      for(int r : expected.range(0))
        for(int c : expected.range(1))
          differences += image[r][c] != expected[r][c] ? 1 : 0;
      CHECK(differences == 0);
      std::filesystem::remove(nutPath);
    }
    // A codec that can't store 16-bit grey exactly is refused rather than losing depth.
    {
      const auto lossyPath = temporaryVideoPath("-lossy.mkv");
      {
        auto writer = FfmpegMediaWriter::open(lossyPath.string(), nlohmann::json {{"codec", "mpeg4"}});
        REQUIRE(writer.isSuccess());
        CHECK_FALSE(writer.value()->writeVideo(depthImage(0)));
      }
      std::filesystem::remove(lossyPath);
    }
    std::filesystem::remove(depthPath);
    std::filesystem::remove(irPath);
  }

  TEST_CASE("Recordings carry their metadata and sidecar", "[Video][IO]")
  {
    initIO();
    // A sidecar of a few kB, as a recorder would store beside the clip.
    nlohmann::json sidecar {{"camera", "Intel RealSense D455"}, {"serial", "234322307775"}};
    for(int i = 0; i < 200; ++i)
      sidecar["frames"].push_back({{"index", i}, {"time_us", 1000000 + i * 33333}});
    const nlohmann::json tags {{"creation_time", "2026-12-01T10:00:00.000000Z"},
                               {"title", "clip-0001"},
                               {"comment", "test recording"},
                               {"camera", "Logitech StreamCam"},
                               {"camera_serial", "7FA2D1D5"},
                               {"source_url", "camera://serial=7FA2D1D5"}};
    auto writeClip = [](const std::filesystem::path &path, const nlohmann::json &options) {
      auto writer = FfmpegMediaWriter::open(path.string(), options);
      REQUIRE(writer.isSuccess());
      for(int i = 0; i < 3; ++i)
        REQUIRE(writer.value()->writeVideo(makeImage(32, 16, i)));
      REQUIRE(writer.value()->close());
    };
    SECTION("Matroska: tags, stream tags and an attachment")
    {
      const auto path = temporaryVideoPath(".mkv");
      writeClip(path, {{"codec", "ffv1"},
                       {"metadata", tags},
                       {"videoMetadata", {{"title", "depth"}, {"depth_scale_m", 0.001}}},
                       {"attachments", {{{"name", "sidecar.json"}, {"mimeType", "application/json"}, {"data", sidecar.dump()}}}}});
      auto container = FfmpegMediaContainer::openFile(path.string()).value();
      auto ffmpeg = std::dynamic_pointer_cast<FfmpegMediaContainer>(container);
      REQUIRE(ffmpeg);
      CHECK(container->metadata("title") == "clip-0001");
      CHECK(container->metadata("camera_serial") == "7FA2D1D5");
      CHECK(container->metadata("source_url") == "camera://serial=7FA2D1D5");
      CHECK(container->metadata("stream_0_title") == "depth");
      CHECK(container->metadata("stream_0_depth_scale_m") == "0.001");
      const auto attachments = ffmpeg->attachments();
      REQUIRE(attachments.size() == 1);
      CHECK(attachments[0].name == "sidecar.json");
      CHECK(attachments[0].mimeType == "application/json");
      CHECK(nlohmann::json::parse(attachments[0].data) == sidecar);
      // The attachment doesn't get in the way of reading the video.
      auto stream = openInputStream<Array<PixelRGB8, 2>>(path.string(), defaultLoadFormatHint(false));
      REQUIRE(stream.valid());
      int frames = 0;
      for(const auto &image : stream) {
        CHECK(image.range() == IndexRange<2>({16, 32}));
        ++frames;
      }
      CHECK(frames == 3);
      std::filesystem::remove(path);
    }
    SECTION("MP4 keeps custom tags, including a large one; attachments need Matroska")
    {
      const auto path = temporaryVideoPath(".mp4");
      nlohmann::json mp4Tags = tags;
      mp4Tags["sidecar"] = sidecar.dump();
      writeClip(path, {{"codec", "mpeg4"}, {"metadata", mp4Tags}});
      auto container = FfmpegMediaContainer::openFile(path.string()).value();
      CHECK(container->metadata("title") == "clip-0001");
      CHECK(container->metadata("camera_serial") == "7FA2D1D5");
      CHECK(container->metadata("creation_time").starts_with("2026-12-01T10:00:00"));
      CHECK(nlohmann::json::parse(container->metadata("sidecar")) == sidecar);
      std::filesystem::remove(path);
      CHECK_FALSE(FfmpegMediaWriter::open(path.string(), {{"attachments", {{{"name", "a.json"}, {"data", "{}"}}}}}).isSuccess());
      std::filesystem::remove(path);
    }
  }
  TEST_CASE("A decoder that fails part way through open-GOP video is replaced without losing a frame", "[Video][IO]")
  {
    // Frame n is a flat grey of 20 + 6n. Keyframes every 12 frames, B-frames, open GOPs: the decode is made to
    // fail after each number of packets in turn, so the failure falls at every place in a GOP, and every frame
    // must still come out once, in order, with its time. The audio alongside must too: going back to decode the
    // video again decodes the audio again, and it used to be queued twice when the video had to go back further.
    const std::string codec = GENERATE(as<std::string> {}, "libx264", "libx265");
    INFO(codec);
    const auto path = temporaryVideoPath(".mp4");
    const int count = 40;
    {
      nlohmann::json options {{"codec", codec}, {"fps", 30}, {"gop", 12}, {"crf", 5}, {"audio", {{"codec", "aac"}, {"channels", 1}}}};
      if(codec == "libx264")
        options["encoderOptions"] = {{"bf", 3}, {"x264-params", "open-gop=1:scenecut=0"}};
      else
        options["encoderOptions"] = {{"x265-params", "open-gop=1:scenecut=0:log-level=error"}};
      auto writer = FfmpegMediaWriter::open(path.string(), options);
      if(!writer.isSuccess())
        SKIP("No " << codec << " encoder");
      for(int n = 0; n < count; ++n) {
        Array<PixelRGB8, 2> image({48, 64});
        const auto grey = static_cast<uint8_t>(20 + 6 * n);
        fill(image, PixelRGB8(grey, grey, grey));
        const MediaTime time(n * 1000000 / 30);
        REQUIRE(writer.value()->writeVideo(image, time));
        Array<float, 2> samples({1600, 1});// 1/30 s at 48 kHz
        for(int i = 0; i < 1600; ++i)
          samples(i, 0) = 0.2f * float(std::sin(2.0 * 3.141592653589793 * 440.0 * double(n * 1600 + i) / 48000.0));
        REQUIRE(writer.value()->writeAudio(AudioChunk<float>(std::move(samples), 48000), time));
      }
      REQUIRE(writer.value()->close());
    }
    auto open = [&]() {
      FfmpegMediaContainer::FileOptions options;
      options.hardwareDecode = false;
      options.deliverRgb = true;
      auto container = FfmpegMediaContainer::openFile(path.string(), options);
      REQUIRE(container.isSuccess());
      return std::dynamic_pointer_cast<FfmpegMediaContainer>(container.value());
    };
    // Each frame's number (from its picture; -1 for audio) and time (us), in the order delivered.
    auto readAll = [](StreamIterator &it) {
      std::vector<std::pair<int, int64_t>> frames;
      while(it.currentFrame()) {
        int number = -1;
        if(it.currentFrame()->streamType() == StreamType::Video) {
          auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it.currentFrame().get());
          REQUIRE(rgb);
          number = int(std::lround((double(rgb->data()[24][32].get<ImageChannel::Green>()) - 20.0) / 6.0));
        }
        frames.emplace_back(number, it.currentFrame()->timestamp().count());
        (void)it.next();
      }
      return frames;
    };
    const std::vector<std::size_t> both {0, 1};
    const auto expected = readAll(*open()->createIterator(both).value());
    REQUIRE(std::ranges::count_if(expected, [](const auto &f) { return f.first >= 0; }) == count);
    REQUIRE(std::ranges::count_if(expected, [](const auto &f) { return f.first < 0; }) > count);
    const long packets = long(expected.size()) + 8;
    for(long after = 0; after < packets; ++after) {
      INFO("fails after " << after << " packets");
      auto container = open();
      container->simulateDecoderFailure(after);
      CHECK(readAll(*container->createIterator(both).value()) == expected);
    }
    std::filesystem::remove(path);
  }

  TEST_CASE("Seeks land on the frame asked for in open-GOP video", "[Video][IO]")
  {
    // Frame n is a flat grey of 20 + 6n, so the picture says which frame it is. Open GOPs (x264's open-gop with
    // B-frames) put frames shown before a keyframe after it in the file: a seek used to start at that keyframe,
    // where they can't be decoded, and land 1 to 3 frames late, reporting success.
    // x265 uses open GOPs by default.
    const std::string codec = GENERATE(as<std::string> {}, "libx264", "libx265");
    INFO(codec);
    const auto path = temporaryVideoPath(".mp4");
    const int count = 36;
    {
      nlohmann::json options {{"codec", codec}, {"fps", 30}, {"gop", 12}, {"crf", 5}};
      if(codec == "libx264")
        options["encoderOptions"] = {{"bf", 3}, {"x264-params", "open-gop=1:scenecut=0"}};
      else
        options["encoderOptions"] = {{"x265-params", "open-gop=1:scenecut=0:log-level=error"}};
      auto writer = FfmpegMediaWriter::open(path.string(), options);
      if(!writer.isSuccess())
        SKIP("No " << codec << " encoder");
      for(int n = 0; n < count; ++n) {
        Array<PixelRGB8, 2> image({48, 64});
        const auto grey = static_cast<uint8_t>(20 + 6 * n);
        fill(image, PixelRGB8(grey, grey, grey));
        REQUIRE(writer.value()->writeVideo(image));
      }
      REQUIRE(writer.value()->close());
    }
    FfmpegMediaContainer::FileOptions options;
    options.hardwareDecode = false;
    options.deliverRgb = true;
    options.frameIndex = true;
    // previous() keeping no frames, fewer than a GOP, and the default.
    options.stepBackFrames = GENERATE(as<std::size_t> {}, 0, 3, 32);
    INFO("stepBackFrames " << options.stepBackFrames);
    auto container = FfmpegMediaContainer::openFile(path.string(), options);
    REQUIRE(container.isSuccess());
    auto made = container.value()->createIterator(0);
    REQUIRE(made.isSuccess());
    auto it = made.value();
    const auto frameNumber = [&it]() {
      auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it->currentFrame().get());
      REQUIRE(rgb);
      return int(std::lround((double(rgb->data()[24][32].get<ImageChannel::Green>()) - 20.0) / 6.0));
    };

    std::vector<MediaTime> times;
    while(it->currentFrame()) {
      CHECK(frameNumber() == int(times.size()));
      times.push_back(it->currentFrame()->timestamp());
      (void)it->next();
    }
    REQUIRE(times.size() == std::size_t(count));
    // The index lists the times frames are delivered with (B-frames and the edit list they bring included).
    const auto *indexed = std::dynamic_pointer_cast<FfmpegMediaContainer>(container.value())->frameTimes(0);
    REQUIRE(indexed);
    CHECK(*indexed == times);

    // Every frame, in an order that jumps back and forth across GOPs.
    for(int k = 0; k < count; ++k) {
      const int n = (k * 7) % count;
      REQUIRE(it->seek(times[std::size_t(n)], SeekFlags::Precise).isSuccess());
      CHECK(it->currentFrame()->timestamp() == times[std::size_t(n)]);
      CHECK(frameNumber() == n);
      CHECK(it->positionIndex() == n);
      REQUIRE(it->seekToIndex(n).isSuccess());
      CHECK(frameNumber() == n);
    }
    // Back from the last frame, one at a time.
    REQUIRE(it->seek(times.back(), SeekFlags::Precise).isSuccess());
    for(int n = count - 2; n >= 0; --n) {
      REQUIRE(it->previous().isSuccess());
      CHECK(frameNumber() == n);
      if(n % 5 == 0) {
        // next() carries on from the frame previous() stepped back to.
        REQUIRE(it->next().isSuccess());
        CHECK(frameNumber() == n + 1);
        REQUIRE(it->previous().isSuccess());
        CHECK(frameNumber() == n);
      }
    }
    // A walk mostly backwards, with steps forward, from the last frame: previous() takes kept frames and
    // decodes again where it must.
    {
      REQUIRE(it->seek(times.back(), SeekFlags::Precise).isSuccess());
      std::mt19937 rng(3);
      int n = count - 1;
      for(int step = 0; step < 120; ++step) {
        const bool back = (rng() % 3) != 0;
        if(back && n > 0) {
          REQUIRE(it->previous().isSuccess());
          --n;
        } else if(n + 1 < count) {
          REQUIRE(it->next().isSuccess());
          ++n;
        } else {
          continue;
        }
        INFO("step " << step);
        CHECK(frameNumber() == n);
        CHECK(it->currentFrame()->timestamp() == times[std::size_t(n)]);
      }
      // A seek forgets the kept frames.
      REQUIRE(it->seek(times[20], SeekFlags::Precise).isSuccess());
      REQUIRE(it->previous().isSuccess());
      CHECK(frameNumber() == 19);
    }
    // From the end (past the last frame) back to the last.
    REQUIRE(it->seek(times.back(), SeekFlags::Precise).isSuccess());
    CHECK_FALSE(it->next().isSuccess());
    REQUIRE(it->previous().isSuccess());
    CHECK(frameNumber() == count - 1);
    CHECK_FALSE(it->next().isSuccess());
    container.value()->close();
    std::filesystem::remove(path);
  }
  TEST_CASE("seekToIndex counts from the stream's first frame", "[Video][IO]")
  {
    // A file starting at 5 s: index n used to be taken as the time n / fps, before the first frame.
    const auto path = temporaryVideoPath(".mkv");
    const int count = 20;
    {
      auto writer = FfmpegMediaWriter::open(path.string(), {{"fps", 30}, {"timeOrigin", 0}});
      REQUIRE(writer.isSuccess());
      for(int n = 0; n < count; ++n) {
        Array<PixelRGB8, 2> image({48, 64});
        const auto grey = static_cast<uint8_t>(20 + 6 * n);
        fill(image, PixelRGB8(grey, grey, grey));
        REQUIRE(writer.value()->writeVideo(image, MediaTime(5000000 + int64_t(n) * 1000000 / 30)));
      }
      REQUIRE(writer.value()->close());
    }
    FfmpegMediaContainer::FileOptions options;
    options.deliverRgb = true;
    auto container = FfmpegMediaContainer::openFile(path.string(), options);
    REQUIRE(container.isSuccess());
    auto it = container.value()->createIterator(0).value();
    REQUIRE(it->currentFrame());
    CHECK(it->currentFrame()->timestamp() >= MediaTime(4990000));
    for(int n : {7, 0, 19, 12}) {
      REQUIRE(it->seekToIndex(n).isSuccess());
      auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it->currentFrame().get());
      REQUIRE(rgb);
      CHECK(std::lround((rgb->data()[24][32].get<ImageChannel::Green>() - 20.0) / 6.0) == n);
    }
    container.value()->close();
    std::filesystem::remove(path);
  }
  TEST_CASE("With a frame index seekToIndex goes to exactly frame n", "[Video][IO]")
  {
    // Uneven spacing and a 1 s gap: without the index, the frame rate estimate misses most frames.
    const auto path = temporaryVideoPath(".mkv");
    const int count = 30;
    std::vector<MediaTime> written;
    {
      auto writer = FfmpegMediaWriter::open(path.string(), {{"fps", 30}, {"timeOrigin", 0}});
      REQUIRE(writer.isSuccess());
      int64_t time = 2000000;
      for(int n = 0; n < count; ++n) {
        Array<PixelRGB8, 2> image({48, 64});
        const auto grey = static_cast<uint8_t>(20 + 6 * n);
        fill(image, PixelRGB8(grey, grey, grey));
        REQUIRE(writer.value()->writeVideo(image, MediaTime(time)));
        written.emplace_back(time);
        time += (n == 12) ? 1000000 : (n % 3 == 0 ? 20000 : 50000);
      }
      REQUIRE(writer.value()->close());
    }
    FfmpegMediaContainer::FileOptions options;
    options.deliverRgb = true;
    options.frameIndex = true;
    auto container = FfmpegMediaContainer::openFile(path.string(), options);
    REQUIRE(container.isSuccess());
    auto it = container.value()->createIterator(0).value();
    const auto *times = std::dynamic_pointer_cast<FfmpegMediaContainer>(container.value())->frameTimes(0);
    REQUIRE(times);
    CHECK(times->size() == std::size_t(count));
    for(int k = 0; k < count; ++k) {
      const int n = (k * 11) % count;
      REQUIRE(it->seekToIndex(n).isSuccess());
      auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(it->currentFrame().get());
      REQUIRE(rgb);
      CHECK(std::lround((rgb->data()[24][32].get<ImageChannel::Green>() - 20.0) / 6.0) == n);
      CHECK(it->positionIndex() == n);
    }
    (void)it->next();
    CHECK(it->positionIndex() == ((11 * (count - 1)) % count) + 1);
    // Past the last frame: the end.
    CHECK(it->seekToIndex(count).error() == VideoErrorCode::EndOfStream);
    CHECK_FALSE(it->currentFrame());
    container.value()->close();

    // Through RavlIO, with the load hint.
    {
      auto stream = openInputStream<Array<PixelRGB8, 2>>(path.string(), nlohmann::json {{"frameIndex", true}});
      REQUIRE(stream.valid());
      int n = 0;
      for(auto &image : stream) {
        CHECK(std::lround((image[24][32].get<ImageChannel::Green>() - 20.0) / 6.0) == n);
        ++n;
      }
      CHECK(n == count);
    }
    std::filesystem::remove(path);
  }
} // namespace Ravl2::Video