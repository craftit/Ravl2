//
// Read the newest frame from a live stream, dropping any the consumer was too slow to take.
//

#include "Ravl2/Video/LatestFrameReader.hh"

#include <spdlog/spdlog.h>

namespace Ravl2::Video
{
  LatestFrameReader::FrameSourceT LatestFrameReader::frameSource(std::shared_ptr<StreamIterator> iterator)
  {
    return [iterator = std::move(iterator), ended = false]() mutable -> std::shared_ptr<Frame> {
      if(ended || !iterator || !iterator->currentFrame())
        return nullptr;
      std::shared_ptr<Frame> frame = iterator->currentFrame();
      // Advance for the next call. Failure other than EndOfStream is logged and the stream ends.
      auto result = iterator->next();
      if(!result.isSuccess()) {
        ended = true;
        if(result.error() != VideoErrorCode::EndOfStream)
          SPDLOG_WARN("Stream ended with error {}", static_cast<int>(result.error()));
      }
      return frame;
    };
  }

  LatestFrameReader::LatestFrameReader(std::shared_ptr<StreamIterator> iterator)
      : LatestFrameReader(frameSource(std::move(iterator)))
  {}

  namespace
  {
    //! Frames already decoded, as pending frames.
    LatestFrameReader::PendingSourceT asPending(LatestFrameReader::FrameSourceT source)
    {
      if(!source)
        return {};
      return [source = std::move(source)]() -> LatestFrameReader::PendingFrameT {
        std::shared_ptr<Frame> frame = source();
        if(!frame)
          return {};
        return [frame = std::move(frame)]() { return frame; };
      };
    }
  }// namespace

  LatestFrameReader::LatestFrameReader(FrameSourceT source)
      : LatestFrameReader(DecodeWhenTaken {}, asPending(std::move(source)))
  {}

  LatestFrameReader::LatestFrameReader(FrameSourceT source, std::function<void()> cancel)
      : LatestFrameReader(DecodeWhenTaken {}, asPending(std::move(source)), std::move(cancel))
  {}

  LatestFrameReader::LatestFrameReader(DecodeWhenTaken, PendingSourceT source, std::function<void()> cancel)
      : mSource(std::move(source)),
        mCancel(std::move(cancel)),
        mThread([this](const std::stop_token &stop) { run(stop); })
  {}

  LatestFrameReader::~LatestFrameReader()
  {
    mThread.request_stop();
    if(mCancel)
      mCancel();
    mChanged.notify_all();
    // ~jthread joins.
  }

  void LatestFrameReader::run(const std::stop_token &stop)
  {
    while(mSource && !stop.stop_requested()) {
      PendingFrameT frame = mSource();
      if(!frame)
        break;
      std::lock_guard lock(mMutex);
      if(mNewest)
        ++mDropped;
      mNewest = std::move(frame);
      mChanged.notify_all();
    }
    std::lock_guard lock(mMutex);
    mEnded = true;
    mChanged.notify_all();
  }

  std::shared_ptr<Frame> LatestFrameReader::next()
  {
    for(;;) {
      PendingFrameT pending;
      {
        std::unique_lock lock(mMutex);
        mChanged.wait(lock, [this] { return mNewest != nullptr || mEnded; });
        if(!mNewest)
          return nullptr;// Ended, nothing unread.
        pending = std::exchange(mNewest, nullptr);
      }
      // Decoded outside the lock, so the reader keeps reading meanwhile. A frame that fails to decode is skipped.
      if(std::shared_ptr<Frame> frame = pending())
        return frame;
    }
  }

  uint64_t LatestFrameReader::droppedFrames() const
  {
    std::lock_guard lock(mMutex);
    return mDropped;
  }

  bool LatestFrameReader::atEnd() const
  {
    std::lock_guard lock(mMutex);
    return mEnded && mNewest == nullptr;
  }

}// namespace Ravl2::Video
