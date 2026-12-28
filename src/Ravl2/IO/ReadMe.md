# RavlIO overview

RavlIO maps URLs and C++ types to registered format handlers. Loading and saving
use parallel APIs: `openInput()` / `openOutput()` select a plan, while
`openInputStream<T>()` / `openOutputStream<T>()` expose typed stream proxies.
The input and output registries use the same URL normalization, protocol
filtering, priority order, and default-handler fallback.

## URL parsing and handler selection

`parseUrl()` splits a URL into its protocol, filename, and extension. A URL
without `://` uses protocol `file`; for example, `image.PNG` becomes protocol
`file`, filename `image.PNG`, extension `png`. The extension is taken from the
filename path, lowercased, and stored without its leading dot. A URL such as
`camera://0` has protocol `camera` and no extension.

When opening a URL, RavlIO:

1. Looks up handlers registered for the normalized extension.
2. Tries matching protocol handlers in descending priority order; equal
   priorities retain registration order.
3. If no extension-specific handler returns a plan, tries handlers registered
   in the catch-all `""` extension bucket, still filtering by protocol.

`InputFormat` and `OutputFormat` registrations provide a comma-separated
extension list, a protocol, and a priority. `supportsExtension()` compares a
single extension case-insensitively against that list. Higher priority values
are tried first. Use a high-priority native handler to precede a generic
fallback handler.

## Plans and type conversion

A handler's `probe()` returns `std::nullopt` when it cannot handle the request,
or a plan describing its native stream and any conversion required by the
caller. `StreamInputPlan` contains a `StreamInputBase`, an optional conversion
from the handler's native type to the requested type, and an input score.
`StreamOutputPlan` contains a `StreamOutputBase`, an optional conversion from
the caller's type to the handler's native type, and `mCost`.

`typeConverterMap().find(to, from)` searches for a conversion chain from the
second argument to the first. For a reader, the common call is
`find(requestedType, nativeType)`; for a writer it is
`find(nativeType, sourceType)`. `ConversionChain::conversionLoss()` is a
preservation score in `[0, 1]`, with higher values indicating less information
loss. A plan's score is handler-provided; registries currently select handlers
by extension, protocol, and priority, not by comparing plan scores.

## Stream lifecycle

The typed input path is:

```cpp
auto input = Ravl2::openInputStream<MyImage>("input.png");
for(const auto &image : input) {
  // Process each image.
}
```

`read(pos)` reads the object at a stream position and moves `pos` on: a frame number for video and numbered
files, so they can be read from any frame (live streams give their next object). `size()` is the number of
objects where the stream knows it (numbered files; not video).

### Numbered files

A file name with one `{}` field that no file has, such as `pic/{}.jpg` or `img_{:05}.png`, reads the numbered
files as one stream (`NumberedFiles.hh`), so a folder of pictures reads like a video. The number is written as fmt
writes an integer. The files run from the first that's there of 0 to 9 to the last before a gap; position *n* is
the *n*-th. Each is read with `ioLoad()`, so any type and format that loads can be read this way.

The output path writes successive objects and can explicitly finalize the
stream:

```cpp
auto output = Ravl2::openOutputStream<MyImage>("output.example");
output.put(image);
if(!output.close()) {
  // The format failed to finalize its output.
}
```

`close()` forwards through wrappers and reports whether finalization succeeded.
The `StreamOutputCall` destructor calls it as a fallback; explicit close is
preferred when the caller needs to observe errors. Ordinary streams may leave
the default close implementation in place. `put()` writes at the stream's
`endOffset()`; sequential encoders should not interpret that position as a
frame number.

## Registering an output format

The output format's probe selects a native type and returns a stream plus an
optional source-to-native conversion. The following illustrates the shape of a
handler; `writeValue()` and `closeWriter()` represent format-specific state and
operations:

```cpp
auto format = std::make_shared<Ravl2::OutputFormatCall>(
  "Example", "example", "file", 0,
  [](const Ravl2::ProbeOutputContext &ctx)
      -> std::optional<Ravl2::StreamOutputPlan> {
    std::function<std::any(std::any)> convert;
    float score = 1.0f;
    if(ctx.mSourceType != typeid(ExampleNative)) {
      auto conversion = Ravl2::typeConverterMap().find(
        typeid(ExampleNative), ctx.mSourceType);
      if(!conversion)
        return std::nullopt;
      const auto chain = *conversion;
      convert = [chain](std::any value) { return chain(value); };
      score = conversion->conversionLoss();
    }

    auto writer = makeWriter(ctx.mFilename);
    auto stream = std::make_shared<Ravl2::StreamOutputCall<ExampleNative>>(
      [writer](const ExampleNative &value, std::streampos pos) {
        writeValue(*writer, value);
        return pos;
      }, 0, std::numeric_limits<std::streampos>::max(),
      [writer] { return closeWriter(*writer); });
    return Ravl2::StreamOutputPlan {stream, std::move(convert), score};
  });
Ravl2::outputFormatMap().add(format);
```

For input formats, implement `InputFormat::probe()` similarly and return a
`StreamInputPlan`. Its stream callback takes `std::streampos&` and returns
`std::optional<T>`; return `std::nullopt` at end of input. Keep probing cheap,
and capture state needed during reading or writing in the returned stream.

## Attributes

`Attributes.hh` is how a stream, device or component offers named settings
and metadata at run time: a camera's focus and exposure, a file's title and
frame rate, an encoder's options, an algorithm's live parameters. It is the
Ravl2 counterpart of RAVL's `AttributeCtrlC`. V4L2 cameras have them now (see
"Implementations" below for what's done and what's planned).

```cpp
auto camera = Ravl2::openInputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>(
  "camera://serial=7FA2D1D5?size=1280x720&focus_automatic_continuous=0&focus_absolute=38");
auto attrs = camera.attributes();
attrs->set("exposure_time_absolute", 300);       // returns the value in effect
nlohmann::json record = attrs->values();          // everything, for a sidecar
nlohmann::json repeat = attrs->settings();        // what apply() can set again
fmt::print("{}", Ravl2::describeAttributes(*attrs));
```

### Shape

- **A handle, not a base class.** Whatever has attributes returns a
  `std::shared_ptr<Attributes>` from an `attributes()` method, or null if it
  has none: `StreamInputBase`, `StreamOutputBase` and the
  `StreamInputProxy` / `StreamOutputProxy` a caller holds, and
  `RealSense::Camera`; planned for `MediaContainer`. A format gives its stream attributes
  with `setAttributes()`.
- **json values, JSON Schema descriptions.** Values are `nlohmann::json`;
  `schema()` (and `schemaOf(name)`) describes every attribute with a JSON
  Schema fragment (type, range, enum or labelled `oneOf`, default,
  `readOnly`) plus four RAVL2 keywords: `x-unit`, `x-step` (counted from the
  minimum, as V4L2 does; values between steps are rounded, not refused),
  `x-order` (the order `apply()` sets things in, so an auto mode is turned off
  before the value it was overriding is set) and `x-volatile` (changes by
  itself, e.g. gain under auto gain). `values()` records everything;
  `settings()` is the writable, active part, which `apply()` restores.
  `reset()` returns to the defaults, values before the modes that override
  them.
- **Components** are dotted names, "color.exposure", appearing as nested
  objects in the schema and values; RAVL's `GetComponent()`.
- **Live.** `get()`/`set()` are thread-safe and may be used while the stream
  is being read. `set()` returns the value in effect after the driver adjusted
  it. `state()` reports dynamic conditions ("active": false while an auto mode
  overrides a value). `onChange()` registers a callback (RAVL's
  `RegisterChangedSignal`).
- **Loud failures.** An unknown name, a read-only attribute, a value outside
  the schema, an inactive control or a device refusal throws `AttributeError`
  naming the attribute and what would be accepted. Rounding to a step isn't an
  error; it shows in the returned value.

### Forwarding through wrappers

A conversion plan, `LatestFrameReader` or proxy wraps the stream the format
returned. Its `attributes()` is `chainAttributes(own, parent)`: its own (often
none) first, then the wrapped stream's, so asking the stream you opened
reaches the camera or file underneath, as RAVL's `ParentCtrl` did.

### URLs

A URL query key that the format doesn't consume itself is set as an attribute
before streaming starts, converted by `parseAttributeValue()` from the
attribute's schema (booleans as 0/1/on/off, menus by value, label or the
unique start of a label, so `auto_exposure=manual`). `camera://` does this
now; other formats will as they gain attributes:

    camera://serial=7FA2D1D5?size=1280x720&fps=30&focus_automatic_continuous=0&focus_absolute=38

An unknown key is still an error, now listing the attributes available.

### Implementations

Done:

1. Core: `AttributeSet` (also a standalone set of settings), `chainAttributes`,
   validation, text parsing, `describeAttributes`; the `attributes()` hooks
   on streams and proxies. Tests: `test/test_attributes.cc`.
2. V4L2 capture (`Video/V4L2Controls.hh`): every driver control under its
   v4l2-ctl name, plus read-only identity (`driver`, `card`, `serial`,
   `usb_id`, `usb_port`, ...) and the capture mode (`width`, `height`,
   `frame_rate`, `pixel_format`). See "Device controls" in
   `Video/CaptureDevices.md`, and the `cameraControls` example.
3. RealSense (`RealSense/SensorAttributes.hh`): sensor options as components
   ("color.", "depth.", "motion.") and the device's identity. See "RealSense
   options" in `Video/CaptureDevices.md`.

Planned, in order:

4. FFmpeg input: container and stream metadata, frame rate, duration, all
   read-only. `MediaContainer::metadata()` stays as a shortcut.
5. FFmpeg output: metadata and codec options, settable before the first
   frame.
6. Display: a panel that builds controls from any `schema()`.
7. Later: helpers such as locking a camera's exposure and white balance after
   its auto modes settle, and a focus sweep scored by image sharpness (a
   StreamCam doesn't report its focus position while autofocus runs).

### Attributes and Configuration

They overlap (named, described, constrained values stored as json, and
`Configuration` already has update callbacks for live changes) but stay
separate mechanisms:

- `Configuration` is defined by the code reading it: an object declares what
  it needs at construction, the json supplies it, and the factory builds
  objects from `_type`.
- Attributes are discovered from what was opened: their set and ranges come
  from the device or file, they change by themselves, and some are read-only
  measurements.

What they share is the description: JSON Schema. Planned:
`Configuration` producing the JSON Schema of what an object reads (to check
config files, document parameters, and drive tools), and an adapter presenting
a `Configuration` subtree's update callbacks as `Attributes`, so the same
Display panel or external integration edits live algorithm parameters and
camera controls alike.

## Thread safety and hints

The global input and output registries protect their maps while adding and
probing handlers. This does not make format handlers, returned streams, or
stream proxies thread-safe; treat each stream as single-threaded unless its
format explicitly documents otherwise. `ProbeInputContext` and
`ProbeOutputContext` are read-only during probing. `openInput()` and
`openOutput()` populate their `mVerbose` convenience fields from the JSON
`verbose` hint. Other `formatHint` keys are format-specific and should be
documented by their handler.

See `InputFormat.hh`, `OutputFormat.hh`, and `ImageIO/ImageIO_Overview.md` for
the format-specific probing and conversion details.
