//
// Created on September 12, 2025
//

#include <algorithm>
#include <limits>
#include <memory>
#include <QAbstractSlider>
#include <QFileDialog>
#include <QMessageBox>
#include <QPixmap>
#include <QResizeEvent>
#include <QSize>

#include "ui_MainWindow.h"
#include "MainWindow.h"

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), mUi(std::make_unique<Ui::MainWindow>())
{
  mUi->setupUi(this);

  mUi->videoWidget->setMinimumSize(320, 240);

  connect(&mVideoPlayer, &VideoPlayer::durationChanged, this, [this](int64_t duration) {
    const auto maxMilliseconds = std::clamp<int64_t>(duration / 1000, 0, std::numeric_limits<int>::max());
    mUi->positionSlider->setMaximum(static_cast<int>(maxMilliseconds));
    mUi->totalTimeLabel->setText(formatTime(duration));
  });

  connect(&mVideoPlayer, &VideoPlayer::positionChanged, this, [this](int64_t position) {
    if(!mUi->positionSlider->isSliderDown()) {
      mUi->positionSlider->setValue(static_cast<int>(position / 1000));
      mUi->currentTimeLabel->setText(formatTime(position));
    }
    updateUI();
  });

  connect(&mVideoPlayer, &VideoPlayer::videoInfoChanged, this, [this](const QString &info) {
    mUi->statusBar->showMessage(info);
  });

  connect(&mUpdateTimer, &QTimer::timeout, this, &MainWindow::updatePlaybackState);
  connect(mUi->positionSlider, &QSlider::actionTriggered, this, [this](int action) {
    if(action != QAbstractSlider::SliderMove) {
      mVideoPlayer.seek(static_cast<int64_t>(mUi->positionSlider->sliderPosition()) * 1000);
    }
  });
  connect(mUi->positionSlider, &QSlider::sliderReleased, this, [this]() {
    mVideoPlayer.seek(static_cast<int64_t>(mUi->positionSlider->value()) * 1000);
  });

  updateUI();
}

MainWindow::~MainWindow()
{
  mUpdateTimer.stop();
}

void MainWindow::openFile(const QString &filePath)
{
  mUpdateTimer.stop();
  mIsPlaying = false;
  mUi->positionSlider->setRange(0, 0);
  mUi->currentTimeLabel->setText(formatTime(0));
  mUi->totalTimeLabel->setText(formatTime(0));
  mUi->statusBar->clearMessage();
  mUi->videoWidget->setPixmap(QPixmap());
  mUi->videoWidget->setText(tr("No video loaded"));

  if(mVideoPlayer.openFile(filePath)) {
    setWindowTitle(QString("SimplePlayer - %1").arg(filePath));
    updateUI();
  } else {
    setWindowTitle(tr("SimplePlayer"));
    updateUI();
    QMessageBox::critical(this, tr("Error"), tr("Could not open video file."));
  }
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
  QMainWindow::resizeEvent(event);
  updateVideoFrame();
}

void MainWindow::on_actionOpen_triggered()
{
  QString filePath = QFileDialog::getOpenFileName(this, tr("Open Video File"), QString(),
                                                  tr("Video Files (*.mp4 *.avi *.mkv *.mov);;All Files (*)"));

  if(!filePath.isEmpty()) {
    openFile(filePath);
  }
}

void MainWindow::on_playPauseButton_clicked()
{
  if(mIsPlaying) {
    mIsPlaying = false;
    mUpdateTimer.stop();
  } else {
    if(mVideoPlayer.isAtEnd()) {
      mVideoPlayer.stop();
    }
    if(mVideoPlayer.isFileLoaded()) {
      mIsPlaying = true;
      mUpdateTimer.setInterval(mVideoPlayer.frameIntervalMilliseconds());
      mUpdateTimer.start();
    }
  }
  updateUI();
}

void MainWindow::on_stopButton_clicked()
{
  mUpdateTimer.stop();
  mIsPlaying = false;
  mVideoPlayer.stop();
  updateUI();
}

void MainWindow::on_positionSlider_sliderMoved(int position)
{
  mUi->currentTimeLabel->setText(formatTime(static_cast<int64_t>(position) * 1000));
}

void MainWindow::on_nextFrameButton_clicked()
{
  mVideoPlayer.nextFrame();
  updateUI();
}

void MainWindow::on_prevFrameButton_clicked()
{
  mVideoPlayer.previousFrame();
  updateUI();
}

void MainWindow::updatePlaybackState()
{
  if(mIsPlaying && !mVideoPlayer.nextFrame()) {
    mIsPlaying = false;
    mUpdateTimer.stop();
    updateUI();
  }
}

void MainWindow::updateVideoFrame()
{
  QPixmap frame = mVideoPlayer.getCurrentFrame();
  if(!frame.isNull()) {
    QSize widgetSize = mUi->videoWidget->size();
    QPixmap scaledFrame = frame.scaled(
      widgetSize,
      Qt::KeepAspectRatio,
      Qt::SmoothTransformation);

    mUi->videoWidget->setText(QString());
    mUi->videoWidget->setPixmap(scaledFrame);
  }
}

void MainWindow::updateUI()
{
  mUi->playPauseButton->setText(mIsPlaying ? tr("Pause") : tr("Play"));

  const bool fileLoaded = mVideoPlayer.isFileLoaded();
  mUi->playPauseButton->setEnabled(fileLoaded);

  mUi->nextFrameButton->setEnabled(!mIsPlaying && fileLoaded);
  mUi->prevFrameButton->setEnabled(!mIsPlaying && fileLoaded);
  mUi->positionSlider->setEnabled(fileLoaded);
  mUi->stopButton->setEnabled(fileLoaded && (mIsPlaying || mVideoPlayer.getPosition() > 0));

  updateVideoFrame();
}

QString MainWindow::formatTime(int64_t microseconds) const
{
  int totalSeconds = static_cast<int>(microseconds / 1000000);
  int hours = totalSeconds / 3600;
  int minutes = (totalSeconds % 3600) / 60;
  int seconds = totalSeconds % 60;
  int ms = static_cast<int>((microseconds % 1000000) / 10000);// Show only 2 digits

  if(hours > 0) {
    return QString("%1:%2:%3.%4")
      .arg(hours, 2, 10, QChar('0'))
      .arg(minutes, 2, 10, QChar('0'))
      .arg(seconds, 2, 10, QChar('0'))
      .arg(ms, 2, 10, QChar('0'));
  } else {
    return QString("%1:%2.%3")
      .arg(minutes, 2, 10, QChar('0'))
      .arg(seconds, 2, 10, QChar('0'))
      .arg(ms, 2, 10, QChar('0'));
  }
}
