# Processing nodes: level, dynamics, tone and speaker management

Status: designed against what slices 3d, 5 and 6 built; not built but for `gain` (section 4.1). The owner answered its
questions on 2026-11-24, 2026-11-25 and 2026-11-29 (section 9): every adjustment is live and a restart must be
justified, and the dynamics types' readouts (gain reduction, a gate's open light) are in this set, as the type meters
of section 4.11, which patchbay draws (P5a waits on the patchbay release that has them, 4.11). It sets out the catalogue of processing node types (transforms, in [the timing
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
| M4 | Asked whether the gain-reduction readout for `limiter` and `compressor`, and the open light for `gate`, are in this set or a later slice: "In this set" | 2026-11-29 | The type meters (4.11): computed by the code on the realtime thread and carried with the port levels, never as status (D16, D23 to D26), built by P2a and P5a and shown by each dynamics type's step |
| M5 | Asked who draws the type meters' bar and lamp in the editor, patchbay or ear: "Patchbay adds them" | 2026-11-29 | Patchbay gains the reduction meter, the lamp, a meter row in the node box and its size (4.11's request to patchbay); P5a uses the patchbay release that has them and waits for it, and ear draws neither itself (D26) |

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
| A time constant, a knee, a hysteresis, a link | `.live(setting::step)`: the dynamics types smooth their gain after the gain computer (D20), so a step of what feeds the computer is smoothed like any change of level; the limiter crossfades its `link` (4.4) | `attackMs`, `holdMs`, `releaseMs`, `kneeDb`, `hysteresisDb`, `link`, `fadeMs` |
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
instance, not the code (D12), so a code a change or a reshape swaps in carries on sample for sample, and a start after
a stop begins from rest (section 5). `gain`'s `clipping` latch is not signal state, but it moves to the instance too
(4.1), so a reshape keeps it.

**A fade in flight finishes first (D21).** A crossfade a code runs from a state the instance keeps (a delay's taps, an
`eq` band's type) is never cut short: a newer target that arrives while one runs, by a step or by a code a commit
swaps in, waits in the instance until the fade ends and then fades from there, the latest target winning. So at most
two taps or two cores sound at once, and a step in the middle of a fade never jumps from a half-faded mix. A fade
whose weights are themselves the state (`select`'s inputs, `eq`'s band weights, `crossover`'s slopes) instead turns
around from where it is. Either way the fade's progress is the instance's, never `Stepped`'s `before` and
`framesSince`, which restart on a second edge ([writing-a-node-type.md](../writing-a-node-type.md#live-rows)).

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
configuration's, and `in` and `out` are the same banks at any channel count.

Its `clipping` latch is `GainCode`'s `latched` member today, and the change version makes a new `GainCode{}`, so a
reshape of `channels` clears `clipping` though nothing reset it. P1 moves the latch to the instance, read and written
by the code that plays (only one code runs at a time), so only `reset-clip` clears it; a stop and a start keep it, as
they keep the configuration. Nothing else is to be added.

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
| `fadeMs` | whole number, 0 to 2000 | 50 | live, step: the next crossfade takes it; one in flight finishes at its own. 0 is a cut at the step's first frame: the code sets the weights and computes no fade rate, so nothing divides by it |

The banks are as `mix`'s, and the paths too. `input` is a choice of the bank names (D14), so `ear.conf` reads
`input in2;`, a client draws a select, and `none` is silence. An input above `inputs` plays as `none` rather than
refusing the edit, as a family member above its count is kept inactive, so lowering `inputs` past the selected one
never refuses a file; the status field `playing` (a `writer::rt` choice of the same names) says what sounds: the
input the latest step fades to, from the step's block on, so it changes once per step and never while a fade runs.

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
| `link` | boolean | `true` | live, step: the applied gain crossfades from the old envelope to the new over 20 ms |

It detects sample peaks (Q3). With `link`, it detects across every channel and applies one gain to all of them, so a
stereo image never shifts (D5). Gain falls to its target within the lookahead (a sliding minimum of the needed gain
over the lookahead, then a ramp down that reaches it by the time the peak plays), so no output sample goes above the
ceiling; with no lookahead the gain falls in the sample itself. It recovers with a one-pole release. The needed gain
of a sample is worked out when it enters the line, L frames before it plays, so while `ceilingDb` ramps it uses the
lower of the ceiling's current value and its target (`Smoothed::target()`): the ceiling at the time it plays is never
lower. The lookahead is declared as the latency on `in` to `out` (D6). The delay line is sized for 20 ms when the
node is configured and kept by the instance, so a change of lookahead only moves the read tap, with `delay`'s
crossfade, and declares the new latency at the commit point (D11). Its type meter `reduction` (4.11, max 40 dB) is
the applied gain's reduction, `−20·log10 g` of the gain the output gets (the lower of the two envelopes while a tap
fade runs, the crossfaded gain while `link` steps), the block's largest across its channels.

*The ceiling across a change of lookahead.* While the tap crossfade runs, the output mixes `x[t−L1]` and `x[t−L2]`,
and an envelope timed to one tap lets a peak through the other: one reaching the shorter tap first plays before the
ramp completes, and a change to 0 ms has no lookahead at all. So the instance runs one envelope per sounding tap,
each a sliding minimum and ramp timed to its own tap, and the applied gain is the lower of the two until the fade
ends. The new tap's envelope is primed on the new code's first block from the line, which already holds every
sample that tap will play next (a scan of at most the 20 ms line, bounded). The tap crossfade is linear, its two
weights summing to 1, so `|g·(a·x1 + b·x2)| ≤ a·c + b·c = c` when `g` meets the ceiling for each tap's sample. A
second change within the fade waits for it (a fade in flight finishes first, section 4), so there are never more than
two taps or two envelopes. `link` keeps the linked and each channel's envelope running at all times, and a step of
it crossfades the applied gain linearly from one to the other over 20 ms: each meets the ceiling, so their linear
mix does.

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

It is a feed-forward compressor in dB with its smoothing in the gain domain, after the gain computer (D20; Giannoulis,
Massberg and Reiss's decoupled peak smoothing of the gain reduction): the level is the sample's `20·log10|x|` (with
`link`, of the largest across the channels), the gain computer maps it through the threshold, ratio and soft knee to a
gain reduction, and a peak follower with separate attack and release smooths that reduction before makeup. So a step
of `kneeDb` or `link`, or a threshold or ratio that moves, moves the computed reduction, and the follower takes it at
the attack and release like any change of level: no step reaches the output. The threshold's and ratio's ramps are
kept anyway, as cheap. The follower's state is the instance's (D12). Its type meter `reduction` (4.11, max 40 dB) is
the follower's smoothed reduction, what the output gets before makeup (makeup is not reduction), the block's largest
across its channels; a duck shows its depth there.

With `key`, the level is read from the `key` bank instead of `in`. A change of `key` gives a new code, which reads
the level from the new bank from its first block; there is no crossfade of the detector's input, since turning `key`
off removes the `key` bank at the swap and the new code has no key ports to fade from. The gain follower carries the
switch: the reduction moves no faster than the attack and release allow. Turning `key` on, the new bank reads zeros
until its routes link, so the level falls to silence first and the gain releases toward no reduction at `releaseMs`,
until the key's signal arrives and the attack takes it down again. That is a duck:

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

It reads its level as `compressor` does (`link`, `key`), but through a fixed peak hold: the largest `|x|` over the last
20 ms (`SlidingMin` run on `−|x|`), so a sine of 50 Hz or above never falls between its peaks and chatters. That level
opens it above `thresholdDb` and closes it below `thresholdDb - hysteresisDb`, and the hold keeps it open for
`holdMs` after the level falls. `attackMs` and `releaseMs` are the gain's, not the detector's: the gain moves between
0 dB and `rangeDb` in the gain domain with them (D20), so a step of `hysteresisDb` or `link` that opens or closes the
gate moves the gain at the attack or release, never at once. It has two type meters (4.11): `reduction` (max 90 dB),
the gain's distance below 0 dB as it moves (a settled closed gate reads `−rangeDb`, and `rangeDb -90`, silence, reads
90), and the light `open`, the detector's state with its hold, on for a block in which any channel's gate was open, so
the light says what the threshold decided and the bar what the gain is doing.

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
`channels 1`). The instance holds all 8 bands' state, so `bands` only enables them. `bandPass` is the cookbook's
constant 0 dB peak gain form, `H(s) = (s/Q) / (s² + s/Q + 1)`.

*The families above `bands`.* `bands` is live, so the families' count row is live, and the built framework then holds
no member: `SettingsTable::familyCounts` leaves the count at 0 for a family whose count row is live, and
`ErasedSpecCode::bind` marks members idle only where that count is above 0 (`type_spec.hpp`). So every member of the
four families ramps and steps whatever `bands` holds, and a band enabled later plays the value its row has reached.
`writing-a-node-type.md#live-rows` says only "above the count its code was made with", which reads ambiguously for a
live count row; P7 says it there.

*Retunes.* While a frequency, gain or Q ramps, the code recomputes the band's coefficients per piece of at most 32
frames from the ramped values, by the built `forSegments`, and pays nothing once every view is steady. It passes
`forSegments` only the views of bands whose weight is above 0, so a band that is off and ramping cuts no pieces.

*Bands in and out.* Each band has a weight in the instance, from 0 (its output is its input) to 1, which moves toward
1 while the band's index is below `io.count` and toward 0 otherwise, at a full travel per 20 ms: a step of `bands`
in the middle of a fade turns the weight around from where it is, and `bands 3 → 5 → 2` never jumps. A band not
processed keeps whatever state it held when it was last on, possibly minutes old, so a band whose weight leaves 0 is
reset to rest first; its start-up transient is faded in from nothing.

*Type changes.* A step of `type.N` runs a second core for 20 ms, seeded with the old core's two state variables
(every TPT response is a mix of a core's outputs, so the seed is a warm start, not a burst), and crossfades from old
to new. The fade's weight, both cores and the type waiting are the instance's: a step while one runs waits for it to
end, the latest winning (a fade in flight finishes first, section 4), so `peak → lowShelf → highPass` within 20 ms
fades peak to lowShelf, then lowShelf to highPass, and never cuts from a half-faded mix.

*Clamping.* A frequency at or above half the graph rate is clamped just below it and the `writer::rt` flag `clamped`
says so, rather than failing the node: a settings change must never stop the audio for a value the code can bound.
`clamped` is worked out from each active band's row target (`Smoothed::target()`), not its ramped frames, so it changes
only when a value set crosses the bound, never during a ramp. A gesture dragged back and forth across half the graph
rate does change it at each crossing; that is a fact changing, set by a hand, and not latched: a latch would say
`clamped` of a band no longer clamped.

### 4.8 `crossover`

| Row | Kind | Default | Change |
|---|---|---|---|
| `freqHz` | decimal, 20 to 20000 Hz, log taper | 80 | live, ramp 20: both outputs' filters move together, so `low` plus `high` stays flat while it ramps |
| `slope` | choice: `lr2`, `lr4`, `lr8` (12, 24 and 48 dB per octave) | `lr4` | live, step: all three slopes' cascades always run, and the code crossfades both outputs to the new slope over 50 ms (D15) |

The banks are `in`, `low` and `high`, each with `channels` members, and it declares `in` to `low` and `in` to `high`.
Linkwitz-Riley: `low` plus `high` sums to an allpass, flat in magnitude, at every slope. That needs `high` inverted at
`lr2` (D22): LR2 is a first-order Butterworth squared, whose in-phase sum `(1 + s²)/(1 + s)²` has a notch at the
crossover frequency; only `low − high`, `(1 − s)/(1 + s)`, is allpass. So at `lr2` the `high` output is the high-pass
negated, and `node-types.md` says so; `lr4` and `lr8` are in phase. A frequency at or above half the graph rate is
clamped and flagged as `eq`'s is.

*A change of slope.* The instance runs all three slopes' cascades on every channel at all times (at most 4 second-order
sections per output for `lr8`, 2 for `lr4`, 2 first-order for `lr2`), so the slope faded to has been running and
carries no start-up transient. Each slope has a weight in the instance, the target's moving to 1 and the others to 0
over 50 ms, and a step mid-fade turns them around from where they are. The fade still mixes filters of different
phase near the crossover frequency (LR2 against LR4 is 90° apart at it, LR4 against LR8 180°), so mid-fade each
output dips there, to a null between `lr4` and `lr8`, for a few milliseconds in a narrow band around it. That dip is
accepted: a change of slope is rare, and a restart would be a gap of the whole signal. Section 6 bounds it.

A three-way split is two crossovers chained, the second splitting the first's `high`. It is exact when the first's
`low` is given the second's phase by allpass `eq` bands at the second's frequency: one `allPass` band of Q 0.707 for
`lr4`, two of Q 0.541 and 1.307 for `lr8` (an RBJ `allPass` is second order). `lr2` needs a first-order allpass, which
`eq` doesn't offer, so a three-way chain at `lr2` is not exact. A sub and its satellites:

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
version swaps in a code that reads the same line from the new tap and crossfades linearly from the old tap over
20 ms, and declares the new latency at the commit point: no hold, no gap and no click (D11). The crossfade's taps,
weight and waiting tap are the instance's, beside the line: a second change of `ms.N` that commits while a fade runs
(a script or an editor can commit, change, prepare and swap within a few milliseconds) waits for the fade to end and
then fades from that tap to its own (a fade in flight finishes first, section 4), so `TapCrossfade` never needs more
than two taps. For those few milliseconds the declared latency is the new one while the old tap still sounds, as it
is through any fade. A change of `channels` declares the latency again, its smallest and largest taken over the new
count.

### 4.10 `tone`

| Row | Kind | Default | Change |
|---|---|---|---|
| `freqHz` | decimal, 10 to 24000 Hz, log taper | 1000 | live, ramp 20: a glide on the logarithm |
| `levelDb` | decimal, -90 to 0 dBFS, `minIsSilence`, db taper | -20 | live, ramp 20 |
| `channels` | whole number, 1 to 64 | 1 | reshape in place |

The same sine on every channel, its phase the instance's, so a reshape or a glide never jumps it. A frequency at or
above half the graph rate is clamped and flagged as `eq`'s is, where the worked example today fails at configure. It
replaces the worked example (D17).

### 4.11 Type meters (a framework piece, not a type)

The owner wants the dynamics readouts in this set (M4). A **type meter** is a value a type's code computes on the
realtime thread every block, which the control port carries with the port levels in the same `levels` notification
and window ([control-port.md](../control-port.md#levels)), 30 a second, and never as status (D16): a status field that
moves every block writes a record each time it changes, on standard output and to every client, and trips
`ear.status-flapping`. A meter writes no record, is never on standard output, and nothing latches it.

*Declared in the spec.* Two kinds (D23), each with a camelCase name and a help line, in a `MeterTable` that
`TypeSpec` gains as `.meters` (empty by default; at most 8, distinct names, checked at compile time as the status table
is):

| Kind | Declared | The code writes, per block | A window's reading | On the wire |
|---|---|---|---|---|
| `reduction` | `meter::reduction<"reduction">(40.0).help(...)`: its `max` in dB, 1 to 120 | `io.meter<m>(db)`: the block's largest gain reduction, in dB, 0 or more | The largest written in the window, 0 to `max` | A number, dB to 1 decimal |
| `light` | `meter::light<"open">().help(...)` | `io.meter<m>(on)`: whether it was on in the block | On when it was on in any block of the window | `true` or `false` |

A meter is the node's, not a channel's (D24): with `link` off, a `reduction` reads the most any channel reduced and a
light is on when any channel's is. A per-channel meter would be an indexed meter, which waits for a user. A code
writes every meter in every block it runs, as it writes every output sample, and `TypeHarness` fails a block that
left one unwritten. A meter is a display, so the framework clamps a value outside its range rather than failing the
node, as a status field's broken value does ([writing-a-node-type.md](../writing-a-node-type.md#status-fields)). It
clamps in `io.meter`, before the fold, never at the read: a value that is not finite (NaN or an infinity) folds as
`max`, a negative one as 0, and one above `max` as `max`. So the fold only ever holds a number from 0 to `max`, and its
max is never `std::max` with a NaN, whose answer depends on the order of its arguments (a NaN would be lost or would
stick for the window).

*A pass-through has none.* A pass-through code never runs a `process`, so it never calls `io.meter`: a spec whose
`.meters` is not empty refuses a `configure` or change version that answers with `passThrough(...)` at compile time, as
a spec with `rt` status fields or log codes already does (`src/core/tests/compile_fail/realtime_bad.cpp`'s
`pass_through_with_rt`). Without it a type that declares a meter and answers with a pass-through would build and read
"no reading" forever, and the harness's check that every meter is written would never run.

*On the realtime thread, wait-free.* Each meter's fold, a float and a written bit, lives in the configuration's
realtime channels ([architecture.md](../architecture.md#the-realtime-channels)), so a code a change swaps in during a
window carries the fold on, and a restart's new configuration starts from none. `io.meter` folds into it (a max or an
or) and the block reads it, both on the one data loop within one `process` callback (the code's `process`, then the
block's publish), so the fold needs no atomic, lock or allocation. `AudioCode` gains `takeMeters(std::span<MeterReading>)
noexcept`, a no-op by default (a pass-through has no meters); `ErasedSpecCode` forwards it to its channels, which
hand over each meter's fold and written bit and clear both. The port block calls it in `publish`, in the cycle that
crosses the window's end, and writes the readings into the same mailbox slot as its ports' levels (`LevelWindow`
gains them, sized when the block is made), so a node's meters and its ports' levels are always one window
([engine.md](../engine.md#levels)). `PortBlockFactory::make` takes the type's meter declarations (names and kinds,
from its spec through its `NodeType`), and `NodeLevels` gains `meters` (`MeterLevel`: a name, a kind and a value).

*A drive starts the fold afresh.* A stop and a start keep the configuration, and so its channels and their fold
([architecture.md](../architecture.md#the-realtime-channels): the snap), and a stop usually lands partway through a
window, after the code folded part of it. So the code's side clears every meter's fold and written bit when it sees
the snap epoch move, in the first block of each drive (its first, and a start after a stop), before that block's
`process`: `ErasedSpecCode` loads the generation word in every block when its spec has live members or meters (one
acquire load, as the advance already does for live members), not only for live members. The epoch never moves before a
swap, so a code a change swaps in still carries the fold on. Without the clear, a `gate` stopped while open would read
`open` in the first window after it starts again closed.

*One window in the mailbox.* `LevelMailbox` is a triple buffer whose every publish also carries the block's window
before it (`PublishedLevels.previous`, copied from `last_`), and `FilterPortBlocks::latestLevels` takes that previous
window from every block whose latest is newer than the snapshot's, so one snapshot is one window across blocks. The
meters ride in the same three places as the ports' levels: `LevelWindow` gains the readings (a value and a reading bit
per meter), the `LevelMailbox` constructor sizes them in `latest`, `previous` and `last_` for the block's meter count,
and `publish` copies `last_`'s readings into `previous` and the new ones into `last_` as it does the levels. A snapshot
that takes a block's previous window so takes that window's meters, never the newer window's or none.

*No reading.* A window has a reading of a meter only when, at the window's end, a code is in the block and the fold's
written bit is set. So a window whose end finds the block silent has none: one in which no code ran (a stop's silence),
and also one in which the code ran for part of the window before a stop. The block calls `takeMeters` only through the
code in it at the boundary (the code a stop released is not the block's to call), and the fold that partial window
collected is cleared by the next drive's snap. A meter is a display, and a stopped node reads "no reading" from the
first window that ends while it is silent.

*On the wire: the feature `meters` (D25).* Additive, as slices 5 and 6 grew it
([control-port.md](../control-port.md#protocol-and-features)):

- `graph.get`'s `features` gains `meters`.
- Each type schema gains `meters` ([control-port.md](../control-port.md#type-schemas)), in declaration order, `[]` for
  a type with none: `{"name", "kind", "help"}`, and a `reduction`'s `max` in dB. `kind` is open: a client draws a
  kind it does not know as its name and its value in text.
- Each `levels` notification gains `meters`: by node, then by meter name, each reading of the window. A node with no
  reading (silent at the window's end, gone, or a type with none) is absent, and `meters` is `{}` when no node has
  one. A snapshot is complete, so a meter missing from it reads "no reading", never its last value. A reading a
  client's schema does not declare is ignored.
- `control-port.md#protocol-and-features` says it in two places: the feature's paragraph says what `meters` adds (each
  schema's `meters` and the `levels` notification's `meters`), and **Every enum is open** gains a meter's `kind`.
  `web/src/protocol.ts`'s `TypeSchema` has `meters?: MeterSchema[]`, optional as `status`, `events` and `actions` are
  under their features, and the `levels` notification's `meters` is optional too, so an ear without the feature reads
  as no meters.

```json
{"jsonrpc":"2.0","method":"levels","params":{"nodes":{"bus":{"in.1":[0.9991,0.5779],"out.1":[0.8913,0.4102]}},"meters":{"bus":{"reduction":4.2},"door":{"reduction":90,"open":false}}}}
```

The fixtures and expectations it touches, in the wire's one commit (P2a). The meters go on the existing test type
`rows` (`src/control/tests/type_schemas_test.cpp`'s `rows::spec`, whose code is never run there), not on a second test
type: one meter of each kind, so `rows.json` stays one schema and the editor's tests draw them from it before any built
type has one. So: every fixture whose Graph lists the features gains `meters` (16, as `gestures` did); `rows.json`'s
`rows` schema gains its two meters; `levels.json` gains a node `probe` of type `rows`, with a reading of each kind in
one window and none in the next (stopped), and `"meters": {}` on the messages before it; `types.json`, regenerated from
the real ear, every schema's `"meters": []` and its new hash; `unknown-values.json` a meter kind and a reading a client
does not know. Every whole schema written inline in a test gains `"meters": []` (`type_schemas_test.cpp`'s `every`
case, which compares the whole schema); a test that checks one field (`schema["status"]`) and `web/`'s inline schemas,
whose `meters` is optional, need nothing. No other fixture: a meter makes no record, event or change.

*In the editor (P5a, D26).* Drawn from the schema alone, nothing naming a type: each meter is a row of the node box
below every port row, its name toward the left and its reading where a port row's meter is. Patchbay stacks a box's
ports (its inputs' rows, then its outputs', each the box's width: [editor.md](../editor.md#the-node-box) once master's
#34 is merged), so the meter rows come after the last output row and before the box's line and footer, and never sit
beside an input, however many inputs a node has (`compressor` with `key` on, `mix`). A `reduction` is a bar
hanging from its right end (0 dB) toward the left over 0 to `max` on a linear dB scale, with its largest held 1.5 s
as the level meter's peak is; a `light` is a lamp, `--pb-ok` while on, `--pb-quiet` while off; a meter with no
reading draws its row empty and muted. The tooltip and the inspector say the reading in words ("reduction 4.2 dB",
"open", "closed", "no reading"). `layout.ts`'s box size counts the meter rows. The level store keeps the readings
with the levels, its listeners per node and meter as per port, so a reading redraws its row alone, and a closed
connection clears them with the levels. Patchbay draws the bar, the lamp and the meter rows (M5): `EarNode.tsx` hands
NodeBox a meter row per declared meter, and the box's height is patchbay's `nodeBoxSize` given the meter count, so
`layout.ts` adds nothing of its own. ear gives the words (the tooltip's and the inspector's, as `meters.ts` does for
the level meter) and the readings through the level store; nothing of the drawing is ear's.

*What patchbay must provide (the request to patchbay's maintainer, M5).* None of it exists in patchbay 0.14.0, whose
`Meter` draws only a dBFS level from a floor up to 0 and whose NodeBox has no row but its ports'. P5a waits on the
patchbay release that has all four, and takes it by the `build(deps)` bump that pins it:

> **Type meters for `@mcurcio/patchbay/graph`** (asked by ear, 2026-11-29). ear's processing types report a value
> per node, 30 times a second, beside the port levels: a gain reduction in dB and an on/off light. ear wants patchbay
> to draw them, from patchbay's tokens, painted outside React as `Meter` is. Four additions:
>
> 1. **`ReductionMeter`**, a bar that fills from its right end (0 dB of reduction) toward the left over a linear dB
>    scale from 0 to `max`. Props, as `Meter`'s where they share a name: `subscribe: LiveSubscribe`; `read: () =>
>    number | null`, the reduction in dB, or `null` for no reading (patchbay draws a value clamped to 0 to `max`; ear
>    sends none outside it);
>    `max: number`, dB at the bar's full end (1 to 120); `holdMs?: number`, how long a tick holds the largest
>    reduction (1500 by default, as `Meter`'s peak), `fallDbPerS?: number`, how fast it then falls toward the current
>    reading (20 by default); `label?: string`, the accessible name, the numbers never announced; `labels?:
>    Partial<ReductionMeterLabels>` with `name` ("Reduction") and `title: (db: number | null) => string` (by default
>    "reduction 4.2 dB" with `formatMeterDb`'s decimal, and "no reading" for `null`), the tooltip refreshed at most
>    every `meterTitleEveryMs`; `ref?: Ref<MeterHandle>`, whose `reset()` empties the bar and forgets the hold.
>    Drawn on `--pb-sunken` (the track), a new token `--pb-meter-reduction` (the bar; light and dark values and
>    contrast held by patchbay's tokens test, as the other meter tokens) and `--pb-meter-peak` (the hold tick); with
>    no reading the track alone, muted (as a disabled box's words). The same height and track as `Meter`'s, so the
>    two line up in one box. `orientation` as `Meter`'s if it costs nothing; ear uses horizontal only.
> 2. **`Lamp`**, a round light. Props: `subscribe: LiveSubscribe`; `read: () => boolean | null` (`null` is no
>    reading); `label?: string`; `labels?: Partial<LampLabels>` with `name` ("Light") and `title: (on: boolean |
>    null) => string` (by default "on", "off", "no reading"; ear passes "open", "closed", "no reading");
>    `ref?: Ref<MeterHandle>`, whose `reset()` draws no reading. On is `--pb-ok`, off `--pb-quiet`, no reading an
>    empty `--pb-line` outline, muted. Its state is never colour alone: the tooltip says it, and the accessible name
>    with `aria-` state says on, off or no reading (a lamp is a state, not a number, so its state is announced).
>    Sized to sit in the same slot as a `Meter`, aligned to the slot's end.
> 3. **`MeterRow`**, a row of a node box that is not a port: no handle, the box's width, `NODE_ROW` high, its label
>    toward the left (as an input's port name sits) and a `trailing` slot at exactly the place and width of
>    `PortRow`'s trailing slot, so a `ReductionMeter` or `Lamp` there lines up with the port meters above it. Props:
>    `id: string`, `label: ReactNode`, `trailing?: ReactNode`, `muted?: boolean`.
> 4. **NodeBox's meter rows and their size.** `NodeBoxProps` gains `meters?: readonly MeterRowSpec[]` (`MeterRow`'s
>    props, keyed by `id`), drawn after every port row (after the outputs when `stacked`, after both columns when
>    `side-by-side`) and before the footer, inside the ports' padding (`NODE_PAD` above the first row and below the
>    last, ports and meter rows together). `NodeBoxShape` gains `meters?: number` (0 by default), and `nodeBoxSize`
>    adds `NODE_ROW` per meter row, with the padding when there are ports or meter rows, so layout code sizes a box
>    with meters by the one formula; its geometry test covers a box with meter rows and no ports.
>
> Each documented on patchbay's graph page beside `Meter` and `NodeBox`, and the new token on its tokens page.

## 5. Shared DSP: the `ear_dsp` package

No type may link another ([architecture.md](../architecture.md#packages)), so the code the dynamics and filter types
share goes in a package below them, as `ear_mdns` sits below `sendspin` and `airplay` (D4). `cmake/NodeType.cmake`
refuses only the packages it lists, so a type may link `ear_dsp` with no change there.

| Target | Owns | Never |
|---|---|---|
| `ear_dsp` (`src/dsp`) | Realtime-safe building blocks, all `noexcept` and allocation-free after construction: dB and factor conversion (`gain_spec.hpp`'s two functions move here); `Svf` (a TPT state-variable filter with the RBJ responses, safe to retune per piece, its state readable to seed another); cascades; Linkwitz-Riley as cascaded Butterworth; `DelayLine` (fixed size, given at construction) and `TapCrossfade` (two read taps on it, crossfaded linearly, and the tap waiting while a fade runs: section 4); `SlidingMin` (the limiter's lookahead, and on `−|x|` the gate's peak hold); `PeakFollower` (attack and release coefficients from milliseconds at a `SampleRate`, run on a gain reduction in dB: D20); `GainComputer` (threshold, ratio, soft knee); `EqualPowerFade`; `ChannelStates<T>`, its blocks owned jointly by the instance and the codes that view them, its pending set, and the count of prepared codes that tells a start from a change (D12) | A thread, a clock, PipeWire, or anything of ear's but `ear_core`'s `SampleRate` and `FrameClock` |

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
added channels and hands the new code the kept ones.

*A block lives as long as the codes that view it.* A change version is not called only once the last swap's old code
was released: a newer change in `changing` ends the change uncommitted (`dropChange`) and calls the change version
again while the original code still plays, since only a commit swaps it
([architecture.md](../architecture.md#changes-in-place)). Freeing a removed channel's block at the next change version
would then free what the running code reads. So each block is owned jointly by the instance's current set and by every
code that views it, a count that only the main loop touches (a code is made, prepared, released and destroyed there),
and it is freed on the main loop when the last owner lets go: the old code destroyed after its swap, or a superseded
change's code destroyed unrun. A change version builds its set from the instance's current set and does not replace
it; the instance keeps the new set aside as pending, with the settings it was made for (`now`). The next change
version's `old` is the settings the configuration applies, so it tells which happened: `old` equal to the pending
set's settings means that change committed, and the pending set becomes current; anything else means it was
superseded, stopped or fell back, and its pending set is dropped, the current set untouched (its new blocks go with
its code). No type is told of a commit, and none needs to be.

*A start begins from rest.* A stop and a start keep the configuration and its instance, and the start prepares the
code it then has again (a stop's silence releases it: `node_host.cpp`'s change flow and the lifecycle test "every
silence for a stop releases and prepares the code afresh"). With the state in the instance, a restarted `delay` would
play up to 1 s left over from before the stop, and filters and envelopes would start from stale state. `prepare` is
called both for a start and for a change while the old code plays, and at a change it must not touch the state. The
instance tells them apart by counting its codes that are prepared and not yet released (main loop only): a code's
`prepare` that finds another prepared is a change while the old code plays, and carries the state; one that finds
none is a start (the first, or after a stop, or of a code a change made while stopped) and resets the state it views
to rest before the first block. `release` lowers the count. `gain`'s latch is not signal state and is never reset by it
(4.1).

## 6. Tests

They follow [testing.md](../testing.md)'s rules: event-gated, nothing skipped, audio checked in the tests. Each type is
tested through `TypeHarness`, its retunes through the harness's `live`, its changes in place and reshapes through the
harness's changes, and its declared latency through the harness's `workOut`. `ear_dsp` has its own unit tests. The
all-type tests (`test/nodes/`, with `live_rows_test.cpp`'s sweep of every live row) take each type through
`validSettings` in `test/nodes/all_types.hpp`.

| What | Proved by |
|---|---|
| `gain`: latency through it, the latch kept | The harness's plan carries `in` to `out` with no delay, and a sink behind it is told what lies upstream of `in`. A clip latched, then `channels 2 → 4`: `clipping` is still true until `reset-clip` |
| `ear_dsp`'s `ChannelStates`: lifetimes and starts | A reshape 4 → 2 superseded before its commit by another change: the running 4-channel code still reads blocks 3 and 4 intact (no block is freed while a code views it: the test counts each block's destruction), the superseded set's new blocks are freed with its code, and the next change builds from the running code's set. A stop and a start: the start's `prepare` resets the state, a change's `prepare` while the old code plays leaves it |
| `mix`: per-input level, master, an input of no members | Two DC inputs come out as the weighted sum. `inputs 3` has banks `in4` to `in8` with no members, and paths from `in1` to `in3` alone. 8 inputs of 64 channels run with every output written |
| `select`: crossfade | Two DC inputs at 1 and -1: the sum of squares of the weights stays 1 within 1e-6 across the fade, and a third step mid-fade fades from where it was. `fadeMs 0` cuts at the step's first frame with every output finite. An `input` above `inputs` plays silence and `playing` says `none`; `playing` names the input faded to from the step's block |
| Type meters: the fold and the window | `ear_core`: `MeterTable`'s compile-time checks (compile-fail cases for two meters of one name, a `max` out of range, and a spec with meters answering with `passThrough`, beside `realtime_bad.cpp`'s `pass_through_with_rt`); a `reduction` folds to the window's largest, a light to any block's; `io.meter` of NaN, of an infinity and of a value above `max` folds `max`, of a negative value 0, in either order with a finite value; `takeMeters` clears the fold and its written bits; a code swapped in during a window carries the fold on; a moved snap epoch clears a fold written before it (a stop partway through a window and a start: the first window after reads only the start's blocks, a light on before the stop reads off). The harness: `meter<m>()` reads the fold since its last read, and a block that left a meter unwritten fails. `ear_pipewire`: `LevelMailbox` carries the meters in `previous` as it does the levels, and a reader that meets two blocks half way through a cycle (one has published window N, one not yet) gets window N - 1's levels and meters from both; on the real data loop, a test type's readings reach `latestLevels` in the same window as its ports' levels; a window of a stop's silence has none, nor does one in which the code ran before a stop partway through it; a gate-like test meter on at the stop reads off in the first window after the start; a change in place during a window keeps the fold |
| Type meters: the wire | `src/control`'s encoders against `types.json`, `rows.json` and `levels.json` (a schema's `meters`, the levels' `meters` with a reading of each kind, `{}` with none); `web/`'s `protocol.test.ts` and `levels.test.ts` replaying `levels.json` and `unknown-values.json`; the system tests holding the real ear to `types.json` |
| Type meters: the editor | `levels.test.ts`: a snapshot without a node's reading reads "no reading", its listener told only when its row changed; the bar's fraction over 0 to `max`, its 1.5 s hold, the lamp's on and off, and a kind not known drawn as text, from `rows.json`'s `rows`; `layout.test.ts`: the box's height is `nodeBoxSize`'s plus one row per meter, with a case of more inputs than outputs (three inputs, one output, two meters) whose meter rows start below the last port row |
| `limiter`: ceiling | White noise at +12 dB never goes above the ceiling on any sample, and the declared latency equals the lookahead's frames. It holds on every sample while `ceilingDb` ramps down, while `link` steps both ways, and through changes of `lookaheadMs` 5 → 20, 20 → 0 and 0 → 5, each with a second change committed mid-fade. Its `reduction` reads the largest applied reduction of the block within 0.1 dB, and 0 for a signal under the ceiling |
| `compressor`: static curve | Steady sines at levels across the knee come out on the computed curve within 0.1 dB. The `key` bank drives it while `in` is constant; steps of `kneeDb` and `link` at a level on the knee move the gain no faster than the attack and release allow. `key` turned off while playing moves the gain no faster than the attack and release allow; turned on, the gain releases at `releaseMs` while the new bank is unlinked, then the key's signal takes it down at the attack. Its `reduction` on a steady sine reads the curve's reduction within 0.1 dB, makeup not counted |
| `gate`: open, hold, close, hysteresis | A burst opens it, the hold keeps it open, silence closes it. A level between the two thresholds doesn't chatter, nor does a 50 Hz sine just above the threshold. A step of `hysteresisDb` that closes it moves the gain at `releaseMs`, not at once. `open` is on for the blocks of the burst and its hold and off after, while `reduction` moves at the attack and release to `−rangeDb`, and reads 90 at `rangeDb -90` |
| `eq`: each band type | The magnitude at f0 and at two other frequencies matches the analytic response of the cookbook's transfer function within 0.01 dB |
| `eq`: retuned while playing | A sine through a band swept by ramps from 20 Hz to 20 kHz, and its Q from 0.1 to 24, never steps by more than the steady response allows and never exceeds, by more than 0.1 dB, the largest steady response over the frequencies (or Qs) the sweep has passed (a +gain peak swept past a fixed sine reaches +gain dB mid-sweep, above both ends); a band added, removed and its type changed each crossfade in 20 ms with no step, and so do `type.1` peak → lowShelf → highPass and `bands` 3 → 5 → 2 stepped within 20 ms, each fade finishing or turning around rather than cutting. A band enabled after minutes off fades in from rest, with no burst of its old state. `clamped` changes once as a set frequency crosses half the graph rate and not during a ramp |
| `crossover`: flat sum | `low` plus `high` for white noise has a flat magnitude within 0.01 dB at every slope (`high` inverted at `lr2`), and each output is down 6 dB at the crossover frequency. A change of slope crossfades in 50 ms: no sample steps further than the steady responses allow, each output's level away from the crossover frequency (below fc/2 and above 2·fc) stays within 0.1 dB of the steady, and the dip near fc lasts no longer than the 50 ms fade; a step mid-fade turns it around |
| `delay`: exact frames, a start from rest | An impulse comes out at exactly `round(ms × rate / 1000)` frames on each channel, and the declared latency is `{min, max}`. `ms.1 500` with noise in, then a stop, silence in and a start: nothing but zeros comes out, no sample left from before the stop |
| `delay` and `limiter`: changed in place | A sine through a change of `ms.1` (and of `lookaheadMs`) stays continuous: no sample steps further than the 20 ms crossfade allows, also when a second change commits while the first fade runs, the node goes `reconfiguring` and back to `running`, never `stopping`, and the declared latency moves at the commit point |
| Reshapes in place | `mix` from 2 inputs to 3 and back, `eq`, `compressor` and `delay` from 2 channels to 4 and back, and `compressor`'s `key`: the inputs and channels that stay play on sample for sample (their filter, envelope and line state carried, D12), never `stopping` |
| `tone` | Its sine at `freqHz` and `levelDb`, a glide with no phase jump, and the page's worked example equal to its files (D17) |
| End to end | A system test (step P16) runs a chain from `ear.conf` through the real ear and checks the WAV, and a `levels.subscribe` client sees the limiter's `reduction` above 0 while the noise is over the ceiling |

## 7. What it changes in the built system

When built: `docs/node-types.md` gains a section per type, a row in its ports table and its count of types;
`docs/architecture.md`'s packages table gains `ear_dsp` and the node types' row each type; `docs/engine.md`'s "no
shipped type does today" of `declareLatency` goes; `test/nodes/all_types.hpp` gains each type's valid settings;
`test/protocol/types.json` gains each type's schema and its new hash, regenerated from the real ear in the type's
commit ([control-port.md](../control-port.md#type-schemas)). The wire changes once, by the feature `meters` (4.11,
D25, step P2a), with `docs/control-port.md`, its fixtures, `src/control/` and `web/src/protocol.ts` in one commit;
every kind and mark the types' rows use is already on it. The type meters add a `### Meters` section to
`writing-a-node-type.md`, and say themselves in `architecture.md#the-realtime-channels` and `engine.md#levels`. The
editor draws any type from its schema; it gains three things nothing in `web/` names a type for: the `db` taper on
ranges that end at 0 dB (D18), families that share a count row drawn as one table (D19), and the type meters (D26). A type folder registers itself ([writing-a-node-type.md](../writing-a-node-type.md#layout-and-registration)),
so nothing else names it. The worked example becomes `tone`'s own files (D17).

## 8. Steps

Each step is one engineer's, in one or a few green commits, in this order; a step depends only on those it names.
Each type's step carries, in its own commit: the folder, its tests, its section in `docs/node-types.md` and its rows in
the tables section 7 names, `all_types.hpp`, `types.json` regenerated from the real ear, and this page trimmed of what
it built. The level tier comes first, as M1 asks, then the speaker types the MOTU rig needs, then dynamics. P2a is the
one step that changes the wire, in one commit with `docs/control-port.md`, `test/protocol/`, `src/control/` and
`web/src/protocol.ts` ([control-port.md](../control-port.md#changing-the-wire)), and so runs `make web-test` as well as
`make test`; P5, P5a and P14 are the editor's (both too), and none of them changes the wire. The numbers below are the
order; the keys stay as they were, and a key with a letter (P2a, P5a) is a step added after the first list.

1. **P1, `gain` declares its latency path and keeps its latch** (none before it). `Gain::configure` declares `in` to
   `out` with `Latency{0, 0}` (4.1, D13); its change version declares nothing, keeping it. The `clipping` latch moves
   from `GainCode` to the instance (4.1). Harness tests: the plan carries the pair, a peer's latency beyond `out` is
   told on `in`, and a latch survives `channels 2 → 4`. `node-types.md#gain` says both; `engine.md`'s "no shipped type
   does today" goes. `fix(gain)`.
2. **P2, `ear_dsp`'s first blocks** (none). The package (`src/dsp`, `ear_dsp`, linking `ear_core` for `SampleRate`
   and `FrameClock` only) with dB and factor conversion (moved from `gain_spec.hpp`, `gain` linking `ear_dsp`),
   `DelayLine`, `TapCrossfade` (two taps, linear, a waiting tap: D21), `EqualPowerFade` and `ChannelStates<T>` with
   D12's rules: blocks owned jointly by the instance's current set and the codes viewing them, freed on the main loop
   by the last owner; the pending set kept or dropped by the next change version's `old`; the count of prepared codes,
   a `prepare` with none resetting to rest. Unit tests at block sizes 1, 7, 256 and 1000, and harness tests of the
   rules through a small test type: a reshape 4 → 2 superseded before its commit leaves the running code's blocks 3
   and 4 alive and the next change builds from the running set; a stop and a start reset, a change while playing does
   not. `architecture.md#packages` gains its row and its place in the dependency rules; `writing-a-node-type.md`
   gains how a type keeps state across a change and a start, which section 5 says.
3. **P2a, the type meters: framework and wire** (none; placed here so P11, P12 and P13 have it). 4.11: `MeterTable`
   and `meter::reduction`, `meter::light` in core with their compile-time checks, `TypeSpec`'s `.meters` and its
   refusal of a pass-through (with its compile-fail case), `io.meter` clamping before it folds (non-finite to `max`,
   negative to 0), the fold in the realtime channels, cleared when `ErasedSpecCode` sees the snap epoch move (the
   generation word loaded in every block when the spec has live members or meters), `AudioCode::takeMeters` and
   `ErasedSpecCode`'s forward, the harness's `meter<m>()` and its check that every meter is written every block;
   `PortBlockFactory::make` taking the meter declarations, the block's `publish` taking the meters only through the
   code in it at the boundary, `LevelWindow` carrying the readings, the `LevelMailbox` constructor sizing them in every
   slot's `latest` and `previous` and in `last_`, `LevelMailbox::publish` copying them into `previous` and `last_` as it
   does the levels, and `NodeLevels` carrying them from the snapshot's window; the feature `meters`, each schema's
   `meters` and the `levels` notification's `meters` in `src/control`; on the web side only `web/src/protocol.ts`
   (`meters` optional on `TypeSchema` and the notification) and the level store's data (`web/src/levels.ts` keeping the
   readings and their listeners), nothing drawn, so it meets master's #34 (whose `levels.ts` change is its header
   comment) in a small merge whichever lands first; the meters on the test type `rows` and the fixtures and inline
   expectations 4.11 lists, `types.json` regenerated from the real ear. The tests of section 6's first two type-meter
   rows. Docs: `control-port.md#protocol-and-features` (the feature's paragraph saying what `meters` adds, and a
   meter's `kind` in **Every enum is open**), `#type-schemas` (a schema's `meters`) and `#levels` (the notification's
   `meters`, and "no reading"), `writing-a-node-type.md` gains `### Meters` (declaring, `io.meter` and its clamp, no
   pass-through), `architecture.md#the-realtime-channels` (the fold, and its clear on the snap) and `engine.md#levels`
   (the window, the mailbox's previous window carrying the meters, "no reading"). `feat(control)`.
4. **P3, `mix`** (P2). 4.2: banks `in1`..`in8` and `out`, the paths of the active inputs redeclared by the change
   version of `inputs`, live levels and mutes, reshapes of `inputs` and `channels` in place; the tests in section 6,
   one at 8 inputs of 64 channels.
5. **P4, `select`** (P2). 4.3: `input` a live stepped choice, the weights in the instance, the equal-power fade from
   the current mix, `fadeMs 0` a cut, `playing` a `writer::rt` choice naming the input faded to; the crossfade test
   with a step mid-fade and a reshape mid-fade.
6. **P5, the editor's `db` taper to 0 dB** (none). D18 in `web/src/taper.ts` and its tests, and
   `editor.md#faders-and-knobs`'s taper table; a range from -60 exactly is drawn too, as the C++ allows. Before P12,
   P13 and P15, so their -60 to 0 and -90 to 0 dB rows are never first drawn as linear faders.
7. **P5a, the editor draws the type meters** (P2a, and the editor on patchbay, which master's #34 brings to this
   branch through `claude/slice-6`). 4.11's editor part (D26): a meter row per declared meter below every port row
   (after the stacked outputs, before the line and footer), a `reduction` bar from 0 dB to `max` with its 1.5 s hold,
   a `light` lamp, "no reading" empty and muted, the tooltip's and the inspector's words, `layout.ts`'s `nodeSize` as
   `nodeBoxSize` given the meter count; drawn by patchbay's `ReductionMeter`, `Lamp` and `MeterRow` in NodeBox's
   `meters` (M5). **Waits on the patchbay release that has them** (4.11's request to patchbay), taken by its
   `build(deps)` bump in this step; nothing of it is drawn by ear meanwhile, and no other step waits on it. Section
   6's editor row of the type meters, from `rows.json`'s `rows`; `editor.md#meters` and `#the-node-box` say it.
8. **P6, `ear_dsp`'s filter** (P2). `Svf` in TPT form with the eight RBJ responses (`bandPass` the constant 0 dB peak
   form), its state read, seeded and reset (D15), cascades, and Linkwitz-Riley 2, 4 and 8 with LR2's `high`
   inverted (D22); tests of the analytic magnitude within 0.01 dB, of a sweep under modulation per 32-frame piece with
   no burst, and of each slope's flat sum.
9. **P7, `eq`** (P6). 4.7: `bands` a live stepped count row read by `io.count`, the four families, `forSegments` by
   32 over the bands that sound, the band weights in the instance turning around mid-fade and a band reset to rest as
   it comes in, the type fade's cores, weight and waiting type in the instance (D21), the `clamped` flag from the rows'
   targets. `writing-a-node-type.md#live-rows` says that a family whose count row is live has no member held: every
   member ramps and steps whatever the count (4.7, from `familyCounts` and `ErasedSpecCode::bind`).
10. **P8, `crossover`** (P6). 4.8: banks `in`, `low` and `high` and both paths, the live ramped frequency moving both
   outputs together, all three slopes' cascades running, the slope weights in the instance and their 50 ms fade with
   its dip bounded as section 6 says, `high` inverted at `lr2` and said in `node-types.md`.
11. **P9, `delay`** (P2). 4.9: lines, write positions and the tap fade in the instance, the change version of `ms.N`
   swapping in a code with the new taps and declaring `{min, max}`, a second change mid-fade waiting for it, a reshape
   declaring the latency again, a start from rest; the change-in-place test of section 6 (no step past the
   crossfade's bound, `reconfiguring` then `running`, the latency moved at the commit) and the stop-and-start test.
12. **P10, `ear_dsp`'s dynamics** (P2). `PeakFollower` on a gain reduction in dB (D20), `GainComputer` with its soft
    knee, and `SlidingMin` over a lookahead of any length up to its size, with tests of the static curve and of
    attack and release times.
13. **P11, `limiter`** (P2, P2a, P10). 4.4: the lookahead line and its tap fade on P2's `DelayLine` and
    `TapCrossfade` (no type links another, so nothing of `delay`'s), one envelope per sounding tap with the lower applied, the new tap's
    envelope primed from the line, the ceiling's lower of current and target, `link`'s gain crossfade, `lookaheadMs`
    in place with its latency, its `reduction` meter from the applied gain; the ceiling test of section 6 through
    every change and its reading.
14. **P12, `compressor`** (P2a, P5, P10). 4.5: smoothing after the gain computer (D20), `key` a reshape in place
    adding the `key` bank and its path, the level read from the new bank from the new code's first block, its
    `reduction` meter from the follower; the tests of section 6 for the knee, `link`, `key` both ways and the
    reading.
15. **P13, `gate`** (P2a, P5, P12). 4.6: the level as `compressor`'s through a 20 ms peak hold, the gain's attack
    and release, hold and hysteresis, `rangeDb` to silence, its `reduction` meter and `open` light.
16. **P14, the editor's family tables** (none: built against `gain`, whose `trimDb.N` and `invert.N` share
    `channels`). D19 in `web/src/form.ts` and `components/SettingsForm.tsx`, from the schema's count rows alone;
    inactive members greyed as today; tests in `form.test.ts`; `editor.md#the-settings-form` says it.
17. **P15, `tone`** (P2, P5). 4.10 as `src/nodes/tone`, and D17: `writing-a-node-type.md#worked-example-tone` shows its
    files, and `ear_doc_example_extract` (`test/doc_example.cmake`) checks each fenced block equal to its file rather
    than compiling a copy; the example's prose about refusing at configure becomes the clamp.
18. **P16, a chain through the real ear** (P2a, P7, P8, P9, P11). A system test: `white` through `eq`, `crossover`,
    `delay` and `limiter` into a `file` node, retuned by `node.set` and a gesture, `ms.1` changed in place and
    `channels` reshaped while it records, the WAV checked continuous and under the ceiling, the records in order,
    and the limiter's `reduction` read from `levels` above 0 while the noise is over the ceiling (P2a's meters through
    the real ear).
19. **P17, delete this page** (all). With its row in `docs/design/README.md`, once every type is built and its
    lasting parts are in the library docs; a step still waiting then (P5a, if patchbay's release has not come) moves
    with its part of 4.11 and the request to patchbay to a design page for the editor's meters.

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
| D12 | Each type's signal state lives in its instance, per channel (`ChannelStates<T>`), and its code is a view of it; a block is freed on the main loop when the last code viewing it and the instance's current set let go, a superseded change's set is dropped with its code, and a `prepare` with no other code prepared (a start) resets the state to rest | A swapped-in code otherwise starts afresh, and its `prepare` may not read what the old code is using. So a change in place or a reshape keeps every kept channel's filters, envelopes and lines sample for sample. A change version can run while the original code still plays (a supersession), so no block may be freed by the calendar of change versions; and a start must not play what was left before its stop |
| D13 | Every processing type declares a path from each input bank to each output bank, with no delay unless it holds audio; `gain` too | Without a path a code is a latency barrier: a sink behind it stamps too late and a source before it is told no playback latency. A change version that declares any path replaces the plan, so it declares every path again |
| D14 | `select`'s `input` is a choice of `none` and the bank names; one above `inputs` plays as `none`, and the `playing` field says what sounds | A choice reads as its bank in `ear.conf` and draws as a select. Refusing it would make lowering `inputs` refuse a file, which a family member above its count never does |
| D15 | `eq`'s change of `type.N` seeds the new core with the old core's state and crossfades 20 ms; `crossover` runs all three slopes' cascades at all times and crossfades 50 ms between them, accepting a brief dip near the crossover frequency | A TPT band's responses share one core's state, so the seed is a warm start. Cascades of different orders share none: one started from rest would add a start-up transient (a period at 80 Hz is 12.5 ms), and running all three costs at most 8 sections per output per channel. Their phases differ near fc (up to 180°), so the mid-fade dip there is inherent to any crossfade; slope changes are rare, and a restart would be a gap of everything |
| D16 | Revised 2026-11-29 (M4): `limiter`'s, `compressor`'s and `gate`'s gain reduction and `gate`'s open light are in this set, as type meters on the levels channel (4.11), never status fields. (It said first: none in v1, since a status field cannot carry them) | A value that moves every block would, as status, write a record each time it changes on standard output and to every client, and trip `ear.status-flapping` (10 changes in 10 s by default): status is for facts, not meters. The levels channel is already a meter's: a latest value per window, 30 a second, never queued, never on standard output |
| D17 | `tone` replaces the worked example: `writing-a-node-type.md`'s example becomes `src/nodes/tone`'s files, and the doc check holds each fenced block equal to its file instead of compiling an extract | Two types named `tone` cannot share one build, and the example today teaches `.restarts("tone has no change in place yet")`, which M3 retires; the real type teaches live rows, a reshape's change version and D12 |
| D18 | The editor draws the `db` taper on a range that ends at 0 dB (from -60 or lower), with the curve's points up to the range's top stretched over the whole travel | The C++ allows a `db` taper from -60 to 0 and the editor draws it only above 0 today (`taper.ts`), so every threshold and `tone`'s level would be a linear fader |
| D19 | The editor draws families that share a count row as one table, a row per member (`eq`'s band: type, frequency, gain, Q; `mix`'s input: level, mute; `gain`'s channel: trim, invert) | Four lists of eight that the eye must line up by number are no way to set a band; the schema already says each family's count row, so nothing names a type |
| D20 | `compressor` and `gate` smooth in the gain domain, after the gain computer (a peak follower on the gain reduction, as Giannoulis, Massberg and Reiss's decoupled smoothing); the gate's own level is a fixed 20 ms peak hold | A follower before the computer leaves a step of the knee, the link or the hysteresis to reach the gain at once, a click; after it, every input of the computer is smoothed alike, so those rows can be steps |
| D21 | A fade whose progress is the instance's finishes before a newer target starts (`delay`'s and `limiter`'s taps, `eq`'s type), or turns around from where it is when its weights are the state (`select`, `eq`'s bands, `crossover`'s slopes); never from `Stepped`'s `before` and `framesSince` | Those restart on a second edge, and a second commit can land within a fade; finishing first bounds what sounds at once to two taps or two cores, so the limiter's ceiling can be proved over two envelopes |
| D22 | `crossover`'s `high` is inverted at `lr2` | Only `low − high` of LR2 is allpass; the in-phase sum notches at fc. Inverting keeps the page's promise, a flat sum at every slope, and is what LR2 crossovers do |
| D23 | A type meter is one of two kinds: `reduction` (dB, 0 to a declared `max`, the window's largest) and `light` (on when on in any block of the window); the kind is open on the wire | The set's readouts are a gain reduction and an open state. A window's largest reduction and any block's light keep a 2 ms limit or a brief opening visible at 30 windows a second, as a level meter's peak does; an average would hide them |
| D24 | A type meter is the node's, not a channel's: the most reduction of any channel, a light on when any channel's is | A linked type has one gain; an unlinked one's readout is what the most-reduced channel does, the one a listener hears change. A per-channel meter is an indexed meter, which waits for a user |
| D25 | Type meters are folded in the configuration's realtime channels, cleared by each drive's snap, read by the port block in its level window through the code in it at the window's end, carried through the level mailbox's previous window with the levels, and sent in the same `levels` notification, under the feature `meters` (each schema's `meters`, the notification's `meters`) | One window for a node's ports and meters, so a GR bar and its port's level never disagree, also when a snapshot takes a block's previous window; the fold and its read are on the one data loop in one callback, so it is wait-free with no atomic; a code swapped in carries it on, and a start never shows a reading from before its stop. Additive wire, gated as slices 5 and 6 gated theirs ([control-port.md](../control-port.md#protocol-and-features)) |
| D26 | The editor draws each declared meter as a row below every port row (after the stacked outputs): a `reduction` as a bar hanging from 0 dB over 0 to `max`, a `light` as a lamp, "no reading" muted, from the schema alone | Beside the level meters, on their rows' geometry, so the box grows by a row per meter and nothing in `web/` names a type; below every port row, so no meter sits beside an input whatever the counts. Settled 2026-11-29 (M5, Q7): patchbay's components draw them, so ear keeps taking patchbay's model where it has the concept |

**The owner's answers (2026-11-24, 2026-11-25 and 2026-11-29):**

| # | Question | Answer |
|---|---|---|
| Q1 | Should `gain` be built now restart-only, or wait for slice 6? | Wait for slice 6 (M2). It did, and is built |
| Q2 | Is 8 the right cap on `mix` and `select` inputs? | 8, as recommended. More inputs means a second `mix` feeding the first |
| Q3 | Should `limiter` detect true peaks (4× oversampled, ITU-R BS.1770) rather than sample peaks? | No preference; the designer's choice stands: sample peaks in v1. True peaks matter for lossy re-encoding (`sendspin` out), and wait for a user |
| Q4 | Should `eq`'s `freqHz`, `gainDb` and `q` be live? | All of them, and every other adjustment too: restarts must be justified (M3, D9, D10) |
| Q5 | Should `crossover` be three-way natively? | No, as recommended. Chaining two is exact for Linkwitz-Riley once the low band gets the second crossover's phase from allpass `eq` bands: one `allPass` band for `lr4`, two (Q 0.541 and 1.307) for `lr8`; `lr2` would need a first-order allpass `eq` doesn't have (4.8) |
| Q6 | A gain-reduction readout for `limiter` and `compressor`, and an open light for `gate`: in this set, or a later slice? | "In this set" (M4, 2026-11-29). The type meters of 4.11, D16 revised and D23 to D26, built by P2a and P5a and shown by P11, P12 and P13 |
| Q7 | Who draws the type meters' bar and lamp (P5a), patchbay or ear? The owner had chosen that patchbay's `Meter` owns the dB scale and that ear takes patchbay's model where it has the concept (2026-11-26, [editor.md](../editor.md#meters)); patchbay had no gain-reduction bar or lamp | "Patchbay adds them" (M5, 2026-11-29), the recommendation: patchbay gains a reduction meter drawn from its right end over a declared range, a lamp, a meter row and its size, all on its tokens (4.11's request to patchbay); it settles D26's components, and P5a waits on that release |

**Open for the owner:** none.
