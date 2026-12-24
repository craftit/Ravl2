# Video module CMake file
# Created on September 6, 2025

# Check for FFmpeg libraries
option(WITH_FFMPEG "Build with FFmpeg media container support" ON)

if(WITH_FFMPEG)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(FFMPEG QUIET
            libavformat
            libavcodec
            libavutil
            libswscale
            libswresample
            libavdevice
        )
    endif()

    if(FFMPEG_FOUND)
        message(STATUS "Found FFmpeg: Building FFmpeg media container support")
        set(HAVE_FFMPEG 1)
        add_compile_definitions(HAVE_FFMPEG=1)
    else()
        message(STATUS "FFmpeg not found: FFmpeg media container support will be disabled")
        set(WITH_FFMPEG OFF)
    endif()
endif()

# Define the Video library with core components
set(VIDEO_SOURCES
    VideoTypes.cc VideoTypes.hh
    Frame.cc Frame.hh
    AudioChunk.cc AudioChunk.hh
    MediaContainer.cc MediaContainer.hh
    MemoryMediaContainer.cc MemoryMediaContainer.hh
    StreamIterator.cc StreamIterator.hh
    VideoIO.cc  VideoIO.hh
    CaptureDevice.cc CaptureDevice.hh
    LatestFrameReader.cc LatestFrameReader.hh
    ReadAheadIterator.cc ReadAheadIterator.hh
    TimedImage.cc TimedImage.hh
    V4L2RawCapture.cc V4L2RawCapture.hh
    V4L2Controls.cc V4L2Controls.hh
    AVFoundationCapture.cc AVFoundationCapture.hh
    JpegFrameDecoder.cc JpegFrameDecoder.hh
)

# Native macOS camera capture: Objective-C++ with ARC, compiled as C++ so it gets the project's C++ settings.
# (Objective-C's bridged casts between CoreFoundation and Foundation types can only be written C style.)
if(APPLE)
    list(APPEND VIDEO_SOURCES AVFoundationCapture.mm)
    set_source_files_properties(AVFoundationCapture.mm PROPERTIES
        LANGUAGE CXX
        COMPILE_OPTIONS "-x;objective-c++;-fobjc-arc;-Wno-old-style-cast")
endif()

# Add FFmpeg components if available
if(WITH_FFMPEG)
    list(APPEND VIDEO_SOURCES
        FfmpegMediaContainer.cc FfmpegMediaContainer.hh
        FfmpegMultiStreamIterator.cc FfmpegMultiStreamIterator.hh
        FfmpegMediaWriter.cc FfmpegMediaWriter.hh
        NetworkStream.cc NetworkStream.hh
    )
endif()

# Define the Video library
add_library(Ravl2Video ${VIDEO_SOURCES})

if(WITH_FFMPEG AND FFMPEG_FOUND)
    target_compile_definitions(Ravl2Video PUBLIC HAVE_FFMPEG=1)
    # Add include directories for FFmpeg
    # SYSTEM: FFmpeg's headers aren't warning-clean (Homebrew's aren't in a system directory, so they'd fail -Werror)
    target_include_directories(Ravl2Video SYSTEM PUBLIC ${FFMPEG_INCLUDE_DIRS})
    # Add link directories for FFmpeg if needed
    target_link_directories(Ravl2Video PUBLIC ${FFMPEG_LIBRARY_DIRS})
endif()

# Create an alias target with the ravl2:: namespace prefix
add_library(ravl2::Ravl2Video ALIAS Ravl2Video)

# MJPEG camera frames decoded straight to RGB (libjpeg-turbo); optional.
find_package(JPEG QUIET)
if(JPEG_FOUND)
    target_link_libraries(Ravl2Video PRIVATE JPEG::JPEG)
    set_source_files_properties(JpegFrameDecoder.cc PROPERTIES COMPILE_DEFINITIONS RAVL2_VIDEO_HAVE_JPEG=1)
endif()

if(APPLE)
    target_link_libraries(Ravl2Video PRIVATE
        "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo" "-framework Foundation")
endif()

# Link with the core library and any other dependencies
target_link_libraries(Ravl2Video
    PUBLIC
        ravl2::Ravl2Core
    PRIVATE
        RAVL2_options
        RAVL2_warnings
)

# Optional GoPro GPMF support
if(WITH_GPMF AND HAVE_GPMF)
    target_link_libraries(Ravl2Video PRIVATE ravl2::Ravl2GoPro)
    target_compile_definitions(Ravl2Video PRIVATE WITH_GPMF=1)
    message(STATUS "Ravl2Video: linking with GoPro GPMF support")
endif()

# Add FFmpeg libraries if available
if(WITH_FFMPEG)
    target_link_libraries(Ravl2Video
        PRIVATE
            ${FFMPEG_LIBRARIES}
    )
    target_include_directories(Ravl2Video SYSTEM
        PRIVATE
            ${FFMPEG_INCLUDE_DIRS}
    )
    target_compile_options(Ravl2Video
        PRIVATE
            ${FFMPEG_CFLAGS}
    )
endif()

# Add include directories
target_include_directories(Ravl2Video
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${PROJECT_BINARY_DIR}/include>
)


# Set installation targets for the library
install(TARGETS Ravl2Video
    EXPORT Ravl2Targets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# Install header files
install(DIRECTORY ${PROJECT_SOURCE_DIR}/src/Ravl2/Video
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/Ravl2
    FILES_MATCHING PATTERN "*.hh"
)

