//
// Read a stream ahead on a background thread, so frames are decoded while the caller works.
//

#include "Ravl2/Video/ReadAheadIterator.hh"

#include <stdexcept>
#include <spdlog/spdlog.h>

namespace Ravl2::Video
{
  namespace
  {
    std::shared_ptr<StreamIterator> required(std::shared_ptr<StreamIterator> source)
    {
      if(!source)
        throw std::runtime_error("ReadAheadIterator: no iterator to read");
      return source;
    }

    std::shared_ptr<StreamIterator> required(VideoResult<std::shared_ptr<StreamIterator>> source)
    {
      if(!source.isSuccess())
        throw std::runtime_error(fmt::format("ReadAheadIterator: the iterator could not be made: {}", toString(source.error())));
      return required(source.value());
    }
  }// namespace

  ReadAheadIterator::ReadAheadIterator(std::shared_ptr<StreamIterator> source, std::size_t depth)
      : StreamIterator(required(source)->container(), source->streamIndex()),
        mSource(std::move(source)),
        mDepth(std::max<std::size_t>(depth, 1))
  {
    setCurrentFrame(mSource->currentFrame());
    mPositionIndex = mSource->positionIndex();
    mAtEnd = mSource->isAtEnd();
    // Nothing to read ahead from an iterator already past its end.
    mReadEnded = !mSource->currentFrame();
    if(mReadEnded)
      mQueue.push_back({VideoResult<void>(VideoErrorCode::EndOfStream), nullptr, streamIndex(), mPositionIndex});
    mThread = std::jthread([this](const std::stop_token &stop) { run(stop); });
  }

  ReadAheadIterator::ReadAheadIterator(VideoResult<std::shared_ptr<StreamIterator>> source, std::size_t depth)
      : ReadAheadIterator(required(std::move(source)), depth)
  {}

  ReadAheadIterator::~ReadAheadIterator()
  {
    mThread.request_stop();
    if(mThread.joinable())
      mThread.join();
  }

  void ReadAheadIterator::run(const std::stop_token &stop)
  {
    while(!stop.stop_requested()) {
      {
        std::unique_lock lock(mMutex);
        mChanged.wait(lock, stop, [this] { return !mReadEnded && mQueue.size() < mDepth; });
        if(stop.stop_requested())
          return;
      }
      // The caller may have sought meanwhile: check again with the source held, then read.
      const std::scoped_lock sourceLock(mSourceMutex);
      {
        const std::scoped_lock lock(mMutex);
        if(mReadEnded || mQueue.size() >= mDepth)
          continue;
      }
      Item item;
      item.result = mSource->next();
      if(item.result.isSuccess()) {
        item.frame = mSource->currentFrame();
        item.streamIndex = mSource->streamIndex();
        item.positionIndex = mSource->positionIndex();
      } else if(item.result.error() != VideoErrorCode::EndOfStream) {
        SPDLOG_WARN("ReadAheadIterator: reading ahead failed: {}", toString(item.result.error()));
      }
      {
        const std::scoped_lock lock(mMutex);
        mReadEnded = !item.result.isSuccess();
        mQueue.push_back(std::move(item));
      }
      mChanged.notify_all();
    }
  }

  void ReadAheadIterator::makeCurrent(Item item)
  {
    setCurrentFrame(std::move(item.frame));
    setStreamIndex(item.streamIndex);
    mPositionIndex = item.positionIndex;
  }

  VideoResult<void> ReadAheadIterator::next()
  {
    Item item;
    {
      std::unique_lock lock(mMutex);
      if(mQueue.empty()) {
        mWaitedFor++;
        mChanged.wait(lock, [this] { return !mQueue.empty(); });
      } else {
        mWaiting++;
      }
      item = mQueue.front();
      // A failure stays queued, so further calls give it again (the end of stream contract).
      if(item.result.isSuccess())
        mQueue.pop_front();
    }
    mChanged.notify_all();
    if(!item.result.isSuccess()) {
      if(item.result.error() == VideoErrorCode::EndOfStream) {
        mAtEnd = true;
        setCurrentFrame(nullptr);
      }
      return item.result;
    }
    makeCurrent(std::move(item));
    return {};
  }

  void ReadAheadIterator::restartFromSource()
  {
    {
      const std::scoped_lock lock(mMutex);
      mQueue.clear();
      mReadEnded = !mSource->currentFrame();
      if(mReadEnded)
        mQueue.push_back({VideoResult<void>(VideoErrorCode::EndOfStream), nullptr, mSource->streamIndex(), mSource->positionIndex()});
    }
    setCurrentFrame(mSource->currentFrame());
    setStreamIndex(mSource->streamIndex());
    mPositionIndex = mSource->positionIndex();
    mAtEnd = mSource->isAtEnd();
    mChanged.notify_all();
  }

  VideoResult<void> ReadAheadIterator::previous()
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    bool readAhead = false;
    {
      const std::scoped_lock lock(mMutex);
      readAhead = !mQueue.empty() && mQueue.front().result.isSuccess();
    }
    // The source is on the last frame read ahead: bring it back to this one first.
    if(readAhead && currentFrame()) {
      auto back = mSource->seek(currentFrame()->timestamp(), SeekFlags::Precise);
      if(!back.isSuccess()) {
        restartFromSource();
        return back;
      }
    }
    // Past the end, the source is past the end too: its previous() goes back to the last frame.
    auto result = mSource->previous();
    restartFromSource();
    return result;
  }

  VideoResult<void> ReadAheadIterator::seek(MediaTime timestamp, SeekFlags flags)
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    auto result = mSource->seek(timestamp, flags);
    restartFromSource();
    return result;
  }

  VideoResult<void> ReadAheadIterator::seekToIndex(int64_t index)
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    auto result = mSource->seekToIndex(index);
    restartFromSource();
    return result;
  }

  VideoResult<void> ReadAheadIterator::reset()
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    auto result = mSource->reset();
    restartFromSource();
    return result;
  }

  bool ReadAheadIterator::isAtEnd() const
  {
    return mAtEnd && !currentFrame();
  }

  int64_t ReadAheadIterator::positionIndex() const
  {
    return mPositionIndex;
  }

  VideoResult<std::shared_ptr<Frame>> ReadAheadIterator::getFrameById(StreamItemId id) const
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    return mSource->getFrameById(id);
  }

  MediaTime ReadAheadIterator::duration() const
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    return mSource->duration();
  }

  bool ReadAheadIterator::canSeek() const
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    return mSource->canSeek();
  }

  std::type_info const &ReadAheadIterator::dataType() const
  {
    const std::scoped_lock sourceLock(mSourceMutex);
    return mSource->dataType();
  }

  uint64_t ReadAheadIterator::framesWaiting() const
  {
    const std::scoped_lock lock(mMutex);
    return mWaiting;
  }

  uint64_t ReadAheadIterator::framesWaitedFor() const
  {
    const std::scoped_lock lock(mMutex);
    return mWaitedFor;
  }

}// namespace Ravl2::Video
