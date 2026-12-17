//
// Read the newest frame from a live stream, dropping any the consumer was too slow to take.
//

#pragma once

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/StreamIterator.hh"

namespace Ravl2::Video
{
  //! Reads a stream on a background thread and keeps only the newest frame.
  //!
  //! For live capture, when processing is slower than the camera: next() returns the most recent frame rather
  //! than a backlog. Frames that arrive while an earlier one is still unread replace it and are counted as
  //! dropped. Each frame keeps the timestamp its iterator gave it (for FFmpeg V4L2 capture, the driver's capture
  //! time, in microseconds of wall-clock time).
  //!
  //! Thread safety: next(), droppedFrames() and atEnd() may be called from any thread. The iterator is used
  //! only by the background thread from construction until destruction; don't use it elsewhere meanwhile.
  //! Not suitable for audio, where every chunk matters.
  class LatestFrameReader
  {
  public:
    //! A source of frames: each call blocks for the next and returns it, or null at the end of the stream.
    using FrameSourceT = std::function<std::shared_ptr<Frame>()>;
    //! A frame read but not yet decoded: calling it decodes the frame (null if that fails, and the frame is skipped).
    using PendingFrameT = std::function<std::shared_ptr<Frame>()>;
    //! A source of pending frames: each call blocks for the next, or returns an empty function at the end.
    using PendingSourceT = std::function<PendingFrameT()>;
    //! Selects the constructor that decodes in next().
    struct DecodeWhenTaken {};

    //! Frames from an iterator positioned on its first frame (as createIterator() leaves it), in order.
    [[nodiscard]] static FrameSourceT frameSource(std::shared_ptr<StreamIterator> iterator);

    //! Start reading. 'iterator' should be positioned on its first frame (as createIterator() leaves it).
    explicit LatestFrameReader(std::shared_ptr<StreamIterator> iterator);

    //! Start reading from any frame source (e.g. a native capture device).
    explicit LatestFrameReader(FrameSourceT source);

    //! Start reading from a frame source whose reads can block for long (a network stream): 'cancel' is called,
    //! from the destroying thread, to make the source's current read return.
    LatestFrameReader(FrameSourceT source, std::function<void()> cancel);

    //! @brief Start reading frames that are decoded only when next() takes them.
    //! The background thread only reads (keeping the newest undecoded frame); next() decodes on the caller's
    //! thread. For a camera faster than its consumer (30 fps read, 4 used): 4 decodes a second, not 30.
    LatestFrameReader(DecodeWhenTaken, PendingSourceT source, std::function<void()> cancel = {});
    //! Stops the background thread. It may wait for the iterator's current read (at most one frame period for
    //! a live device; a source given a cancel function is told to stop it).
    ~LatestFrameReader();

    LatestFrameReader(const LatestFrameReader &) = delete;
    LatestFrameReader &operator=(const LatestFrameReader &) = delete;

    //! Wait for a frame newer than the last one returned (decoding it here, if the source defers decoding).
    //! @return the frame, or null once the stream has ended (or failed) and no unread frame remains.
    [[nodiscard]] std::shared_ptr<Frame> next();

    //! Frames replaced before they were read.
    [[nodiscard]] uint64_t droppedFrames() const;

    //! True once the stream has ended and the last frame has been read.
    [[nodiscard]] bool atEnd() const;

  private:
    void run(const std::stop_token &stop);

    PendingSourceT mSource;
    std::function<void()> mCancel;//!< Ends a blocked read of mSource (may be empty)
    mutable std::mutex mMutex;
    std::condition_variable_any mChanged;
    PendingFrameT mNewest;//!< Unread frame, if any (decoded when taken).
    bool mEnded = false;
    uint64_t mDropped = 0;
    std::jthread mThread;//!< Declared last: started after the members it uses, stopped first.
  };

}// namespace Ravl2::Video
