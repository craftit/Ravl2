# Video Interface Specification for Non-Linear Markup Tool

## Core Concepts

1. **File Container**: Abstracts the source of video data (file, memory, network)
2. **Stream Iterator**: Provides access to individual streams within a container
3. **Seek Operations**: Random access to time points in streams
4. **Thread Safety**: Support for concurrent access patterns

## Key Components

### MediaContainer

- Represents a video file/source containing multiple streams
- Maintains metadata about all streams (codec, resolution, duration)
- Container metadata queries are thread-safe (shared_mutex protected)
- Supports both file-based (FfmpegMediaContainer) and in-memory (MemoryMediaContainer) sources
- Delegates actual decoding to FFmpeg or other backends

### StreamIterator

- Provides sequential access to frames/chunks in presentation timestamp order
- Maintains position within the stream(s)
- Can iterate over a single stream or multiple streams simultaneously (FfmpegMultiStreamIterator delivers frames from all selected streams in temporal order)
- Each iterator maintains its own packet queue and frame state

## Important Design Considerations

1. **Separation of Concerns**:
    - Container handles resource management
    - Iterators handle navigation

2. **Thread Safety Model**:
    - Container metadata queries (stream count, properties, duration) are thread-safe
    - Each iterator maintains its own packet queue and frame state
    - **FfmpegMediaContainer limitation**: Iterators share the underlying FFmpeg format context and codec contexts with the container. Multiple iterators on the same FfmpegMediaContainer must NOT be used concurrently from different threads. For parallel processing, open a separate FfmpegMediaContainer per thread
    - MemoryMediaContainer iterators are independent and safe for concurrent use

3. **Memory Management**:
    - Clear ownership model for decoded frames
    - Support for frame reference counting
    - Optional frame caching for frequent access patterns

4. **Error Handling**:
    - Robust error reporting
    - Recovery mechanisms for corrupted streams
    - Graceful degradation when frames are missing

5. **Performance Optimizations**:
    - Frames of several streams merged in time order by a priority queue, which reads ahead (decoded, not yet
      converted) but delivers a frame as soon as every other stream has reached its time; video is converted when
      a frame becomes current
    - Files decode with FFmpeg's threads, one per core (`FileOptions::decodeThreads`, load hint `"decodeThreads"`)
    - H.264 and HEVC files decode on an NVIDIA GPU (NVDEC) when one is free (`FileOptions::hardwareDecode`, load
      hint `"hwDecode"`). If the hardware decoder fails part way through (the GPU busy or lost), the stream goes on
      with the software decoder: the file is decoded again from the keyframe before the failure, and frames
      already delivered are not delivered again, so none is lost or repeated. (`simulateDecoderFailure()` tests it.)
      A file that can't seek (raw H.264, for one) goes on from the next keyframe instead, losing the frames
      between; frames without timestamps after the gap keep their own times (from their packets' durations).
    - Seeks by time go through the demuxer's own index, decoding forward from the keyframe before the target
      (further back in open-GOP video, where frames shown before a keyframe are stored after it)
    - Decoding ahead on a background thread: `ReadAheadIterator` (`ReadAheadIterator.hh`, RavlIO load hint
      `"readAhead": n`) wraps any iterator and reads up to n frames ahead, decoded and converted, while the caller
      works on the last one. On 4K HEVC with 15 ms of work a frame: 20.9 -> 15.2 ms a frame, `next()` 5.9 ->
      0.2 ms. Seeks and `previous()` go through it (dropping what was read ahead). Not used by default: it costs
      a thread and the frames' memory, and stepping back and forth is better done on the iterator itself.
    - `previous()` decodes forward from the keyframe before the current frame and keeps the frames it passes
      (`FileOptions::stepBackFrames`, 32 by default; load hint `"stepBackFrames"`), so the steps back after it
      take a kept frame: on a 4K HEVC clip with a keyframe every 30 frames, 5 ms a step instead of about 260, and
      0.4 s to step into the previous GOP instead of 1.9. The kept frames are dropped by a seek; stepping forward
      from them with `next()` keeps them, so stepping back and forth is cheap. Each costs a decoded frame's memory
      (4K 4:2:0 8-bit: about 12 MB; frames stepped forward over are kept converted).
    - Zero-copy video frame delivery using shared_ptr aliasing to FFmpeg frame buffers
    - Audio frames are copied out of FFmpeg buffers (allowing immediate buffer reuse)
    - Each frame has a unique identifier (integer) for persistent referencing within a stream
      - Used for storing annotations in other parts of the software

6. **Synchronization**:
    - Mechanisms to align frames from different streams
    - Handling of variable frame rates across streams
    - Compensation for clock drift between streams
    - Support for variable frame rate streams

7. **Metadata Handling**:
    - Extraction and storage of file level metadata (e.g., EXIF, XMP)
    - Support for metadata streams associated with the video.
    - Efficient querying of metadata across streams

8. **Use Ravl2 containers for data presented for processing**:
    - Use Ravl2 data containers for frames and audio chunks
    - Ensure compatibility with existing Ravl2 processing pipelines
    - Leverage Ravl2's memory management and threading capabilities
    - Use a wrapped class for images containing the identifier, timestamp, and image/audio/meta data
    - Data should be presented in a decoded state for processing
    - See Ravl2/Pixel/.. for pixel types. Use Array<*Pixel,2> for images
    - For audio, use Array<float> or Array<short> depending on the source format. For multiple channels, use Array<float,2>
    - Follow Ravl2 code style and idioms
    - For time use std::chrono classes when dealing with time-based operations where sensible. Ideally keep the concepts of a time and a duration separate.

9. **Prototyping this interface**:
    - Unit tests and example code will be placed in the 'tests' subdirectory
    - Provide an 'in-memory' implementation for testing and use cases where memory is not an issue
    - Use FFmpeg for file-based implementations
    - The first stage is to prototype the interface and get feedback

## Reading through RavlIO

- Images: `openInputStream<Array<PixelRGB8, 2>>("clip.mp4")` (or any image type there's a conversion to).
- With timestamps: `openInputStream<Video::TimedImage<ImageT>>(...)`.
- Audio: `openInputStream<Video::AudioChunk<float>>("clip.mp4")` reads the first audio stream (also `int16_t`,
  `int32_t`, `uint8_t`, `double`); each chunk has its `sampleRate()` and `startTime()`.
- Everything: `openInputStream<std::shared_ptr<Video::Frame>>(...)` gives every video and audio stream's frames in
  time order, each in its decoded type.
- Stream positions are frame (or chunk) indices: a stream can be read again from `begin()`, and a position seeks.
  Live devices ignore positions. Going to a position estimates the frame's time from the average frame rate, which
  is exact only for constant-rate video without gaps; the load hint `"frameIndex": true` (`FileOptions::frameIndex`)
  indexes every frame's time as the file opens, so a position is exactly that frame. The index is built in the
  background by reading the file once without decoding (a 455 MB 4K clip: 0.1 s from the page cache; from disk, as
  long as reading it), and the first seek waits for it.

## Colour

RAVL2's YUV types (`PixelYUV8`, `YUV420Image<C>`, ...) are full range BT.601 YCbCr, as JPEG uses. Video is
usually limited range (16-235), and HD video uses the BT.709 matrix, so each combination has its own type
(`YCbCrFamily`: `BT601`, `BT709`, `BT601Limited`, `BT709Limited`; `YCbCr420Image<C, family>`,
`PixelYCbCr<C, family>`), and the type says how to convert to RGB.

- Video frames come in the file's own family, as decoded, with no colour pass: most HD is
  `YCbCr420Image<uint8_t, YCbCrFamily::BT709Limited>`. Untagged video is taken as BT.709 from 720 lines up and
  BT.601 below; matrices without a family (BT.2020, ...) come as RGB.
- Asking RavlIO for `Array<PixelRGB8, 2>` has FFmpeg convert to RGB directly, in the file's matrix.
- Asking for another family (e.g. `YUV420Image<uint8_t>`) converts plane by plane (`convertYCbCrFamily`): a
  range change is a multiply-add per sample, a matrix change a little more.
- The writer writes frames in the output's matrix and range without a colour pass (see `colourMatrix` below).
- Subsampled chroma is taken as video puts it for the limited range families (in line with the left pixel of each
  pair, `chromaCositedLeft()`), and as JPEG does for the full range ones (centred). RAVL2's conversions resample
  between the two and interpolate to RGB.
- The reader reads where a file's chroma is (the frame's or stream's `chroma_location`; untagged, its range's
  convention). Samples tagged somewhere else (centred limited range video, as MPEG-1 and some cameras write; 4K
  HEVC's top-left) are interpolated to where the delivered family has them (`moveChromaSamples()`), and RGB is
  converted from where they are (swscale otherwise takes them as centred).
- The writer converts 4:2:0 output itself, RGB included, to the output's family with its positions (limited: left;
  `yuvj420p`: centred), and tags the stream with them. An image starting on an odd row or column is moved to the
  frame's (0, 0) first, its chroma interpolated onto the frame's grid (`moveOrigin()`).

## Writing compressed media

When FFmpeg support is enabled, RavlIO can write video files through
`openOutputStream<T>()`. The default video encoder is H.264 (preferring
`libx264`), with CRF 23 and a medium preset; MPEG-4 is used when H.264 is not
available or the selected container defaults to another codec. The first
image determines the output dimensions. Supported direct inputs are
`Array<PixelRGB8, 2>`, `Array<PixelBGR8, 2>`, `YCbCr420Image<uint8_t, family>` (including
`YUV420Image<uint8_t>`), and grey `Array<uint16_t, 2>` / `Array<uint8_t, 2>` through `FfmpegMediaWriter`; other
image types are accepted when the type-conversion registry can convert them to
RGB8.

```cpp
auto output = Ravl2::openOutputStream<Ravl2::Array<Ravl2::PixelRGB8, 2>>(
  "output.mp4", {{"fps", 30}, {"crf", 23}, {"preset", "medium"}});
output.put(image);
if(!output.close()) {
  // The encoder or container could not be finalized.
}
```

Timestamped video and audio can be written as `std::shared_ptr<Frame>` objects.
Use `FrameData<ImageT>` with `StreamType::Video` for video, and
`FrameData<AudioChunk<float>>` or `FrameData<AudioChunk<int16_t>>` with
`StreamType::Audio` for audio. Audio arrays are organized as samples by
channels. The first timestamp encountered establishes a shared media time
origin; video and audio timestamps are preserved relative to it, unless the
`timeOrigin` option (microseconds, in the timestamps' clock) sets the origin:
files written with the same `timeOrigin` (e.g. colour and depth from one camera)
read back with matching timestamps. Plain image streams use the configured fixed
frame rate. Matroska (.mkv) stores times in milliseconds; .mp4 and .nut keep
finer times.

### Metadata and attachments

A recording can describe itself, so it says what it is without its sidecar:
- `metadata`: tags for the file, as an object of strings (other values are stored as JSON text), e.g.
  `{"creation_time": "2026-12-01T10:00:00Z", "title": "clip-0001", "camera_serial": "7FA2D1D5"}`.
- `videoMetadata`, `audioMetadata`: tags for the video or audio stream, e.g. `{"title": "depth",
  "depth_scale_m": 0.001}`. Matroska keeps any stream tag; MP4 keeps few.
- `attachments` (Matroska only): files stored in the container, e.g.
  `[{"name": "sidecar.json", "mimeType": "application/json", "data": "<the JSON>"}]`.
- `muxerOptions`: options for FFmpeg's muxer (`avformat_write_header`), e.g. `{"movflags": "+faststart"}`.
- `encoderOptions`: options for FFmpeg's video encoder (`avcodec_open2`), e.g. `{"bf": 3, "x264-params":
  "open-gop=1"}`; one the encoder doesn't have is warned about.
- `format`: the container, as an FFmpeg muxer name (e.g. `mpegts`, `rtsp`, `flv`), for writing to a network URL
  (`udp://`, `rtsp://`, `srt://`, `rtmp://`); otherwise it's chosen from the file's extension.

MP4 stores tags other than the standard ones (title, comment, creation_time, ...) only with
`movflags=use_metadata_tags`, which the writer adds whenever tags are given; a tag of a few kB (a whole sidecar)
is fine. In Matroska, put a sidecar in as an attachment.

Reading back: `FfmpegMediaContainer::metadata(key)` gives a file tag, and `metadata("stream_<n>_<tag>")` a stream
tag; keys are matched ignoring case, as Matroska stores tag names in upper case. `attachments()` gives the
attached files. `ffprobe -show_entries format_tags:stream_tags` shows the tags too.

### Depth and other grey video

`writeVideo(Array<uint16_t, 2>)` (e.g. depth in mm) and `writeVideo(Array<uint8_t, 2>)` (e.g. IR) write
losslessly: unless `codec` or `pixelFormat` are given, with FFV1 (version 3, with slice CRCs) as `gray16le` /
`gray`. FFV1 needs a container that takes it: .mkv, .nut or .avi, not .mp4. A 16-bit image the chosen codec
can't store exactly is refused. Read back, 16-bit grey video arrives as `Array<uint16_t, 2>` with every value
(including 0) as written, and 8-bit grey as `Array<PixelI8, 2>` (or ask for `Array<uint8_t, 2>`):

```cpp
auto depth = Video::FfmpegMediaWriter::open("depth.mkv", {{"timeOrigin", firstCaptureTime.count()}}).value();
depth->writeVideo(depthImage, captureTime);
...
for(const auto &frame : openInputStream<Video::TimedImage<Array<uint16_t, 2>>>("depth.mkv"))
  use(frame.image, frame.timestamp);// timestamp: captureTime - firstCaptureTime
```

The writer has one video stream: colour and depth go in separate files with the same `timeOrigin`.

The JSON format hint accepts `fps`, `codec`, `crf`, `bitrate`, `preset`, `gop`,
`pixelFormat`, `timeOrigin`, `metadata`, `videoMetadata`, `audioMetadata`, `attachments`, `muxerOptions`, `encoderOptions`,
`colourMatrix` (`"bt601"` or `"bt709"`: the YCbCr matrix written; by default the
matrix of the first frame if it's a YCbCr image, else BT.601), and `hwAccel` (`"none"` by default, or `"auto"` to try FFmpeg's
VideoToolbox, NVENC, QSV, or AMF encoders before falling back to software). Set
`audio` to `true` or to an object containing `codec`, `sampleRate`, `channels`,
and `bitrate` to declare an audio stream. AAC is the default audio codec. Audio
is resampled from each chunk's `sampleRate()` to the output rate, which is
`sampleRate` if given, else the first chunk's rate. A writer that declared audio
but got none writes the file without an audio stream.
Calling `close()` flushes delayed packets and writes the container trailer;
destruction also closes the stream as a fallback.



---

This design allows for efficient non-linear access to video streams while supporting concurrent processing tasks like thumbnail generation, annotation, and playback.