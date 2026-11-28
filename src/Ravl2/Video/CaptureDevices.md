# Capture devices

How to read live cameras through RavlIO, what you get, and where capture is heading.

```cpp
auto camera = Ravl2::openInputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>(
    "camera:///dev/video8?size=1280x720&fps=60&format=mjpeg&latest=1");
while(true) {
  auto image = camera.get();   // throws or ends the stream when the device stops
  ...
}
```

## URL forms

`camera://<device>[?<option>=<value>&...]`

| Device part | Meaning |
|---|---|
| `/dev/video8` | A V4L2 device path (Linux). |
| `8` | An index. On Linux it means `/dev/video8`. On macOS it is the AVFoundation device index. |
| *(empty)* | The platform default (`/dev/video0` on Linux, device 0 on macOS). |
| `/dev/v4l/by-id/usb-046d_Logitech_StreamCam_7FA2D1D5-video-index0` | A udev alias. It is stable across replugging; symlinks are followed. |
| `serial=7FA2D1D5` | The camera with this USB serial (see [Choosing a camera](#choosing-a-camera)). |
| `usb=046d:0893` | The camera with this USB vendor:product (`usb=046d` for the vendor alone). |
| `port=3-1` | The camera on this USB port: bus 3, port 1. Use this for cameras whose serial isn't unique. |
| `name=streamcam` | The camera whose driver name contains this text, in any case. |

| Option | Example | Meaning |
|---|---|---|
| `size` | `size=1280x720` | Frame size, width x height. |
| `fps` | `fps=60` | Frame rate. |
| `format` | `format=mjpeg` | Capture format, as FFmpeg/V4L2 names it: `mjpeg`, `yuyv422`, `nv12`, `h264`, and so on. `yuyv`, `yuy2`, `mjpg` and `jpeg` are accepted too. |
| `latest` | `latest=1` | Deliver only the newest frame (see [Buffering](#buffering)). |

The device part never includes the query, so `/dev/video8?size=...` opens `/dev/video8`.

An option that is left out uses the device's default. That is usually its first mode, often 640x480.

### Choosing a camera

`/dev/videoN` numbers change when cameras are replugged and when the machine reboots, so a calibration or a
fixed setup should name the camera by identity. Criteria are separated by commas, and all of them must match:
`camera://usb=048e:0880,port=1-3?size=640x480`. Exactly one camera must match. If none or several do, opening
throws `std::invalid_argument` with a list of the attached cameras and their identities:

```
  /dev/video0  USB Webcam  usb=048e:0880 serial=SN0001 port=1-2
  /dev/video8  Logitech StreamCam  usb=046d:0893 serial=7FA2D1D5 port=3-1
```

A serial identifies a unit only if the maker gives each one a different serial. Some cheap webcams give every
unit the same placeholder (`SN0001` above). For those, the USB port is the only stable handle, so plug the camera
into the same port each time.

Getting identities without opening a camera for capture (`Ravl2/Video/CaptureDevice.hh`):
- `listCaptureDevices()` lists every attached camera. Metadata-only nodes, such as a UVC camera's second node,
  are left out.
- `captureDeviceIdentity(path)` gives one device's identity: driver name, driver, V4L2 `bus_info`, USB vendor
  and product ids, serial, USB port, sysfs path, the resolved `/dev/videoN`, and its `/dev/v4l` aliases.
- `captureIdentityForUrl(url)` gives the identity of the camera a URL refers to, for recording which camera a
  calibration belongs to.

These read V4L2 and sysfs, without streaming, so they work on a camera that is in use. Through the Video API, an
open device's identity is also in its container's metadata (`capture.serial`, `capture.usb`, `capture.port`,
`capture.name`, `capture.device`, ...). On platforms other than Linux, only the device path is known.

### Errors

`openInputStream` **throws** `std::invalid_argument` for these, with a message, instead of quietly doing something
else or returning a stream that isn't `valid()`. Catch it where a camera URL comes from a user:

```cpp
try {
  auto camera = Ravl2::openInputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>(url);
  ...
} catch(const std::invalid_argument &e) {
  SPDLOG_ERROR("Camera: {}", e.what());   // names the option and lists the device's modes
}
```

It throws when:
- an option is unknown or malformed (`Unknown capture URL option 'colour'`);
- the device doesn't offer a requested setting. The message names the setting and lists every mode the device
  has, for example `Capture device '/dev/video8' doesn't support size=800x600. It offers:` followed by lines such
  as `mjpeg 1280x720 @ 60, 30 fps`;
- the device opened in a different mode from the one requested. FFmpeg's V4L2 input lets the driver substitute a
  size it can do, and only logs a warning, so the opened stream is checked against the request.

A device that can't be opened at all, when no options were given, isn't an error at this stage. Other handlers
get a chance, and `openInputStream` returns a stream that isn't `valid()`.

### Which handler opens it

1. **FFmpegCapture** (priority 0) is tried first, for every form. It uses V4L2 on Linux, AVFoundation on macOS
   and DirectShow on Windows. It is the only handler that understands options.
2. **OpenCV** (priority -1) is the fallback, for a bare index only (`camera://1`, no options), when FFmpeg can't
   open the device. It handles grey, BGR and BGRA frames.

Video files go through the same interface (`openInputStream<...>("clip.mp4")`). `latest` doesn't apply to
files.

## What you get

**Frame types.** Any image type there's a conversion to. The device's frames are decoded (MJPEG) or converted
(YUYV, NV12, ...), so `Array<PixelRGB8, 2>` works whatever the camera's format. YUV is full range, RAVL2's
convention; video is usually limited range and is expanded on the way in.

**Timestamps.** Ask for `Video::TimedImage<ImageT>` instead of the bare image, and each element carries its
frame's time and id:

```cpp
auto camera = Ravl2::openInputStream<Ravl2::Video::TimedImage<Ravl2::Array<Ravl2::PixelRGB8, 2>>>(
    "camera:///dev/video8?size=1280x720&fps=30&format=mjpeg&latest=1");
auto frame = camera.get();
process(frame.image, frame.timestamp);   // microseconds
```

For V4L2 the timestamp is the kernel's buffer timestamp, which FFmpeg converts to wall-clock time in its
default timestamp mode. It is taken when the frame was captured, not when your code received it. For files it is
the frame's presentation time. The common image types are registered (RGB, RGBA, BGR, grey, YUV 4:2:0); call
`Video::registerTimedImageType<ImageT>()` once for others. The Video API (`FfmpegMediaContainer`,
`StreamIterator`) gives the same times through `Frame::timestamp()`.

## Buffering

**Default.** Reads are in order and block until the next frame arrives. If you read more slowly than the camera
delivers, frames queue up. FFmpeg's V4L2 input asks the driver for up to 256 buffers, so latency can grow to
seconds before the driver starts dropping frames.

**`latest=1`.** A background thread reads continuously and keeps only the newest frame. Each `get()` waits for a
frame newer than the last one returned, and the frames in between are dropped. This is what a live recogniser
wants: low latency rather than every frame. The same behaviour is available through the Video API as
`Ravl2::Video::LatestFrameReader`, which also counts the frames it dropped.

## Design notes for future work

### A native V4L2 backend

FFmpeg's V4L2 input covers sizes, rates, formats and timestamps, which is all the requirements so far. A native
backend (V4L2 ioctls with mmap or DMABUF buffers, registered as another `camera` handler) would be worth writing
for any of these:
- **Camera controls**: exposure, gain, focus, white balance and power-line frequency (`VIDIOC_S_CTRL`). These
  matter for vision work, and FFmpeg doesn't expose them.
- **Buffer control**: a small, fixed buffer count for low latency without a reader thread, and a count of the
  frames the driver dropped.
- **Monotonic timestamps**: the kernel's `CLOCK_MONOTONIC` capture time, unconverted. This is needed for syncing
  with other sensors on the same clock.
- **Zero-copy**: YUYV or NV12 frames mapped straight into RAVL2 arrays.
- **Several cameras** opened and triggered together.

`CaptureDevice.hh` (URL parsing, `listCaptureModes()`, `checkCaptureRequest()`) doesn't depend on FFmpeg so that
such a backend can share it. URLs would stay the same, and a backend could be chosen with an option such as
`backend=v4l2`.

### Audio capture

Audio isn't implemented, but the capture design should leave room for it:
- **URLs.** The same scheme would work for audio, for example `audio://hw:1,0?rate=48000&channels=2&format=s16`
  for ALSA, or `audio://default` for PulseAudio or PipeWire. FFmpeg's `alsa` and `pulse` inputs produce streams
  that the existing iterator already decodes to `AudioChunk<T>`.
- **Never drop audio.** `latest` makes no sense for audio. Audio needs a queue sized to the processing
  deadline, and a count of overruns when it fills.
- **One clock.** Capture timestamps for video (V4L2) and audio (ALSA) must share a clock, or carry their clock
  domain, so that streams can be aligned. Raw monotonic timestamps are another reason for a native backend.
- **Devices with both** (the StreamCam has a microphone) appear to the OS as separate video and audio devices.
  The plan is one container per device, aligned by timestamp. A combined `MediaContainer` holding both streams
  could come later.
- **The interface.** A RavlIO stream of images can't carry audio. Audio-visual capture belongs to the Video API
  (`MediaContainer` and `StreamIterator`), which already supports several streams of different types.
