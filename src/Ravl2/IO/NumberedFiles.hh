//! @file
//! @brief Numbered files read as one stream: `pic/{}.jpg` is pic/0.jpg, pic/1.jpg, ... in order, so a folder of
//! pictures reads like a video.
//! @code
//! auto pictures = Ravl2::openInputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>("walk/pic/{}.jpg");
//! for(auto &picture : pictures) { ... }
//! @endcode
//! The number goes where the file name has a `{}` field, written as fmt writes an integer: `{}` for 0, 1, 2...,
//! `{:05}` for 00000, 00001... The files run from the first that's there of numbers 0 to 9, to the last before one
//! that's missing. Stream position n is the n-th file, so a stream can be read from any file (and again). Each is
//! read with ioLoad(), so any type and file format that can be loaded can be read this way.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include "Ravl2/IO/InputFormat.hh"

namespace Ravl2
{
  //! True if 'filename' has one `{}` field that an integer can be written into (and no file has that name).
  [[nodiscard]] bool isNumberedFiles(const std::string &filename);

  //! The name of file 'number' of 'pattern'; none if the pattern can't take an integer.
  [[nodiscard]] std::optional<std::string> numberedFileName(const std::string &pattern, std::int64_t number);

  //! @brief The numbered files of 'pattern', as a stream: from the first there of numbers 0 to 9 to the last before
  //! a gap. None if there are none. For openInput().
  [[nodiscard]] std::optional<StreamInputPlan> openNumberedFiles(const ProbeInputContext &ctx);
}// namespace Ravl2
