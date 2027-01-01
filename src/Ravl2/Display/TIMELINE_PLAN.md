# Timeline: one current time shared by the display's views

> **Status: phase 1 done (2026-12-27): `Timeline.hh`, `TimelineState.hh`, `Ui/Timeline.cc`. Phase 2's pose
> tracks and points with times done (2026-12-27): `Timed3D.hh`. Image sequences and numbered files done
> (2026-12-28): `ImageSequence.hh`, `IO/NumberedFiles.hh`. Phase 3's saying what isn't shown, and meshes (textured too) with times, done (2026-12-28);
> picking next.** Replaces phase 7f of `PHASE7_TIMESERIES_PLAN.md`. Asked for by EnkiVision, from a
> throwaway web page for a 143 s walk (713 pictures, ~100,000 points, a camera path, signals per picture), where
> linking a 3D map, the picture, a timeline and a few lines of text to one moment showed map faults in minutes.

## Using it

Three ideas: **one current time**, **timeline rows** (signals against time), and **things that follow the
time** (a picture, a camera). Each is one call, in `Timeline.hh`, `ImageSequence.hh` and `Timed3D.hh`:

```cpp
namespace dd = Ravl2::DebugDisplay;
dd::initDisplay();

// Timeline rows: a value at each time, named spans, single moments.
dd::timelineValues("speed m/s", times, speed, {.max = 1.5f});   // values above 1.5 drawn orange
dd::timelineValues("matches", times, links, {.min = 20.0f});    // below 20 drawn orange
dd::timelineSpans("piece", starts, ends, names);
dd::timelineEvents("loop closed", loopTimes);

// Things that follow the time.
auto video = openInputStream<Array<PixelRGB8, 2>>("walk.mp4");  // any RavlIO image stream: video, numbered files...
dd::imageSequence("picture", times, video);              // shows the frame at the time
dd::imageSequence("picture", openInputStream<Array<PixelRGB8, 2>>("pic/{}.jpg"));  // numbered files, frame n at n
dd::poseTrack("map", "camera", times, cameraToWorld);   // the path, and the camera's outline at the time
dd::timedPoints("map", "seen", points, pointTimes, {.window = 3.0});  // points seen near the time
dd::timedMesh("map", "room", texturedMesh, faceTimes, {.window = 3.0}); // faces seen near the time
dd::cameraView("seen", "map", "camera", {.fx = 1400, .fy = 1400, .cx = 959.5, .cy = 539.5, .width = 1920, .height = 1080});
ioSave("display://map:Name=points:PointSize=2", points); // anything else, as before

// The time: set it, read it, or be told when the user moves it.
dd::setTime(12.5);
double now = dd::currentTime();
dd::onTimeChanged([](double t) { SPDLOG_INFO("at {:.2f} s", t); });
```

The window then has a timeline panel with a cursor: dragging it, the arrow keys (one picture a press) or play
move the time, and the picture, the camera and a readout of each row's value follow. Every call is
thread-safe and returns at once; times are seconds (or frame numbers: 0, 1, 2...).

## What it is for

Stepping through a recording and seeing everything at one moment: the picture, where the camera was, the
signals around it, and which values are doubtful. Moving any of them moves the others: drag the timeline and
the picture and camera follow; click the path and the timeline jumps there.

## Phase 1: the time and the timeline panel (about 2 days)

**The current time.** One per display, in seconds (a frame index is a time too: 0, 1, 2...).
- `setTime(t)`, `currentTime()` and `onTimeChanged(callback)`, as in the example. Callbacks run on the GUI
  thread, so they must be quick (post to the program's own queue).
- The range is that of everything given a time, unless set (`setTimeRange()`).
- Stepping (arrow keys) goes to the next or previous time anything has (a picture, a pose, a row's sample),
  so one key press is one picture.
- Play and pause, at a chosen speed; playing stops at the end.

**The timeline panel** (`Ui/Timeline.cc`, ImPlot, one shared time axis):
- A cursor to drag; zoom and pan with the mouse; a button to fit all.
- Rows, named, drawn in the order given (`timelineValues`, `timelineSpans`, `timelineEvents`; sending a row
  again under its name replaces it):
  - *values*: a line or bars, with optional limits; samples outside them are drawn in the warning colour
    (orange), so bad stretches stand out;
  - *intervals*: coloured spans with names (pieces of a walk, gaps, floors);
  - *events*: single moments with names.
- A readout under it: each row's value or interval at the cursor, out-of-limit values in orange. This is the
  page's "few lines of text for that moment".

**Tests**: the time, ranges, stepping and rows headless; dragging the cursor and the arrow keys under ImGui with
bgfx's Noop renderer, as `test/Display_Input3D_tests.cc` drives the 3D view.

The display's windows are tiled into one layout (`Ui/Dockspace.hh`), so the picture, the map and the Timeline
no longer cover each other. Pictures and camera views are stacked in a column by their shape, pictures first and
the same width, so a photo sits above the view from its camera; the rest go beside them, and the Timeline takes
only the height its rows need.

Features over the pictures (`Overlays.hh`, done 2026-12-30): named layers of points and segments over a picture
or camera view, fixed or a set a frame read on demand as the time moves; 3D segments with times (`timedLines()`),
also seen through the camera.

Lists of things to look at (`timelineChecks()`, done 2026-12-30): items with a title, a note and times or spans to
compare, in a Checks window below the Controls; a click goes to an item's time (again, its next), Previous and
Next go through them, and the item picked is marked on the timeline. Not yet: a verdict and a note typed against
each, handed back to the program; a 3D place or view to go to with the time.

## Phase 2: things that follow the time (about 2 days)

- **Image sequences** (`imageSequence`, done; times from `TimedImage` streams and live streams not yet): a channel given times and a RavlIO input stream
  (`openInputStream<ImageT>(url)`), so anything Ravl2 reads in sequence works: video files, numbered image
  files, and the formats added later. Frame *n* is read at stream position *n* (video seeks with
  `seekToIndex()`). Times can be left out for a `TimedImage` stream (each frame's own time) or a plain index.
  Streams that can't seek (live cameras) show the latest frame instead of following the cursor.
- **Numbered image files as a stream** (done; an IO format, useful beyond the display): `pic/{}.jpg` read as a
  sequence, frame *n* from file *n*, so a folder of pictures plays like a video. It shows the picture nearest the cursor.
  Pictures are read on a worker thread, with a small cache and the next few read ahead, so a long recording isn't
  held in memory and dragging doesn't stall the window.
- **Pose tracks in 3D** (`poseTrack`, done): a camera pose per time (camera to world) drawn as one camera outline at
  the cursor, with the path itself as lines.
- **Points with times** (`timedPoints`, done): a point cloud given a time per point can show only those within a window around the
  cursor (a slider). The points are sorted by time when sent, so those shown are one run of the buffer.
- **Meshes with times** (`timedMesh`, done 2026-12-28; asked for by EnkiVision Mac): a mesh, textured or not, with a
  time per face shows only the faces near the cursor. Faces are sorted by time (a textured mesh's within each
  texture's), so those shown are one run of the buffer per texture.
- **Camera views** (`cameraView`, done 2026-12-28; asked for by EnkiVision Mac): another channel's 3D view seen by
  a pose track's camera at the time, with its intrinsics, beside the picture taken there. The scene's GPU items
  are shared, not copied (a 290 MB texture stays one).

## Phase 3: picking and notes (about 1 day)

- **Clicking in 3D** (paths done 2026-12-28): a click within 8 pixels of a pose track's path sets the time there
  (in proportion between poses, in 3D); hovering rings the place and says the time. Where the path passes more
  than once, the pass nearest the current time is picked. Timed points and faces not yet.
- **Hidden data said on screen** (done): missing values and gaps between spans drawn and read as such; the 3D
  view says what's hidden ("2 items hidden", points outside a time
  window), so a hidden ceiling doesn't look like missing points.

## Later, separately

- E: points coloured by a named value through a colour map, with a range and a key.
- F: a view from straight above without perspective, a scale bar, and a height band.
- G: two results compared, side by side or swapped with a key (named items and show/hide cover part of it).
- Saving the whole view to a file that opens later without the program.

## Testing on real data

EnkiVision's walk view (713 pictures, ~99,000 points with a time and three values each, the camera poses, and an
earlier map to compare) is on dragon, and stays there: Charles's office footage, not for the repository. A
program in scratch reads it there. The repository gets a synthetic example (`examples/exTimeline.cc`).
