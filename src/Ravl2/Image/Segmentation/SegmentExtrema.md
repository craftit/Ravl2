# SegmentExtrema: state of the work (2026-12-05)

Status notes for the MSER / extremal-region extractors, so the optimisation work can be picked up again later.
Open items are tracked as IMP-13, IMP-14 and IMP-15 in `ReviewFindings.md`; this file summarises where things stand.

## Classes

| Class | Files | What it is |
|---|---|---|
| `SegmentExtremaCore` | `SegmentExtrema.hh/.cc` | Non-template shared state: parameters, region records (`ExtremaRegion`, hot `RegionCounts`), per-level area/perimeter histograms and their pool, `thresholds()` (margin search), border rejection, contour tracer and mask output. |
| `SegmentExtremaBase` / `SegmentExtrema<PixelT>` | `SegmentExtrema.hh/.cc` | Matas-style pass: counting sort by level, then union-find over a padded 32-bit label image. **Fastest; the default choice.** Supports `IndexRangeSet` ROIs. |
| `SegmentExtremaLinear<PixelT>` | `SegmentExtremaLinear.hh/.cc` | Nistér–Stewénius flood with a component stack (no sort, no union-find). `uint8_t`/`uint16_t` only, no ROI. Results close to, not identical with, the Matas class (about 1.6% more thresholds; merge ties and flat-minimum seeds differ). |
| `SegmentExtremaER<PixelT>` | `SegmentExtremaER.hh/.cc` | Experimental. Matas pass instantiated with `ExtremaEulerStats`, which adds per-level Euler number (holes = 1 − E). Can filter MSER thresholds (`setLevelFilter`) or replace the margin search (`setRegionSelector`, stock `selectStableLevels`). With MSER selection its output is identical to `SegmentExtrema`. |

All three share the same IO: `apply(img)` → `std::vector<Boundary>`, `apply(img, callback)`, `applyMask(img)`.
The client code that uses them is outside this repository; matching IO is sufficient for switching.

## Pipeline (Matas class)

1. **Sort** (`sortPixels`): counting sort of 32-bit pixel offsets by level, reverse scan order within a level;
   clears labels; collects image-edge pixels separately (no per-pixel edge tests).
2. **Regions** (`GenerateRegions`): adds pixels level by level; `connectedLabels`/`findLabel` (path compression,
   no write when unchanged), `addRegion`/`addPixel`/`mergeRegions` (larger `mTotal` survives). Tracks area,
   crack-edge perimeter (`4 − 2k` per pixel) and `mTouchLevel` (first level touching the image/ROI edge).
3. **Thresholds** (`thresholds()`): margin search using `area + 2.1·sqrt(area)`, 1.15 duplicate check, min/max
   size; with border rejection on, stops at `mTouchLevel`.
4. **Grow**: boundaries by contour tracing on the image (`pix <= t`) with hole search, stopping when the traced
   edge count reaches the tracked perimeter. Regions not touching the border use an unchecked, pointer-based
   tracer (range asserts in debug). Masks use the scanline flood fill.

ROIs must be non-overlapping (`std::invalid_argument` otherwise); ROI-edge contact counts as border contact, and
outputs are confined to the ROI (fenced copy when border rejection is off).

## Thinning thresholds

A region that stays stable while it grows is reported again every 15% of area, so many regions have nested near
twins with near-copy descriptors (EnkiVision measured 40-80% on D455 frames). Two options, off by default, apply to
all three classes through `SegmentExtremaCore`:

- `setMinAreaRatio(r)` (default 1.15): how far apart in area one region's thresholds must be. 1.25 matches OpenCV's
  minDiversity of 0.2; 1 thins nothing; under 1, or not finite, throws. Once set, it thins a region selector's
  levels too; unset, a selector's aren't thinned.
- `setStableLevelsOnly(true)`: candidates are only the levels where the margin is a local maximum (the middle of
  a flat top), instead of every level over the minimum margin. Refused with a region selector (see "How the
  settings relate").

On the clip (Matas, callback): 251588 thresholds by default, 198639 with a ratio of 1.25, 237099 with stable levels
only, 194692 with both. The benchmark takes `--min-area-ratio` and `--stable-only`.

**Measured in EnkiVision (2026-12-10, a box, rebuilt models): keep the defaults for tracking.** On turntable frames
a ratio of 1.25 took the extractor's flecks from 177 to 134 (in twin pairs: 67% to 45%), stable levels only to 173
(61%); stills barely changed. But on a recording of the box held and moved in clutter, frames with a pose fell from
610 to 287 (1.25), 386-458 (stable only) and 195-213 (both), for at most 229 to 155 ms of extraction; both together
also gave 14-20% wrong tracks on the turntable. The near-twin sizes help matching through motion and blur.

Twins can't come from different region records: when two regions merge, the larger keeps its record and goes on,
so a parent is at least twice the area of the child that merged into it. A parent/child check found none.

## Benchmark

`examples/benchmarkExtrema.cc` (target `benchmarkExtrema`, built when `Ravl2Video` is available). It preloads the
luma plane of `data/sample-5s.mp4` (171 frames, 1920×1080), so decode time is excluded, and times each phase.

```
cmake --build cmake-build-release --target benchmarkExtrema -j 8
cmake-build-release/examples/benchmarkExtrema --algorithm matas|linear|er --mode callback|boundary|mask [--reject-border]
    [--er-select mser|stable] [--max-holes N] [--frames N] [--repeat R] [--inv]
```

(The Release tree was configured with `RAVL2_ENABLE_DISPLAY_STACK=OFF`.) The MP4 is a throughput and
candidate-count workload only; it does not measure region repeatability.

### Reference checksums (current code)

Any change intended to be output-preserving must reproduce these.

| Algorithm / mode | Rejection off | Rejection on |
|---|---|---|
| Matas callback | `13342902109910498972` | `14850043834330138474` |
| Matas boundary | `2587214462386979622` | `14816294769011968448` |
| Linear callback | `6512863698279527365` | — |
| Linear boundary | `5006836938112627283` | `11528881856751801780` |
| ER (MSER) | same as Matas | same as Matas |
| ER stable callback | `9173906401237470793` | — |
| ER stable boundary | — | `17814903078825658107` |

Notes: all but ER stable changed when thresholds giving the same pixels (no pixels between the levels) were
merged into one (3% of thresholds on the clip; the counts were 259243 with rejection off and 237944 on, now 251588
and 230883). The rejection-on values changed intentionally in `78b3358` (border cutoff in `thresholds()`). The older
linear rejection-on value `5227713891345708311` predates that fix.

### Performance (2026-12-05, Release, one run each, ±2–5% noise)

Frames/s on the 1080p clip (Mpixel/s in brackets):

| Algorithm | Callback | Boundary | Boundary, rejection on |
|---|---|---|---|
| Matas | 20.34 (42.2) | 17.11 (35.5) | 19.45 (40.3) |
| Linear | 19.76 (41.0) | 16.80 (34.8) | 19.18 (39.8) |
| ER, MSER | 17.70 (36.7) | 15.19 (31.5) | 17.38 (36.0) |
| ER, stable | 17.70 (36.7) | not run (~0.8) | 14.71 (30.5) |

Matas, boundary with rejection, per frame: sort 7.0 ms, regions 41.3 ms, thresholds 2.0 ms, grow 1.2 ms.
The region pass is about 80% of the time. Linear's region pass is about 49 ms; ER's about 47.5 ms.

Session progress (Matas, boundary, rejection off): 11.69 → 17.11 frames/s (about +46%); region pass about
60 → 40 ms/frame.

## Done (commits on `devel`)

| Commit | Change |
|---|---|
| `dce9725` | Bug fixes (limit pixels, sizes, dedup `lastInd`, empty range), cheap wins, MP4 benchmark. |
| `297d9ea` | Counting sort, border-touch level and rejection option, perimeter tracking, contour tracer with hole search. |
| `951e3da` | Unchecked pointer tracer for interior regions, perimeter-bounded walks, region-sized crossing lists. |
| `6419abe` | 32-bit labels and compact union-find parent array (region pass about −12%). |
| `e252674`, `f44a27c` | `SegmentExtremaCore` split, `SegmentExtremaLinear` and its tuning. |
| `92d9096` | IMP-14 items 1–2: no redundant label writes, distinct raw labels resolved once. |
| `50502ef` | IMP-14 item 3: hot/cold region split. |
| `78b3358` | IMP-14 item 7: threshold search stops at the touch level (small correctness fix with rejection on). |
| `e4d8608`, `515e723` | ROI outputs confined to the ROI, ROI-edge rejection, non-overlap check, no full label clear per ROI call. |
| `b49211a`, `7cff7a0` | `SegmentExtremaER`: Euler tracking via a 1-bit labelled bitmap and 512-entry table; written-range history clears. |

## Ride footage (2026-12-27)

EnkiVision sent 15 frames of bike-ride footage (1920×1080 luma, kept off the repository: they show people and
number plates) and timed both polarities, one thread, minimum size 120, margin 10, against OpenCV's MSER. On these
the linear class is the faster one, unlike on the MP4 clip: on dragon, Matas with border rejection 107 ms a frame,
linear with rejection 82, OpenCV 83 (frood: 178, 151, 143).

- A maximum size of 40,000 px (as OpenCV was given) changes nothing with border rejection on: every region over
  it touches the frame's edge. The same 7,237 regions and the same time.
- The linear flood mispredicts about two branches a pixel, about half its time; no line stands out.
- The first call on an extractor faults in about 190 MB (linear) or 260 MB (Matas), mostly the region map, sized
  for half the pixels; later calls reuse it.
- Changes kept (output identical, all reference checksums above unchanged): hole tracing uses a flat
  open-addressing set of crack edges, reused between regions, instead of two `std::unordered_set`s (one allocation
  an edge, and a hash in which (16, 0) and (0, 1) collide): about 4% of both classes. The linear flood's four-way
  neighbour loop is unrolled through a `switch` on the direction it resumes at: about 5% more of the linear class.
  Together, on dragon at rest (fastest of 3, mean of 15 frames, both polarities): linear with rejection 75.3 ->
  68.2 ms (OpenCV 75.4), Matas with rejection 98.6 -> 95.0, Matas without 126.0 -> 119.8.
- Tried and dropped: copying the image without the value-limit test and counting levels in four tables (about 1%).
- `newRegion()` is 6% of the linear class, most of it zeroing recycled histograms; zeroing on first write instead
  would put a test in every pixel's update. Not tried.

## Tried and not adopted

| Idea | Result |
|---|---|
| Level checkpoints instead of per-level histograms, Matas (IMP-13) | Output identical, regions unchanged, thresholds about 50% slower. Retry for 16-bit/HDR with contiguous per-region runs. |
| Label prefetching (IMP-14 item 4) | No gain at distances 8 and 16. |
| Clearing labels during the sort (item 5) | Within noise. |
| Deferred per-pixel Euler history writes (ER) | Slightly slower. |
| 16-bit Euler histories | Deferred: 0–1 ms/frame expected on 8-bit; needs wrap-around arithmetic with a `P(t) < 131,072` exactness check. |
| Same-level run handling | Mean run length 1.24 on the clip; expected 0–4%. Revisit only for flat/generated images. |
| Flood fill vs tracer | Tracer kept; with rejection on, boundaries cost about 1.2 ms/frame either way. |

## How the settings relate

There are two ways to choose a region's levels, and the settings each reads differ.

**MSER selection** (the default; `SegmentExtrema`, `SegmentExtremaLinear`, and `SegmentExtremaER` without a selector):
`thresholds()` looks for levels whose margin (how many levels the area stays within `area + 2.1·sqrt(area)`) is
over `minMargin`, then thins them with `minAreaRatio` (and `stableLevelsOnly`). `minSize`, `maxSize` and border
rejection limit the area.

**A region selector** (`SegmentExtremaER::setRegionSelector()`, or `selectStableLevels()`): the selector chooses
levels from each region's per-level measurements, and `thresholds()` isn't run. So:

| Setting | MSER selection | With a selector |
|---|---|---|
| `minSize`, `maxSize` | limit the area | limit the area of each level chosen |
| border rejection | regions touching the edge are dropped | the same |
| `setLevelFilter()` | filters the levels found | filters the levels chosen |
| `minMargin` | the stability limit: a level's margin must be over it | **not a stability limit.** It only drops a region that merged into another fewer than `minMargin` levels after it began (its history is dropped when it closes), so the selector never sees it |
| `setMinAreaRatio()` | thins each region's levels (default 1.15) | **only once set** (default 1, no thinning, as before): thins the levels chosen the same way. Of two levels nearer in area than the ratio, the one with the larger margin (measured as MSER selection does, over the region's levels) is kept |
| `setStableLevelsOnly()` | keeps only the levels where the margin peaks | **refused**: `std::invalid_argument` from `setRegionSelector()` (and so `selectStableLevels()`) if it's on, or from `apply()` if it was turned on afterwards. The selector chooses the levels |

**`selectStableLevels(delta, maxVariation)`** is MSER as Nistér and Stewénius, and OpenCV's code, define it. At
level *i* of a region, the area variation is

    v(i) = (A(i + delta) − A(i − delta)) / A(i)

with `delta` levels **each side**, and a level is reported where `v` is a local minimum (no more than the level
below, less than the level above) and at most `maxVariation`. A region needs at least `2·delta + 3` levels, from
where it begins to where it merges, to report any.

OpenCV's code (`mser.cpp`, `updateTree()`) measures the same, `(h1->size − h0->size) / size` at `val ± delta`; its
documentation (`features2d.hpp`) describes a one-sided comparison, which is wrong. OpenCV differs in two ways: it
accepts a region that began fewer than `delta` levels below *i* (it measures from where the region began), and it
follows a region past its merge into the one it merged with. EnkiVision measured that allowing the first added 6
to 9 % to the count of regions on two walks (2026-12-28).

## Open items

- **IMP-14 (6):** compiler output, `__restrict`, native tuning, LTO. Profile-guided optimisation is left to the
  application build.
- **IMP-14 (8):** stop histogram updates after the last useful level (risk of changing margins; histogram traffic
  measured as cheap).
- **IMP-14 (9, 10):** checkpoints and perimeter-check merge in the linear class; low value unless that class is kept.
- **Tracer follow-up:** avoid rereading corner pixels (about 2% of time with rejection). The hole-search hash sets
  were replaced on 2026-12-27.
- **1-bit labelled bitmap in the Matas pass:** deferred, expected gain within noise.
- **ER selection rules (IMP-15):** need a repeatability dataset (repeated captures, controlled intensity noise and
  transforms) to judge stability; the stable rule keeps much larger regions, so use it with rejection or a lower
  maximum size.
- **HDR benchmark load:** needed before retrying IMP-13 / 16-bit histories.
- **Build:** the full `tests` target needs the OpenCV module's header problem fixed; segmentation tests run via
  the Debug `tests` target filter `SegmentExtrema*`.
