# Capture devices

How to read live cameras and network streams (RTSP, SRT, UDP, RTMP: see "Network streams") through RavlIO, what
you get, and where capture is heading.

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
| *(empty)* | The platform default (`/dev/video0` on Linux, device 0 on macOS). On macOS, without a `format`, RAVL2 asks for `nv12` (the cameras' own format; FFmpeg's default, yuv420p, isn't offered). |
| `/dev/v4l/by-id/usb-046d_Logitech_StreamCam_7FA2D1D5-video-index0` | A udev alias. It is stable across replugging; symlinks are followed. |
| `serial=7FA2D1D5` | The camera with this USB serial (see [Choosing a camera](#choosing-a-camera)). |
| `usb=046d:0893` | The camera with this USB vendor:product (`usb=046d` for the vendor alone). |
| `port=3-1` | The camera on this USB port: bus 3, port 1. Use this for cameras whose serial isn't unique. |
| `name=streamcam` | The camera whose name contains this text, in any case. The name can be the driver's (cut at 31 characters) or the full USB product name. |
| `serial=224223133394,role=depth` | One part of a multi-stream camera, such as an Intel RealSense's `video`, `depth` or `infrared` node. |

| Option | Example | Meaning |
|---|---|---|
| `size` | `size=1280x720` | Frame size, width x height. |
| `fps` | `fps=60` | Frame rate. On macOS any rate inside one of the camera's ranges (15 on a camera offering 15–30 fps) sets the camera to it. |
| `format` | `format=mjpeg` | Capture format, as FFmpeg/V4L2 names it: `mjpeg`, `yuyv422`, `nv12`, `h264`, and so on. `yuyv`, `yuy2`, `mjpg` and `jpeg` are accepted too. |
| `latest` | `latest=1` | Deliver only the newest frame (see [Buffering](#buffering)). |
| `timeout` | `timeout=2` | Seconds a read waits for a frame before failing (default 5; `0` waits forever). |
| *a control* | `focus_absolute=38` | Any other key is a device control, set before streaming starts (Linux V4L2; see [Device controls](#device-controls)). |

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

### Discovering devices

`listMediaDevices()` lists physical devices rather than device nodes. Each device carries its identity and its
parts: colour, depth, infrared and metadata nodes, plus any audio input on the same USB device (a webcam's
microphone). Each part RAVL2 can open comes with its URL. `describeMediaDevices()` prints the list:

```
  Intel(R) RealSense(TM) Depth Camera 455 (depth camera)  usb=8086:0b5c serial=224223133394 port=4-6
    depth       /dev/video2 [z16]
    metadata    /dev/video3
    infrared    /dev/video4 [gray uyvy422 y8i y12i]  camera://serial=224223133394,role=infrared?format=gray
    video       /dev/video6 [yuyv422 rgb24]  camera://serial=224223133394,role=video
  Logitech StreamCam  usb=046d:0893 serial=7FA2D1D5 port=3-9
    video       /dev/video8 [mjpeg yuyv422]  camera://serial=7FA2D1D5
    metadata    /dev/video9
    audio input hw:CARD=StreamCam
```

Each device's URL names it by serial when the serial is unique among the attached devices and doesn't look like
a placeholder. Otherwise it uses the USB ids and port, e.g. `camera://usb=048e:0880,port=5-1`. A serial counts as
a placeholder if it has six characters or fewer (`SN0001`), one repeated character, or consecutive digits
(`123456789`); see `looksLikePlaceholderSerial()`.

A node's role comes from the formats it offers: `z16` means depth, and grey or `y8i` on an Intel RealSense means
infrared. Metadata nodes have no URL, and neither do audio inputs, since audio capture isn't implemented.

### Depth cameras

A RealSense's nodes can be read in two ways.

**Through `camera://` (V4L2, no SDK needed).**

| URL | Reader | Delivers |
|---|---|---|
| `camera://serial=224223133394,role=depth?format=z16` | RAVL2 (`V4L2RawCapture`) | `Array<uint16_t, 2>` raw depth units, 0 = no depth |
| `camera://serial=224223133394,role=infrared?format=y8i` | RAVL2 (`V4L2RawCapture`) | `Array<uint8_t, 2>`, the left image |
| `camera://serial=224223133394,role=infrared?format=gray` | FFmpeg | the left image |
| `camera://serial=224223133394,role=video` | FFmpeg | colour |

`role=depth` with no format means `format=z16`. This route gives raw depth units only. For metres, use the D4xx
default of 1 mm per unit, or the RealSense module. There is no calibration, no alignment, and no synchronisation
between the colour and depth streams. Each stream has its own timestamps, on `CLOCK_MONOTONIC` like other V4L2
cameras.

**Through `Ravl2/RealSense/RealSenseCamera.hh` (librealsense2).** This is built when the SDK is installed
(`RAVL2_WITH_REALSENSE`, default on). CMake looks in the usual places, then in ROS installs
(`/opt/ros/*/lib/<arch>/cmake/realsense2`), which are often the only copy. Point it at another install with
`-Drealsense2_DIR=<directory containing realsense2Config.cmake>`; the configure log says which copy it used, or
where it looked. It gives:
- synchronised colour, depth and infrared frame sets;
- depth in metres, using the device's depth scale;
- the factory calibration as `PinholeCamera4` cameras, and the depth-to-colour transform;
- depth aligned to colour;
- playback of recordings: `.bag` files, or `.db3` (rosbag2) files for librealsense built for ROS 2, such as ROS
  Jazzy's.

Notes from a D455:
- **Two serials.** librealsense names a D4xx by its module serial (`DeviceInfo::serial`, e.g. `234322307775`);
  its USB nodes, and so `camera://serial=` and `captureIdentityForUrl()`, show the ASIC serial
  (`DeviceInfo::asicSerial`, e.g. `224223133394`). `Options::serial` accepts either.
- **Frame sets.** librealsense sends a set whenever any stream has a new frame and fills the others with their
  previous frames (colour is one sensor; depth and infrared another). `Camera::next()` skips sets with nothing
  new; `FrameSet::depthRepeated` / `colorRepeated` / `infraredRepeated` mark old frames, and each stream has its
  own frame number and capture time (`colorTimestamp`, ...). To record, write a stream only when its frame isn't
  a repeat, at its own time.
- **What the camera did.** Each stream's frame metadata (`FrameSet::colorMetadata`, `depthMetadata`,
  `infraredMetadata`) holds the exposure, gain, laser power, device timestamps and so on that librealsense reports
  for that frame, under its names in snake case (`actual_exposure`, `gain_level`, `sensor_timestamp`, ...).
  On Linux the device sends them only with librealsense's kernel patch or its RSUSB backend; without, the maps
  hold only what librealsense adds itself. `Camera::activeProfiles()` gives the size, rate and format each stream
  actually has, which may not be what was asked for when a request left them at 0.
- **Bandwidth.** Colour, depth and both infrared imagers at 1280x720@30 lose frames below librealsense (its own
  tools do the same); `Options::infraredRight = false` streams the left imager only, and then all streams keep
  30 fps.
- **Colour calibration.** The D455 colour camera uses "Inverse Brown Conrady". Despite the name, librealsense
  applies it as a forward distortion (undistorted to distorted), nearly OpenCV's; `convertCamera()` fits OpenCV's
  model to it and reports the error (0.01 px worst case with a D455's coefficients), so `toCamera()` gives a `PinholeCamera4`.
- **Recording depth.** Write depth (`Array<uint16_t, 2>`) and infrared losslessly with `FfmpegMediaWriter` (FFV1
  in .mkv), with the same `timeOrigin` as the colour file; see "Depth and other grey video" in `ReadMe.md`.

Use it for anything that combines depth with colour. The list is Linux only for now; on macOS and Windows use
`FfmpegMediaContainer::enumerateDevices()`.

### Identities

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
- an option is malformed, or is neither a capture option nor a control of the device (`Unknown capture URL option
  'colour'`, followed by the device's controls);
- a control can't be set: out of range, read-only, or inactive because an automatic mode overrides it;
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
   - On macOS, without a `format` or with `format=nv12` or `format=bgra`, it reads the camera through
     AVFoundation directly (`AVFoundationCapture`), timed by the camera's presentation time. It sets any rate
     inside the camera's ranges; FFmpeg's avfoundation input can set only the top of each range. It delivers what
     is cheapest for the reader: a reader wanting RGB (or BGR, RGBA, BGRA) gets RGB from the camera's BGRA, which
     macOS converts; others get the camera's own 4:2:0 as `YCbCr420Image<uint8_t, family>`, in the matrix the
     camera tags its frames with (video or full range as it gives it). `format=nv12` or `format=bgra` chooses.
     Cameras are listed by `listCaptureDevices()` (the path is the index; `serial` is AVFoundation's unique id;
     `usb=` works for USB cameras; `formats` is `nv12, bgra`, in order of preference) and their modes by
     `listCaptureModes()`, with rate ranges, each size as nv12 and then bgra. Set `RAVL2_MACOS_CAPTURE=ffmpeg`
     to use FFmpeg instead; then a rate below the top of a range runs the camera at the top and drops frames.
     Opening asks for camera access if this program hasn't been given it.
     An iPhone used as a Continuity Camera is listed only for an app bundle whose Info.plist sets
     `NSCameraUseContinuityCameraDeviceType`; a plain command-line program sees the Mac's own and USB cameras.
     Listing cameras makes macOS power the camera briefly (FFmpeg's listing does the same), without streaming.
     While Reactions are on for a program (`AVCaptureDevice.reactionEffectsEnabled`), macOS can run its gesture,
     face and object models inside it on every camera frame: on a MacBook at 640x480 15 fps a native reader cost
     15% of a core with them running and 5.8% without, RAVL2's own reading under 1%. RAVL2 logs this once at
     open. They are switched in Control Centre > Video Effects while the camera is in use, but for a
     command-line program the menu may show the terminal's settings rather than the program's (on 2026-12-12 it
     showed everything off while the program's setting stayed on; after opening it the models stopped anyway).
     An app bundle can default them off with `NSCameraReactionEffectGesturesEnabledDefault`.
   - MJPEG cameras read as RGB (or BGR, RGBA, BGRA) are decoded straight to RGB with libjpeg-turbo when RAVL2
     is built with libjpeg: about 2 ms a 1280x720 frame, against 5.4 ms for FFmpeg's decoder and the conversion
     from 4:2:2. Other readers get the decoded 4:2:2 as before.
   - Raw YUYV and UYVY cameras read as RGB (or BGR, RGBA, BGRA) are converted to RGB straight from the camera's
     buffer by `packed422ToRgb()`, in the camera's range and matrix (untagged, as V4L2 frames are: video range
     BT.601, UVC's default) with colour interpolated from where it is: about 1.4 ms a 1280x720 frame, against
     about 4.1 ms before. Other readers get `Array<PixelYUYV8, 2>`, expanded to full range, as before.
2. **OpenCV** (priority -1) is the fallback, for a bare index only (`camera://1`, no options), when FFmpeg can't
   open the device. It handles grey, BGR and BGRA frames.

Video files go through the same interface (`openInputStream<...>("clip.mp4")`). `latest` doesn't apply to
files.

### Device controls

On Linux, a camera's V4L2 controls (focus, exposure, gain, white balance, power line frequency, ...) are
attributes of the stream (see "Attributes" in `IO/ReadMe.md`). They are named as `v4l2-ctl --list-ctrls-menus`
names them, with the driver's ranges, steps, defaults and menus, so a setting is plainly what the hardware does.

Set them in the URL, before streaming starts:

    camera://serial=7FA2D1D5?size=1280x720&fps=30&format=mjpeg&focus_automatic_continuous=0&focus_absolute=38&auto_exposure=manual&exposure_time_absolute=300&gain=136&white_balance_automatic=0&white_balance_temperature=4800&exposure_dynamic_framerate=0

or on the open stream, at any time (controls belong to the device, so they can be changed while it streams):

```cpp
auto attrs = camera.attributes();
attrs->set("focus_absolute", 40);          // returns the value in effect, after the driver's rounding
attrs->apply(cameraJson["controls"]);      // several at once, json
sidecar["controls"] = attrs->values();     // what was in effect, with the camera's identity and mode
```

- **Order.** Absolute focus, exposure and white balance are *inactive* while their automatic mode is on, and the
  driver refuses them (`state(name)["active"]` says which). A URL or `apply()` sets automatic modes first, so
  `focus_absolute=38&focus_automatic_continuous=0` works in either order; a single `set()` of an inactive control
  throws, naming it.
- **Menus** are integers with labels; `auto_exposure` on a StreamCam has only `1` (Manual Mode) and `3`
  (Aperture Priority Mode). Text takes the value, the label, or the start of one: `auto_exposure=manual`.
- **Units** are the driver's: `exposure_time_absolute` is in 100 µs (300 = 30 ms), `white_balance_temperature`
  in kelvin; focus has no unit, and its scale differs by camera.
- **Persistence.** UVC cameras keep settings until they're unplugged or power-cycled, including after the stream
  closes. RAVL2 doesn't restore anything on close; store `values()` with each recording, and use `reset()` (or
  `cameraControls --reset`) to go back to the driver's defaults.
- **Live values.** Controls marked `x-volatile` (e.g. `gain` under auto exposure) change by themselves; read them.
  A StreamCam reports gain and white balance live while their auto modes run, but `focus_absolute` keeps its last
  manual value while autofocus runs, so the autofocus position can't be read back.
- **Identity and mode.** Read-only `device_path`, `driver`, `card`, `product`, `bus_info`, `serial`, `usb_id`,
  `usb_port`, and the opened `width`, `height`, `frame_rate` and `pixel_format`, come with the controls.

`examples/cameraControls` lists and sets them without streaming, like `v4l2-ctl`:

    cameraControls camera://serial=7FA2D1D5
    cameraControls camera://serial=7FA2D1D5 --set focus_automatic_continuous=0 --set focus_absolute=38
    cameraControls camera://serial=7FA2D1D5 --json
    cameraControls camera://serial=7FA2D1D5 --reset

Not yet: AVFoundation (macOS) and DirectShow (Windows) controls.

### RealSense options

The options of a RealSense's sensors, through librealsense, are attributes of the open `RealSense::Camera`
(`Ravl2/RealSense/SensorAttributes.hh`). Each sensor is a component: `depth` (the stereo module, which also takes
the infrared images), `color` and `motion`. Options have librealsense's names ("Enable Auto Exposure" is
`enable_auto_exposure`), ranges, defaults and labels.

```cpp
RealSense::Options options;
options.settings = {{"depth", {{"enable_auto_exposure", false}, {"exposure", 8500}, {"laser_power", 150}}}};
auto camera = RealSense::Camera::open(options);       // settings are made once streaming has started
auto attrs = camera.attributes();
attrs->set("color.enable_auto_white_balance", false); // at any time, from any thread
sidecar["camera"] = attrs->values();                  // with serials, firmware and temperatures
```

- **Automatic modes.** `exposure` and `gain` are inactive while `enable_auto_exposure` is on, and `white_balance`
  while `enable_auto_white_balance` is, as with V4L2. librealsense would turn the automatic mode off when they're set;
  here that has to be asked for, so restoring stored settings can't turn it off by accident.
- **Limits.** `depth.auto_exposure_limit` and `auto_gain_limit` are inactive while their `..._toggle` is off; turn it
  on to set one. (In librealsense, setting a limit turns its toggle on.)
- **Idle cameras are slow to set.** When it isn't streaming, a D455 is often busy for a second or two after a set.
  Reads are tried again until it answers, so `--set` and `--reset` can take a while. While streaming this doesn't happen.
- **While streaming** a few options can't be changed (`depth.auto_exposure_mode`). Options that already have the value
  asked for aren't sent, so `apply()` of stored settings works unless one of those has to change.
- **Threads.** Every handle to one camera in a process shares a lock. Another program changing options isn't kept out.
- **Temperatures** can be read only while the depth sensor streams; otherwise they are `null`.
- **Presets.** Setting `depth.visual_preset` changes other options too. `apply()` sets it first; read the others
  again afterwards, as `onChange()` reports only the preset. On D4xx cameras only presets 0 to 5 (Custom to Medium
  Density) can be set. **Don't set 6 or 7 through librealsense either:** a D455 (firmware 5.17.3.10) refused 6, and
  after 7 it stopped answering and its USB controller failed, which took every device on it down. 7 isn't proven to be
  the cause.
- **Going back from a preset.** A preset also changes depth parameters that aren't options (librealsense's "advanced
  mode"). They stay changed after the program ends, when `visual_preset` reads 0 (Custom) again, and **`reset()` doesn't
  undo them**. They are the attribute `advanced_mode`, a json object, so store `settings()` before setting a preset and
  `apply()` it afterwards. `values()` has them too, so a recording's sidecar says what they were. They're only there if
  the camera has advanced mode on (the D455 tried did); RAVL2 doesn't switch it.
- **Reset** leaves `thermal_compensation`, `error_polling_enabled` and `sequence_name` alone, as librealsense's
  defaults for them aren't how a D455 starts.
- **Units** are the device's: depth exposure is in µs, colour exposure in 100 µs.
- **Recordings** have the options that were recorded, read-only. `Options::settings` isn't applied to them.
- `openDeviceAttributes(serial)` gives the options without streaming, as does the example:

      cameraControls --realsense 224223133394
      cameraControls --realsense 224223133394 --set depth.enable_auto_exposure=off --set depth.exposure=8500

## What you get

**Frame types.** Any image type there's a conversion to. The device's frames are decoded (MJPEG) or converted
(YUYV, NV12, ...), so `Array<PixelRGB8, 2>` works whatever the camera's format. Planar YCbCr comes in the
device's own family (see "Colour" in `ReadMe.md`); packed YUYV/UYVY is RAVL2's full range BT.601, so
limited range frames are expanded on the way in.

**Timestamps.** Ask for `Video::TimedImage<ImageT>` instead of the bare image, and each element carries its
frame's time and id:

```cpp
auto camera = Ravl2::openInputStream<Ravl2::Video::TimedImage<Ravl2::Array<Ravl2::PixelRGB8, 2>>>(
    "camera:///dev/video8?size=1280x720&fps=30&format=mjpeg&latest=1");
auto frame = camera.get();
process(frame.image, frame.timestamp);   // microseconds
```

The clock depends on the source:
- **V4L2 cameras (Linux):** the kernel's capture timestamp on `CLOCK_MONOTONIC`, in microseconds, which FFmpeg
  passes through unconverted. It is the same clock as `std::chrono::steady_clock` on Linux, so
  `steady_clock::now().time_since_epoch()` minus the timestamp is the delay since capture. It records when the
  frame was captured, not when your code received it.
- **Files:** the frame's presentation time from the start of the stream.
- **Other platforms:** whatever FFmpeg's device input gives; not yet checked.
- **RealSense module:** the device's frame time, with its clock named in `FrameSet::timestampDomain`; each
  stream's own time in `colorTimestamp`, `depthTimestamp` and `infraredTimestamp`.

The common image types are registered for `TimedImage` (RGB, RGBA, BGR, grey, 16-bit grey, YUV 4:2:0); call
`Video::registerTimedImageType<ImageT>()` once for others. The Video API (`FfmpegMediaContainer`,
`StreamIterator`) gives the same times through `Frame::timestamp()`.

## Buffering

Capture devices are read with no read-ahead, so frames are delivered as soon as they are decoded. Opening, and each read, waits up to `timeout` seconds (default 5) for the device, then fails with an error
rather than stalling, for example when a camera starts sending corrupted buffers. Once a read has timed out,
later reads fail at once.

**Default.** Reads are in order and block until the next frame arrives. If you read more slowly than the camera
delivers, frames queue up. FFmpeg's V4L2 input asks the driver for up to 256 buffers, so latency can grow to
seconds before the driver starts dropping frames.

**`latest=1`.** A background thread reads continuously and keeps only the newest frame. Each `get()` waits for a
frame newer than the last one returned, and the frames in between are dropped. This is what a live recogniser
wants: low latency rather than every frame. The same behaviour is available through the Video API as
`Ravl2::Video::LatestFrameReader`, which also counts the frames it dropped.

For a camera whose frames decode on their own (MJPEG, raw YUYV, through FFmpeg), the background thread only reads:
it copies each frame's data and keeps the newest, and `get()` decodes the one it takes, on the caller's thread. A
camera at 30 fps read 4 times a second then costs 4 decodes (and conversions) a second, not 30. Other video
(H.264 cameras, network streams) is decoded as it arrives, as each frame depends on the ones before. The raw V4L2
formats and macOS capture copy each frame as it arrives (they have nothing to decode).

## Network streams

Live video over the network is read the same way: `rtsp://`, `rtsps://`, `srt://`, `udp://` and `rtp://`
(MPEG-TS), `rtmp://` and `rtmps://` URLs go to FFmpeg (`NetworkStream.hh`), with RAVL2's options after `#`. The
fragment isn't sent to the server, so the options can't clash with the protocol's own query options (SRT's and
UDP's `timeout`, say).

```cpp
// A GoPro pushing RTMP to MediaMTX on the LAN, re-served as RTSP:
auto camera = Ravl2::openInputStream<Ravl2::Video::TimedImage<Ravl2::Array<Ravl2::PixelRGB8, 2>>>(
    "rtsp://hub.local:8554/gopro#latest=1&reconnect=60");
auto frame = camera.get();
// frame.timestamp: the stream's own time; frame.arrival: when it arrived (system clock, microseconds since 1970)
```

| Option | Default | Meaning |
|---|---|---|
| `latest=0\|1` | 0 | Keep only the newest frame, as for cameras (see Buffering) |
| `timeout=S` | 5 | Seconds without a frame before the stream counts as dropped (0: wait forever) |
| `opentimeout=S` | 10 | Seconds to connect (or, listening, for a sender) and identify the stream (0: forever) |
| `reconnect=S` | 30 | After a drop, keep trying to reconnect this long (0: end the stream; -1: forever) |
| `transport=tcp\|udp` | tcp | RTSP only. TCP doesn't smear frames when WiFi loses packets |
| `listen=0\|1` | 0 | RTSP and RTMP: wait for a sender to connect rather than connect to a server. For SRT use its own `?mode=listener`; `udp://@:PORT` always listens |

They behave as a live source:
- **No file assumptions.** No seeking, no duration, no end: a stream that stops sending is a drop, not the end.
- **Reconnecting.** A drop (the connection closes, or `timeout` passes without a frame) is logged as a warning and
  the stream is reopened, once a second, until it comes back (logged) or `reconnect` seconds pass (an error;
  the stream then ends). Frame ids keep counting up, and times keep increasing: after a reconnection they continue
  from the last frame's by the time that passed, as the new connection's own times start afresh.
- **Times.** Each frame has the stream's own presentation time (`Frame::timestamp()`, `TimedImage::timestamp`,
  microseconds; for RTSP from the RTP timestamps) and its arrival time (`Frame::arrivalTime()`,
  `TimedImage::arrival`): the system clock when it was decoded, so with clocks in step (NTP) it can be compared
  with a sender's clock or another machine's. Camera frames have no arrival time.
- **Low delay.** Packets are delivered as they come (no read-ahead), and decoders output each frame as soon as
  they can. Opening takes about a second while FFmpeg identifies the stream (it needs a keyframe).
- **Stopping.** Destroying the stream, or `NetworkStreamReader::cancel()`, ends a waiting read at once.
- A reader wanting RGB gets it as for cameras (`preferRgb`): MJPEG decoded with libjpeg, others converted.

`NetworkStreamReader` gives the same without RavlIO, with `reconnections()`. `FfmpegMediaWriter` can send a stream
for testing (`format` option, e.g. `{"format": "mpegts", "codec": "mpeg2video"}` to `udp://127.0.0.1:5000`).
The tests (`test_network_stream.cc`) send over loopback: MPEG-TS over UDP, a drop and reconnection, cancelling,
and an RTSP sender pushing to a listening reader. Pulling from an RTSP server (MediaMTX) needs a server and isn't
tested here.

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
- **The interface.** RavlIO already reads audio from files as `AudioChunk<T>` (each chunk with its sample rate and
  start time), and every stream's frames as `std::shared_ptr<Frame>`; an `audio://` handler would plug into the
  same plans. Audio-visual capture with both streams together belongs to the Video API (`MediaContainer` and
  `StreamIterator`), which already supports several streams of different types.
