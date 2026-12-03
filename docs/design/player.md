# The `player` node type: playing audio files

Status: designed, not built. A source type that plays a local audio file, or every audio file in a folder in order,
onto the graph. Its second phase is the first user of the converter companion's set mode, which
[`slice-3c-remainder.md`](slice-3c-remainder.md#3-t5-the-converter-companions-set-and-tracked-modes) designed and left
waiting for a first user.

[V] = verified in the file named; [U] = unverified, with the step or test that checks it.

## 1. The maintainer's words that bind it

| # | The maintainer's words | Date | What it means here |
|---|---|---|---|
| P1 | "I want ear to support playing arbitrary audio files. Add a node type for playing files from a local file or directory." | 2026-12-03 | A node type; its `path` names one file or one folder |
| TM5 | Conversion is a converter companion: PipeWire's converter between the node's own side and the graph, owned by the node (cited from [`slice-3c-remainder.md`](slice-3c-remainder.md#1-the-maintainers-words-that-bind-it)) | 2026-11-13 | A file at 44.1 kHz in a 48 kHz graph is converted by PipeWire's resampler, never by code in ear (section 5) |
| TM8 | Set and tracked are built on the module-run base with their first user (same table) | 2026-11-13 | `player` is that first user, for set mode only |

## 2. What PipeWire offers, and what it does not

PipeWire 1.4.2, the image's version, has **no file-playing node to embed**:

- `pw-play` / `pw-cat` is a client program: it opens the file with libsndfile and plays it into a running PipeWire
  daemon as a `pw_stream`. ear runs no daemon and serves no socket ([`architecture.md`](../architecture.md#not-built-yet)),
  so it cannot be a node's program, and its decoding is libsndfile's, which ear already links (`file`).
- No SPA plugin or module reads an audio file as a source. `module-filter-chain`'s convolver reads impulse responses
  with libsndfile, but only at load, as filter coefficients. `audiotestsrc` makes test signals only.
- `module-pipe-tunnel` (ear's [pipe receiver](../engine.md#pipe-receivers)) reads raw samples from a FIFO, but it steers
  its resampler by its ring's fill: after every start and resync the pitch wobbles by tenths of a percent for seconds
  ([`engine.md`](../engine.md#pipe-receivers), measured), and a writer that runs ahead resyncs with a jump. Both suit a
  live stream with its own clock; a file has no clock and can be read as fast as asked, so neither is right for one.

What PipeWire **does** offer is the part that matters: its converter (audioconvert in an adapter, with its resampler),
reached through an ear-made `pw_stream`, whose ratio a node may set with `pw_stream_set_rate`
([`slice-3c-remainder.md`](slice-3c-remainder.md#31-the-interfaces)). So decoding is libsndfile's, rate conversion is
PipeWire's, and the ring between them and pacing are the framework's [source](../writing-a-node-type.md#sources).

## 3. The type

```conf
node player music { path "albums/kind-of-blue"; channels 2; loop true; }
route music:out.1 desk:play.1;
route music:out.2 desk:play.2;
```

The name is `player`: `file` is the recorder's, and `play` is a `card` port's.

| Key | Kind | Rule | Default | Change |
|---|---|---|---|---|
| `path` | text, required | Relative to the media folder (`--media-dir`): non-empty, not absolute, no `..` component; one file or one folder | — | restart (in place later, as `file`'s: [`live-follow-ons.md`](live-follow-ons.md#file-and-card-in-place)) |
| `channels` | whole number | 1 to 8 | 2 | in place, a reshape (once a reshape of a node with companions is built; restart until then) |
| `loop` | boolean | Start the list again after its last track | `false` | live: read at the end of the list |

| Port bank | Ports |
|---|---|
| `out` | `out.1`..`out.N` |
| `from_file` (inside) | its source, or in phase 2 its converted source |

- **The list.** A file is a list of one. A folder's list is its regular files whose names end in a suffix libsndfile
  reads (section 4), in byte order of their names, one level deep (no subfolders, so the order is plain and a tree
  of albums is one node per album). It is read again each time the list starts, so files added to the folder are
  played on the next pass. An empty list is no failure: the node runs silent, its status says `empty`.
- **Channels.** A track's channel c plays on `out.c`. A mono track plays on every output; a track with fewer channels
  than `channels` leaves the rest silent; one with more drops the rest, said once per track as a note. No downmix: a
  downmix with set coefficients is routes into a `mix` ([node-types.md](../node-types.md#what-needs-no-type)).
- **A track that will not open** (refused by libsndfile, gone since the list was read, a channel count over 64) is
  skipped with a note naming it and why; the node fails only if no track of a non-empty list opens in one pass,
  `lost: no track in <path> could be played` (so a folder of PDFs does not spin).
- **Gapless.** Consecutive tracks at one rate are written to the one ring back to back: no gap, no fade between them.
  A change of rate between tracks is section 5's.
- **Start and stop.** A start plays from the beginning of the list; a stop drops what the ring holds (the source's
  rule) and its decoder pauses. *Why not resume:* every other type starts from rest
  ([node-types.md](../node-types.md#tone)); resuming is the `pause` action's.

**Actions** ([writing-a-node-type.md](../writing-a-node-type.md#actions)), each a call to its decoder loop:

| Action | Arguments | What |
|---|---|---|
| `next` | none | Clears the ring (`SourceWriter::clear()`: the source's 5 ms fade) and plays the next track; past the last, the first if `loop`, else silence |
| `previous` | none | The same to the track before; the first stays the first |
| `pause` / `resume` | none | Pause stops writing and idles the writer (no shortfall counted); resume writes on from where it stopped. The ring's own edges give the fades |
| `seek` | `seconds`, decimal ≥ 0 | Clears the ring and plays the current track from that time (`sf_seek`); past its end is the next track |

**Status** ([writing-a-node-type.md](../writing-a-node-type.md#status-fields)): `track` (the file's path under the
media folder), `index` and `count` (its place in the list), `rate` (the track's), `positionS` (seconds decoded into
the ring, updated at most every 250 ms: what is heard trails it by the ring), `state` (`playing`, `paused`, `ended`,
`empty`). **Events:** `track-started` (path, index), `list-ended`.

It has no input, so it declares no latency path; its source's ring is latency beyond its bank, as every source's is.
It has no clock (a file has none): it gives its source no `SourceClock`, so after a stall the ring plays on from where
it was, which for a file is right ([the timing model](../architecture.md#the-timing-model), rule 3).

## 4. Layers

| Piece | Layer | Why there |
|---|---|---|
| `src/nodes/player/`: settings, banks, actions, status, the `Decoder` loop state | the type | Only the type knows a playlist |
| libsndfile, `PRIVATE` to `ear_node_player` | the type's link | As `file` links it; nothing else sees it |
| **The media folder**: `--media-dir` (default `media`, `/var/lib/ear/media` in the image), opened at boot and held as a descriptor; `MediaFolder` in `ear_core` (`list(dir)`, `open(path)`, both beneath the folder only, `openat2` with `RESOLVE_BENEATH`, read-only, from a dedicated loop), its adapter in `ear_runtime` | core interface, runtime adapter | A path a peer's text names is opened beneath a folder by the framework, as recordings are; the type never holds a path outside it. Read-only and unclaimed: any number of nodes may play one file |
| The converted source (phase 2) | `ear_core` interface, `ear_pipewire` stream body | T5's own design, unchanged |

The media folder is **not** the recordings folder: that one is written by `file` nodes and judged by claims, and a
player reading a recording another node is writing would read a growing file. An operator who wants to play their
recordings points `--media-dir` at the same folder.

The decoder is a **dedicated loop** (`loop::dedicated<"decoder", Decoder>`): it blocks in `sf_readf_float` and in
`SourceWriter::write` with patience, which a strand may not. It reads in blocks of 1024 frames, converts layout (the
track's channels to the bank's, section 3) and writes; a full ring makes the write wait, which is its only pacing. A
file opened from the media folder is handed to libsndfile with `sf_open_fd(fd, SFM_READ, &info, SF_TRUE)`.

**Formats.** What the image's libsndfile reads: WAV, AIFF, FLAC, Ogg Vorbis, Ogg Opus, and MP3 (libsndfile 1.1 and
later, through mpg123) [U: Debian trixie's `libsndfile1` is 1.2.2 built with mpg123; a test decodes one file of each
suffix in the dev image]. Not AAC, M4A or ALAC (section 7).

## 5. Rates: phase 1, then the converter's set mode

**Phase 1, buildable now.** A plain source, the ring at the graph rate. A track whose rate is not the graph's is
skipped, with a note: `<track>: 44100 Hz, not the graph's 48000 Hz (rate conversion is not built yet)`. Useful for
a library already at the graph's rate and for test material; not for "arbitrary" files, most music being 44.1 kHz.

**Phase 2: T5's set mode, with `player` its first user.** `cx.convertedSource<RatioMode::set>(fromFile, ring,
ConverterShape{.nodeRate = <the track's rate>})`, built exactly as
[`slice-3c-remainder.md`](slice-3c-remainder.md#3-t5-the-converter-companions-set-and-tracked-modes) designs it, its
checks (3.3) and tests (3.5) included. `player` never calls `SetRatio::set`: a file has no clock to correct for, so the
ratio stays the nominal one, `nodeRate / graph rate`. Its tests are T5's set-mode tests plus a 44.1 kHz WAV played
into a 48 kHz graph, checked by frequency per tenth of a second from the first window (no settling: no loop steers it).

**A change of rate between tracks** is the one thing T5 does not yet say. Two ways:

1. **The stream renegotiates its format** (`pw_stream_update_params` with the new rate) at the boundary, once the ring
   has drained the old track [U: that the adapter reconfigures audioconvert's resampler without leaving the graph
   group or dropping the link; a 3.3-style check]. One companion for the node's life; a gap of the drain.
2. **A replacement converted source**, make-before-break, as a change replaces one
   ([writing-a-node-type.md](../writing-a-node-type.md#sinks-and-sources-in-a-change)). This needs a type to ask for
   its own change, which no type can today.

Recommended: 1, if its check passes; else a track at a rate other than the converter's is skipped with a note, as in
phase 1, and 2 is filed. Either way a rate change costs a short gap; same-rate tracks stay gapless.

## 6. Tests

Phase 1, through `TypeHarness` and the system tests ([testing.md](../testing.md)): a WAV of a known ramp plays sample
for sample on `out.1`; a folder of three plays in byte order, gapless (the last frame of one and the first of the next
adjacent); `loop`; mono onto two outputs; a track with more channels than outputs (the note); a track at another rate
skipped (the note); an unreadable file skipped, a folder with none readable `lost`; an empty folder `empty`; `next`,
`previous`, `seek`, `pause` and `resume` each by the frames they leave; a stop drops the ring and a start plays from
the top; a path refused at parse (`..`, absolute); a symlink out of the media folder refused at open; one file of each
suffix in section 4 decodes. Phase 2: section 5's.

## 7. Open

| Question | Recommendation |
|---|---|
| AAC / M4A / ALAC | Out of scope: libsndfile reads none, and FFmpeg's libraries are a large dependency for one type. If wanted, a separate decoder behind the same `Decoder` interface, its own decision |
| Subfolders, shuffle, a playlist file (`.m3u`) | Not now: one folder, byte order. Each is a setting added later with no change to the rest |
| Build phase 1 alone first, or wait for phase 2 | Phase 1 first: it proves the media folder, the list and the actions with no engine work; phase 2 adds rates beneath it |

## 8. Decided, and rejected

| Decided | Why |
|---|---|
| A new type `player`, not a mode of `file` | One type is one direction; `file`'s settings, claims and sink are all a recorder's |
| A read-only media folder, opened by the framework | A peer's text names the path; only the framework opens a path beneath a folder, as recordings |
| No `SourceClock` | A file has no clock; the ring playing on after a stall is the timing model's rule for a source without one |
| libsndfile | Already linked and in the image; covers the common lossless and lossy formats but AAC |

| Rejected | Why not |
|---|---|
| A pipe receiver fed by the decoder (or by `ffmpeg` as a program) | Its fill-steered resampler wobbles pitch for seconds after each start and resyncs when the writer runs ahead (section 2); a file needs a set ratio |
| Resampling in ear (libsamplerate, or `ffmpeg -ar`) | TM5: conversion is PipeWire's converter ([`slice-3c-remainder.md`](slice-3c-remainder.md#36-decided-and-rejected)) |
| `pw-cat` as a node's program | It is a client of a PipeWire daemon, which ear does not run |
