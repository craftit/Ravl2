//
// Native macOS camera capture through AVFoundation.
//

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

#include "Ravl2/Array.hh"
#include "Ravl2/Video/CaptureDevice.hh"
#include "Ravl2/Video/Frame.hh"
#include "Ravl2/Video/VideoTypes.hh"

namespace Ravl2::Video
{
  //! @brief Streams a macOS camera through AVFoundation, in its native 4:2:0 (NV12) output.
  //!
  //! Used by camera:// on macOS when no format, or format=nv12, is asked for (set RAVL2_MACOS_CAPTURE=ffmpeg to use
  //! FFmpeg's avfoundation input instead). Unlike FFmpeg's input it sets any rate inside a camera's rate range (15 fps
  //! on a camera offering 15-30), so the camera itself runs at that rate. Frames are
  //! FrameData<YCbCr420Image<uint8_t, family>>: video range or full range as the camera gives it, the BT.709 matrix
  //! from 720 lines up, else BT.601 (frames tagged otherwise are converted to it). They carry the camera's
  //! presentation time (the host clock, CLOCK_UPTIME_RAW, in microseconds) and a count as id.
  //!
  //! The device is "" (the first camera), an index into listCaptureDevices() ("0", "1", ...), or a camera's
  //! unique id or name. Opening asks for camera access if it hasn't been given; it fails if access is refused.
  //! next() waits up to the read timeout. Not thread-safe; one reader at a time. Elsewhere the constructor throws.
  class AVFoundationCapture
  {
  public:
    //! Open the camera at 'params' size and rate and start it.
    //! @throws std::invalid_argument if the camera doesn't offer the size or rate (listing what it does), or isn't
    //! found; std::runtime_error for other failures, including camera access refused.
    explicit AVFoundationCapture(const DeviceParameters &params);
    ~AVFoundationCapture();

    AVFoundationCapture(const AVFoundationCapture &) = delete;
    AVFoundationCapture &operator=(const AVFoundationCapture &) = delete;

    //! The next frame, or null if the camera delivers nothing within the read timeout or was disconnected (logged).
    [[nodiscard]] std::shared_ptr<Frame> next();

    //! The type next() delivers: YCbCr420Image<uint8_t, family> for the camera's range and matrix.
    [[nodiscard]] const std::type_info &dataType() const;

    [[nodiscard]] int width() const;
    [[nodiscard]] int height() const;
    //! The rate the camera was set to (0 if it was left at its default).
    [[nodiscard]] float frameRate() const;

    struct Impl;

  private:
    std::unique_ptr<Impl> mImpl;
  };

  //! True when camera:// on this platform goes through AVFoundationCapture: macOS, unless RAVL2_MACOS_CAPTURE=ffmpeg.
  [[nodiscard]] bool useNativeMacCapture();

  //! macOS cameras, in the order AVFoundation lists them; devicePath is the index. Empty elsewhere.
  [[nodiscard]] std::vector<CaptureDeviceIdentity> listMacCaptureDevices();

  //! A macOS camera's modes ('device' as AVFoundationCapture takes it), one per size, with its rate ranges. All are
  //! delivered as nv12; the description lists the camera's own formats. Empty elsewhere or if not found.
  [[nodiscard]] std::vector<CaptureMode> listMacCaptureModes(const std::string &device);

  namespace detail
  {
    //! USB vendor and product ids (4 lower-case hex digits) from an AVFoundation modelID such as
    //! "UVC Camera VendorID_1133 ProductID_2195" ("046d", "0893"); empty strings if it doesn't have them.
    [[nodiscard]] std::pair<std::string, std::string> usbIdsFromModelId(std::string_view modelId);

    //! Where a CoreVideo chroma location (kCVImageBufferChromaLocationTopFieldKey: "Left", "Center", "TopLeft",
    //! "Top", "BottomLeft", "Bottom") puts the samples, as moveChromaSamples() takes it: {rows, columns}.
    [[nodiscard]] std::optional<std::array<float, 2>> chromaFractionFromCoreVideo(std::string_view location);

    //! The index of the first range [min, max] (frames per second) holding 'fps'.
    [[nodiscard]] std::optional<std::size_t> rateRangeFor(const std::vector<std::pair<float, float>> &ranges, float fps);

    //! Split interleaved Cb,Cr rows (NV12's second plane, 'stride' bytes apart, the first at 'uv') into 'cb' and
    //! 'cr', which must have the same range; row and column 0 of the source are their first.
    void splitInterleavedChroma(Array<uint8_t, 2> &cb, Array<uint8_t, 2> &cr, const uint8_t *uv, std::size_t stride);

    //! Copy rows of 8-bit samples ('stride' bytes apart, the first at 'src') into 'dst', from its first row and column.
    void copyRows(Array<uint8_t, 2> &dst, const uint8_t *src, std::size_t stride);
  }// namespace detail

}// namespace Ravl2::Video
