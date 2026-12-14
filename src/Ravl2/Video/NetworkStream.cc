//
// Live network video streams read like a camera, reconnecting when they drop.
//

#include "Ravl2/Video/NetworkStream.hh"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <stdexcept>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#include "Ravl2/Video/FfmpegMediaContainer.hh"
#include "Ravl2/Video/StreamIterator.hh"

namespace Ravl2::Video
{
  namespace
  {
    std::string lowerCase(std::string_view text)
    {
      std::string result(text);
      std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return result;
    }

    float parseSeconds(std::string_view text, std::string_view key)
    {
      float value = 0;
      const auto *end = text.data() + text.size();
      auto [ptr, ec] = std::from_chars(text.data(), end, value);
      if(ec != std::errc() || ptr != end)
        throw std::invalid_argument(fmt::format("Network stream option '{}': '{}' is not a number", key, text));
      return value;
    }

    bool parseFlag(std::string_view text, std::string_view key)
    {
      const std::string value = lowerCase(text);
      if(value == "1" || value == "true" || value == "yes" || value.empty())
        return true;
      if(value == "0" || value == "false" || value == "no")
        return false;
      throw std::invalid_argument(fmt::format("Network stream option '{}': '{}' is not 0 or 1", key, text));
    }

    MediaTime systemNow()
    {
      return std::chrono::duration_cast<MediaTime>(std::chrono::system_clock::now().time_since_epoch());
    }
  }// namespace

  bool isNetworkStreamProtocol(std::string_view protocol)
  {
    static constexpr std::array<std::string_view, 7> protocols {"rtsp", "rtsps", "srt", "udp", "rtp", "rtmp", "rtmps"};
    const std::string lower = lowerCase(protocol);
    return std::find(protocols.begin(), protocols.end(), lower) != protocols.end();
  }

  NetworkStreamRequest parseNetworkStreamUrl(const std::string &url)
  {
    NetworkStreamRequest request;
    const auto hash = url.find('#');
    request.stream.url = url.substr(0, hash);
    if(hash == std::string::npos)
      return request;
    const std::string_view options = std::string_view(url).substr(hash + 1);
    std::size_t start = 0;
    while(start <= options.size()) {
      const auto amp = options.find('&', start);
      const std::string_view item = options.substr(start, amp == std::string_view::npos ? std::string_view::npos : amp - start);
      start = amp == std::string_view::npos ? options.size() + 1 : amp + 1;
      if(item.empty())
        continue;
      const auto eqAt = item.find('=');
      const std::string key = lowerCase(item.substr(0, eqAt));
      const std::string_view value = eqAt == std::string_view::npos ? std::string_view() : item.substr(eqAt + 1);
      if(key == "latest") {
        request.latestOnly = parseFlag(value, key);
      } else if(key == "listen") {
        request.stream.listen = parseFlag(value, key);
      } else if(key == "timeout" || key == "opentimeout") {
        const float seconds = parseSeconds(value, key);
        if(seconds < 0)
          throw std::invalid_argument(fmt::format("Network stream option '{}': '{}' must be 0 (wait forever) or more", key, value));
        (key == "timeout" ? request.stream.readTimeout : request.stream.openTimeout) = seconds;
      } else if(key == "reconnect") {
        request.reconnectFor = parseSeconds(value, key);
      } else if(key == "transport") {
        const std::string transport = lowerCase(value);
        if(transport != "tcp" && transport != "udp")
          throw std::invalid_argument(fmt::format("Network stream option 'transport': '{}' is not tcp or udp", value));
        request.stream.transport = transport;
      } else {
        throw std::invalid_argument(fmt::format("Unknown network stream option '{}' (expected latest, timeout, opentimeout, "
                                                "reconnect, transport or listen)",
                                                item));
      }
    }
    return request;
  }

  NetworkStreamReader::NetworkStreamReader(NetworkStreamRequest request)
      : mRequest(std::move(request)),
        mCancelled(std::make_shared<std::atomic<bool>>(false))
  {
    mRequest.stream.cancel = mCancelled;
    if(!connect(mRequest.stream.openTimeout))
      throw std::runtime_error(fmt::format("Can't open network stream '{}'", mName.empty() ? mRequest.stream.url : mName));
    mType = &mIterator->dataType();
  }

  NetworkStreamReader::~NetworkStreamReader()
  {
    cancel();
    disconnect();
  }

  void NetworkStreamReader::cancel()
  {
    {
      std::lock_guard lock(mWaitMutex);
      *mCancelled = true;
    }
    mWaitChanged.notify_all();
  }

  bool NetworkStreamReader::connect(float openTimeout)
  {
    NetworkStreamParameters params = mRequest.stream;
    params.openTimeout = openTimeout;
    auto opened = FfmpegMediaContainer::openNetworkStream(params);
    if(!opened.isSuccess())
      return false;
    auto container = std::static_pointer_cast<FfmpegMediaContainer>(opened.value());
    if(mName.empty()) {
      const auto &metadata = container->metadata();
      const auto url = metadata.find("stream.url");
      mName = url != metadata.end() ? url->second : params.url;
    }
    std::size_t video = container->streamCount();
    for(std::size_t i = 0; i < container->streamCount(); ++i)
      if(container->streamType(i) == StreamType::Video) {
        video = i;
        break;
      }
    if(video == container->streamCount()) {
      SPDLOG_WARN("Network stream '{}' has no video", mName);
      container->close();
      return false;
    }
    // The iterator reads the first frame as it's made.
    container->armReadDeadline();
    try {
      auto iterator = container->createIterator(video);
      if(!iterator.isSuccess() || !iterator.value()->currentFrame()) {
        SPDLOG_WARN("Network stream '{}': no frame within {} s of connecting", mName, params.readTimeout);
        container->close();
        return false;
      }
      mIterator = iterator.value();
    } catch(const std::exception &error) {
      SPDLOG_WARN("Network stream '{}': {}", mName, error.what());
      container->close();
      return false;
    }
    if(auto properties = container->videoProperties(video); properties.isSuccess() && mProperties.width == 0)
      mProperties = properties.value();
    mContainer = container;
    mFirstPending = true;
    return true;
  }

  void NetworkStreamReader::disconnect()
  {
    mIterator.reset();
    if(mContainer) {
      mContainer->close();
      mContainer.reset();
    }
    mFirstPending = false;
  }

  bool NetworkStreamReader::reconnect()
  {
    disconnect();
    if(*mCancelled)
      return false;
    if(mRequest.reconnectFor == 0) {
      SPDLOG_WARN("Network stream '{}' dropped; not reconnecting (reconnect=0)", mName);
      return false;
    }
    const auto start = std::chrono::steady_clock::now();
    const bool forever = mRequest.reconnectFor < 0;
    const auto limit = std::chrono::duration<float>(mRequest.reconnectFor);
    if(forever)
      SPDLOG_WARN("Network stream '{}' dropped; reconnecting", mName);
    else
      SPDLOG_WARN("Network stream '{}' dropped; reconnecting for up to {:g} s", mName, mRequest.reconnectFor);
    unsigned attempts = 0;
    while(!*mCancelled) {
      const auto elapsed = std::chrono::steady_clock::now() - start;
      if(!forever && elapsed >= limit)
        break;
      // Each attempt waits no longer than the time left (or the open timeout, if shorter).
      float openTimeout = mRequest.stream.openTimeout;
      if(!forever) {
        const float left = std::chrono::duration<float>(limit - elapsed).count();
        openTimeout = openTimeout > 0 ? std::min(openTimeout, left) : left;
      }
      ++attempts;
      if(connect(std::max(openTimeout, 0.001f))) {
        ++mReconnections;
        mRebase = true;
        SPDLOG_INFO("Network stream '{}' back after {:.1f} s ({} attempt{})", mName,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), attempts, attempts == 1 ? "" : "s");
        return true;
      }
      // A refused connection fails at once: pause before trying again (cancel() wakes it).
      std::unique_lock lock(mWaitMutex);
      mWaitChanged.wait_for(lock, std::chrono::seconds(1), [this] { return mCancelled->load(); });
    }
    if(!*mCancelled)
      SPDLOG_ERROR("Network stream '{}' didn't come back within {:g} s; ending it", mName, mRequest.reconnectFor);
    return false;
  }

  std::shared_ptr<Frame> NetworkStreamReader::next()
  {
    while(!*mCancelled) {
      if(!mIterator && !reconnect())
        return nullptr;
      std::shared_ptr<Frame> frame;
      if(mFirstPending) {
        frame = mIterator->currentFrame();
        mFirstPending = false;
      } else {
        mContainer->armReadDeadline();
        if(mIterator->next().isSuccess())
          frame = mIterator->currentFrame();
      }
      if(!frame) {
        if(*mCancelled)
          return nullptr;
        if(!reconnect())
          return nullptr;
        continue;
      }
      if(frame->dataType() != *mType) {
        SPDLOG_ERROR("Network stream '{}' now gives {} rather than {}; ending it", mName, typeName(frame->dataType()), typeName(*mType));
        return nullptr;
      }
      const MediaTime arrival = systemNow();
      if(mRebase && mLastTime && mLastArrival) {
        // After a reconnection the stream's times start afresh: continue from the last frame's by the time that
        // passed between them.
        mOffset = *mLastTime + std::max(arrival - *mLastArrival, MediaTime(1)) - frame->timestamp();
      }
      mRebase = false;
      MediaTime time = frame->timestamp() + mOffset;
      if(mLastTime && time <= *mLastTime)
        time = *mLastTime + MediaTime(1);
      frame->setTiming(mNextId++, time);
      frame->setArrivalTime(arrival);
      mLastTime = time;
      mLastArrival = arrival;
      return frame;
    }
    return nullptr;
  }

}// namespace Ravl2::Video
