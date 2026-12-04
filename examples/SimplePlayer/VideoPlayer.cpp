//
// Created on September 12, 2025
//

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <QImage>
#include <spdlog/spdlog.h>

#include "Ravl2/Pixel/Pixel.hh"
#include "Ravl2/Qt/Image.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/MediaContainer.hh"
#include "Ravl2/Video/StreamIterator.hh"
#include "Ravl2/Video/VideoTypes.hh"
#include "VideoPlayer.h"

VideoPlayer::VideoPlayer(QObject *parent)
    : QObject(parent) {}

VideoPlayer::~VideoPlayer()
{
  if(mMediaContainer) {
    mMediaContainer->close();
  }
}

bool VideoPlayer::openFile(const QString &filePath)
{
  if(mMediaContainer) {
    mMediaContainer->close();
    mMediaContainer.reset();
    mVideoIterator.reset();
  }
  mVideoStreamIndex = 0;
  mFrameIntervalMilliseconds = 40;
  mFrameDurationUs = 0;
  mLastTimestamp = 0;
  mCurrentFrame = QPixmap();

  auto result = Ravl2::Video::MediaContainer::openFile(filePath.toStdString());
  if(!result.isSuccess()) {
    SPDLOG_ERROR("Failed to open video file {}: {}", filePath.toStdString(),
                 std::string(Ravl2::Video::toString(result.error())));
    return false;
  }

  mMediaContainer = result.value();

  bool foundVideoStream = false;
  for(std::size_t i = 0; i < mMediaContainer->streamCount(); ++i) {
    if(mMediaContainer->streamType(i) == Ravl2::Video::StreamType::Video) {
      mVideoStreamIndex = i;
      foundVideoStream = true;
      break;
    }
  }

  if(!foundVideoStream) {
    SPDLOG_WARN("No video stream found in file {}", filePath.toStdString());
    mMediaContainer->close();
    mMediaContainer.reset();
    return false;
  }

  using VideoFrameData = Ravl2::Array<Ravl2::PixelRGB8, 2>;
  auto iteratorResult = mMediaContainer->createIterator(typeid(VideoFrameData), mVideoStreamIndex);
  if(!iteratorResult.isSuccess()) {
    SPDLOG_ERROR("Failed to create video iterator: {}", std::string(Ravl2::Video::toString(iteratorResult.error())));
    mMediaContainer->close();
    mMediaContainer.reset();
    return false;
  }

  mVideoIterator = iteratorResult.value();

  const auto propertiesResult = mMediaContainer->videoProperties(mVideoStreamIndex);
  if(propertiesResult.isSuccess()) {
    const auto &properties = propertiesResult.value();
    if(!properties.isVariableFrameRate && std::isfinite(properties.frameRate) && properties.frameRate > 0) {
      const double frameDurationUs = 1000000.0 / static_cast<double>(properties.frameRate);
      const double maxFrameDurationUs = 1000.0 * static_cast<double>(std::numeric_limits<int>::max());
      mFrameDurationUs = static_cast<int64_t>(std::llround(std::clamp(frameDurationUs, 1.0, maxFrameDurationUs)));
      const double intervalMilliseconds = std::clamp(frameDurationUs / 1000.0, 1.0,
                                                     static_cast<double>(std::numeric_limits<int>::max()));
      mFrameIntervalMilliseconds = static_cast<int>(std::lround(intervalMilliseconds));
    }
  }

  if(!updateFrame()) {
    SPDLOG_ERROR("Failed to decode the first video frame in {}", filePath.toStdString());
    mMediaContainer->close();
    mMediaContainer.reset();
    mVideoIterator.reset();
    return false;
  }

  emit durationChanged(getDuration());
  emit positionChanged(getPosition());
  emit videoInfoChanged(getVideoInfo());

  return true;
}

void VideoPlayer::stop()
{
  if(!mMediaContainer || !mVideoIterator) {
    return;
  }

  auto result = mVideoIterator->reset();
  if(!result.isSuccess()) {
    SPDLOG_ERROR("Failed to reset video iterator: {}", std::string(Ravl2::Video::toString(result.error())));
    return;
  }

  if(updateFrame()) {
    emit positionChanged(getPosition());
  }
}

void VideoPlayer::seek(int64_t position)
{
  if(!mMediaContainer || !mVideoIterator) {
    return;
  }

  const int64_t duration = getDuration();
  position = std::max<int64_t>(position, 0);
  if(duration > 0) {
    const int64_t frameDuration = mFrameDurationUs > 0 ? mFrameDurationUs
                                                       : static_cast<int64_t>(mFrameIntervalMilliseconds) * 1000;
    const int64_t lastFramePosition = std::max<int64_t>(0, duration - frameDuration);
    position = std::min(position, lastFramePosition);
  }

  Ravl2::Video::MediaTime timestamp(position);
  auto result = mVideoIterator->seek(timestamp, Ravl2::Video::SeekFlags::Precise);
  if(!result.isSuccess()) {
    SPDLOG_DEBUG("Failed to seek to position {}: {}", position, std::string(Ravl2::Video::toString(result.error())));
    return;
  }

  if(updateFrame()) {
    emit positionChanged(getPosition());
  }
}

bool VideoPlayer::nextFrame()
{
  if(!mMediaContainer || !mVideoIterator) {
    return false;
  }

  auto result = mVideoIterator->next();
  if(!result.isSuccess()) {
    if(result.error() == Ravl2::Video::VideoErrorCode::EndOfStream) {
      return false;
    }

    SPDLOG_ERROR("Failed to move to next video frame: {}", std::string(Ravl2::Video::toString(result.error())));
    return false;
  }

  if(!updateFrame()) {
    return false;
  }
  emit positionChanged(getPosition());
  return true;
}

bool VideoPlayer::previousFrame()
{
  if(!mMediaContainer || !mVideoIterator) {
    return false;
  }

  const int64_t currentPosition = mVideoIterator->isAtEnd() ? mLastTimestamp : getPosition();
  if(currentPosition <= 0) {
    return false;
  }

  if(mFrameDurationUs > 0 && mVideoIterator->canSeek()) {
    const int64_t targetPosition = std::max<int64_t>(0, currentPosition - mFrameDurationUs - 1);
    const auto seekResult = mVideoIterator->seek(Ravl2::Video::MediaTime(targetPosition), Ravl2::Video::SeekFlags::Precise);
    if(seekResult.isSuccess() && updateFrame() && getPosition() < currentPosition) {
      emit positionChanged(getPosition());
      return true;
    }
    SPDLOG_DEBUG("Precise backward seek failed; falling back to previous frame");
  }

  if(!mVideoIterator->canSeek()) {
    return false;
  }

  const auto result = mVideoIterator->previous();
  if(!result.isSuccess()) {
    SPDLOG_WARN("Failed to move to previous video frame: {}", std::string(Ravl2::Video::toString(result.error())));
    return false;
  }

  if(!updateFrame()) {
    return false;
  }
  emit positionChanged(getPosition());
  return true;
}

int64_t VideoPlayer::getPosition() const
{
  if(!mVideoIterator) {
    return 0;
  }

  return mVideoIterator->isAtEnd() ? mLastTimestamp : mVideoIterator->position().count();
}

int64_t VideoPlayer::getDuration() const
{
  if(!mMediaContainer) {
    return 0;
  }

  return mMediaContainer->duration().count();
}

bool VideoPlayer::isFileLoaded() const
{
  return mMediaContainer && mVideoIterator;
}

bool VideoPlayer::isAtEnd() const
{
  return !mVideoIterator || mVideoIterator->isAtEnd();
}

int VideoPlayer::frameIntervalMilliseconds() const
{
  return mFrameIntervalMilliseconds;
}

QPixmap VideoPlayer::getCurrentFrame() const
{
  return mCurrentFrame;
}

bool VideoPlayer::updateFrame()
{
  if(!mVideoIterator) {
    return false;
  }

  const auto &frame = mVideoIterator->currentFrame();
  if(!frame) {
    return false;
  }

  mCurrentFrame = convertFrameToPixmap(frame);
  if(mCurrentFrame.isNull()) {
    return false;
  }

  mLastTimestamp = frame->timestamp().count();
  return true;
}

QPixmap VideoPlayer::convertFrameToPixmap(const std::shared_ptr<Ravl2::Video::Frame> &frame)
{
  if(!frame) {
    return {};
  }

  try {
    using VideoFrameData = Ravl2::Array<Ravl2::PixelRGB8, 2>;
    const auto rgbArray = frame->castOpt<VideoFrameData>();
    if(!rgbArray) {
      SPDLOG_ERROR("Unable to convert video frame to RGB8 pixels");
      return {};
    }
    return QPixmap::fromImage(Ravl2::toQImage(*rgbArray));
  } catch(const std::exception &e) {
    SPDLOG_ERROR("Error creating QImage from video frame: {}", e.what());
    return {};
  }
}

QString VideoPlayer::getVideoInfo() const
{
  if(!mMediaContainer || !mVideoIterator) {
    return QString();
  }

  auto propertiesResult = mMediaContainer->videoProperties(mVideoStreamIndex);
  if(!propertiesResult.isSuccess()) {
    return QString("Error getting video properties");
  }

  auto properties = propertiesResult.value();

  return QString("%1x%2, %3 fps, %4 codec")
    .arg(properties.width)
    .arg(properties.height)
    .arg(properties.frameRate, 0, 'f', 2)
    .arg(QString::fromStdString(properties.codec.name));
}