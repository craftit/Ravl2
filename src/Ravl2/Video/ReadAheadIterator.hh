//
// Read a stream ahead on a background thread, so frames are decoded while the caller works.
//

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#include "Ravl2/Video/StreamIterator.hh"

namespace Ravl2::Video
{
  //! @brief Reads another iterator ahead on a background thread: next() takes a frame that is already decoded
  //! (and converted) while the caller was busy with the last one.
  //!
  //! Every frame is delivered, in order (unlike LatestFrameReader, which keeps only the newest, for live
  //! capture). For files: decoding a 4K frame takes as long as a good deal of processing, and here the two
  //! overlap. Without it, the iterator's own read-ahead queue decodes ahead too, but on the caller's thread.
  //!
  //! @code
  //! auto iterator = std::make_shared<ReadAheadIterator>(container->createIterator(0).value());
  //! while(iterator->currentFrame()) {
  //!   process(*iterator->currentFrame());// the next frames are being decoded meanwhile
  //!   if(!iterator->next().isSuccess())
  //!     break;
  //! }
  //! @endcode
  //!
  //! seek(), seekToIndex(), previous() and reset() wait for the thread's current read, drop the frames read
  //! ahead, act on the iterator, and then read ahead again from there. previous() from a frame with frames read
  //! ahead of it costs a seek back to that frame first: for stepping back and forth through a file, use the
  //! iterator itself.
  //!
  //! Thread safety: use a ReadAheadIterator from one thread at a time, like any iterator. The wrapped iterator
  //! belongs to it from construction until destruction: don't use it elsewhere meanwhile.
  class ReadAheadIterator : public StreamIterator
  {
  public:
    //! Start reading ahead. 'source' is positioned where it should start (as createIterator() leaves it, on its
    //! first frame); its current frame is this one's.
    //! @param depth The most frames read ahead and waiting (at least 1). Each costs a frame's memory.
    explicit ReadAheadIterator(std::shared_ptr<StreamIterator> source, std::size_t depth = 4);

    //! From createIterator()'s result; throws std::runtime_error if that failed.
    explicit ReadAheadIterator(VideoResult<std::shared_ptr<StreamIterator>> source, std::size_t depth = 4);

    //! Stops the background thread, after its current read.
    ~ReadAheadIterator() override;

    ReadAheadIterator(const ReadAheadIterator &) = delete;
    ReadAheadIterator &operator=(const ReadAheadIterator &) = delete;

    //! The next frame, waiting for it if it isn't read yet. The end of stream contract is StreamIterator's.
    VideoResult<void> next() override;
    VideoResult<void> previous() override;
    VideoResult<void> seek(MediaTime timestamp, SeekFlags flags = SeekFlags::Precise) override;
    VideoResult<void> seekToIndex(int64_t index) override;
    VideoResult<void> reset() override;

    [[nodiscard]] bool isAtEnd() const override;
    [[nodiscard]] int64_t positionIndex() const override;
    [[nodiscard]] VideoResult<std::shared_ptr<Frame>> getFrameById(StreamItemId id) const override;
    [[nodiscard]] MediaTime duration() const override;
    [[nodiscard]] bool canSeek() const override;
    [[nodiscard]] std::type_info const &dataType() const override;

    //! The most frames read ahead.
    [[nodiscard]] std::size_t depth() const
    {
      return mDepth;
    }

    //! How many times next() found its frame already read (to see whether reading ahead keeps up).
    [[nodiscard]] uint64_t framesWaiting() const;
    //! How many times next() had to wait for its frame.
    [[nodiscard]] uint64_t framesWaitedFor() const;

  private:
    //! A frame read ahead, with what the iterator said about it.
    struct Item {
      VideoResult<void> result;//!< Of the iterator's next(): on failure there is no frame.
      std::shared_ptr<Frame> frame;
      std::size_t streamIndex = 0;
      int64_t positionIndex = 0;
    };

    void run(const std::stop_token &stop);

    //! With mSourceMutex held: take the source's position as the current one, drop what was read ahead, and
    //! read ahead again.
    void restartFromSource();

    //! Make 'item' the current frame.
    void makeCurrent(Item item);

    std::shared_ptr<StreamIterator> mSource;
    std::size_t mDepth;
    int64_t mPositionIndex = 0;
    bool mAtEnd = false;

    //! Held while the source is used (by the thread for each read, by the caller to seek). Taken before mMutex.
    mutable std::mutex mSourceMutex;
    //! Guards the queue and the flags below.
    mutable std::mutex mMutex;
    std::condition_variable_any mChanged;
    std::deque<Item> mQueue;//!< Frames read ahead, in order; the last may be a failure.
    bool mReadEnded = false;//!< The thread has queued a failure (the end of the stream or an error): it stops.
    uint64_t mWaiting = 0;
    uint64_t mWaitedFor = 0;
    std::jthread mThread;//!< Declared last: started after the members it uses, stopped first.
  };

}// namespace Ravl2::Video
