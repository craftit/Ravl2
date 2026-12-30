//! @file
//! @brief Pictures that follow the timeline (Timeline.hh): a channel shows the frame of a RavlIO stream nearest
//! the current time, so anything Ravl2 reads in sequence can be scrubbed: video files, numbered image files
//! (`pic/{}.jpg`, see IO/NumberedFiles.hh), and formats added later.
//! @code
//! namespace dd = Ravl2::DebugDisplay;
//! auto video = Ravl2::openInputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>("walk.mp4");
//! dd::imageSequence("picture", times, video);           // frame n at times[n]
//! dd::imageSequence("picture", openInputStream<Array<PixelRGB8, 2>>("pic/{}.jpg"));  // frame n at time n
//! @endcode
//! Frames are read on a thread of the sequence's own, with the last few kept and the next few read ahead in the
//! direction the time is moving, so dragging the cursor doesn't stall the window. The frames' times also go to
//! the timeline: its range, the arrow keys (one frame a press) and its readout ("frame 17 of 713").
//! Calls are thread-safe and return at once.
#pragma once

#include <any>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <fmt/format.h>
#include "Ravl2/IO/InputSequence.hh"
#include "Ravl2/IO/Save.hh"

namespace Ravl2::DebugDisplay
{
  namespace detail
  {
    //! A sequence's frames, type-erased: read frame n; show a frame read.
    struct SequenceSource {
      std::function<std::optional<std::any>(std::int64_t)> read;
      std::function<void(const std::any &)> show;
    };
    //! Start following the time in 'channel'; replaces a sequence already there.
    void startImageSequence(const std::string &channel, std::vector<double> times, SequenceSource source);

    //! @brief Follow the time under 'key' (a channel's pictures, or a layer's features): show the frame nearest
    //! it, read on a thread of its own. With 'timelineFrames', the frames' times go to the timeline under that
    //! name. Replaces a sequence under the key. Times must increase (else std::invalid_argument, naming 'what').
    void startSequence(const std::string &key, const std::string &what, std::vector<double> times, SequenceSource source,
                       std::optional<std::string> timelineFrames);

    //! Stop following the time under 'key'; false if nothing was.
    bool stopSequence(const std::string &key);

    //! The frame last shown under 'key'.
    [[nodiscard]] std::optional<std::int64_t> sequenceShown(const std::string &key);
  }// namespace detail

  //! @brief Show in 'channel' the frame of 'stream' nearest the timeline's time: frame n at times[n]. Times must
  //! increase (else std::invalid_argument); frames past the stream's end aren't shown. Replaces a sequence already
  //! in the channel.
  template <typename ImageT>
  void imageSequence(const std::string &channel, std::span<const double> times, StreamInputProxy<ImageT> stream)
  {
    if(!stream.valid())
      throw std::invalid_argument(fmt::format("imageSequence '{}': the stream isn't open", channel));
    detail::SequenceSource source;
    source.read = [stream](std::int64_t n) -> std::optional<std::any> {
      std::streampos pos(n);
      auto image = stream.read(pos);
      if(!image)
        return std::nullopt;
      return std::any(std::move(*image));
    };
    source.show = [url = "display://" + channel](const std::any &image) {
      (void)ioSave(url, std::any_cast<const ImageT &>(image));
    };
    detail::startImageSequence(channel, std::vector<double>(times.begin(), times.end()), std::move(source));
  }

  //! @brief The same with frame numbers as times (frame n at time n). The stream must know its length (numbered
  //! files do; else std::invalid_argument): give video times.
  template <typename ImageT>
  void imageSequence(const std::string &channel, StreamInputProxy<ImageT> stream)
  {
    const auto size = stream.size();
    if(!size)
      throw std::invalid_argument(fmt::format("imageSequence '{}': the stream's length isn't known; give a time for each frame", channel));
    std::vector<double> times(static_cast<size_t>(*size));
    for(size_t i = 0; i < times.size(); ++i)
      times[i] = double(i);
    imageSequence(channel, std::span<const double>(times), std::move(stream));
  }

  //! Stop showing a sequence in 'channel' (the last frame stays); false if there was none.
  bool stopImageSequence(const std::string &channel);

  //! For tests: the frame a channel's sequence last showed; none if none yet, or no sequence.
  [[nodiscard]] std::optional<std::int64_t> imageSequenceShown(const std::string &channel);
}// namespace Ravl2::DebugDisplay
