//
// Live network streams (NetworkStream.hh): a sender in the test streams over loopback, so no camera or server is
// needed.
//

#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <unistd.h>

#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Video/FfmpegMediaWriter.hh"
#include "Ravl2/Video/NetworkStream.hh"
#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/LatestFrameReader.hh"
#include "Ravl2/Video/FfmpegMultiStreamIterator.hh"
#include "Ravl2/Video/TimedImage.hh"
#include "Ravl2/Video/VideoIO.hh"

namespace Ravl2::Video
{
  namespace
  {
    using namespace std::chrono_literals;

    //! A port for this test process (tests run in parallel, one per process).
    int testPort(int offset)
    {
      return 20000 + (::getpid() % 2000) * 8 + offset;
    }

    //! Streams 64x48 frames of one colour at 25 fps to 'url' (in 'format') from a thread, in bursts: send for each
    //! duration in 'bursts', pausing 'pause' between them (closing and reopening the sender).
    class Sender
    {
    public:
      Sender(std::string url, std::string format, std::vector<std::chrono::milliseconds> bursts,
             std::chrono::milliseconds pause = 0ms, std::chrono::milliseconds startDelay = 0ms, std::string codec = "mpeg2video")
          : mThread([=, this](const std::stop_token &stop) {
              std::this_thread::sleep_for(startDelay);
              Array<PixelRGB8, 2> image(IndexRange<2>({{0, 47}, {0, 63}}));
              fill(image, PixelRGB8(200, 40, 40));
              for(std::size_t b = 0; b < bursts.size() && !stop.stop_requested(); ++b) {
                if(b > 0)
                  std::this_thread::sleep_for(pause);
                nlohmann::json options {{"format", format}, {"codec", codec}, {"fps", 25}, {"gop", 5}};
                if(format == "rtsp")
                  options["muxerOptions"] = {{"rtsp_transport", "tcp"}};
                auto writer = FfmpegMediaWriter::open(url, options);
                if(!writer.isSuccess())
                  continue;
                ++mOpened;
                const auto end = std::chrono::steady_clock::now() + bursts[b];
                while(std::chrono::steady_clock::now() < end && !stop.stop_requested()) {
                  if(writer.value()->writeVideo(image))
                    ++mSent;
                  std::this_thread::sleep_for(40ms);
                }
                static_cast<void>(writer.value()->close());
              }
            })
      {}

      int sent() const { return mSent; }
      int opened() const { return mOpened; }

    private:
      std::atomic<int> mSent {0};
      std::atomic<int> mOpened {0};
      std::jthread mThread;// last: stopped first
    };
  }// namespace

  TEST_CASE("Network stream URLs take RAVL2 options after the hash", "[Video][Network]")
  {
    CHECK(isNetworkStreamProtocol("rtsp"));
    CHECK(isNetworkStreamProtocol("SRT"));
    CHECK(isNetworkStreamProtocol("udp"));
    CHECK(isNetworkStreamProtocol("rtmp"));
    CHECK_FALSE(isNetworkStreamProtocol("file"));
    CHECK_FALSE(isNetworkStreamProtocol("camera"));

    const auto plain = parseNetworkStreamUrl("srt://hub:9000?streamid=read:cam&latency=200");
    CHECK(plain.stream.url == "srt://hub:9000?streamid=read:cam&latency=200");
    CHECK_FALSE(plain.latestOnly);
    CHECK(plain.reconnectFor == 30.0f);

    const auto options = parseNetworkStreamUrl("rtsp://user:pw@hub:8554/gopro#latest=1&timeout=2.5&opentimeout=0&reconnect=-1&transport=UDP&listen=0");
    CHECK(options.stream.url == "rtsp://user:pw@hub:8554/gopro");
    CHECK(options.latestOnly);
    CHECK(options.stream.readTimeout == 2.5f);
    CHECK(options.stream.openTimeout == 0.0f);
    CHECK(options.reconnectFor < 0);
    CHECK(options.stream.transport == "udp");
    CHECK_FALSE(options.stream.listen);

    CHECK_THROWS_AS(parseNetworkStreamUrl("udp://@:1234#fps=10"), std::invalid_argument);
    CHECK_THROWS_AS(parseNetworkStreamUrl("udp://@:1234#timeout=soon"), std::invalid_argument);
    CHECK_THROWS_AS(parseNetworkStreamUrl("udp://@:1234#transport=quic"), std::invalid_argument);
  }

  TEST_CASE("An MPEG-TS stream over UDP reads live with arrival times", "[Video][Network]")
  {
    const int port = testPort(0);
    Sender sender(fmt::format("udp://127.0.0.1:{}?pkt_size=1316", port), "mpegts", {6000ms});
    const auto opening = std::chrono::steady_clock::now();
    auto stream = openInputStream<TimedImage<Array<PixelRGB8, 2>>>(fmt::format("udp://127.0.0.1:{}#timeout=2&opentimeout=5", port));
    CHECK(std::chrono::steady_clock::now() - opening < 4s);
    std::optional<TimedImage<Array<PixelRGB8, 2>>> previous;
    for(int i = 0; i < 10; ++i) {
      auto frame = stream.get();
      REQUIRE(frame.image.range().size(0) == 48);
      REQUIRE(frame.image.range().size(1) == 64);
      REQUIRE(frame.arrival.has_value());
      const auto now = std::chrono::duration_cast<MediaTime>(std::chrono::system_clock::now().time_since_epoch());
      CHECK(now - *frame.arrival < MediaTime(1000000));
      CHECK(now >= *frame.arrival);
      if(previous) {
        CHECK(frame.id == previous->id + 1);
        CHECK(frame.timestamp > previous->timestamp);
      }
      previous = frame;
    }
    const auto centre = previous->image[24][32];
    CHECK(std::abs(int(centre.get<ImageChannel::Red>()) - 200) < 16);
    CHECK(std::abs(int(centre.get<ImageChannel::Green>()) - 40) < 16);
  }

  TEST_CASE("A network stream that drops is reconnected with its times continuing", "[Video][Network]")
  {
    const int port = testPort(1);
    // Sends 2 s, stops for 2 s, sends again.
    Sender sender(fmt::format("udp://127.0.0.1:{}?pkt_size=1316", port), "mpegts", {2000ms, 4000ms}, 2000ms);
    NetworkStreamRequest request = parseNetworkStreamUrl(fmt::format("udp://127.0.0.1:{}#timeout=0.5&opentimeout=3&reconnect=10", port));
    NetworkStreamReader reader(request);
    std::shared_ptr<Frame> previous;
    MediaTime biggestGap {0};
    const auto start = std::chrono::steady_clock::now();
    while(reader.reconnections() == 0 || std::chrono::steady_clock::now() - start < 5s) {
      auto frame = reader.next();
      REQUIRE(frame);
      if(previous) {
        CHECK(frame->id() == previous->id() + 1);
        CHECK(frame->timestamp() > previous->timestamp());
        biggestGap = std::max(biggestGap, frame->timestamp() - previous->timestamp());
      }
      previous = frame;
      REQUIRE(std::chrono::steady_clock::now() - start < 15s);
    }
    CHECK(reader.reconnections() >= 1);
    // The pause shows in the stream's times, as it did on the clock.
    CHECK(biggestGap > MediaTime(1500000));
  }

  TEST_CASE("Cancelling a network stream ends a waiting read at once", "[Video][Network]")
  {
    const int port = testPort(2);
    Sender sender(fmt::format("udp://127.0.0.1:{}?pkt_size=1316", port), "mpegts", {2000ms});
    NetworkStreamReader reader(parseNetworkStreamUrl(fmt::format("udp://127.0.0.1:{}#timeout=10&opentimeout=5&reconnect=-1", port)));
    // Read until the sender stops; the next read then waits (up to 10 s, then reconnects forever).
    std::thread canceller([&reader] {
      std::this_thread::sleep_for(3500ms);
      reader.cancel();
    });
    const auto start = std::chrono::steady_clock::now();
    while(reader.next()) {
    }
    const auto waited = std::chrono::steady_clock::now() - start;
    canceller.join();
    CHECK(waited < 5s);// the sender stopped at about 2 s, the cancel at 3.5; the read timeout is 10 s
  }

  TEST_CASE("Destroying a latest-frame network stream doesn't wait for the network", "[Video][Network]")
  {
    const int port = testPort(3);
    Sender sender(fmt::format("udp://127.0.0.1:{}?pkt_size=1316", port), "mpegts", {3000ms});
    const auto senderEnds = std::chrono::steady_clock::now() + 3000ms;
    std::chrono::steady_clock::duration closing {};
    {
      auto stream = openInputStream<Array<PixelRGB8, 2>>(fmt::format("udp://127.0.0.1:{}#latest=1&timeout=20&opentimeout=5", port));
      static_cast<void>(stream.get());
      // Once the sender has stopped, the reader thread is waiting on the socket.
      std::this_thread::sleep_until(senderEnds + 500ms);
      const auto start = std::chrono::steady_clock::now();
      stream = StreamInputProxy<Array<PixelRGB8, 2>>();
      closing = std::chrono::steady_clock::now() - start;
    }
    CHECK(closing < 1s);
  }

  TEST_CASE("An RTSP sender can push to a listening reader", "[Video][Network]")
  {
    const int port = testPort(4);
    const std::string url = fmt::format("rtsp://127.0.0.1:{}/live", port);
    // The reader listens first; the sender connects a moment later.
    Sender sender(url, "rtsp", {5000ms}, 0ms, 500ms);
    NetworkStreamReader reader(parseNetworkStreamUrl(url + "#listen=1&opentimeout=8&timeout=3"));
    for(int i = 0; i < 5; ++i) {
      auto frame = reader.next();
      REQUIRE(frame);
      CHECK(frame->arrivalTime().has_value());
    }
    CHECK(reader.videoProperties().width == 64);
  }
  TEST_CASE("Intra-only live video is read ahead and decoded only when taken", "[Video][Network]")
  {
    // MJPEG over RTSP stands in for a camera: a live source whose frames decode independently.
    const int port = testPort(5);
    const std::string url = fmt::format("rtsp://127.0.0.1:{}/live", port);
    Sender sender(url, "rtsp", {5000ms}, 0ms, 500ms, "mjpeg");
    NetworkStreamParameters params;
    params.url = url;
    params.listen = true;
    params.openTimeout = 8;
    params.readTimeout = 3;
    params.preferRgb = true;
    auto opened = FfmpegMediaContainer::openNetworkStream(params);
    REQUIRE(opened.isSuccess());
    auto container = std::static_pointer_cast<FfmpegMediaContainer>(opened.value());
    std::size_t video = 0;
    while(video < container->streamCount() && container->streamType(video) != StreamType::Video)
      ++video;
    REQUIRE(video < container->streamCount());
    container->armReadDeadline();
    auto made = container->createIterator(video);
    REQUIRE(made.isSuccess());
    auto iterator = std::dynamic_pointer_cast<FfmpegMultiStreamIterator>(made.value());
    REQUIRE(iterator);
    REQUIRE(iterator->canDeferDecode());

    std::atomic<int> decoded {0};
    LatestFrameReader::PendingSourceT source = [iterator, &decoded]() -> LatestFrameReader::PendingFrameT {
      auto pending = FfmpegMultiStreamIterator::readPending(iterator);
      if(!pending.isSuccess())
        return {};
      return [decode = pending.value(), &decoded]() {
        ++decoded;
        return decode();
      };
    };
    {
      LatestFrameReader reader(LatestFrameReader::DecodeWhenTaken {}, source);
      // Take a frame now and then: the reader reads every frame (25 fps) but only these are decoded.
      int taken = 0;
      for(int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(300ms);
        auto frame = reader.next();
        REQUIRE(frame);
        ++taken;
        auto *rgb = dynamic_cast<FrameData<Array<PixelRGB8, 2>> *>(frame.get());
        REQUIRE(rgb);
        CHECK(rgb->data().range(1).size() == 64);
        const auto pixel = rgb->data()[20][30];
        CHECK(std::abs(int(pixel.get<ImageChannel::Red>()) - 200) < 16);
        CHECK(std::abs(int(pixel.get<ImageChannel::Green>()) - 40) < 16);
      }
      CHECK(decoded == taken);
      CHECK(reader.droppedFrames() >= 10);// read but never decoded
    }
  }
}// namespace Ravl2::Video
