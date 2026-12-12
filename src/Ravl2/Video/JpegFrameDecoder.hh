//
// MJPEG frames decoded straight to RGB with libjpeg(-turbo).
//

#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "Ravl2/Array.hh"
#include "Ravl2/Pixel/Pixel.hh"

namespace Ravl2::Video
{
  //! True if Ravl2 was built with libjpeg, so decodeJpegToRgb() works.
  [[nodiscard]] bool haveJpegToRgb();

  //! @brief Decode one JPEG image (an MJPEG camera frame) straight to RGB.
  //! libjpeg-turbo decodes, upsamples and converts in one SIMD pass: about 2 ms for 1280x720 where FFmpeg's decoder
  //! and RAVL2's 4:2:2 conversion took 5.4. Its upsampling interpolates chroma at the JPEG sample positions, as
  //! RAVL2's conversion does, so the results agree within a few levels. Frames without Huffman tables (as many
  //! webcams send) get the standard ones.
  //! @return std::nullopt for a corrupt frame (logged at debug level) or without libjpeg.
  [[nodiscard]] std::optional<Array<PixelRGB8, 2>> decodeJpegToRgb(std::span<const uint8_t> data);

}// namespace Ravl2::Video
