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

  LatestFrameReader::LatestFrameReader(FrameSourceT source)
      : mSource(std::move(source)),
        mThread([this](const std::stop_token &stop) { run(stop); })
  {}

  LatestFrameReader::LatestFrameReader(FrameSourceT source, std::function<void()> cancel)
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
      std::shared_ptr<Frame> frame = mSource();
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
    std::unique_lock lock(mMutex);
    mChanged.wait(lock, [this] { return mNewest != nullptr || mEnded; });
    return std::exchange(mNewest, nullptr);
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
