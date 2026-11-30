//
// Created on September 6, 2025
//

#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <type_traits>
#include "Ravl2/Array.hh"
#include "Ravl2/Video/VideoTypes.hh"
#include "Ravl2/Video/Frame.hh"

namespace Ravl2::Video
{
  //! Audio chunks, this wrapper mainly exists to distinguish the data from images.

  template<typename SampleT>
  class AudioChunk
  {
  public:
    //! Default constructor
    AudioChunk() = default;

    //! Construct from samples (rows) by channels (columns), the sample rate in Hz (0 if unknown) and the time of
    //! the first sample.
    explicit AudioChunk(Array<SampleT, 2> data, int sampleRate = 0, MediaTime start = MediaTime(0))
      : mAudioData(std::move(data)),
        mSampleRate(sampleRate),
        mStart(start)
    {}

    const Array<SampleT, 2> &data() const
    { return mAudioData; } //!< The audio data: samples (rows) by channels (columns)

    //! Samples per second, or 0 if unknown. The writer resamples from it; it used to assume the output's rate.
    [[nodiscard]] int sampleRate() const { return mSampleRate; }

    //! Time of the first sample (as decoded, the presentation time of the chunk).
    [[nodiscard]] MediaTime startTime() const { return mStart; }

  private:
    Array<SampleT, 2> mAudioData; //!< The audio data
    int mSampleRate = 0;
    MediaTime mStart {0};
  };

} // namespace Ravl2::Video
