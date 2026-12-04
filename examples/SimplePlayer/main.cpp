//
// Created on September 12, 2025
//

#include <string>
#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QString>

#include "MainWindow.h"
#include "Ravl2/Resource.hh"
#include "Ravl2/config.hh"
#include "Ravl2/Logging.hh"
#include "Ravl2/Video/VideoIO.hh"

int main(int argc, char *argv[])
{
  QApplication app(argc, argv);
  app.setApplicationName("SimplePlayer");
  app.setApplicationVersion("0.1.0");

  Ravl2::Video::initIO();
  Ravl2::initializeLogging();

  QCommandLineParser parser;
  parser.setApplicationDescription("Simple video player using Ravl2");
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addPositionalArgument("file", "The video file to open.");
  parser.process(app);

  MainWindow mainWindow;
  mainWindow.show();

  QString filePath;

  const QStringList args = parser.positionalArguments();
  if(!args.isEmpty()) {
    filePath = args.first();
  } else {
    const std::string defaultFile = "sample-5s.mp4";
    Ravl2::addResourcePath("data", RAVL_SOURCE_DIR "/data");

    std::string resourceFile = Ravl2::findFileResource("data", defaultFile);
    if(!resourceFile.empty()) {
      filePath = QString::fromStdString(resourceFile);
      SPDLOG_INFO("Using default sample video from resource: {}", resourceFile);
    } else {
      SPDLOG_WARN("Could not find default sample video resource {}", defaultFile);
    }
  }

  if(!filePath.isEmpty()) {
    QFileInfo fileInfo(filePath);
    if(fileInfo.exists() && fileInfo.isFile()) {
      mainWindow.openFile(filePath);
    } else {
      SPDLOG_WARN("Video file does not exist: {}", filePath.toStdString());
    }
  }

  return app.exec();
}