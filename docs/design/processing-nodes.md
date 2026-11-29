# Processing nodes: level, dynamics, tone and speaker management

Status: designed against what slices 3d, 5 and 6 built; not built but for `gain` (section 4.1). The owner answered its
questions on 2026-11-24 and 2026-11-25 (section 9), the last of them that every adjustment is live and a restart must
be justified. It sets out the catalogue of processing node types (transforms, in [the timing
model](../architecture.md#the-timing-model)'s words) a graph needs besides its sources and sinks, the shared DSP code
under them, and the steps that build them (section 8). Every framework piece they ride on is built: decimal, choice
and boolean rows, indexed families with count rows ([writing-a-node-type.md](../writing-a-node-type.md#decimal-rows),
[#choice-rows](../writing-a-node-type.md#choice-rows), [#indexed-families](../writing-a-node-type.md#indexed-families)),
live rows with ramps and steps ([#live-rows](../writing-a-node-type.md#live-rows)), retunes and gestures
([architecture.md](../architecture.md#retunes), [#gestures](../architecture.md#gestures)), changes in place and
reshapes ([#changes-in-place](../architecture.md#changes-in-place), [#reshapes](../architecture.md#reshapes)), status
fields the code writes ([writing-a-node-type.md](../writing-a-node-type.md#reporting-from-the-code)) and declared
latency per bank pair ([engine.md](../engine.md#latency-per-bank-pair)). This page uses them and repeats none of them.

## 1. The owner's words

| # | The owner's words | Date | What it means here |
|---|---|---|---|
| M1 | "add basic mixer nodes, like volume, mute, etc. what are the basic nodes that would be useful when building a graph? compressor? boost? gate?" | 2026-11-24 | A catalogue, a recommended first set and its order (sections 3 and 8); volume and mute first, then the rest of the level tier |
| M2 | Asked whether `gain` should be built restart-only now or wait for slice 6: "I can wait til slice 6" | 2026-11-24 | `gain` came with slice 6 and is built ([node-types.md](../node-types.md#gain)) |
| M3 | Asked whether `eq`'s frequency, gain and Q should be live: "Ideally all adjustments are live. Node restarts should be justified." | 2026-11-25 | Every row of every type here changes without a restart: live, in place or a reshape in place (decision D9). None restarts |

## 2. What a graph can already do, and what it cannot

Routes cover more than they seem to. Before adding a type, check that a route can't already do the job:

| Need | Already done by | Why no type |
|---|---|---|
| Sum several sources at unity | Several routes into one input port: PipeWire mixes them ([control-port.md](../control-port.md#levels): "the sum when several routes mix into it") | A `sum` type would copy what the port's mix already does |
| One source to several places (split, duplicate, mono to both speakers) | Several routes from one output port | Fan-out is free |
| Swap or remap channels | Routes naming other members | Routes are the patch bay |
| Silence | An unlinked input reads zeros ([writing-a-node-type.md](../writing-a-node-type.md#the-code)) | Nothing to make |
| Meter a point | Every public port is metered ([control-port.md](../control-port.md#levels)) | Every port already has a meter |
| Click-free start and stop | The framework's 5 ms fades ([architecture.md](../architecture.md#fades)) | The framework already does it |
| Volume, mute, trim, polarity | `gain` ([node-types.md](../node-types.md#gain)) | Built |

What routes cannot do is change a signal. Besides `gain`'s level, that covers choosing between sources, a console's
per-source levels, dynamics (limit, compress, gate, duck), tone (EQ) and the speaker work the owner's MOTU 24Ao rig
needs (crossover to a sub, per-speaker delay, a protecting limiter). Those are the types below.

## 3. The catalogue

Tiers are ordered by how much a router needs them. Each row's mark is chosen by the built rule
([writing-a-node-type.md](../writing-a-node-type.md#change-marks)), and none restarts (M3, D9):

| Need | Mark | Rows here |
|---|---|---|
| A level, a frequency, a Q, a threshold, a ratio | `.live(setting::ramp(20))` (decimal) | `levelDb.N`, `masterDb`, `freqHz`, `freqHz.N`, `gainDb.N`, `q.N`, `ceilingDb`, `thresholdDb`, `ratio`, `makeupDb`, `rangeDb`, `levelDb` |
| A toggle that would click | `.live(setting::ramp(10))` (boolean, a weight from 0 to 1) | `mute.N` |
| A time constant, a knee, a hysteresis, a link | `.live(setting::step)`: the envelope already smooths the switch | `attackMs`, `holdMs`, `releaseMs`, `kneeDb`, `hysteresisDb`, `link`, `fadeMs` |
| A choice the code crossfades | `.live(setting::step)` (choice or whole number); the code crossfades on `changed()` | `select`'s `input`, `eq`'s `bands` and `type.N`, `crossover`'s `slope` |
| A row that changes the declared latency | `.inPlace()`, a change version that swaps in a new code and declares the new latency (rule 3 of the change marks; D11) | `delay`'s `ms.N`, `limiter`'s `lookaheadMs` |
| A row that changes the ports | `.shapesPorts().inPlace()`, a reshape in place: none of these types has a companion, so it is never a restart ([architecture.md](../architecture.md#reshapes)) | `channels`, `inputs`, `key` |

A **restart** (a 5 ms fade out, a gap while it reconfigures and a 5 ms fade in:
[architecture.md](../architecture.md#restarts-and-changes-of-settings)) is used by no row here.

| Tier | Type | Ports | What it is for |
|---|---|---|---|
| 1 Level | `gain` | `in.1..N` → `out.1..N` | Volume, mute, per-channel trim, polarity. Built ([node-types.md](../node-types.md#gain)); 4.1 says what it still owes |
| 1 Level | `mix` | `in1.1..C` … `in8.1..C` → `out.1..C` | A console: up to 8 C-channel inputs, each with its own level and mute, plus a master level |
| 1 Level | `select` | `in1.*` … `in8.*` → `out.*` | A source selector that crossfades: radio, AirPlay or Sendspin into one zone |
| 2 Dynamics | `limiter` | `in.*` → `out.*` | A brickwall ceiling with lookahead: protects speakers and keeps a summed bus out of clipping |
| 2 Dynamics | `compressor` | `in.*` (+ `key.*`) → `out.*` | Evens out level. With its `key` input it ducks: music drops under an announcement |
| 2 Dynamics | `gate` | `in.*` (+ `key.*`) → `out.*` | Closes on near-silence: hiss and hum between tracks, noise from an idle RTP stream |
| 3 Tone and speakers | `eq` | `in.*` → `out.*` | Parametric EQ, 1 to 8 bands, the same on every channel. "Boost" in the tonal sense, a bass or treble shelf, is a band |
| 3 Tone and speakers | `crossover` | `in.*` → `low.*`, `high.*` | A Linkwitz-Riley split for a sub and its satellites. Three-way is two of them chained |
| 3 Tone and speakers | `delay` | `in.*` → `out.*` | Per-channel delay in ms: lines up speakers at different distances, or sound with a screen |
| 4 Utility | `tone` | → `out.*` | A sine at a set frequency and level, for checking speakers and levels. It becomes the worked example (D17) |

**Not proposed, and why:**

- **`mute`** is a row of `gain` (built) and of each `mix` input, not a type. A type that does nothing but multiply by
  0 or 1 would be a `gain` with one row.
- **"Boost"** is covered twice: `gain` (to +24 dB) and `mix` (to +12 dB) for level, and `eq`'s shelves and peaks for
  tonal boost. Loudness-style "bass boost" is an `eq` setting, and presets are for the editor or a `@set` in
  `ear.conf`.
- **`matrix`** (a gain at every crosspoint) needs a two-dimensional family, which the framework doesn't have (a family
  has one count row). Routes already handle remapping and fan-in sums, so its one remaining job, a downmix with set
  coefficients, can be routes into a `mix`. Deferred until someone needs it.
- **`expander`** and **`deesser`** are a `gate` with a ratio and a `compressor` with a filtered key. They wait for a
  real user.
- **Reverb, chorus and other creative effects** are for producing audio, not routing it.
- **`pink`** noise for room measurement would sit beside `white`, but it belongs with the measurement tooling, not
  this set.

## 4. The types

Every type with channels has a `channels` row (whole number, 1 to 64, default 2, `.shapesPorts().inPlace()`), and its
banks take that many members. Ranges are inclusive. A ramp's milliseconds are within the built 1 to 1000. Every type's
live members, each family counted at its count row's maximum, are under the built limit of 256 (the most is
`eq`'s 33; the built `gain` has 130). Every type declares a path from each input bank to each output bank, of no delay unless the row says
otherwise (D13), so latency downstream reaches every source upstream. Every type keeps its signal state in the
instance, not the code (D12), so a code a change or a reshape swaps in carries on sample for sample.

A dB row's taper is `db` when its range reaches from -60 or lower to 0 or higher (`mix`'s levels, every threshold,
`rangeDb`, `tone`'s `levelDb`), else `linear` (`ceilingDb`, `makeupDb`, `eq`'s `gainDb.N`); a frequency's and a Q's is
`log`. The editor draws `db` only for a range that goes above 0 dB today; step P5 makes it draw ranges that end at
0 dB (D18).

No type here has a `check` across rows, so none can refuse a retune, and no gesture on one is ever aborted `crossed`.

### 4.1 `gain` (built)

Slice 6 built everything this page designed for it, and as designed: `channels` a reshape in place, live `gainDb`
(-90 to +24 dB, -90 silence, ramp 20), live boolean `mute` (ramp 10, D7), live families `trimDb.N` (ramp 20) and
`invert.N` (ramp 10, from +1 through 0 to -1), and the latched `clipping` flag, `clipped` event and `reset-clip`
trigger ([node-types.md](../node-types.md#gain)).

What it lacks is one line: its `configure` declares no path from `in` to `out`, so its code is a latency barrier.
A sink downstream of it (a `sendspin` node's `to`) stamps its chunks with no upstream latency, and a source upstream of
it (an `airplay` node's) is told no playback latency from the card behind it. It must declare `in` to `out` with no
delay (D13, step P1). Its reshape's change version needs no declaration of its own: one that declares none keeps the
configuration's, and `in` and `out` are the same banks at any channel count. Nothing else is to be added.

### 4.2 `mix`

| Row | Kind | Default | Change |
|---|---|---|---|
| `inputs` | whole number, 1 to 8 | 2 | reshape in place |
| `channels` | whole number, 1 to 64 | 2 | reshape in place |
| `levelDb.N` | decimal family by `inputs`, -90 to +12 dB, `minIsSilence`, db taper | 0 | live, ramp 20 |
| `mute.N` | boolean family by `inputs` | `false` | live, ramp 10 |
| `masterDb` | decimal, -90 to +12 dB, `minIsSilence`, db taper | 0 | live, ramp 20 |

The banks are `in1` to `in8` and `out`. Bank `inK` has `channels` members when K is at most `inputs`, and none
otherwise (D3). `out.c` is the sum over the active inputs of `inK.c × level(K) × (1 − mute.K)`, times the master. A
level or the master at -90 is exact zeros. An input a reshape adds needs no ramp in: its bank is new and has no
links, so it reads zeros until a route reaches it, and its level is the member's value from its first sample (the
built rule for a member a reshape makes active).

The code declares a path of no delay from each active input bank to `out`, `in1` to `out` … `inK` to `out`. Since a
change version that declares any path replaces the whole plan, the change version of `inputs` declares every active
input's path again; one of `channels` alone declares none. At its maximum, 8 inputs of 64 channels, the block has 576
ports; step P3 runs it there once.

*Why `mix` when fan-in sums:* fan-in sums at unity, with no level, no mute and nothing for the editor to draw as a
fader per source. `mix` is the console strip. Fan-in stays the answer for a fixed unity sum.

### 4.3 `select`

| Row | Kind | Default | Change |
|---|---|---|---|
| `inputs` | whole number, 2 to 8 | 2 | reshape in place |
| `channels` | whole number, 1 to 64 | 2 | reshape in place |
| `input` | choice: `none`, `in1` … `in8` | `in1` | live, step |
| `fadeMs` | whole number, 0 to 2000 | 50 | live, step: the next crossfade takes it; one in flight finishes at its own |

The banks are as `mix`'s, and the paths too. `input` is a choice of the bank names (D14), so `ear.conf` reads
`input in2;`, a client draws a select, and `none` is silence. An input above `inputs` plays as `none` rather than
refusing the edit, as a family member above its count is kept inactive, so lowering `inputs` past the selected one
never refuses a file; the status field `playing` (a `writer::rt` choice of the same names) says what sounds.

On a step of `input` the code fades over `fadeMs` from the current mix to the new input: each input's weight `g_k`
falls on a quarter cosine and the new one's rises to keep `Σ g_k² = 1`, an equal-power crossfade from whatever was
playing, so a step in the middle of a fade starts from where it is rather than cutting the first source. The weights
are the instance's state (D12), so a reshape in the middle of a fade carries on. *Why not `mix` with mutes:* one
control means exactly one source at a time, and the crossfade is equal-power, not two linear ramps that dip 3 dB in
the middle.

### 4.4 `limiter`

| Row | Kind | Default | Change |
|---|---|---|---|
| `ceilingDb` | decimal, -30 to 0 dBFS | -1 | live, ramp 20 |
| `releaseMs` | decimal, 1 to 2000 | 100 | live, step |
| `lookaheadMs` | decimal, 0 to 20 | 5 | in place: it changes the declared latency (D11) |
| `link` | boolean | `true` | live, step: the gain envelope already smooths the switch |

It detects sample peaks (Q3). With `link`, it detects across every channel and applies one gain to all of them, so a
stereo image never shifts (D5). Gain falls to its target within the lookahead (a sliding minimum of the needed gain
over the lookahead, then a ramp down that reaches it by the time the peak plays), so no output sample goes above the
ceiling; with no lookahead the gain falls in the sample itself. It recovers with a one-pole release. The lookahead is
declared as the latency on `in` to `out` (D6). The delay line is sized for 20 ms when the node is configured and kept
by the instance, so a change of lookahead only moves the read tap, with `delay`'s crossfade, and declares the new
latency at the commit point (D11). It shows no gain reduction in v1 (D16, owner question 1).

### 4.5 `compressor`

| Row | Kind | Default | Change |
|---|---|---|---|
| `thresholdDb` | decimal, -60 to 0, db taper | -20 | live, ramp 20 |
| `ratio` | decimal, 1 to 20, log taper | 4 | live, ramp 20 |
| `kneeDb` | decimal, 0 to 24 | 6 | live, step |
| `attackMs` | decimal, 0.1 to 200 | 10 | live, step |
| `releaseMs` | decimal, 1 to 5000 | 150 | live, step |
| `makeupDb` | decimal, -24 to +24 | 0 | live, ramp 20 |
| `link` | boolean | `true` | live, step |
| `key` | boolean | `false` | reshape in place: adds the `key` bank, `channels` members (D8) |

It is a feed-forward compressor: the detector is a peak follower with separate attack and release, the gain computer
has a soft knee, and the work is done in dB. With `key`, the detector reads the `key` bank instead of `in`. A change of
`key` gives a new code, which crossfades its detector's input from the old bank to the new over 20 ms from its first
block, the detector's envelope being the instance's (D12), so the gain never jumps. That is a duck:

```conf
node compressor duck { key true; thresholdDb -40; ratio 10; attackMs 5; releaseMs 400; }
route music:out.1 duck:in.1;
route music:out.2 duck:in.2;
route doorbell:out.1 duck:key.1;      # the announcement drives the duck
route doorbell:out.1 zone:in2.1;      # and is mixed in over the ducked music
route duck:out.1 zone:in1.1;
route duck:out.2 zone:in1.2;
```

The code declares paths of no delay from `in` and, with `key`, from `key` to `out`, so the key's source is told the
latency downstream; the change version of `key` declares both again, or `in` alone.

### 4.6 `gate`

| Row | Kind | Default | Change |
|---|---|---|---|
| `thresholdDb` | decimal, -90 to 0, db taper | -60 | live, ramp 20 |
| `hysteresisDb` | decimal, 0 to 20 | 3 | live, step: it closes at `thresholdDb - hysteresisDb` |
| `rangeDb` | decimal, -90 to 0, `minIsSilence`, db taper | -90 | live, ramp 20 |
| `attackMs`, `holdMs`, `releaseMs` | decimal, 0.1 to 50, 0 to 2000 and 1 to 5000 | 1, 50, 200 | live, step |
| `link`, `key` | as `compressor`'s | `true`, `false` | as `compressor`'s |

It uses the same detector as `compressor`. Its gain moves between 0 dB and `rangeDb` with the attack and release, and
the hold keeps it open for a while after the level falls. It shows no open flag in v1, for the reason D16 gives.

### 4.7 `eq`

| Row | Kind | Default | Change |
|---|---|---|---|
| `bands` | whole number, 1 to 8 | 1 | live, step: the families' count row, read by `io.count`; a band added or removed crossfades over 20 ms between its output and its input |
| `type.N` | choice family by `bands`: `peak`, `lowShelf`, `highShelf`, `lowPass`, `highPass`, `notch`, `bandPass`, `allPass` | `peak` | live, step: the band runs the old and the new response for 20 ms and crossfades |
| `freqHz.N` | decimal family, 10 to 24000 Hz, log taper | 1000 | live, ramp 20 (on the logarithm, as a log taper ramps) |
| `gainDb.N` | decimal family, -24 to +24 dB | 0 | live, ramp 20 |
| `q.N` | decimal family, 0.1 to 24, log taper | 0.707 | live, ramp 20 |

Each band is a state-variable filter in its topology-preserving (TPT) form, one per channel, with the RBJ Audio EQ
Cookbook's responses (D10); the bands are the same on every channel, so a speaker of its own is an `eq` of its own (or
`channels 1`). The instance holds all 8 bands' state, so `bands` only enables them. While a frequency, gain or Q
ramps, the code recomputes the band's coefficients per piece of at most 32 frames from the ramped values, by the
built `forSegments`, and pays nothing once every view is steady. A step of `type.N` runs a second core for 20 ms,
seeded with the old core's two state variables (every TPT response is a mix of the same core's outputs, so the seed
is a warm start, not a burst) and crossfades from old to new by the step's `before`, `value` and `framesSince`, which
the channels keep across a swap. A step of `bands` crossfades the band in or out the same way. A frequency at or above
half the graph rate is clamped just below it and the `writer::rt` flag `clamped` says so, rather than failing the
node: a settings change must never stop the audio for a value the code can bound.

### 4.8 `crossover`

| Row | Kind | Default | Change |
|---|---|---|---|
| `freqHz` | decimal, 20 to 20000 Hz, log taper | 80 | live, ramp 20: both outputs' filters move together, so `low` plus `high` stays flat while it ramps |
| `slope` | choice: `lr2`, `lr4`, `lr8` (12, 24 and 48 dB per octave) | `lr4` | live, step: the new slope's filters start from rest and the code crossfades both outputs over 50 ms (D15) |

The banks are `in`, `low` and `high`, each with `channels` members, and it declares `in` to `low` and `in` to `high`.
Linkwitz-Riley: `low` plus `high` sums to an allpass, flat in magnitude. A frequency at or above half the graph rate
is clamped and flagged as `eq`'s is. A sub and its satellites:

```conf
node crossover xo { channels 2; freqHz 80; }
node mix sub { inputs 1; channels 1; }       # L and R lows fan into one input: the mono sub
route xo:low.1 sub:in1.1;
route xo:low.2 sub:in1.1;
route sub:out.1 motu:play.3;
route xo:high.1 motu:play.1;
route xo:high.2 motu:play.2;
```

### 4.9 `delay`

| Row | Kind | Default | Change |
|---|---|---|---|
| `ms.N` | decimal family by `channels`, 0 to 1000 | 0 | in place (D11) |

It delays each channel by the nearest whole frame. It declares `Latency{min, max}` on `in` to `out`, the smallest and
largest of its active channels' delays (D6). A change of delay changes that latency, which only a change version can
declare, so `ms.N` is in place rather than live. Each channel's line is sized for the row's maximum at the graph rate
when the channel is made (about 190 kB at 48 kHz) and kept by the instance with its write position (D12); the change
version swaps in a code that reads the same line from the new tap and crossfades from the old tap over 20 ms, and
declares the new latency at the commit point: no hold, no gap and no click (D11). A change of `channels` declares the
latency again, its smallest and largest taken over the new count.

### 4.10 `tone`

| Row | Kind | Default | Change |
|---|---|---|---|
| `freqHz` | decimal, 10 to 24000 Hz, log taper | 1000 | live, ramp 20: a glide on the logarithm |
| `levelDb` | decimal, -90 to 0 dBFS, `minIsSilence`, db taper | -20 | live, ramp 20 |
| `channels` | whole number, 1 to 64 | 1 | reshape in place |

The same sine on every channel, its phase the instance's, so a reshape or a glide never jumps it. A frequency at or
above half the graph rate is clamped and flagged as `eq`'s is, where the worked example today fails at configure. It
replaces the worked example (D17).

## 5. Shared DSP: the `ear_dsp` package

No type may link another ([architecture.md](../architecture.md#packages)), so the code the dynamics and filter types
share goes in a package below them, as `ear_mdns` sits below `sendspin` and `airplay` (D4). `cmake/NodeType.cmake`
refuses only the packages it lists, so a type may link `ear_dsp` with no change there.

| Target | Owns | Never |
|---|---|---|
| `ear_dsp` (`src/dsp`) | Realtime-safe building blocks, all `noexcept` and allocation-free after construction: dB and factor conversion (`gain_spec.hpp`'s two functions move here); `Svf` (a TPT state-variable filter with the RBJ responses, safe to retune per piece, its state readable to seed another); cascades; Linkwitz-Riley as cascaded Butterworth; `DelayLine` (fixed size, given at construction) and `TapCrossfade` (two read taps on it, crossfaded); `SlidingMin` (the limiter's lookahead); `PeakFollower` (attack and release coefficients from milliseconds at a `SampleRate`); `GainComputer` (threshold, ratio, soft knee); `EqualPowerFade`; `ChannelStates<T>` (D12) | A thread, a clock, PipeWire, or anything of ear's but `ear_core`'s `SampleRate` and `FrameClock` |

The rules that apply to it:

- **Any block size.** `block_size` can be anything from 1 to 2^32 - 1 ([graph-file.md](../graph-file.md#the-graph-block)),
  so no block may assume a power of two or a minimum length. State carries across blocks sample for sample.
- **Denormals are already flushed** on the data thread ([engine.md](../engine.md#denormals)), so a decaying filter or
  envelope needs no guard of its own.
- **Allocation happens on the main loop**: in `configure`, in a change version, or in a new code's `prepare`, never in
  `process` ([writing-a-node-type.md](../writing-a-node-type.md#the-change-version)).
- **Write every output sample**, as every type does. The harness's NaN fill catches a band or channel that was skipped.

**State in the instance (D12).** A code a change version swaps in starts afresh unless the type carries its state
into it, and a new code's `prepare` runs while the old code still plays, so it may not copy the old code's state. So
each type keeps its signal state (filter states, envelopes, delay lines and their write positions, crossfade weights)
in its instance, one block per channel in a `ChannelStates<T>` plus one for what the channels share (a linked
detector), and its code is a view of them. Only one code runs at a time (the swap is one invoke between two cycles),
so the new code carries on from the last sample the old one wrote. A reshape's change version makes blocks for the
added channels and hands the new code the kept ones; the removed channels' blocks are retired, not freed, since the
old code reads them until the swap, and freed at the start of the next change version or with the instance, by which
time the old code has been released ([architecture.md](../architecture.md#changes-in-place)).

## 6. Tests

They follow [testing.md](../testing.md)'s rules: event-gated, nothing skipped, audio checked in the tests. Each type is
tested through `TypeHarness`, its retunes through the harness's `live`, its changes in place and reshapes through the
harness's changes, and its declared latency through the harness's `workOut`. `ear_dsp` has its own unit tests. The
all-type tests (`test/nodes/`, with `live_rows_test.cpp`'s sweep of every live row) take each type through
`validSettings` in `test/nodes/all_types.hpp`.

| What | Proved by |
|---|---|
| `gain`: latency through it | The harness's plan carries `in` to `out` with no delay, and a sink behind it is told what lies upstream of `in` |
| `mix`: per-input level, master, an input of no members | Two DC inputs come out as the weighted sum. `inputs 3` has banks `in4` to `in8` with no members, and paths from `in1` to `in3` alone. 8 inputs of 64 channels run with every output written |
| `select`: crossfade | Two DC inputs at 1 and -1: the sum of squares of the weights stays 1 within 1e-6 across the fade, and a third step mid-fade fades from where it was. An `input` above `inputs` plays silence and `playing` says `none` |
| `limiter`: ceiling | White noise at +12 dB never goes above the ceiling on any sample, and the declared latency equals the lookahead's frames |
| `compressor`: static curve | Steady sines at levels across the knee come out on the computed curve within 0.1 dB. The `key` bank drives it while `in` is constant; `key` turned on and off while playing moves the gain with no step |
| `gate`: open, hold, close, hysteresis | A burst opens it, the hold keeps it open, silence closes it. A level between the two thresholds doesn't chatter |
| `eq`: each band type | The magnitude at f0 and at two other frequencies matches the analytic response of the cookbook's transfer function within 0.01 dB |
| `eq`: retuned while playing | A sine through a band swept by ramps from 20 Hz to 20 kHz, and its Q from 0.1 to 24, never steps by more than the steady response allows and never exceeds the larger of the two steady outputs by more than 0.1 dB; a band added, removed and its type changed each crossfade in 20 ms with no step |
| `crossover`: flat sum | `low` plus `high` for white noise has a flat magnitude within 0.01 dB at every slope, and each output is down 6 dB at the crossover frequency; a change of slope crossfades in 50 ms with no step |
| `delay`: exact frames | An impulse comes out at exactly `round(ms × rate / 1000)` frames on each channel, and the declared latency is `{min, max}` |
| `delay` and `limiter`: changed in place | A sine through a change of `ms.1` (and of `lookaheadMs`) stays continuous: no sample steps further than the 20 ms crossfade allows, the node goes `reconfiguring` and back to `running`, never `stopping`, and the declared latency moves at the commit point |
| Reshapes in place | `mix` from 2 inputs to 3 and back, `eq`, `compressor` and `delay` from 2 channels to 4 and back, and `compressor`'s `key`: the inputs and channels that stay play on sample for sample (their filter, envelope and line state carried, D12), never `stopping` |
| `tone` | Its sine at `freqHz` and `levelDb`, a glide with no phase jump, and the page's worked example equal to its files (D17) |
| End to end | A system test (step P16) runs a chain from `ear.conf` through the real ear and checks the WAV |

## 7. What it changes in the built system

When built: `docs/node-types.md` gains a section per type, a row in its ports table and its count of types;
`docs/architecture.md`'s packages table gains `ear_dsp` and the node types' row each type; `docs/engine.md`'s "no
shipped type does today" of `declareLatency` goes; `test/nodes/all_types.hpp` gains each type's valid settings;
`test/protocol/types.json` gains each type's schema and its new hash, regenerated from the real ear in the type's
commit ([control-port.md](../control-port.md#type-schemas)). The wire itself does not change: every kind and mark the
types use is already on it. The editor draws any type from its schema; it gains two things nothing in `web/` names a
type for: the `db` taper on ranges that end at 0 dB (D18) and families that share a count row drawn as one table
(D19). A type folder registers itself ([writing-a-node-type.md](../writing-a-node-type.md#layout-and-registration)),
so nothing else names it. The worked example becomes `tone`'s own files (D17).

## 8. Steps

Each step is one engineer's, in one or a few green commits, in this order; a step depends only on those it names.
Each type's step carries, in its own commit: the folder, its tests, its section in `docs/node-types.md` and its rows in
the tables section 7 names, `all_types.hpp`, `types.json` regenerated from the real ear, and this page trimmed of what
it built. The level tier comes first, as M1 asks, then the speaker types the MOTU rig needs, then dynamics. P5 and
P14 are the editor's (`make web-test` as well as `make test`), and neither changes the wire.

1. **P1, `gain` declares its latency path** (none before it). `Gain::configure` declares `in` to `out` with
   `Latency{0, 0}` (4.1, D13); its change version declares nothing, keeping it. A harness test: the plan carries the
   pair, and a peer's latency beyond `out` is told on `in`. `node-types.md#gain` says it; `engine.md`'s "no shipped
   type does today" goes. `fix(gain)`.
2. **P2, `ear_dsp`'s first blocks** (none). The package (`src/dsp`, `ear_dsp`, linking `ear_core` for `SampleRate`
   and `FrameClock` only) with dB and factor conversion (moved from `gain_spec.hpp`, `gain` linking `ear_dsp`),
   `DelayLine`, `TapCrossfade`, `EqualPowerFade` and `ChannelStates<T>` with its retired list (D12), each with unit
   tests at block sizes 1, 7, 256 and 1000; `architecture.md#packages` gains its row and its place in the dependency
   rules. Check first that a change version runs only after the last swap's old code was released, which D12's
   freeing relies on, and say where `architecture.md#changes-in-place` already does.
3. **P3, `mix`** (P2). 4.2: banks `in1`..`in8` and `out`, the paths of the active inputs redeclared by the change
   version of `inputs`, live levels and mutes, reshapes of `inputs` and `channels` in place; the tests in section 6,
   one at 8 inputs of 64 channels.
4. **P4, `select`** (P2). 4.3: `input` a live stepped choice, the weights in the instance, the equal-power fade from
   the current mix, `playing` a `writer::rt` choice; the crossfade test with a step mid-fade and a reshape mid-fade.
5. **P5, the editor's `db` taper to 0 dB** (none). D18 in `web/src/taper.ts` and its tests, and
   `editor.md#faders-and-knobs`'s taper table; a range from -60 exactly is drawn too, as the C++ allows.
6. **P6, `ear_dsp`'s filter** (P2). `Svf` in TPT form with the eight RBJ responses, its state read and seeded (D15),
   cascades and Linkwitz-Riley 2, 4 and 8; tests of the analytic magnitude within 0.01 dB, of a sweep under
   modulation per 32-frame piece with no burst, and of LR's flat sum.
7. **P7, `eq`** (P6). 4.7: `bands` a live stepped count row read by `io.count`, the four families, `forSegments`
   by 32, the type and band crossfades from `Stepped`'s `before`, `value` and `framesSince`, the `clamped` flag. Check
   first how the slots of members above a live count row's value behave, and say it in
   `writing-a-node-type.md#live-rows` if it does not already.
8. **P8, `crossover`** (P6). 4.8: banks `in`, `low` and `high` and both paths, the live ramped frequency moving both
   outputs together, the slope's 50 ms crossfade from rest.
9. **P9, `delay`** (P2). 4.9: lines and write positions in the instance, the change version of `ms.N` swapping in a
   code with the new taps and declaring `{min, max}`, a reshape declaring it again; the change-in-place test of
   section 6 (no step past the crossfade's bound, `reconfiguring` then `running`, the latency moved at the commit).
10. **P10, `ear_dsp`'s dynamics** (P2). `PeakFollower`, `GainComputer` with its soft knee, and `SlidingMin` over a
    lookahead of any length up to its size, with tests of the static curve and of attack and release times.
11. **P11, `limiter`** (P9, P10). 4.4: the lookahead line and its tap crossfade as `delay`'s, linked detection, the
    ceiling never passed on any sample, `lookaheadMs` in place with its latency.
12. **P12, `compressor`** (P10). 4.5: `key` a reshape in place adding the `key` bank and its path, the detector
    crossfading between banks over 20 ms from the new code's first block.
13. **P13, `gate`** (P12). 4.6: the compressor's detector and `key`, hold and hysteresis, `rangeDb` to silence.
14. **P14, the editor's family tables** (P3 or P7, to see it on a real type). D19 in `web/src/form.ts` and
    `components/SettingsForm.tsx`, from the schema's count rows alone; inactive members greyed as today; tests in
    `form.test.ts`; `editor.md#the-settings-form` says it.
15. **P15, `tone`** (P2). 4.10 as `src/nodes/tone`, and D17: `writing-a-node-type.md#worked-example-tone` shows its
    files, and `ear_doc_example_extract` (`test/doc_example.cmake`) checks each fenced block equal to its file rather
    than compiling a copy; the example's prose about refusing at configure becomes the clamp.
16. **P16, a chain through the real ear** (P3, P7, P8, P9, P11). A system test: `white` through `eq`, `crossover`,
    `delay` and `limiter` into a `file` node, retuned by `node.set` and a gesture, `ms.1` changed in place and
    `channels` reshaped while it records, the WAV checked continuous and under the ceiling, the records in order.
17. **P17, delete this page** (all). With its row in `docs/design/README.md`, once every type is built and its
    lasting parts are in the library docs; open question 1, if still open, moves to the page that designs the meter.

## 9. Decisions taken, and the owner's answers

**Decisions this page takes (the designer's, open to the owner's veto):**

| # | Decision | Why |
|---|---|---|
| D1 | No `sum`, `split`, `matrix` or `meter` type | Routes and port meters already do these jobs (section 2) |
| D2 | Mute is a row of `gain` and `mix`, not a type. "Boost" is `gain`'s and `mix`'s range and `eq`'s shelf | One type per job. Each would be a `gain` with one row |
| D3 | `mix` and `select` declare a fixed `in1` to `in8`, and the unused ones have no members | A spec's banks are fixed at compile time. Banks with no members are already legal. One bank per input keeps routes readable (`zone:in2.1`) |
| D4 | Shared DSP lives in a new `ear_dsp` package below the node types | No type links another. `ear_mdns` already sets the precedent |
| D5 | Dynamics are linked across channels by default | A stereo image must not shift when one side peaks |
| D6 | A limiter's lookahead and a delay's delay are declared latency on `in` to `out` | Both really hold audio, and sinks and sources downstream stamp and buffer by declared latency ([engine.md](../engine.md#latency-per-bank-pair)) |
| D7 | A live boolean ramps from 0 to 1 over its ramp, and the code multiplies by it. Built in slice 6 ([writing-a-node-type.md](../writing-a-node-type.md#live-rows)) | Mute and polarity must be click-free toggles, and a toggle is a boolean in the editor, not a fader |
| D8 | A sidechain is a `key` input bank that a boolean row adds, a reshape in place | A key needs its own routes, and a bank is what routes name. A live row never changes the ports, so `key` is in place, not live |
| D9 | No row restarts its node: each is live, in place, or a reshape in place | M3. A restart stops the audio for a change the code can make while it plays. None of these types has a companion, the one reason a reshape still restarts |
| D10 | Filters (`eq`, `crossover`) are TPT state-variable filters with the cookbook's responses, retuned per piece of at most 32 frames while a parameter ramps (`forSegments`) | A direct-form biquad whose coefficients move can burst; a TPT filter stays stable and smooth under modulation, with the same steady response |
| D11 | A change of delay (`delay`'s `ms.N`, `limiter`'s `lookaheadMs`) is in place: a line sized for the maximum, kept by the instance, read by a new code from a new tap that crossfades from the old over 20 ms, the new latency declared at the commit point | Only a change version declares latency (the built rule 3 of the change marks); the crossfade avoids the click a jumping tap makes |
| D12 | Each type's signal state lives in its instance, per channel (`ChannelStates<T>`), and its code is a view of it; removed channels' blocks are retired until the next change version | A swapped-in code otherwise starts afresh, and its `prepare` may not read what the old code is using. So a change in place or a reshape keeps every kept channel's filters, envelopes and lines sample for sample |
| D13 | Every processing type declares a path from each input bank to each output bank, with no delay unless it holds audio; `gain` too | Without a path a code is a latency barrier: a sink behind it stamps too late and a source before it is told no playback latency. A change version that declares any path replaces the plan, so it declares every path again |
| D14 | `select`'s `input` is a choice of `none` and the bank names; one above `inputs` plays as `none`, and the `playing` field says what sounds | A choice reads as its bank in `ear.conf` and draws as a select. Refusing it would make lowering `inputs` refuse a file, which a family member above its count never does |
| D15 | `eq`'s change of `type.N` seeds the new core with the old core's state and crossfades 20 ms; `crossover`'s change of `slope` starts the new filters from rest and crossfades 50 ms | A TPT band's responses share one core's state, so the seed is a warm start. Cascades of different orders share none, and a filter started from rest needs longer before it is faded fully in; slope changes are rare |
| D16 | No gain-reduction field (`limiter`, `compressor`) and no open flag (`gate`) in v1 | A value that moves every block would write a status record each time it changes on standard output and to every client, and trip `ear.status-flapping` (10 changes in 10 s by default): status is for facts, not meters. Owner question 1 |
| D17 | `tone` replaces the worked example: `writing-a-node-type.md`'s example becomes `src/nodes/tone`'s files, and the doc check holds each fenced block equal to its file instead of compiling an extract | Two types named `tone` cannot share one build, and the example today teaches `.restarts("tone has no change in place yet")`, which M3 retires; the real type teaches live rows, a reshape's change version and D12 |
| D18 | The editor draws the `db` taper on a range that ends at 0 dB (from -60 or lower), with the curve's points up to the range's top stretched over the whole travel | The C++ allows a `db` taper from -60 to 0 and the editor draws it only above 0 today (`taper.ts`), so every threshold and `tone`'s level would be a linear fader |
| D19 | The editor draws families that share a count row as one table, a row per member (`eq`'s band: type, frequency, gain, Q; `mix`'s input: level, mute; `gain`'s channel: trim, invert) | Four lists of eight that the eye must line up by number are no way to set a band; the schema already says each family's count row, so nothing names a type |

**The owner's answers (2026-11-24 and 2026-11-25):**

| # | Question | Answer |
|---|---|---|
| Q1 | Should `gain` be built now restart-only, or wait for slice 6? | Wait for slice 6 (M2). It did, and is built |
| Q2 | Is 8 the right cap on `mix` and `select` inputs? | 8, as recommended. More inputs means a second `mix` feeding the first |
| Q3 | Should `limiter` detect true peaks (4× oversampled, ITU-R BS.1770) rather than sample peaks? | No preference; the designer's choice stands: sample peaks in v1. True peaks matter for lossy re-encoding (`sendspin` out), and wait for a user |
| Q4 | Should `eq`'s `freqHz`, `gainDb` and `q` be live? | All of them, and every other adjustment too: restarts must be justified (M3, D9, D10) |
| Q5 | Should `crossover` be three-way natively? | No, as recommended. Chaining two is exact for Linkwitz-Riley once the low band gets a matching allpass, which is an `eq` band (`allPass`) |

**Open for the owner:**

1. A gain-reduction readout for `limiter` and `compressor` (and an open light for `gate`) needs a channel the framework
   lacks: a type's own meter, carried like a port's level on the levels bell, not as status. Recommendation: ship v1
   without it (D16) and design the meter as its own small slice when a readout is wanted.
