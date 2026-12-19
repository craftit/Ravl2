//
// Created by charles galambos on 12/09/2025.
//

#include <set>
#include <vector>

#include "Ravl2/Catch2checks.hh"
#include "Ravl2/Resource.hh"
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Pixel/PixelPlane.hh"
#include "Ravl2/Video/VideoIO.hh"
#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Logging.hh"

namespace Ravl2::Video
{
  [[maybe_unused]] void init()
  {
    initIO(); // make sure video io is linked.
  }

  TEST_CASE("VideoStreamIO", "[IO]")
  {
    initIO(); // make sure video io is linked.
    std::string fn = "sample-5s.mp4";
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    fn = Ravl2::findFileResource("data", fn, true);

    using ImageT = Ravl2::Array<Ravl2::PixelRGB8, 2>;
    StreamInputProxy<ImageT> inputStream = Ravl2::openInputStream<ImageT>(fn, defaultLoadFormatHint(true));
    CHECK(inputStream.valid());
    auto image = inputStream.get();
    CHECK(!image.empty());
  }

  TEST_CASE("VideoStreamIO reaches end of stream", "[IO]")
  {
    initIO();
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    const std::string fn = Ravl2::findFileResource("data", "sample-5s.mp4", true);

    // The reader used to return the last frame forever once the file ended.
    // Read the decoder's native type, with no colour pass: untagged 1080p is BT.709 limited range.
    using ImageT = Ravl2::YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>;
    auto inputStream = Ravl2::openInputStream<ImageT>(fn, defaultLoadFormatHint(false));
    REQUIRE(inputStream.valid());
    size_t count = 0;
    for([[maybe_unused]] const auto &image : inputStream) {
      if(++count > 1000)
        break;
    }
    // sample-5s.mp4 has 171 video frames.
    CHECK(count == 171);
  }

  TEST_CASE("FfmpegMultiStreamIterator_Basic", "[Video]")
  {
#if 0
      addResourcePath("data", RAVL_SOURCE_DIR "/data");
      auto fn = Ravl2::findFileResource("data", "sample-5s.mp4", true);
#else
      std::string fn = RAVL_SOURCE_DIR "/../data/sample-5s.mp4";
#endif
    {
      std::shared_ptr<FfmpegMediaContainer> container;
      //! Open the media container
      {
        auto containerResult = FfmpegMediaContainer::openFile(fn);
        REQUIRE(containerResult.isSuccess());
        container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
        REQUIRE(container != nullptr);
      }
      {
        //! Create a multi-stream iterator with default settings (all streams)
        FfmpegMultiStreamIterator iterator(container);

        //! Check iterator is valid
        CHECK(!iterator.isAtEnd());

        //! Get the first frame
        auto frame = iterator.currentFrame();
        REQUIRE(frame != nullptr);

        //! Check frame has valid timestamp
        CHECK(frame->timestamp().count() >= 0);
      }
      REQUIRE(container != nullptr);
      container.reset();
    }
    SPDLOG_INFO("Test complete");
  }

  TEST_CASE("FfmpegMultiStreamIterator getFrameById leaves the iterator where it was", "[Video]")
  {
    initIO();
    const std::string fn = RAVL_SOURCE_DIR "/../data/sample-5s.mp4";
    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    // Reference: ids of the first 12 frames read straight through, from a separate container (a second iterator on
    // the same container starts wherever the shared demuxer was left).
    std::vector<StreamItemId> ids;
    {
      auto refContainer = std::dynamic_pointer_cast<FfmpegMediaContainer>(FfmpegMediaContainer::openFile(fn).value());
      REQUIRE(refContainer != nullptr);
      FfmpegMultiStreamIterator ref(refContainer);
      for(int i = 0; i < 12 && ref.currentFrame(); ++i) {
        ids.push_back(ref.currentFrame()->id());
        (void)ref.next();
      }
    }
    REQUIRE(ids.size() == 12);

    FfmpegMultiStreamIterator it(container);
    for(int i = 0; i < 8; ++i)
      (void)it.next();
    REQUIRE(it.currentFrame()->id() == ids[8]);
    // Looking up an earlier frame used to seek this iterator's shared demuxer.
    auto found = it.getFrameById(ids[3]);
    REQUIRE(found.isSuccess());
    CHECK(found.value()->id() == ids[3]);
    CHECK(it.currentFrame()->id() == ids[8]);
    (void)it.next();
    CHECK(it.currentFrame()->id() == ids[9]);
  }

  TEST_CASE("Single-stream iterator seeks to frames", "[Video]")
  {
    initIO();
    const std::string fn = RAVL_SOURCE_DIR "/../data/sample-5s.mp4";
    auto container = FfmpegMediaContainer::openFile(fn).value();
    std::size_t videoIndex = container->streamCount();
    for(std::size_t i = 0; i < container->streamCount(); ++i)
      if(container->streamType(i) == StreamType::Video)
        videoIndex = i;
    REQUIRE(videoIndex < container->streamCount());
    auto itResult = container->createIterator(videoIndex);
    REQUIRE(itResult.isSuccess());
    auto it = itResult.value();
    // Forward and backward precise seeks land on the first frame at or after the target (they used to report
    // success and stay on the first frame).
    for(int64_t targetUs : {2500000, 1000000, 4000000, 500000}) {
      REQUIRE(it->seek(MediaTime(targetUs), SeekFlags::Precise).isSuccess());
      REQUIRE(it->currentFrame());
      const auto ts = it->currentFrame()->timestamp().count();
      CHECK(ts >= targetUs);
      CHECK(ts < targetUs + 50000);// within about a frame at 30 fps
      CHECK_FALSE(it->isAtEnd());
    }
    // Seeking past the end fails rather than reporting success.
    CHECK_FALSE(it->seek(MediaTime(60000000), SeekFlags::Precise).isSuccess());
  }

  TEST_CASE("FfmpegMultiStreamIterator_Frame_Presentation_Order", "[Video]")
  {
    initIO();
    std::string fn = "sample-5s.mp4";
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    fn = Ravl2::findFileResource("data", fn, true);

    //! Open the media container
    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    //! Create a multi-stream iterator for the video stream only
    std::vector<std::size_t> videoStreams;
    for (std::size_t i = 0; i < container->streamCount(); ++i)
    {
      if (container->streamType(i) == StreamType::Video)
      {
        videoStreams.push_back(i);
        break; // Just get the first video stream
      }
    }
    REQUIRE(!videoStreams.empty());

    FfmpegMultiStreamIterator iterator(container, videoStreams);

    //! Track presentation timestamps to ensure they're monotonically increasing
    MediaTime previousPts(-1);
    int frameCount = 0;
    const int MAX_FRAMES_TO_CHECK = 20; // Limit the number of frames we check

    while (!iterator.isAtEnd() && frameCount < MAX_FRAMES_TO_CHECK)
    {
      auto frame = iterator.currentFrame();
      REQUIRE(frame != nullptr);

      MediaTime currentPts = frame->timestamp();

      //! For the first frame, just record the PTS
      if (previousPts.count() < 0)
      {
        previousPts = currentPts;
      }
      else
      {
        //! Check that frames are in increasing presentation order
        CHECK(currentPts >= previousPts);
        previousPts = currentPts;
      }

      iterator.next();
      frameCount++;
    }

    //! Ensure we read at least some frames
    CHECK(frameCount > 0);
  }

  TEST_CASE("FfmpegMultiStreamIterator_Seeking", "[Video]")
  {
    initIO();
    // Initialize logging to ensure debug messages are visible in debug builds
    Ravl2::initializeLogging();
    std::string fn = "sample-5s.mp4";
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    fn = Ravl2::findFileResource("data", fn, true);

    //! Open the media container
    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    //! Create a multi-stream iterator
    FfmpegMultiStreamIterator iterator(container);

    //! Skip the test if seeking isn't supported for this container/file
    if (!iterator.canSeek())
    {
      SKIP("This media file doesn't support seeking");
      return;
    }

    //! Get the duration
    MediaTime duration = iterator.duration();
    REQUIRE(duration.count() > 0);

    //! Seek to the middle of the stream
    MediaTime midPoint = duration / 2;
    auto seekResult = iterator.seek(midPoint);
    REQUIRE(seekResult.isSuccess());

    //! Get the frame at the seek position
    auto frame = iterator.currentFrame();
    REQUIRE(frame != nullptr);

    //! Verify the timestamp is close to where we sought to
    MediaTime frameTime = frame->timestamp();
    //! Check that the frame timestamp is within a reasonable range of the seek position
    //! Typically we can only seek to a keyframe, so the actual frame might be slightly
    //! before or after the requested position
    CHECK(frameTime >= midPoint - MediaTime(1000000));
    CHECK(frameTime <= midPoint + MediaTime(1000000)); // Within 1 second either direction

    //! Test seeking back to the beginning
    seekResult = iterator.reset();
    REQUIRE(seekResult.isSuccess());

    frame = iterator.currentFrame();
    REQUIRE(frame != nullptr);

    //! First frame should have a small timestamp
    CHECK(frame->timestamp().count() < 1000000); // Less than 1 second
  }

  TEST_CASE("Single-stream iterator steps backwards through frames", "[Video]")
  {
    initIO();
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    const std::string fn = Ravl2::findFileResource("data", "sample-5s.mp4", true);

    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    std::vector<std::size_t> videoStreams;
    for(std::size_t i = 0; i < container->streamCount(); ++i) {
      if(container->streamType(i) == StreamType::Video) {
        videoStreams.push_back(i);
        break;
      }
    }
    REQUIRE(!videoStreams.empty());

    FfmpegMultiStreamIterator iterator(container, videoStreams);
    constexpr int kForwardFrameCount = 45;
    constexpr int kBackwardFrameCount = 5;
    std::vector<int64_t> timestamps;
    timestamps.reserve(kForwardFrameCount);

    for(int i = 0; i < kForwardFrameCount; ++i) {
      const auto frame = iterator.currentFrame();
      REQUIRE(frame != nullptr);
      timestamps.push_back(frame->timestamp().count());
      if(i + 1 < kForwardFrameCount) {
        REQUIRE(iterator.next().isSuccess());
      }
    }

    for(int i = 1; i <= kBackwardFrameCount; ++i) {
      REQUIRE(iterator.previous().isSuccess());
      const auto frame = iterator.currentFrame();
      REQUIRE(frame != nullptr);
      const auto expectedTimestamp = timestamps[static_cast<std::size_t>(kForwardFrameCount - i - 1)];
      CHECK(frame->timestamp().count() == expectedTimestamp);
    }

    const int64_t frameDuration = timestamps[1] - timestamps[0];
    REQUIRE(iterator.seek(MediaTime(timestamps.back()), SeekFlags::Precise).isSuccess());
    for(int i = 1; i <= kBackwardFrameCount; ++i) {
      const auto currentFrame = iterator.currentFrame();
      REQUIRE(currentFrame != nullptr);
      const int64_t targetTimestamp = currentFrame->timestamp().count() - frameDuration - 1;
      REQUIRE(iterator.seek(MediaTime(targetTimestamp), SeekFlags::Precise).isSuccess());
      const auto frame = iterator.currentFrame();
      REQUIRE(frame != nullptr);
      const auto expectedTimestamp = timestamps[static_cast<std::size_t>(kForwardFrameCount - i - 1)];
      CHECK(frame->timestamp().count() == expectedTimestamp);
    }
  }

  TEST_CASE("FfmpegMultiStreamIterator_Multiple_Streams", "[Video]")
  {
    initIO();
    std::string fn = "sample-5s.mp4";
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    fn = Ravl2::findFileResource("data", fn, true);

    //! Open the media container
    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    //! Skip test if file doesn't have multiple streams
    if (container->streamCount() < 2)
    {
      SKIP("Test file doesn't have multiple streams");
      return;
    }

    //! Create a multi-stream iterator with all streams
    FfmpegMultiStreamIterator iterator(container);

    //! Process a few frames to check stream switching works properly
    int frameCount = 0;
    const int MAX_FRAMES_TO_CHECK = 20;
    std::set<std::size_t> seenStreamIndices;

    while (!iterator.isAtEnd() && frameCount < MAX_FRAMES_TO_CHECK)
    {
      frameCount++;
      seenStreamIndices.insert(iterator.currentStreamIndex());
      iterator.next();
    }

    //! We should have seen frames from at least one stream
    CHECK(!seenStreamIndices.empty());

    //! Print information about which streams we saw
    INFO("Saw frames from " << seenStreamIndices.size() << " different streams");
  }

  TEST_CASE("Video and audio read together come out in time order with none lost", "[Video]")
  {
    // Frames are delivered as soon as every stream has reached their time, not after a fixed read-ahead.
    initIO();
    const std::string fn = RAVL_SOURCE_DIR "/../data/sample-5s.mp4";
    auto count = [&](std::size_t stream) {
      auto c = FfmpegMediaContainer::openFile(fn).value();
      auto it = c->createIterator(stream).value();
      std::size_t n = 0;
      while(it->currentFrame()) {
        ++n;
        (void)it->next();
      }
      return n;
    };
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(FfmpegMediaContainer::openFile(fn).value());
    REQUIRE(container->streamCount() == 2);
    const std::size_t expected[2] = {count(0), count(1)};
    FfmpegMultiStreamIterator it(container);
    for(MediaTime start : {MediaTime(-1), MediaTime(2000000)}) {
      if(start >= MediaTime(0))
        REQUIRE(it.seek(start, SeekFlags::Precise).isSuccess());
      std::size_t seen[2] = {0, 0};
      MediaTime last(-1);
      while(it.currentFrame()) {
        CHECK(it.currentFrame()->timestamp() >= last);
        last = it.currentFrame()->timestamp();
        ++seen[it.currentStreamIndex()];
        (void)it.next();
      }
      if(start < MediaTime(0)) {
        CHECK(seen[0] == expected[0]);
        CHECK(seen[1] == expected[1]);
      } else {
        CHECK(seen[0] > 0);
        CHECK(seen[1] > 0);
      }
    }
  }

  TEST_CASE("FfmpegMultiStreamIterator_Successive_Frame_Timecodes", "[Video]")
  {
    initIO();
    std::string fn = "sample-5s.mp4";
    addResourcePath("data", RAVL_SOURCE_DIR "/data");
    fn = Ravl2::findFileResource("data", fn, true);

    //! Open the media container
    auto containerResult = FfmpegMediaContainer::openFile(fn);
    REQUIRE(containerResult.isSuccess());
    auto container = std::dynamic_pointer_cast<FfmpegMediaContainer>(containerResult.value());
    REQUIRE(container != nullptr);

    //! Find first video stream
    std::vector<std::size_t> videoStreams;
    for (std::size_t i = 0; i < container->streamCount(); ++i)
    {
      if (container->streamType(i) == StreamType::Video)
      {
        videoStreams.push_back(i);
        break;
      }
    }
    REQUIRE(!videoStreams.empty());

    FfmpegMultiStreamIterator iterator(container, videoStreams);
    REQUIRE(!iterator.isAtEnd());

    //! Iterate through a number of frames and check timestamp progression
    const int MAX_FRAMES = 100; //!< Limit frames to inspect
    MediaTime previousPts(-1);
    std::vector<long long> deltas; //!< Microsecond deltas between frames
    int framesSeen = 0;

    while (!iterator.isAtEnd() && framesSeen < MAX_FRAMES)
    {
      auto frame = iterator.currentFrame();
      REQUIRE(frame != nullptr);
      MediaTime pts = frame->timestamp();

      if (previousPts.count() >= 0)
      {
        auto delta = pts.count() - previousPts.count();
        //! Delta must be positive (strictly increasing PTS)
        CHECK(delta > 0);
        //! Delta should be less than 0.5s to be plausible for typical video material
        CHECK(delta < 500000); // 500 ms
        if (delta > 0 && delta < 500000)
          deltas.push_back(delta);
      }
      previousPts = pts;
      iterator.next();
      ++framesSeen;
    }

    CHECK(framesSeen > 2); //!< Should have seen at least a few frames
    CHECK(!deltas.empty());

    //! Compute average delta to ensure an overall sensible frame rate
    long long sum = 0;
    for (auto d : deltas) sum += d;
    long long avg = sum / static_cast<long long>(deltas.size());

    INFO("Average frame delta: " << avg << " microseconds across " << deltas.size() << " intervals");

    //! Average delta should correspond to a frame rate between ~2 fps (500000 us) and 200 fps (5000 us)
    CHECK(avg >= 5000);
    CHECK(avg <= 500000);
  }
}
