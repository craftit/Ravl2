//
// Created on September 12, 2025
//

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <QObject>
#include <QPixmap>
#include <QString>

namespace Ravl2::Video
{
  class MediaContainer;
  class Frame;
  class StreamIterator;
}// namespace Ravl2::Video

//! VideoPlayer class that interfaces with Ravl2 MediaContainer
class VideoPlayer : public QObject
{
  Q_OBJECT

public:
  //! Constructor
  explicit VideoPlayer(QObject *parent = nullptr);

  //! Destructor
  ~VideoPlayer() override;

  //! Open a video file
  bool openFile(const QString &filePath);

  //! Stop playback and reset to beginning
  void stop();

  //! Seek to position (in microseconds)
  void seek(int64_t position);

  //! Move to next frame
  bool nextFrame();

  //! Move to previous frame
  bool previousFrame();

  //! Get current position (in microseconds)
  int64_t getPosition() const;

  //! Get total duration (in microseconds)
  int64_t getDuration() const;

  //! Check if a file is loaded
  bool isFileLoaded() const;

  //! Check if the iterator has reached the end of the video
  bool isAtEnd() const;

  //! Get the playback timer interval in milliseconds
  int frameIntervalMilliseconds() const;

  //! Get the current frame as a QPixmap
  QPixmap getCurrentFrame() const;

signals:
  //! Signal emitted when the video duration changes
  void durationChanged(int64_t duration);

  //! Signal emitted when the current position changes
  void positionChanged(int64_t position);

  //! Signal emitted when video information changes
  void videoInfoChanged(const QString &info);

private:
  //! Update the current frame
  bool updateFrame();

  //! Convert a Ravl2 frame to QPixmap
  QPixmap convertFrameToPixmap(const std::shared_ptr<Ravl2::Video::Frame> &frame);

  //! Get video stream information as a string
  QString getVideoInfo() const;

  std::shared_ptr<Ravl2::Video::MediaContainer> mMediaContainer;//!< The media container
  std::shared_ptr<Ravl2::Video::StreamIterator> mVideoIterator; //!< Iterator for the video stream
  std::size_t mVideoStreamIndex = 0;                            //!< Index of the video stream in the container
  int mFrameIntervalMilliseconds = 40;                          //!< Playback interval, defaulting to 25 fps
  int64_t mFrameDurationUs = 0;                                 //!< Frame duration for constant-rate video
  int64_t mLastTimestamp = 0;                                   //!< Timestamp of the last successfully displayed frame
  QPixmap mCurrentFrame;                                        //!< Current frame as a QPixmap
};
