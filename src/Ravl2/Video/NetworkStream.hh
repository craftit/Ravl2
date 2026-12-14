//
// Live network video streams (RTSP, SRT, UDP/RTP MPEG-TS, RTMP) read like a camera, reconnecting when they drop.
// See "Network streams" in CaptureDevices.md.
//

#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <typeinfo>

#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::Video
{
  class FfmpegMediaContainer;
  class StreamIterator;

  //! True for the URL schemes read as live network streams: rtsp, rtsps, srt, udp, rtp, rtmp, rtmps.
  [[nodiscard]] bool isNetworkStreamProtocol(std::string_view protocol);

  //! A network stream URL and RAVL2's options for it.
  struct NetworkStreamRequest
  {
    NetworkStreamParameters stream; //!< stream.url is the URL for FFmpeg, without RAVL2's options
    float reconnectFor = 30.0f;     //!< Seconds to keep trying after the stream drops; 0: don't; < 0: forever
    bool latestOnly = false;        //!< Deliver only the newest frame (see LatestFrameReader)
  };

  //! @brief Split RAVL2's options from a network stream URL. They follow '#', which isn't sent to the server, so they
  //! can't clash with the protocol's own query options (SRT's and UDP's "timeout", say):
  //!   rtsp://hub:8554/gopro#latest=1&timeout=5&reconnect=60&transport=udp
  //! Options: latest=0|1, timeout=S (reads; default 5), opentimeout=S (connecting; default 10; 0: forever),
  //! reconnect=S (default 30; 0: off; -1: forever), transport=tcp|udp (RTSP), listen=0|1 (RTSP, RTMP: wait for a
  //! sender). Throws std::invalid_argument naming an unknown or malformed option.
  [[nodiscard]] NetworkStreamRequest parseNetworkStreamUrl(const std::string &url);

  //! @brief A live network stream's video frames, reconnecting when it drops.
  //! Frames carry the stream's own times (made to keep increasing across reconnections: after one they continue
  //! from the last by the time that passed), ids counting from 0, and their arrival time (Frame::arrivalTime(),
  //! the system clock). next() is for one thread; cancel() may be called from any.
  class NetworkStreamReader
  {
  public:
    //! Connect, and wait for the first frame. Throws std::runtime_error if the stream can't be opened.
    explicit NetworkStreamReader(NetworkStreamRequest request);
    ~NetworkStreamReader();

    NetworkStreamReader(const NetworkStreamReader &) = delete;
    NetworkStreamReader &operator=(const NetworkStreamReader &) = delete;

    //! The next video frame, waiting for it. Null once the stream has ended: it dropped and didn't come back within
    //! the reconnect time, or the reader was cancelled.
    [[nodiscard]] std::shared_ptr<Frame> next();

    //! From any thread: end the current read or reconnection; next() returns null from now on.
    void cancel();

    //! The type of the frames' data (as the stream was when first opened).
    [[nodiscard]] const std::type_info &dataType() const { return *mType; }

    //! The video's properties when first opened.
    [[nodiscard]] const VideoProperties &videoProperties() const { return mProperties; }

    //! The URL as shown in logs (without a password).
    [[nodiscard]] const std::string &name() const { return mName; }

    //! Times the stream has been reconnected.
    [[nodiscard]] unsigned reconnections() const { return mReconnections; }

  private:
    //! Open the stream and position on its first frame; false (logged) if it can't.
    bool connect(float openTimeout);
    //! Close it, then try to connect again until the reconnect time is up; false if it didn't come back.
    bool reconnect();
    void disconnect();

    NetworkStreamRequest mRequest;
    std::string mName;
    std::shared_ptr<std::atomic<bool>> mCancelled;
    std::mutex mWaitMutex;
    std::condition_variable mWaitChanged;//!< Wakes a reconnection's pause on cancel()

    std::shared_ptr<FfmpegMediaContainer> mContainer;
    std::shared_ptr<StreamIterator> mIterator;
    bool mFirstPending = false;//!< The iterator is on a frame not yet returned
    const std::type_info *mType = &typeid(void);
    VideoProperties mProperties;

    StreamItemId mNextId = 0;
    std::optional<MediaTime> mLastTime;   //!< Of the last frame returned (after mOffset)
    std::optional<MediaTime> mLastArrival;//!< Its arrival
    MediaTime mOffset {0};                //!< Added to the stream's times (changes at a reconnection)
    bool mRebase = false;                 //!< Set mOffset from the next frame (after a reconnection)
    unsigned mReconnections = 0;
  };

}// namespace Ravl2::Video
