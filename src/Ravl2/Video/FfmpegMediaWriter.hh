//
// Compressed media output using FFmpeg.
//

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#include <nlohmann/json.hpp>

#include "Ravl2/Video/AudioChunk.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoTypes.hh"
#include "Ravl2/Pixel/PixelPlane.hh"

namespace Ravl2::Video
{
  //! FFmpeg-backed writer for compressed video with optional audio.
  //! The writer is not thread-safe. It owns all FFmpeg resources and finalizes
  //! the container when close() is called or when the writer is destroyed.
  class FfmpegMediaWriter
  {
  public:
    struct Impl;
    //! Open a media file writer. Video dimensions are determined from the first frame.
    //! @param path Output file path, or a network URL (udp://, rtsp://, srt://, rtmp://) with the "format" option.
    //! @param options JSON options including format (FFmpeg muxer name, e.g. mpegts; else from the extension),
    //!   fps, codec, crf, preset, pixelFormat, audio, hwAccel, timeOrigin,
    //!   metadata / videoMetadata / audioMetadata (tags), attachments (Matroska), muxerOptions and encoderOptions (see
    //!   Video/ReadMe.md).
    //! @return A writer on success, or a video error code.
    [[nodiscard]] static VideoResult<std::shared_ptr<FfmpegMediaWriter>> open(const std::string &path,
                                                                               const nlohmann::json &options = nlohmann::json::object());

    ~FfmpegMediaWriter();

    FfmpegMediaWriter(const FfmpegMediaWriter &) = delete;
    FfmpegMediaWriter &operator=(const FfmpegMediaWriter &) = delete;

    //! Write an RGB8 image at the supplied media timestamp or configured frame rate.
    [[nodiscard]] bool writeVideo(const Array<PixelRGB8, 2> &image, std::optional<MediaTime> timestamp = std::nullopt);

    //! Write a BGR8 image at the supplied media timestamp or configured frame rate.
    [[nodiscard]] bool writeVideo(const Array<PixelBGR8, 2> &image, std::optional<MediaTime> timestamp = std::nullopt);

    //! Write a planar YCbCr 4:2:0 image (RAVL2's YUV420Image, or another family) at the supplied media timestamp
    //! or configured frame rate. Frames already in the output's matrix and range (e.g. HD video read as
    //! YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> and written as yuv420p) are written without a colour pass.
    [[nodiscard]] bool writeVideo(const YUV420Image<uint8_t> &image, std::optional<MediaTime> timestamp = std::nullopt);
    [[nodiscard]] bool writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT709> &image, std::optional<MediaTime> timestamp = std::nullopt);
    [[nodiscard]] bool writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT601Limited> &image, std::optional<MediaTime> timestamp = std::nullopt);
    [[nodiscard]] bool writeVideo(const YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited> &image, std::optional<MediaTime> timestamp = std::nullopt);

    //! Write a single channel image losslessly: 16-bit (e.g. depth in mm) or 8-bit (e.g. IR) grey. Unless the
    //! "codec" option says otherwise these are written with FFV1 as gray16le / gray, which needs a container
    //! that takes FFV1 (.mkv, .nut, .avi; not .mp4). A 16-bit image the encoder can't store exactly is refused.
    [[nodiscard]] bool writeVideo(const Array<uint16_t, 2> &image, std::optional<MediaTime> timestamp = std::nullopt);
    [[nodiscard]] bool writeVideo(const Array<uint8_t, 2> &image, std::optional<MediaTime> timestamp = std::nullopt);

    //! Write a timestamped frame. Supported image and audio payloads are documented in Video/ReadMe.md.
    [[nodiscard]] bool writeFrame(const Frame &frame);

    //! Write a multi-channel audio chunk. Array dimensions are samples by channels. Audio at a rate other than
    //! the output's (the chunk's sampleRate(), when known) is resampled.
    template <typename SampleT>
    [[nodiscard]] bool writeAudio(const AudioChunk<SampleT> &chunk, std::optional<MediaTime> timestamp = std::nullopt)
    {
      if constexpr(std::is_same_v<SampleT, float>)
        return writeAudioFloat(chunk.data(), timestamp, chunk.sampleRate());
      else if constexpr(std::is_same_v<SampleT, int16_t>)
        return writeAudioInt16(chunk.data(), timestamp, chunk.sampleRate());
      else
        return false;
    }

    //! Flush encoders and write the container trailer. Safe to call more than once.
    [[nodiscard]] bool close() noexcept;

  private:
    explicit FfmpegMediaWriter(std::unique_ptr<Impl> impl);
    [[nodiscard]] bool initializeAudio(int channels, int sampleRate = 0);
    [[nodiscard]] bool writeAudioFloat(const Array<float, 2> &audio, std::optional<MediaTime> timestamp, int sampleRate);
    [[nodiscard]] bool writeAudioInt16(const Array<int16_t, 2> &audio, std::optional<MediaTime> timestamp, int sampleRate);
    [[nodiscard]] bool writePacked(const uint8_t *data, int width, int height, int lineSize, int pixelFormat,
                                  std::optional<MediaTime> timestamp);
    template <typename CompT>
    [[nodiscard]] bool writeGrey(const Array<CompT, 2> &image, std::optional<MediaTime> timestamp);
    template <YCbCrFamily family>
    [[nodiscard]] bool writePlanar420(const YCbCr420Image<uint8_t, family> &image, std::optional<MediaTime> timestamp);
    //! RGB to 4:2:0 output, converted in RAVL2; std::nullopt if the output isn't 4:2:0 (or the size is odd).
    template <typename PixelT>
    [[nodiscard]] std::optional<bool> writeRgbAs420(const Array<PixelT, 2> &image, std::optional<MediaTime> timestamp);

    std::unique_ptr<Impl> mImpl;
  };

} // namespace Ravl2::Video