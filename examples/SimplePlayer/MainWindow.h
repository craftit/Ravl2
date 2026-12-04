//
// Created on September 12, 2025
//

#pragma once

#include <cstdint>
#include <memory>
#include <QMainWindow>
#include <QResizeEvent>
#include <QTimer>
#include <QString>

#include "VideoPlayer.h"

namespace Ui
{
  class MainWindow;
}

//! Main window for the SimplePlayer application
class MainWindow : public QMainWindow
{
  Q_OBJECT

public:
  //! Constructor
  explicit MainWindow(QWidget *parent = nullptr);

  //! Destructor
  ~MainWindow() override;

  //! Open a video file
  void openFile(const QString &filePath);

protected:
  //! Handle resize events
  void resizeEvent(QResizeEvent *event) override;

private slots:
  //! Handle file open action
  void on_actionOpen_triggered();

  //! Handle play/pause button
  void on_playPauseButton_clicked();

  //! Handle stop button
  void on_stopButton_clicked();

  //! Update the displayed time while dragging the slider
  void on_positionSlider_sliderMoved(int position);

  //! Handle frame step forward
  void on_nextFrameButton_clicked();

  //! Handle frame step backward
  void on_prevFrameButton_clicked();

  //! Update UI with current playback state
  void updatePlaybackState();

private:
  //! Update video display
  void updateVideoFrame();

  //! Update UI elements based on video state
  void updateUI();

  //! Format time display (HH:MM:SS.ms)
  QString formatTime(int64_t microseconds) const;

  std::unique_ptr<Ui::MainWindow> mUi;
  VideoPlayer mVideoPlayer;
  QTimer mUpdateTimer;
  bool mIsPlaying = false;
};
