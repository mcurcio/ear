# Node types

ear has seventeen built-in node types. Each is its own library in `src/nodes/<type>/`, declared by one
settings table and one list of port banks ([writing-a-node-type.md](writing-a-node-type.md)).
Settings are written in a node's braces in `ear.conf` ([graph-file.md](graph-file.md)) or sent as
JSON on the control port; the refusal texts below are exactly what `invalid-settings` carries.
How every node starts, stops, fails and restarts is the framework's, the same for all types
([architecture.md](architecture.md#the-node-lifecycle)).

## What needs no type

Routes already do some jobs a type might seem to be for, so ear has no type for them: several routes into one input
port sum at unity (PipeWire mixes them: [control-port.md](control-port.md#levels)); several routes from one output
port split or duplicate it; routes naming other members swap or remap channels; an unlinked input reads zeros
([writing-a-node-type.md](writing-a-node-type.md#the-code)); every public port is metered; and the framework's 5 ms
fades make every start and stop click-free ([architecture.md](architecture.md#fades)). Mute is a row of `gain` and of
each `mix` input, not a type, and a boost is `gain`'s and `mix`'s range and `eq`'s shelves and peaks; a preset is a
`@set` in `ear.conf`.

Not built, as none has a user yet: a `matrix` (a gain at every crosspoint, which needs a family with two count rows;
a downmix with set coefficients is routes into a `mix` meanwhile); an expander and a de-esser (a `gate` with a ratio,
a `compressor` with a filtered key); `pink` noise for room measurement; a `limiter` that detects true peaks between
samples, which matters for lossy re-encoding such as a `sendspin` node's output; and a three-way `crossover`, which is
two chained ([#crossover](#crossover)).

## Ports at a glance

| Type | Inputs | Outputs | Inside banks (no route can name them) |
|---|---|---|---|
| `white` | none | `noise.mono` | none |
| `tone` | none | `out.1`..`out.N` | none |
| `gain` | `in.1`..`in.N` | `out.1`..`out.N` | none |
| `mix` | `in1.1`..`in1.C` to `in8.1`..`in8.C` (the banks beyond `inputs` have none) | `out.1`..`out.C` | none |
| `select` | `in1.1`..`in1.C` to `in8.1`..`in8.C` (the banks beyond `inputs` have none) | `out.1`..`out.C` | none |
| `eq` | `in.1`..`in.N` | `out.1`..`out.N` | none |
| `crossover` | `in.1`..`in.N` | `low.1`..`low.N`, `high.1`..`high.N` | none |
| `delay` | `in.1`..`in.N` | `out.1`..`out.N` | none |
| `limiter` | `in.1`..`in.N` | `out.1`..`out.N` | none |
| `compressor` | `in.1`..`in.N`, and with `key` `key.1`..`key.N` | `out.1`..`out.N` | none |
| `gate` | `in.1`..`in.N`, and with `key` `key.1`..`key.N` | `out.1`..`out.N` | none |
| `file` | `record.left`, `record.right` | none | `writer` (its sink) |
| `player` | none | `out.left`, `out.right` | `from_file` (its source) |
| `card` | `play.1`..`play.N` (audio going to the card) | `capture.1`..`capture.M` | `to_card`, `from_card` |
| `rtp` | none | `stream.1`..`stream.N` | `from_rtp` |
| `sendspin` | `to.left`, `to.right` | `from.left`, `from.right` | none |
| `airplay` | none | `out.1`, `out.2` | `from_airplay` |

**How settings are checked.** The table checks a settings object in a fixed order, so the first
problem a refusal names is stable: not an object; then an undeclared key (the first in sorted
order); then each row in the table's order (missing, then a key given with one it may not be
given with, then the kind and the range or meaning); then the type's own rule across settings. A
whole number must be a JSON integer (`5004.5`, `"5004"` and `true` are not), and so must a rate,
in hertz (in `ear.conf` a rate is written with its unit:
[graph-file.md](graph-file.md#rates)). Every refusal's text
and order is tested in `test/nodes/settings_refusals_test.cpp`.

## `white`

Uniform white noise in [-1, 1) on one output, `noise.mono`. It takes no settings: any key is
`unknown key <key> (white takes no settings)`. It acquires nothing, so it runs as soon as its
block is ready.

```conf
node white noise;
```

## `tone`

The same sine on every output, for checking speakers and levels: `out.1` to `out.N` each play it at `freqHz` and
`levelDb`, from one phase, so every channel is the same sample. Its frequency and level are live; its channel count
reshapes it in place. Its files are [writing-a-node-type.md](writing-a-node-type.md#worked-example-tone)'s worked
example.

```conf
node tone beep { freqHz 1000; levelDb -20; channels 2; }
route beep:out.1 desk:play.1;
route beep:out.2 desk:play.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `freqHz` | decimal | 10 to 24000 Hz | 1000 | live, ramped over 20 ms on its logarithm | `freqHz: must be a number of Hz from 10 to 24000` |
| `levelDb` | decimal | -90 to 0 dB of full scale, the sine's peak; -90 is silence | -20 | live, ramped over 20 ms | `levelDb: must be a number of dB from -90 to 0` |
| `channels` | whole number | 1 to 64 | 1 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |

| Status field | Writer | Values | Shown |
|---|---|---|---|
| `clamped` | the code | `true` while the frequency is at or above half the graph rate | in the node's panel |

- **The sine.** Frame n plays `level × sin(2π × phase)`, then the phase moves on by that frame's frequency over the
  graph rate, in cycles kept from 0 to 1 in double precision; the level is `10^(levelDb/20)`, and `levelDb -90` is
  exact zeros (its row's `minIsSilence`). A start begins at phase 0, and the start's 5 ms fade-in is the framework's
  ([architecture.md](architecture.md#fades)).
- **Glides.** A change of `freqHz` or `levelDb` is a [retune](architecture.md#retunes): no hook, no restart, no `node`
  record. The frequency ramps over 20 ms on its logarithm, so a glide moves by equal musical steps (halfway through
  1 kHz to 4 kHz it plays 2 kHz), and the level over 20 ms in dB ([writing-a-node-type.md](writing-a-node-type.md#live-rows)).
  The phase only ever moves on by a frame's frequency, so a glide never jumps it: no step from one frame to the next
  is larger than the fastest sine's own and the level's.
- **Clamping.** A frequency at or above half the graph rate (above 0.499 of it, `ear_dsp`'s `maxCycles`; at 48 kHz
  only the top of the range, above 23952 Hz) plays at 0.499 cycles a frame, just below it, where it is still a sine
  at its level, and the status flag `clamped` says so, as [`eq`](#eq)'s does: worked out each block from the row's
  target, so it changes only when a value set crosses the bound, never during a glide. No rate is refused: the
  setting is kept, and plays as it can.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes), never a stop. The
  phase is the instance's ([writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)), so the
  sine plays on sample for sample across the swap, a glide in flight included, and a channel added plays it in step
  with the others from its first frame.
- **A start begins from rest.** A start after a stop plays as a new node does, at phase 0 with the values it reads
  then, nothing left from before the stop.
- It has no input, so it declares no latency path. It acquires nothing, so it runs as soon as its block is ready. It
  has no restart row.

## `gain`

A gain per channel: `out.N` is `in.N` scaled, every adjustment live but the channel count.

```conf
node gain amp { gainDb -6; }
node gain amp2 { channels 4; gainDb -6; trimDb.3 -1.5; invert.2 true; }
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `gainDb` | decimal | -90 to 24 dB; -90 is silence | 0 | live, ramped over 20 ms | `gainDb: must be a number of dB from -90 to 24` |
| `mute` | boolean | | `false` | live, ramped over 10 ms | `mute: must be true or false` |
| `trimDb.1`..`trimDb.64` | decimal, a family by `channels` | -24 to 24 dB, on top of `gainDb` | 0 | live, ramped over 20 ms | `trimDb.<n>: must be a number of dB from -24 to 24` |
| `invert.1`..`invert.64` | boolean, a family by `channels` | the channel's polarity | `false` | live, ramped over 10 ms | `invert.<n>: must be true or false` |

- **The factor.** Channel `c`'s is `10^(gainDb/20) × 10^(trimDb.c/20) × (1 − mute) × (1 − 2 × invert.c)`, each live
  value as its ramp has it on that frame ([writing-a-node-type.md](writing-a-node-type.md#live-rows)): a ramped boolean
  is a weight from 0 to 1, so `mute` fades to silence over 10 ms and `invert.c` swings the channel from 1 through 0 to
  -1 over 10 ms, never a click. `gainDb` at -90 is exact zeros whatever the trim adds (its row's `minIsSilence`, which a
  control shows as -inf); anywhere else it is the plain factor, so -6 dB is 0.5012.
- **Live.** A change of `gainDb`, `mute`, a trim or an inversion, by `node.set`, `node.update`, a hand edit or an
  edit through the editor, is a [retune](architecture.md#retunes): its new value reaches the code at once, ramped, with
  no hook called, no restart and no `node` record; `node.updated` says `applied: "retune"` and names the keys in
  `retuned`, and standard output writes one `param` record per key
  ([output-records.md](output-records.md#param)).
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes): the channels kept
  play on with no gap and the node never stops; the type's change version gives a code for the new ports, on the
  same clip latch. A trim or inversion is taken for every member up to 64, whatever `channels` is; one above the count
  is kept, inactive, and plays its value from the first sample of the channel a later reshape makes active (`trimDb.3 -6`
  with `channels 2`, then `channels 4`: channel 3 is -6 dB from its first sample, with no ramp from 0 dB). A trim above
  64 is refused `trimDb.65: no such member (channels is at most 64)`.
- **Clipping.** The status flag `clipping` turns true the first block an output goes above full scale and stays true
  (latched) until the action `reset-clip` clears it; the event `clipped` (`warn`, "channel {channel} clipped at {peakDb}
  dB", the first channel over and its peak) is raised once per latch. It never limits: what is above full scale is
  passed on. The latch is the instance's, not the code's (the code that plays reads and writes it, and only one plays
  at a time), so a reshape of `channels`, a stop and a start keep it, as they keep the configuration; only `reset-clip`
  clears it, and a restart, which makes a new configuration, starts it clear.
- **Latency.** Its configuration declares `in` to `out` a path with no delay
  ([writing-a-node-type.md](writing-a-node-type.md#latency)), so it is no latency barrier: a sink downstream (a
  `sendspin` node's `to`) stamps its chunks with what lies upstream of `in`, and a source upstream (an `airplay` node's)
  is told the playback latency of the card behind `out`. Its change version declares none, so the path stays across a
  reshape (`in` and `out` are the same banks at any count). It holds no audio: a sample leaves on the frame it came in.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `mix`

A console: up to 8 inputs of `channels` channels each, summed channel by channel into `out`, each input at its own
level and mute, times a master level; every adjustment live but the two counts.

```conf
node airplay radio;
node mix desk { inputs 3; levelDb.1 -6; mute.3 true; masterDb -3; }
route radio:out.1 desk:in1.1;
route radio:out.2 desk:in1.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `inputs` | whole number | 1 to 8 | 2 | in place, changes the ports | `inputs: must be a whole number of inputs, 1-8` |
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `levelDb.1`..`levelDb.8` | decimal, a family by `inputs` | -90 to 12 dB; -90 is silence | 0 | live, ramped over 20 ms | `levelDb.<n>: must be a number of dB from -90 to 12` |
| `mute.1`..`mute.8` | boolean, a family by `inputs` | the input's mute | `false` | live, ramped over 10 ms | `mute.<n>: must be true or false` |
| `masterDb` | decimal | -90 to 12 dB; -90 is silence | 0 | live, ramped over 20 ms | `masterDb: must be a number of dB from -90 to 12` |

- **The banks.** A spec's banks are fixed, so all of `in1` to `in8` are declared and bank `inK` has `channels`
  members when K is at most `inputs`, none otherwise; one bank per input keeps a route readable (`desk:in2.1`).
- **The sum.** `out.c` is the sum over the active inputs K of `inK.c × 10^(levelDb.K/20) × (1 − mute.K)`, times
  `10^(masterDb/20)`, each live value as its ramp has it on that frame
  ([writing-a-node-type.md](writing-a-node-type.md#live-rows)): a mute fades its input out over 10 ms, a level or the
  master moves over 20 ms, never a click. A level or the master at -90 is exact zeros (its row's `minIsSilence`): an
  input at -90 adds nothing, and the master at -90 silences every output whatever the levels. It never limits: a sum
  above full scale is passed on.
- **Live.** A change of a level, a mute or the master is a [retune](architecture.md#retunes), as `gain`'s are: no hook,
  no restart, no `node` record. A level or mute is taken for every input up to 8, whatever `inputs` is; one above the
  count is kept, inactive, and plays its value from the first sample of the input a later reshape makes active.
- **Counts in place.** A change of `inputs` or `channels` is a [reshape in place](architecture.md#reshapes): the inputs
  and channels kept play on with no gap and the node never stops. An input a reshape adds is a new bank with no links,
  so it reads zeros until a route reaches it. The code holds nothing between blocks (every factor is a live slot's), so
  the code a reshape swaps in has nothing to carry.
- **Latency.** Its configuration declares a path with no delay from each active input bank to `out`, `in1` to `out`
  … `inK` to `out` ([writing-a-node-type.md](writing-a-node-type.md#latency)), so it is no latency barrier: a sink
  downstream hears the paths through every input side by side, and a source upstream of any input is told the playback
  latency behind `out`. A bank with no members has no path. A change version that declares any path replaces the plan,
  so a change of `inputs` declares every active input's path again; one of `channels` alone declares none, and the
  paths stay. It holds no audio: a sample leaves on the frame it came in.
- **Why a type when fan-in sums.** Several routes into one input port already sum at unity; `mix` is for a level, a
  mute and a fader per source. Fan-in stays the answer for a fixed unity sum. At its most, 8 inputs of 64 channels,
  the block has 576 ports.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `select`

A source selector: up to 8 inputs of `channels` channels each, of which one plays into `out`, a change of input
crossfading at equal power from what plays to the input chosen; every adjustment live but the two counts.

```conf
node airplay radio;
node sendspin music;
node select zone { input in2; fadeMs 200; }
route radio:out.1 zone:in1.1;
route radio:out.2 zone:in1.2;
route music:from.left zone:in2.1;
route music:from.right zone:in2.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `inputs` | whole number | 2 to 8 | 2 | in place, changes the ports | `inputs: must be a whole number of inputs, 2-8` |
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `input` | choice | `none`, `in1` … `in8` | `in1` | live, stepped | `input: must be one of "none", "in1", "in2", "in3", "in4", "in5", "in6", "in7" and "in8"` |
| `fadeMs` | whole number | 0 to 2000 ms | 50 | live, stepped | `fadeMs: must be a whole number of ms, 0-2000` |

| Status field | Writer | Values | Shown |
|---|---|---|---|
| `playing` | the code | `none`, `in1` … `in8`: the input the latest step fades to | on the box |

- **The banks** are `mix`'s ([above](#mix)): all of `in1` to `in8`, bank `inK` with `channels` members when K is at
  most `inputs`, none otherwise.
- **The input.** `input` names a bank, so `ear.conf` reads `input in2;` and a client draws a select; `none` plays
  silence. An input beyond `inputs` plays as `none` rather than being refused, as a family member above its count is
  kept inactive, so lowering `inputs` past the input chosen never refuses a file.
- **The crossfade.** On a step of `input` the code fades over `fadeMs` from what plays now to the new input: each other
  input's weight falls as `cos θ` from where it was and the new one's rises to keep the sum of the weights' squares at
  1, θ going from 0 to π/2 over the fade (`ear_dsp`'s `EqualPowerFade`, [architecture.md](architecture.md#packages)).
  So a fade from one input to another keeps the power steady, 3 dB down on each in the middle where two linear ramps
  dip 3 dB in all, and a fade to or from `none` falls to or rises from silence. The fade's frame i, from the step's
  block's first frame, is its (i + 1)th step of `round(fadeMs × rate / 1000)`, so it lands on the new input on its last
  frame, as a [ramp](writing-a-node-type.md#live-rows) does. `out.c` is the sum over the inputs of `inK.c` times
  input K's weight on that frame. It never limits.
- **A step mid-fade turns around.** The weights are the state: a step while a fade runs fades from the weights as they
  are to the newer input, at equal power throughout, so no input is cut
  ([writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)).
- **`fadeMs`** is taken by the next crossfade; a step of it while one runs leaves that one at its own length. `0` is a
  cut: the weights are set at the step's first frame, and no fade rate is computed, so nothing divides by it.
- **`playing`** names the input the latest step fades to (`none` for `none` or an input beyond `inputs`), from the
  step's block on: it changes once per step, never while a fade runs. A reshape that takes away the input chosen sets
  it to `none` (its ports are gone, so it is silent at once), and one that makes the input chosen active again fades it
  in from silence over `fadeMs` and names it.
- **Live.** A change of `input` or `fadeMs` is a [retune](architecture.md#retunes): no hook, no restart, no `node`
  record.
- **Counts in place.** A change of `inputs` or `channels` is a [reshape in place](architecture.md#reshapes), never a
  stop. The weights are the instance's, not the code's, so a fade in flight carries on across the swap sample for
  sample.
- **A start begins settled.** A start after a stop plays the input chosen at its first block, with no fade left over
  from before the stop; the start's own 5 ms fade-in is the framework's ([architecture.md](architecture.md#fades)).
- **Latency** is `mix`'s ([above](#mix)): a path with no delay from each active input bank to `out`, declared again by
  a change of `inputs`. It holds no audio: a sample leaves on the frame it came in.
- **Why not `mix` with mutes.** One control means exactly one source at a time, and the crossfade keeps the power
  steady, where a mute fading out under one fading in dips 3 dB in the middle.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `eq`

A parametric equaliser: 1 to 8 bands in series, the same on every channel, `out.N` being `in.N` through them; every
adjustment live but the channel count. "Boost" in the tonal sense, a bass or treble shelf, is a band.

```conf
node eq room { bands 3; type.1 lowShelf; freqHz.1 120; gainDb.1 4; freqHz.2 2500; gainDb.2 -3; q.2 2;
               type.3 highPass; freqHz.3 30; }
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `bands` | whole number | 1 to 8, the bands that sound, from band 1 | 1 | live, stepped | `bands: must be a whole number of bands, 1-8` |
| `type.1`..`type.8` | choice, a family by `bands` | `peak`, `lowShelf`, `highShelf`, `lowPass`, `highPass`, `notch`, `bandPass`, `allPass` | `peak` | live, stepped | `type.<n>: must be one of "peak", "lowShelf", "highShelf", "lowPass", "highPass", "notch", "bandPass" and "allPass"` |
| `freqHz.1`..`freqHz.8` | decimal, a family by `bands` | 10 to 24000 Hz | 1000 | live, ramped over 20 ms on its logarithm | `freqHz.<n>: must be a number of Hz from 10 to 24000` |
| `gainDb.1`..`gainDb.8` | decimal, a family by `bands` | -24 to 24 dB, read by `peak` and the shelves | 0 | live, ramped over 20 ms | `gainDb.<n>: must be a number of dB from -24 to 24` |
| `q.1`..`q.8` | decimal, a family by `bands` | 0.1 to 24 | 0.707 | live, ramped over 20 ms on its logarithm | `q.<n>: must be a number from 0.1 to 24` |

| Status field | Writer | Values | Shown |
|---|---|---|---|
| `clamped` | the code | `true` while an active band's frequency is at or above half the graph rate | in the node's panel |

- **The bands.** Each is `ear_dsp`'s state-variable filter with the RBJ Audio EQ Cookbook's response its `type.N`
  names ([writing-a-node-type.md](writing-a-node-type.md#filters)): its magnitude and phase are the cookbook biquad's
  at every frequency, `bandPass` is the constant 0 dB peak form, and `gainDb.N` is read by `peak`, `lowShelf` and
  `highShelf` alone. Band 1 plays first, then band 2, up to `bands`. A `peak` of 0 dB, the default band, is its input
  exactly. The bands are the same on every channel, so a speaker of its own is an `eq` of its own (or `channels 1`).
- **Live.** A change of `bands` or of any band's row is a [retune](architecture.md#retunes): no hook, no restart, no
  `node` record. A frequency, gain or Q ramps over 20 ms (a frequency and a Q on the logarithm, as a log taper ramps),
  and the code tunes each band from the ramped values per piece of at most 32 frames while one moves, and once a block
  once all hold still; a band that does not sound is not tuned. A band swept by hand over its whole range of frequency
  or Q within a second stays within 1 dB of the largest steady response it has passed; one moved across its whole
  range in a single 20 ms ramp overshoots more, as any filter moved that fast does, and rings out to its new response
  ([writing-a-node-type.md](writing-a-node-type.md#filters)).
- **A band in or out fades over 20 ms.** Each band has a weight from 0, its output being its input, to 1, its
  response: band k's output is its input plus the weight times (its response minus its input). The weight moves toward
  1 while k is at most `bands` and toward 0 otherwise, a full travel per 20 ms, frame i of a fade being its (i + 1)th
  step as a [ramp](writing-a-node-type.md#live-rows)'s is. The weights are the state, so a step of `bands` in the
  middle of a fade turns each weight around from where it is (`bands 3 → 5 → 2` within 20 ms: bands 4 and 5 rise and
  fall back, band 3 falls), never a jump. A band at weight 0 is not played, so its state goes stale; one whose weight
  leaves 0 is reset to rest first, and its own onset is faded in from nothing, never a burst of what it held when it
  was last on, possibly minutes ago.
- **A change of type crossfades two cores over 20 ms.** Each band has two filter cores per channel; a step of
  `type.N` seeds the second with the first's state (every response is a mix of one core's outputs, so the seed is a
  warm start) and fades linearly from the old response to the new, then the new core plays alone. A step while a type
  fade runs waits for it to end and is taken at the first block after, the latest winning: `peak → lowShelf →
  highPass` within 20 ms fades peak to lowShelf, then lowShelf to highPass, and never cuts from a half-faded mix
  ([writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)). A band that does not sound
  takes its type at once.
- **The families above `bands`.** `bands` is live, so every member of the four families follows its row whatever
  `bands` holds ([writing-a-node-type.md](writing-a-node-type.md#live-rows)): a band enabled later plays the value its
  rows have reached, its ramps already run.
- **Clamping.** A frequency at or above half the graph rate (above 0.499 of it, `ear_dsp`'s `maxCycles`) plays just
  below it, and the status flag `clamped` says so, rather than failing the node: a settings change never stops the audio
  for a value the code can bound. It is worked out each block from each active band's row target, not its ramped
  frames, so it changes only when a value set crosses the bound, never during a ramp. A gesture dragged back and forth
  across half the rate changes it at each crossing: it is a fact, not latched.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes), never a stop. The
  filters' state and the fades are the instance's, not the code's, so the channels kept play on sample for sample
  across the swap, a fade in flight included; a channel added starts from rest.
- **A start begins from rest.** A start after a stop plays as a new node does: every filter at rest, each band's weight
  settled on the `bands` it reads then and its type taken at once, with nothing left from before the stop; the start's
  own 5 ms fade-in is the framework's ([architecture.md](architecture.md#fades)).
- **Latency.** Its configuration declares `in` to `out` a path with no delay, as `gain`'s does
  ([above](#gain)), and its change version declares none, so the path stays across a reshape. A filter's phase is no
  held audio: an impulse through a 0 dB peak leaves on the frame it came in.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `crossover`

A Linkwitz-Riley split of every channel into `low` and `high`, for a sub and its satellites: `low.N` and `high.N` are
`in.N` below and above the frequency, and their sum is `in.N` through an allpass, flat in magnitude. Its frequency and
slope are live; its channel count reshapes it in place.

```conf
node crossover xo { channels 2; freqHz 80; }
node mix sub { inputs 1; channels 1; }       # L and R lows fan into one input: the mono sub
route xo:low.1 sub:in1.1;
route xo:low.2 sub:in1.1;
route sub:out.1 motu:play.3;
route xo:high.1 motu:play.1;
route xo:high.2 motu:play.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `freqHz` | decimal | 20 to 20000 Hz | 80 | live, ramped over 20 ms on its logarithm | `freqHz: must be a number of Hz from 20 to 20000` |
| `slope` | choice | `lr2`, `lr4`, `lr8`: 12, 24 and 48 dB per octave | `lr4` | live, stepped, crossfaded over 50 ms | `slope: must be one of "lr2", "lr4" and "lr8"` |

| Status field | Writer | Values | Shown |
|---|---|---|---|
| `clamped` | the code | `true` while the frequency is at or above half the graph rate | in the node's panel |

- **The split.** Each slope is `ear_dsp`'s `LinkwitzRiley` ([writing-a-node-type.md](writing-a-node-type.md#filters)):
  a first-, second- or fourth-order Butterworth squared on each output, so each is down 6 dB at the frequency and
  falls 12, 24 or 48 dB per octave beyond it, and low plus high is an allpass, flat within 0.01 dB from 20 Hz to
  20 kHz at every slope. **At `lr2` the `high` output is inverted:** a first-order Butterworth squared's in-phase sum
  notches at the frequency, and only low minus high is allpass, so `high` is the high-pass negated; at `lr4` and `lr8`
  both are in phase. A route that sums `low` and `high` again (or a listener between a sub and a satellite) hears the
  flat sum at every slope.
- **Three-way** is two crossovers chained, the second splitting the first's `high`. It is exact when the first's `low`
  is given the second's phase by allpass [`eq`](#eq) bands at the second's frequency: one `allPass` band of Q 0.707 for
  `lr4`, two of Q 0.541 and 1.307 for `lr8`. `lr2` would need a first-order allpass, which `eq` doesn't offer, so a
  three-way chain at `lr2` is not exact.
- **Live frequency.** A change of `freqHz` or `slope` is a [retune](architecture.md#retunes): no hook, no restart, no
  `node` record. The frequency ramps over 20 ms on its logarithm and both outputs' filters are tuned together from
  the ramped value, per piece of at most 32 frames while it moves ([writing-a-node-type.md](writing-a-node-type.md#filters)),
  so low plus high stays flat as it moves: a sine through a split swept over the whole range and back within a
  second, by edits 20 ms apart, keeps low plus high within 0.1 dB of it.
- **A change of slope crossfades over 50 ms.** All three slopes' splits run on every channel at all times, so the
  slope faded to has been running and carries no start-up transient. Each slope has a weight, and the weights sum to
  1: the slope `slope` names rises by 1/50 ms a frame (frame i of the fade its (i + 1)th step, as a
  [ramp](writing-a-node-type.md#live-rows)'s is) and the others fall in proportion, so once it reaches 1 the others are
  exactly 0 and each output is the new slope's split exactly, as if it had always played. The weights are the state,
  so a step in the middle of a fade turns it around from where it is (`lr4 → lr8 → lr4` within 25 ms: lr4 rises back
  from a half over 25 ms; a third slope asked mid-fade rises from 0 over the full 50 ms while the other two fall
  together), never a jump.
- **What a fade mixes.** Two slopes' outputs differ in phase, so for the fade's few milliseconds each output is a mix
  of two filters, not either one. Near the frequency it dips, to a null between `lr4` and `lr8` (180° apart there).
  In its own band (`low` below the frequency, `high` above) each output stays between the two slopes' steady levels
  but for a dip that shrinks away from the frequency: between `lr4` and `lr8` at most 1.5 dB an octave away and 0.15
  dB three octaves away; between `lr2` and `lr8`, `low` at most 3.3 dB an octave away and 0.15 dB three octaves away;
  between `lr2` and `lr4`, `low` within 0.02 dB. Since `lr2`'s `high` is the others' inverted far above the
  frequency, a fade between `lr2` and `lr4` or `lr8` takes `high` through a null at its middle there (three octaves
  up, 25 dB down against `lr4`, 14 dB against `lr8`): the satellites fade out and back in, inverted, over the 50 ms.
  A change of slope is rare, and a restart would be a gap of everything; the fade is never a click.
- **Clamping.** A frequency at or above half the graph rate (above 0.499 of it, `ear_dsp`'s `maxCycles`; only a rate
  under 40 kHz has one in the range) plays just below it, and the status flag `clamped` says so, as [`eq`](#eq)'s
  does: worked out each block from the row's target, so it changes only when a value set crosses the bound, never
  during a ramp.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes), never a stop. The
  splits' state and the slopes' weights are the instance's, so the channels kept play on sample for sample across the
  swap, a fade in flight included; a channel added starts from rest.
- **A start begins from rest.** A start after a stop plays as a new node does: every split at rest and the weights
  settled on the slope it reads then, with nothing left from before the stop; the start's own 5 ms fade-in is the
  framework's ([architecture.md](architecture.md#fades)).
- **Latency.** Its configuration declares `in` to `low` and `in` to `high` paths with no delay, so latency beyond
  either output reaches every source upstream (beyond `low` 256 frames and beyond `high` 512, `in` is told
  `{256, 512}`), and its change version declares none, so the paths stay across a reshape. A filter's phase is no
  held audio: an impulse leaves both outputs on the frame it came in.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `delay`

Every channel delayed by its own time, in whole frames: speakers at different distances lined up, or sound with a
screen. Each channel's delay is a change in place that crossfades from the old delay and declares the new latency;
its channel count reshapes it in place. Nothing restarts it.

```conf
node delay align { channels 3; ms.1 2.9; ms.2 2.9; ms.3 0; }   # the satellites 1 m nearer than the sub
route xo:high.1 align:in.1;
route xo:high.2 align:in.2;
route sub:out.1 align:in.3;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `ms.1`..`ms.N` | decimal, a family by `channels` | 0 to 1000 ms | 0 | in place, crossfaded over 20 ms | `ms.2: must be a number of ms from 0 to 1000` |

- **Whole frames.** Channel N plays `in.N` delayed by `round(ms.N × rate / 1000)` frames, half a frame rounding up
  (`FrameClock::framesNearest`): at 48 kHz 1.5 ms is 72 frames and 1000 ms 48000, at 44.1 kHz 1.5 ms is 66. 0 ms is
  the input itself. A delay is no filter: the sample comes out unchanged.
- **Latency.** Its configuration declares `in` to `out` a path of `{least, most}` of the active channels' delays in
  frames ([writing-a-node-type.md](writing-a-node-type.md#latency)), so a sink behind it stamps its chunks that much
  later and a source before it is told that much more playback latency (`ms.1 5`, `ms.2 12.5` at 48 kHz: `{240,
  600}`; with 256 frames beyond `out`, `in` is told `{496, 856}`). A member above `channels` counts nothing.
- **Why in place, not live.** A delay changes the declared latency, which only a change version declares
  ([writing-a-node-type.md](writing-a-node-type.md#change-marks), rule 3), so `ms.N` is marked in place: a change
  of it (or of `channels`) is a [change in place](architecture.md#changes-in-place), `reconfiguring` and back to
  `running`, never a stop. Each change version answers with a new code reading the same lines from the new taps, and
  declares the path again from them; the new latency is carried at the commit point, with the swap.
- **A change crossfades over 20 ms.** Each channel's line, its write position and its tap crossfade are the
  instance's (`ear_dsp`'s `DelayLine` and `TapCrossfade`,
  [writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)), so the code swapped in reads
  the line on from the sample the old one left, and fades linearly from the old tap to the new: frame i of the fade is
  its (i + 1)th step, so it lands on the new tap alone on frame 959 at 48 kHz. No hold, no gap and no click: no frame
  steps further than the signal's own step plus 1/960 of the two taps' difference. For those 20 ms the output mixes
  the signal at two times (a brief comb), and the declared latency is already the new one while the old tap still
  sounds. A channel whose delay did not change plays on untouched.
- **A fade in flight finishes first.** A second change that commits while a channel's fade runs (a script or the
  editor can commit, change and swap within a few milliseconds) waits for that fade to end and then fades from its
  tap to the newest, so at most two taps ever sound. A change whose code never played, its swap overtaken by a newer
  change's before a cycle ran, is never faded to: the newest wins.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes), never a stop: the
  kept channels' lines and fades carry on sample for sample across the swap, a fade in flight included. A channel
  added starts from rest, a silent line on its own delay with no fade, so it plays zeros until its delay has passed.
  The latency is declared again over the new count.
- **A start begins from rest.** A stop and a start keep the configuration, and the start silences every line and
  settles each channel on the delay it reads then, with no fade, so nothing from before the stop ever comes out (a
  delay changed while stopped is taken at the start this way); the start's 5 ms fade-in is the framework's
  ([architecture.md](architecture.md#fades)).
- **Memory.** Each channel's line holds the longest delay, 1000 ms at the graph rate (192 kB at 48 kHz, 768 kB at
  192 kHz), made on the main loop when the channel is made and kept by the instance; a change never allocates in
  the code.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `limiter`

A brickwall ceiling with lookahead on every channel: it protects speakers and keeps a summed bus out of clipping. No
output sample goes above the ceiling. Its ceiling, release and link are live, its lookahead is a change in place that
crossfades and declares the new latency, and its channel count reshapes it in place. Nothing restarts it.

```conf
node limiter guard { ceilingDb -1; lookaheadMs 5; }
route zone:out.1 guard:in.1;
route zone:out.2 guard:in.2;
route guard:out.1 speakers:play.1;
route guard:out.2 speakers:play.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `ceilingDb` | decimal | -30 to 0 dBFS | -1 | live, a 20 ms ramp | `ceilingDb: must be a number of dB from -30 to 0` |
| `releaseMs` | decimal | 1 to 2000 ms | 100 | live, a step | `releaseMs: must be a number of ms from 1 to 2000` |
| `lookaheadMs` | decimal | 0 to 20 ms | 5 | in place, crossfaded over 20 ms | `lookaheadMs: must be a number of ms from 0 to 20` |
| `link` | boolean | `true` or `false` | `true` | live, a step crossfaded over 20 ms | `link: must be true or false` |

| Meter | Kind | Reads |
|---|---|---|
| `reduction` | reduction, 0 to 40 dB | The most gain reduction the output got in the window, `−20·log10 g` of the lowest gain applied to any channel ([writing-a-node-type.md](writing-a-node-type.md#meters)); 0 for a signal under the ceiling. A meter reads within its range, so a reduction past 40 dB (peaks more than 40 dB over the ceiling) reads 40 while the full gain is applied |

- **The ceiling.** It detects sample peaks (not true peaks between samples). Each sample's needed gain, the ceiling over
  its magnitude or 1 at or below it, is worked out as it enters the line, `L = round(lookaheadMs × rate / 1000)` frames
  before it plays (`FrameClock::framesNearest`: 5 ms is 240 frames at 48 kHz). The gain applied as a sample plays is
  the average over `L + 1` frames of the sliding minimum of the needed gain over `L + 1` frames (`ear_dsp`'s
  `SlidingMin`, [writing-a-node-type.md](writing-a-node-type.md#dynamics)): every minimum averaged covers that
  sample, so the average is never above its need, and the gain falls linearly over the `L + 1` frames that end on a
  peak, reaching its need as it plays. It recovers with a one-pole release on the gain, `1 − 1/e` of the way back in
  `releaseMs`, which only ever rises toward the average, never past it. The sums are in fixed point (2^30 for a gain of
  1, rounded down), so they never drift. With no lookahead the gain falls in the sample itself. So no sample comes out
  above the ceiling but by a float's rounding (a millionth), and a signal under it comes out exactly, `L` frames late.
- **Link.** With `link` (the default) one gain, from the loudest channel's needed gain, goes to every channel, so a
  stereo image never shifts; without it each channel has its own. Both envelopes run at all times, and a step of
  `link` crossfades the applied gain linearly between them over 20 ms (frame `i` of the fade its `(i + 1)`th step); a
  step back mid-fade turns it around from where it is. Each gain meets the ceiling, so their mix does. A start takes
  the `link` it reads then, with no fade.
- **A ceiling that moves.** `ceilingDb` ramps over 20 ms, and a sample's need is worked out against the lower of the
  ceiling's value and its target as it enters, so a ceiling ramping down is met by every sample that enters after the
  edit. The samples already in the line then were limited against the higher ceiling: each plays scaled by the
  ceiling of the frame it plays on over the one it was limited against, a factor that follows the ceiling's own ramp
  (never a step) for at most `L` frames, so no sample plays above the ceiling of its own frame, however the ceiling
  moves. A ceiling ramping up leaves the factor 1; a steady one leaves it exactly 1.
- **Latency.** Its configuration declares `in` to `out` a path of `{L, L}`
  ([writing-a-node-type.md](writing-a-node-type.md#latency)), so a sink behind it stamps its chunks that much later
  and a source before it is told that much more playback latency.
- **Why the lookahead is in place, not live.** It changes the declared latency, which only a change version declares
  ([writing-a-node-type.md](writing-a-node-type.md#change-marks), rule 3): a change of `lookaheadMs` (or of
  `channels`) is a [change in place](architecture.md#changes-in-place), `reconfiguring` and back to `running`, never a
  stop. Each change version answers with a new code reading the same lines from the new tap, and declares the path
  again; the new latency is carried at the commit point, with the swap.
- **A change of lookahead crossfades over 20 ms.** Each channel's line (sized for 20 ms when the channel is made) and
  the tap crossfade are the instance's (`ear_dsp`'s `DelayLine` and `TapCrossfade`,
  [writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)), so the read tap fades linearly
  from the old to the new as `delay`'s does ([#delay](#delay)). While both taps sound, each detector runs an envelope
  per tap, each timed to its own tap, and the applied gain is the lower of the two: the output mixes two samples with
  weights summing to 1, each under the ceiling at that gain, so the mix is. The new tap's envelope is primed on the
  frame its fade begins: every minimum before then is the least need of the samples the line holds that the tap plays
  next (the sliding minimum already holds them), and its gain starts no higher than the sounding one's; when the fade
  ends the new envelope's gain is brought no higher than the old one's was, so the applied gain carries on with no step
  up. A second change that commits while the fade runs waits for it to end (a fade in flight finishes first), so there
  are never more than two taps or two envelopes. A signal under the ceiling plays through it as `delay`'s fade does,
  frame for frame.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes), never a stop: the
  kept channels' lines, detectors and the shared tap fade carry on sample for sample, and unlinked their output is
  exactly that of a node not reshaped. A channel added starts from rest, a silent line and no reduction. Linked, the
  added channels join the one detector from their first frame.
- **A start begins from rest.** A stop and a start keep the configuration, and the start silences every line, clears
  every detector and settles on the lookahead and `link` it reads then, with no fade, so it plays as a new node does;
  the start's 5 ms fade-in is the framework's ([architecture.md](architecture.md#fades)).
- **Cost and memory.** Every channel has its own detector beside the linked one, each a sliding minimum and two
  envelopes over 20 ms at the graph rate, with its line: about 27 kB a channel at 48 kHz, 108 kB at 192 kHz, made on
  the main loop and kept by the instance; the code never allocates.
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `compressor`

A feed-forward compressor on every channel: it evens out level, and with its `key` input it ducks, so music drops
under an announcement. Every adjustment is live but the channel count and `key`, which reshape it in place. Nothing
restarts it.

```conf
node compressor duck { key true; thresholdDb -40; ratio 10; attackMs 5; releaseMs 400; }
route music:out.1 duck:in.1;
route music:out.2 duck:in.2;
route doorbell:out.1 duck:key.1;      # the announcement drives the duck
route doorbell:out.1 zone:in2.1;      # and is mixed in over the ducked music
route duck:out.1 zone:in1.1;
route duck:out.2 zone:in1.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `thresholdDb` | decimal | -60 to 0 dBFS | -20 | live, a 20 ms ramp | `thresholdDb: must be a number of dB from -60 to 0` |
| `ratio` | decimal | 1 to 20 | 4 | live, a 20 ms ramp on its logarithm | `ratio: must be a number from 1 to 20` |
| `kneeDb` | decimal | 0 to 24 dB | 6 | live, a step | `kneeDb: must be a number of dB from 0 to 24` |
| `attackMs` | decimal | 0.1 to 200 ms | 10 | live, a step | `attackMs: must be a number of ms from 0.1 to 200` |
| `releaseMs` | decimal | 1 to 5000 ms | 150 | live, a step | `releaseMs: must be a number of ms from 1 to 5000` |
| `makeupDb` | decimal | -24 to 24 dB | 0 | live, a 20 ms ramp | `makeupDb: must be a number of dB from -24 to 24` |
| `link` | boolean | `true` or `false` | `true` | live, a step | `link: must be true or false` |
| `key` | boolean | `true` or `false` | `false` | in place, changes the ports | `key: must be true or false` |

| Meter | Kind | Reads |
|---|---|---|
| `reduction` | reduction, 0 to 40 dB | The most smoothed gain reduction of any channel in the window, before makeup (makeup is not reduction): a duck shows its depth here ([writing-a-node-type.md](writing-a-node-type.md#meters)); 0 for a signal under the threshold. A meter reads within its range, so a reduction past 40 dB (at a low threshold and a high ratio, 57 dB for a 0 dBFS level at -60 and 20) reads 40 while the full reduction is applied |

- **The gain.** Each frame the level is the sample's `20·log10|x|` (a sample peak, no average), with `link` the
  largest across the channels. `ear_dsp`'s `GainComputer` maps it through `thresholdDb`, `ratio` and the soft knee
  `kneeDb` wide centred on the threshold to a gain reduction in dB
  ([writing-a-node-type.md](writing-a-node-type.md#dynamics)), and a `PeakFollower` per channel smooths that reduction,
  `1 − 1/e` of the way in `attackMs` while it rises and in `releaseMs` while it falls. Channel `c`'s output is
  `in.c × 10^((makeupDb − r_c) / 20)`, `r_c` its follower's value on that frame. So a steady level comes out on the
  curve, a 0 dBFS level at threshold -20 and ratio 4 down 15 dB, and a signal under the threshold whose follower is at
  rest comes out exactly.
- **Smoothed after the gain computer.** The follower runs on the computed reduction, not on the level (Giannoulis,
  Massberg and Reiss's decoupled peak smoothing of the gain reduction), so whatever moves the computed reduction (the
  level, a threshold or ratio that ramps, a step of `kneeDb` or `link`) reaches the output no faster than the attack
  and release allow: a step of the knee at a level on it moves the gain at the attack or the release, never at once.
  The threshold's and ratio's ramps are kept anyway, as cheap. A step of `attackMs` or `releaseMs` takes the new pole
  from the next block, the value carried on. `makeupDb` is a plain gain after the reduction, ramped over 20 ms in dB.
- **Link.** Every channel has its own follower at all times. With `link` each follows the one reduction computed from
  the loudest channel, so a stereo image never shifts; without it each follows its own channel's. A step of `link`
  changes what each follower follows, and each moves to it at the attack or the release: unlinked, a quiet channel that
  was pulled down by a loud one releases; linked again, it is taken down at the attack. A channel a reshape adds joins
  from no reduction, at the attack, so for its first `attackMs` or so it is under the others' reduction.
- **Key.** With `key` the level is read from the `key` bank (`key.c` for channel `c` unlinked, the loudest key channel
  linked) instead of `in`, so another signal ducks this one; `in` is only played through at the gain. A change of
  `key` is a [reshape in place](architecture.md#reshapes), never a stop: the change version gives a new code that reads
  the level from the new bank from its first block, and the followers carry the switch on. There is no crossfade of
  the detector's input, since turning `key` off removes the `key` bank at the swap and the new code has none to fade
  from: the level becomes `in`'s and the gain moves to it at the attack or release. Turning `key` on, the new bank
  reads zeros until its routes link, so the level falls to silence and the gain releases toward no reduction at
  `releaseMs` until the key's signal arrives and the attack takes it down again.
- **Latency.** Its configuration declares `in` to `out` and, with `key`, `key` to `out` paths with no delay
  ([writing-a-node-type.md](writing-a-node-type.md#latency)), so the key's source is told the playback latency behind
  `out` too, and a sink downstream hears the paths through `in` and `key` side by side. A change version that declares
  any path replaces the plan, so a change of `key` declares both again, or `in`'s alone; one of `channels` alone
  declares none and the paths stay. It holds no audio: a sample leaves on the frame it came in.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes): the kept channels'
  followers are the instance's (`ear_dsp`'s `ChannelStates`,
  [writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)), so they carry on sample for
  sample, and unlinked their output is exactly that of a node not reshaped. With `key` the `key` bank grows and shrinks
  with `in`.
- **A start begins from rest.** A stop and a start keep the configuration, and the start brings every follower to no
  reduction, so it plays as a new node does; the start's 5 ms fade-in is the framework's
  ([architecture.md](architecture.md#fades)).
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `gate`

A noise gate on every channel: it closes on near-silence, so hiss and hum between tracks and the noise of an idle RTP
stream are not heard, and with its `key` input another signal opens it. Every adjustment is live but the channel count
and `key`, which reshape it in place. Nothing restarts it.

```conf
node gate quiet { thresholdDb -55; hysteresisDb 6; holdMs 100; releaseMs 400; }
route radio:stream.1 quiet:in.1;
route radio:stream.2 quiet:in.2;
route quiet:out.1 zone:in1.1;
route quiet:out.2 zone:in1.2;
```

| Key | Kind | Rule | Default | Change | Refused with |
|---|---|---|---|---|---|
| `channels` | whole number | 1 to 64 | 2 | in place, changes the ports | `channels: must be a whole number of channels, 1-64` |
| `thresholdDb` | decimal | -90 to 0 dBFS | -60 | live, a 20 ms ramp | `thresholdDb: must be a number of dB from -90 to 0` |
| `hysteresisDb` | decimal | 0 to 20 dB | 3 | live, a step | `hysteresisDb: must be a number of dB from 0 to 20` |
| `rangeDb` | decimal | -90 to 0 dB, -90 silence | -90 | live, a 20 ms ramp | `rangeDb: must be a number of dB from -90 to 0` |
| `attackMs` | decimal | 0.1 to 50 ms | 1 | live, a step | `attackMs: must be a number of ms from 0.1 to 50` |
| `holdMs` | decimal | 0 to 2000 ms | 50 | live, a step | `holdMs: must be a number of ms from 0 to 2000` |
| `releaseMs` | decimal | 1 to 5000 ms | 200 | live, a step | `releaseMs: must be a number of ms from 1 to 5000` |
| `link` | boolean | `true` or `false` | `true` | live, a step | `link: must be true or false` |
| `key` | boolean | `true` or `false` | `false` | in place, changes the ports | `key: must be true or false` |

| Meter | Kind | Reads |
|---|---|---|
| `reduction` | reduction, 0 to 90 dB | The most any channel's gain was below 0 dB in the window, as it moves: 0 while open, `−rangeDb` for a gate settled closed, 90 for a closed gate at `rangeDb -90` (silence) |
| `open` | light | On for a window in which any channel's gate was open, its hold counted: what the threshold decided, while the bar says what the gain is doing |

- **The level.** Each channel's level is a peak hold: the largest `|x|` of what it detects over the last 20 ms
  (`ear_dsp`'s `SlidingMin` on `−|x|`, [writing-a-node-type.md](writing-a-node-type.md#dynamics)), so a sine of 50 Hz
  or above never falls between its peaks and chatters, and a level stays up for 20 ms after the signal stops. With
  `link` the gate's level is the largest of the channels' peak holds; with `key` each channel's peak hold reads
  `key.c` instead of `in.c`, as `compressor`'s level does ([#compressor](#compressor)).
- **The decision.** A gate opens on a frame whose level is above `thresholdDb`, and stays open while the level is at
  or above `thresholdDb − hysteresisDb`; once it has been below that close level for more than `holdMs` (rounded to
  whole frames) it closes, so with no hold it closes on the first frame below. A level between the two never changes
  it, opening or closing. The decision runs on every frame, at the threshold's ramp where it ramps, so a ramping
  threshold opens it on the frame it passes the level. A step of `hysteresisDb` or `holdMs` takes effect from the next
  block, a hold in progress compared with the new `holdMs`.
- **The gain.** Each channel's gain follows its gate's decision as a reduction in dB, after it (Giannoulis, Massberg
  and Reiss's decoupled smoothing, as `compressor`'s), with `ear_dsp`'s `PeakFollower`: toward 0 dB while open, at
  `attackMs` (1 − 1/e of the way in that time), and toward `rangeDb` while closed, at `releaseMs`. Channel `c`'s output
  is `in.c × 10^(−r_c / 20)`, `r_c` its follower's value on that frame. So whatever moves the decision (a burst, the
  threshold's ramp, a step of `hysteresisDb`, `holdMs` or `link` that opens or closes it) reaches the output at the
  attack or the release, never at once, and a gate that has been open long enough plays its input exactly.
  `rangeDb` ramps over 20 ms, a closed gain following it at the attack or the release.
- **Silence.** `rangeDb -90` is silence: once a closing gain is within 0.1 dB of -90 it is taken there and the channel
  plays exact zeros, its reduction reading 90, a last step of at most 10^(−89.9/20) of the signal (below -89 dBFS). At
  any other range a closed gate plays its input at that gain. The row's low end is not marked `minIsSilence`, since an
  open gate at -90 plays its input ([writing-a-node-type.md](writing-a-node-type.md#decimal-rows)).
- **Link.** Every channel has its own peak hold, decision and follower at all times, and the linked decision runs on
  every frame too. With `link` each channel's gain follows the linked decision, so a stereo image never shifts; without
  it each follows its own. A step of `link` changes which decision each gain follows, and each moves to it at the
  attack or the release: unlinked, a quiet channel a loud one held open closes as its own decision says (at once if
  its own level never opened it); linked again, it opens at the attack.
- **Key.** With `key` the level is read from the `key` bank (`key.c` for channel `c` unlinked, the loudest key channel
  linked) instead of `in`, so another signal opens the gate; `in` is only played through at the gain. A change of
  `key` is a [reshape in place](architecture.md#reshapes), never a stop: the change version gives a new code that reads
  the new bank from its first block, and the peak holds, decisions and followers carry the switch on, so for 20 ms the
  peak hold still holds the old bank's peaks. Turning `key` on, the new bank reads zeros until its routes link, so the
  gate closes once the old peaks have left the hold.
- **Latency.** Its configuration declares `in` to `out` and, with `key`, `key` to `out` paths with no delay
  ([writing-a-node-type.md](writing-a-node-type.md#latency)), declared again as `compressor`'s are: a change of `key`
  declares both again, or `in`'s alone; one of `channels` alone declares none and the paths stay. It holds no audio: a
  sample leaves on the frame it came in.
- **Channels in place.** A change of `channels` is a [reshape in place](architecture.md#reshapes): the kept channels'
  state is the instance's (`ear_dsp`'s `ChannelStates`, with the linked decision in a block of its own,
  [writing-a-node-type.md](writing-a-node-type.md#state-across-a-change-and-a-start)), so they carry on sample for
  sample, and unlinked their output is exactly that of a node not reshaped. A channel added starts closed at the
  range, its peak hold silent. With `key` the `key` bank grows and shrinks with `in`.
- **A start begins closed.** A stop and a start keep the configuration, and the start brings every channel to rest:
  its peak hold silent, its decision closed and its gain at the range read on its first frame, so it plays as a new
  node does and opens at the attack; the start's 5 ms fade-in is the framework's
  ([architecture.md](architecture.md#fades)).
- It acquires nothing, so it runs as soon as its block is ready. It has no restart row.

## `file`

Records its two inputs into a 32-bit float stereo WAV file at the graph frequency.

```conf
node file rec { path "take1.wav"; }
```

| Key | Kind | Rule | Refused with |
|---|---|---|---|
| `path` | text, required | Relative to the recordings folder (`--recordings-dir`): non-empty, not absolute, no `..` component | `path: missing`, `path: must be a non-empty string`, `path: must be relative to the recordings folder, without ".."` |

- **One writer per path.** Its path is a [recording](writing-a-node-type.md#recordings) and so a claim, judged
  before the file is touched: a second `file` node on a path another one records to fails `start-failed: cannot open
  take1.wav: held by node <first>`, and the first one's file is left as it is (`take1.wav` and `./take1.wav` are one
  path). Removing one node and adding another on its path in one edit works: the new one waits until the old one's
  file is finished and closed, then opens it.
- **Where it writes.** The file is opened beneath the recordings folder only (`openat2` with
  `RESOLVE_BENEATH` on the folder's descriptor, held from boot), so a symlink that leads out fails
  the node `start-failed: cannot open <path>: it leads outside the folder`, and so does a missing subfolder (none is
  made). It is created or truncated on ear's I/O thread before the node is configured, never on the main loop; an
  open past 5 s fails it `start-failed: cannot open <path>: not opened within 5 s`.
- **How it writes.** It writes no audio code: the framework's pass-through copies `record` to its
  inside bank `writer`, whose sink holds 2 s of ring. The WAV is opened on the sink's own thread,
  never the main loop or the realtime thread; if libsndfile refuses it, the node fails
  `start-failed: cannot open <path>: <reason>` before it is configured, and if the open has not
  finished within 5 s, `start-failed: the sink writer's consumer did not begin within 5 s`.
- **What it records.** Every cycle its code drove, sample for sample (its bank is never faded), and
  none while it is stopped: a stop closes nothing, a start appends again. The file is complete once
  its configuration is torn down (a restart, a disable, a removal, or ear stopping). A restart
  finishes the old file and truncates and opens the path afresh.
- **A failed file node stays failed** (`recovery::none()`): it never
  [recovers](architecture.md#recovery) by itself, and waits for `node.start` or `node.restart`.
  *Why:* a retry configures afresh, which would truncate the recording it was writing, and an
  hour's take would be lost to a failure nobody saw.
- **Drops.** A full ring drops frames and counts them; the count is the `dropped=` of the node's
  `removed` record and `droppedFrames` on `node.gone`. A short write (a full disk) is said once, as
  a note, `write-short <path>: <reason>`.

## `player`

Plays audio files from the media folder (`--media-dir`): one file, or every audio file of a folder in name order,
gapless or crossfaded, in stereo at the graph rate whatever each file's own rate and channels.

```conf
node player music { path "albums/Blue"; crossfadeS 3; loop true; }
route music:out.left desk:play.1;
route music:out.right desk:play.2;
```

| Key | Kind | Rule | Default | Refused with |
|---|---|---|---|---|
| `path` | text, required | A file, or a folder whose audio files play, relative to the media folder: non-empty, not absolute, no `..` component; changed in place | | `path: missing`, `path: must be a non-empty string`, `path: must be relative to the media folder, without ".."` |
| `loop` | boolean | Start the list again after its last track; changed in place | `false` | `loop: must be true or false` |
| `crossfadeS` | decimal | Each change of track overlaps the next by this long, 0 to 10 s in tenths; 0 is gapless; changed in place | `0` | `crossfadeS: must be a number of s from 0 to 10` |

- **What it plays.** A `path` naming a file plays that file, whatever its name. One naming a folder plays the regular
  files directly in it (not its subfolders, nor a symlink that leads out) whose names end, in any case, in `.wav`,
  `.aif`, `.aiff`, `.aifc`, `.flac`, `.mp3`, `.ogg`, `.oga`, `.opus`, `.m4a`, `.m4b`, `.mp4`, `.aac`, `.alac`, `.caf`,
  `.mka`, `.wma`, `.wv` or `.ape`, in byte order of their names (so `01 …` before `02 …`); others (`cover.jpg`) are not
  listed. The list is read again at the start of every pass, so files added to a folder play on the next one. Every
  path is opened beneath the media folder only ([writing-a-node-type.md](writing-a-node-type.md#the-media-folder)).
- **Decoding and the rate.** FFmpeg (libavformat and libavcodec, the image's Debian packages) decodes each track, and
  libswresample converts it to the graph rate in the node, so the outputs always run at the graph rate and a 44.1 kHz
  file plays at its pitch in a 48 kHz graph; a track at the graph rate passes sample for sample. *Why in the node, not
  a converter companion:* the owner's choice (2026-12-03), so that two tracks at different rates can be mixed into one
  output for a crossfade; a file has no clock of its own, so the ratio is fixed per track and nothing drifts
  ([architecture.md](architecture.md#the-timing-model), rule 5). A packet the decoder refuses as damaged is skipped, as
  players do; a read error ends the track early.
- **Stereo, always.** Outputs `out.left` and `out.right`; no inputs. libswresample makes each track stereo in the
  pass that resamples it: a stereo track is itself, a mono one plays at its level on both sides, and one of more
  channels is downmixed by its speakers (FFmpeg's matrix for its layout, or its default layout for the channel count
  when the file names none), scaled so no output sums past full scale. *Why fixed:* the node plays music, which is
  stereo; a downmix by speaker layout is right where a channel-for-channel mapping drops or misplaces channels, and
  outputs that never change shape need no setting and no restart.
- **Gapless and crossfade.** With `crossfadeS 0` one track's first frame follows the last's at once. Otherwise every
  change of track overlaps the two by `crossfadeS`, an equal-power fade (cosine out, sine in): at a track's end its
  last `crossfadeS` (or all of it, if shorter) overlaps the next one's start, and `next`, `previous` and the end of the
  list fade the same way. A change of `crossfadeS` or `loop` takes effect at the next change of track; a change of
  `path` plays the new list from its top at once.
- **The source.** The node writes no audio code: a decoder on its own loop (`ear-decoder <node>`) renders the
  programme into a source of 200 ms (rounded up to a power of two frames) on the inside bank `from_file`, passed
  straight to `out` ([writing-a-node-type.md](writing-a-node-type.md#sources)). The source has no clock: the ring
  paces the decoder. An action is heard within that ring's length; one that cuts (`next` or `previous` with no
  crossfade, `seek`, a new `path`) clears the ring, whose next 5 ms fade out.
- **Stop and start.** A stop drops what the ring holds; a start plays the list from its top. A restart does the same in
  a new configuration.
- **Failures.** A path that cannot be listed (missing, unreadable, leading out of the folder) fails the node `lost:
  cannot read <path>: <why>`; so does a pass in which no track could be played, `lost: no track of the list could be
  played`. A track that will not open or decode is skipped with `track-skipped` and the next plays. A folder with no
  audio file in it is no failure: its state is `empty`. A host with no media folder (a test's) fails the node
  `start-failed: configure threw: no media folder in this host`. A failed node tries again by itself, after the
  [wait](architecture.md#recovery) for a node that had rested (the list is read only once the node runs, so a path
  that cannot be listed fails it after it rested), and plays the list from its top. `node.restart` plays it again at
  once.

### The player's status, events and actions

The node reports through the framework ([writing-a-node-type.md](writing-a-node-type.md#status-and-events)); every
field is the decoder loop's, and belongs to the configuration (a restart resets them).

| Field | Kind | Means |
|---|---|---|
| `state` | `playing`, `paused`, `ended` or `empty`; `ended` at first | On the node's box. `ended`: past the list's last track (or not yet started); `empty`: the path holds no audio file |
| `track` | text | The track playing, its path in the media folder; `""` once the list ended |
| `index`, `count` | numbers | Its place in the list, from 1, and the list's length |
| `rate` | number, Hz | The track's own rate, before it is converted to the graph's |
| `positionS` | decimal, s | How far into the track the decoder is, every 250 ms in tenths; what is heard trails it by the ring |

| Event | Severity | Sentence |
|---|---|---|
| `track-started` | `info` | `playing {track}`, as the track's first frame is rendered |
| `track-skipped` | `warn` | `skipped {track}: {reason}`, FFmpeg's or the folder's words |
| `list-ended` | `info` | `the list ended` |

Actions ([control-port.md](control-port.md#actions), `node.invoke`), each on the decoder loop:

| Action | Arguments | What |
|---|---|---|
| `next` | none | The next track, crossfaded or cut; after the last, the list ends (with `loop`, its first). Once the list ended, it plays from the top |
| `previous` | none | The track before; on the first track, that track from its start |
| `pause` | none | What the ring holds plays out, then silence (no shortfall); `state` `paused` |
| `resume` | none | Plays on from where it paused |
| `seek` | `seconds` (decimal, 0 to 10^7, in thousandths) | The track playing from that time, a cut; past its end, the next track. Refused `no track is playing` when the list ended |

## `card`

A sound card through ALSA, behind the node's port block.

```conf
node card desk { card MOTU; playback 2; }
node card mic  { card USB2; capture 1; }
```

| Key | Kind | Rule | Default | Refused with |
|---|---|---|---|---|
| `card` | text, required | The ALSA card id as in `/proc/asound/cards`: 1 to 15 of letters, digits, `-`, `_`. Never an index or an ALSA device string | | `card: must be an ALSA card id, 1-15 characters of [A-Za-z0-9_-] (as in /proc/asound/cards)` |
| `playback` | whole number | 0 to 64 channels | 0 | `playback: must be a whole number of channels, 0-64` |
| `capture` | whole number | 0 to 64 channels | 0 | `capture: must be a whole number of channels, 0-64` |
| (across) | | at least one of `playback` and `capture` above 0 | | `playback or capture: at least one must be above 0` |

- Inputs `play.1`..`play.N` (N = `playback`) pass straight through to the inside bank `to_card`,
  joined to a playback ALSA node `<node>.playback`; a capture ALSA node `<node>.capture` feeds the
  inside bank `from_card`, which passes to outputs `capture.1`..`capture.M`. The type writes no
  audio code.
- The card opens at the graph frequency, as `hw:CARD=<id>,DEV=0`. *Why only a card id:* no user
  text reaches ALSA unparsed, and ALSA's `file` plugin can run commands.
- **Finding the id.** The `card` row's schema says `valuesFrom: "soundCards"`: a client offers the
  ids `soundCards.get` lists ([control-port.md](control-port.md#sound-cards)), each with its name,
  whether its device 0 is open, which other node uses it, and whether ear's `/dev/snd` can reach it,
  and the editor draws the row as a pick that still takes a typed id ([editor.md](editor.md#the-card-pick)).
  The list is a hint: a card not plugged in yet is still a good value.
- **The card never drives the graph's clock.** ear's internal clock always does; a linked card
  follows it, resampled to it, so no output is bit-perfect, and its rate takes a few seconds to
  settle after it starts ([engine.md](engine.md#sound-cards)).
- The node is `running` once the card's PCM runs and every channel is linked. A card that cannot
  open, or is lost later (unplugged, a rate the kernel refuses, a link that fails), makes the node
  `failed engine-refused: <detail>`; its block and routes stay, and the rest of the graph keeps its
  clock. A card that opens but whose PCM has not run within 10 s fails it `engine-refused: the card
  never started: <card id>` ([engine.md](engine.md#readiness-deadlines)). A card node never
  [recovers](architecture.md#recovery) by itself (`recovery::none()`): `node.restart` or `node.start`
  opens the card afresh, as does `node.update` with changed settings; an update with the same
  settings changes nothing. *Why:* a card that failed because its USB device wedged would be opened
  again on ear's main loop every minute, and whether that open can block the whole of ear (the
  limit below) is not yet checked on the hardware.
- A **stopped** card keeps its device open and plays the block's silence; a **disabled** one
  releases the device, so another program may use it.
- Changing `playback` or `capture` changes the node's ports, so the node is replaced (its routes
  are removed and added again).
- **A known limit:** ALSA's open, drop and close run on ear's main loop, so a USB card that wedges
  inside the kernel can block every node and the control port's graph requests until ear restarts.
  The main-loop watchdog reports it.
- **A MOTU (or any card that validates rates)** fails at open when the graph frequency is not the
  rate set on the card; that fails the card node only. The MOTU 24Ao and its Linux quirks
  are the `ear-on-talos` skill's (`.claude/skills/ear-on-talos/SKILL.md`).

## `rtp`

Receives one RTP audio stream from the network, such as FPP's.

```conf
node rtp fpp { address "0.0.0.0"; port 5004; format "L24"; channels 2; rate 48khz; latencyMs 100; }
```

| Key | Kind | Rule | Default | Refused with |
|---|---|---|---|---|
| `address` | text, required | `0.0.0.0` (any sender) or an IPv4 multicast group, 224.0.0.0 to 239.255.255.255, as a plain dotted quad | | `address: must be "0.0.0.0" or an IPv4 multicast group (224.0.0.0-239.255.255.255), as a dotted quad` |
| `port` | whole number, required | 1 to 65535 | | `port: must be a whole number, 1-65535` |
| `format` | text, required | `L16` or `L24` (big-endian PCM) | | `format: must be "L16" or "L24"` |
| `channels` | whole number, required | 1 to 64 | | `channels: must be a whole number, 1-64` |
| `rate` | rate | 8 kHz to 192 kHz, the sender's rate: `44.1khz` in `ear.conf`, `44100` (Hz) on the control port | the graph frequency | `rate: must be a rate from 8khz to 192khz (on the control port, a whole number of Hz)` |
| `latencyMs` | whole number | 1 to 1000, the receive buffer | 100 | `latencyMs: must be a whole number of milliseconds, 1-1000` |

- Outputs `stream.1`..`stream.N`; no inputs. The receiver, `<node>.rtp`, feeds the inside bank
  `from_rtp`, passed straight through. The receiver's `latencyMs` is latency beyond `from_rtp`
  ([engine.md](engine.md#latency-per-bank-pair)), carried to `stream`, so downstream nodes are
  told it.
- The stream follows the graph's clock and never drives it. A sender at another rate is
  resampled to the graph frequency.
- **Changes in place.** A change of `address`, `port`, `format`, `rate` or `latencyMs` is made
  without a restart ([architecture.md](architecture.md#changes-in-place)): `node fpp
  reconfiguring: port`, then `running`. `stream` is held silent (a 5 ms fade to zero), the
  receiver replaced, and `stream` fades back in once the new one runs; so the audio is silent for
  as long as PipeWire takes to load the new receiver (not yet measured). On a new port the new receiver is made
  beside the old one, which keeps its port until the change commits and is destroyed then
  (make-before-break, [writing-a-node-type.md](writing-a-node-type.md#make-before-break)); on the
  same port, break-first (the old one destroyed, then the new one made: two receivers on one port
  would split its datagrams). A new port is claimed first: one held by another node or program
  falls back to a restart (`could not apply port in place: ...`), which then fails as a start on
  that port would. `channels` makes the ports, so a
  change of it replaces the node.
- **Why only those addresses:** a unicast address does not mean "this host's address" to
  PipeWire: it would hear only that sender, and only when it sends from the same port it sends to.
  A host name is refused because looking it up blocks the main loop (15 s for `fpp.local` once).
- **No packets is not a failure.** With no sender the node is `running` and silent (its meters show
  it). A sender that restarts (a new SSRC) is heard again.
- **Status:** `receiving` (a flag, on the node's box): whether packets arrive, the receiver's own
  word, copied by the framework ([writing-a-node-type.md](writing-a-node-type.md#status-fields)).
  It turns `false` between one and two seconds after the last packet, and `true` at the next. A
  receiver starts out saying it receives, before any packet, so a node with no sender reads
  `receiving` for about a second after it starts, until the module's first check
  ([engine.md](engine.md#rtp-receivers)).
- **One node per UDP port.** The port is the node's [claim](writing-a-node-type.md#claims), judged
  before its receiver is made. A second `rtp` node on it fails at once,
  `node fpp2 failed start-failed: cannot bind UDP port 5004: held by node fpp`, even when the two
  listen to different multicast groups (allowing that waits for a multicast test). A port another
  program holds fails the node at once with the kernel's reason,
  `node fpp failed start-failed: cannot bind UDP port 5004: Address already in use`; on a multicast
  `address`, a program that shares the port with `SO_REUSEADDR` (a monitor listening to the group)
  is left to share it, as PipeWire's receiver would ([engine.md](engine.md#rtp-receivers)). Free the port
  and the node runs at its next attempt, after the [wait](architecture.md#recovery) for a node that
  never rested, or at once on `node.start` or `node.restart`. A node removed and another added on its port in one
  edit, or two nodes swapping ports, wait for the old one to let go (`ear.claim-wait`, `waitingFor`
  `claim`), then run.
- **A program that takes the port after ear checked it** (between the claim's probe and the
  receiver's bind) is not caught there: PipeWire only logs the failed bind, so the node stays
  `configuring` waiting for `fpp.rtp`, and fails at the receiver's 5 s readiness deadline,
  `node fpp failed engine-refused: the RTP receiver never ran (UDP port 5004 held?)`
  ([engine.md](engine.md#readiness-deadlines)).
- **A packet lost or out of order** resets the receiver, so about `latencyMs` of silence follows.
  Even one sending thread over loopback reorders packets under load.
- **Channel limits:** a datagram longer than 1280 bytes is cut short and garbled, so 1 ms packets
  at 48 kHz fit up to 8 channels of L24 or 13 of L16. The receiver's ring holds 4 MiB (about 455 ms
  of 64 channels of L24 at 48 kHz); a `latencyMs` near that overruns. `latencyMs` is rounded down
  to whole packet times (100 became 96.9 ms for 2-channel L16).
- Tested only with a sender on 127.0.0.1; multicast is not tested yet. Getting FPP's stream into a
  pod is the `ear-on-talos` skill's. The PipeWire facts behind all this are in
  [engine.md](engine.md#rtp-receivers).

**On an untrusted network.** The UDP port has no login, as port 7777 has none: anyone who reaches
it can play audio into the graph. Keep it reachable only from the sender's network.

- The receiver handles packets on the graph's one realtime data loop, and every resync (any
  sequence mismatch, or an overrun) zeroes its whole 4 MiB ring there. A flood of datagrams with
  changing sequence numbers (the source address and SSRC do not matter and can be spoofed) stalls
  every node's processing: cards underrun and `file` nodes drop frames. A `latencyMs` above what
  the ring holds for the stream does the same with no attacker.
- With `sess.ignore-ssrc` and `0.0.0.0`, a second sender is not dropped: two overlapping senders
  (an old FPP still sending while a new one starts) garble the audio for as long as both send.
- A malformed datagram logs one PipeWire warning on the realtime thread, so a flood of them floods
  the log; a group in `224.0.0.0/24` (which the grammar allows) brings steady non-RTP traffic.
- Each receiver costs a fixed 4 MiB ring, a connection and a socket, and the graph has no limit on
  its nodes: anyone who reaches port 7777 can add receivers until the pod runs out of memory.

**Not built:** a failure for a port taken between ear's probe and the receiver's bind (ear binding
the port itself and handing it over, or a PipeWire that reports it); multicast
tested, and a multicast-capable pod network; a larger datagram (`net.mtu`) for many channels, and
a `latencyMs` bound tied to the ring (`latencyMs * rate / 1000 * channels * bytesPerSample` under
4 MiB); packet handling on a data loop of its own (`context.data-loops` and the module's
`node.loop.class`); refusing `224.0.0.0/24` and other well-known groups; two `rtp` nodes on one
port for two multicast groups (a claim keyed by group and port); a limit on engine companions; SAP discovery; IPv6 and a sender-address filter; an
RTP sender.

## `sendspin`

Music Assistant's audio in and out, over the Sendspin protocol. Its outputs play what Music
Assistant sends; what is routed to its inputs is sent to Music Assistant.

```conf
node sendspin kitchen { server "ws://192.0.2.10:8927/sendspin"; name "Kitchen"; }   # dials
node sendspin porch { port 8928; name "Porch"; }                                      # listens, advertises
node sendspin study;                                                                  # listens on 8928, named "study"
```

| Key | Kind | Rule | Default | Refused with |
|---|---|---|---|---|
| `server` | text | `ws://<host>[:<port>]/<path>`: host a dotted quad or letters, digits, `-` and `.` (at most 253); path of `/` and `[A-Za-z0-9._~-]`; at most 512 bytes in all; no `wss://`, user, query or fragment | none: listen | `server: must be ws://<host>[:<port>]/<path>` |
| `port` | whole number | 1 to 65535, only without `server` | 8928 | `port: must be a whole number, 1-65535`; `port: only without "server"` |
| `name` | text | 1 to 64 bytes of UTF-8, no control characters | the node's name | `name: must be 1 to 64 bytes of UTF-8 with no control characters` |

- Outputs `from.left`, `from.right`; inputs `to.left`, `to.right`. The server sends FLAC 24 stereo,
  resampled by it to the graph frequency; the node sends PCM 24 stereo at the graph frequency when
  the server asks. The node follows the graph's clock and never drives it.
- **With `server` it dials; without, it listens** on `port` and advertises `_sendspin._tcp` over
  mDNS. Never both: the spec forbids a client dialling while it advertises, and a dialling node
  opens no listening socket. A host name is looked up on the library's transport thread, never on
  the main loop.
- **The connection is not the node's health.** The node is `running` with no server, its outputs
  silent; the graph keeps running whatever the server does. The connection is its status
  ([below](#status-and-events)).

### Pairing

Pairing by a code is required, for good: a server that approves the node without pairing gets no
roles and no audio (`connection` `connected` with `paired` false). To pair: get the node connected
(Music Assistant offers pairing only to a connected client, whichever side dialled), start pairing
in Music Assistant, read the code from the node's `pairingCode` and type it there. The code is a
callout: the editor shows it on the node as a banner
([editor.md](editor.md#status-events-and-diagnostics)), and standard output has it as a `status`
record (`node kitchen pairingCode "" -> 123-456`); from a script,

```bash
ear | jq -r 'select(.kind == "status" and .field == "pairingCode" and .to != "") | "\(.node) \(.to)"'
```

Once paired: the `paired` event, `pairingCode` back to `""` and `paired` true. A wrong code keeps
the same code showing.

20 wrong rounds hold pairing back (`pairingHeld` true, a callout) for this client's life; the
count is in memory, so `node.restart` (or a change of settings, or restarting ear) releases it,
while `node.stop` and `node.start` do not. Any network peer can burn these rounds (the spec does
not partition them by server or address).

### The identity file

Each node's identity and pairings are `<config-dir>/sendspin-<node>.key`, mode 0600: one JSON
object with audit fields (`createdAt`, `createdBy`, `changedAt`, `changedBy`) and the library's
blobs in base64url (private key, pairing secrets, output delay). At most 64 KiB, written whole on
each change through the confined folder, swapped in as `ear.conf` is. It holds a private key:
never log it or send it to the editor. It is the node's store `key`
([writing-a-node-type.md](writing-a-node-type.md#stores)): opened, narrowed and judged off the main
loop before any of the node's work runs, and created if missing, so a node that cannot trust its
file never runs.

- A wider mode is narrowed, not refused, at each boot for every key file in the folder (whatever
  its node) and at each configuration and save. *Why:* a Kubernetes `fsGroup` widens it on every
  mount. What boot cannot narrow is a `log` record from source `sendspin`.
- Renaming a node makes a new identity (re-pair); `node.remove` leaves the file, so a name added
  back inherits it. To wipe an identity, delete the file and `node.restart` the node.
- A file it cannot trust (not JSON, a missing field, a key of the wrong size, a symlink, too
  large) fails the node `start-failed` before it was ever `running`, left unchanged but for its
  mode: fix or delete it. No new identity is minted over it, or the server's trust would be lost
  silently. A missing file in a folder it cannot write fails the node too.
- A key file something else changed or removed since it was read fails the write
  (the `key-write-failed` event), and theirs stands. A write the disk has not finished within 5 s is judged
  by what the store then holds: written if it shows the new record, else `key-write-failed`
  (`not confirmed within 5 s`), though it may still land; the pairing holds for this run either
  way.

### Status and events

The node reports through the framework
([writing-a-node-type.md](writing-a-node-type.md#status-and-events)): its status fields are on
the wire (a node's `status`, `node.statusChanged`) and on standard output as `status` records, one
per change of a field, paced per field ([output-records.md](output-records.md#status)); its events
are `node.eventRaised` and `event` records. Every field is the worker's. They belong to the
configuration: a restart, a failure, a disable or a removal resets them (`node <n> status reset`),
while a stop, a start and a change in place keep them, the worker rewriting what the change
touched. The node writes no `note` records.

| Field | Kind | Means |
|---|---|---|
| `clientId` | text | The node's Sendspin client id, from its key file. A change in place keeps the id, so it writes no record |
| `connection` | `dialling`, `listening` or `connected`; unknown until the client is made | On the node's box. Back to `dialling` or `listening` once the connection read lost for 5 s (it reads lost through a re-handshake, hence the 5 s), and at a change in place. A dialling node redials then, and every 31 s until connected, so a server back after the first redial can take up to 31 s to be heard. With `running` and silent meters, `dialling` is no server yet, not a failure |
| `url` | text | The server it dials; `""` while it listens |
| `listenPort` | number | The port it listens on; 0 while it dials |
| `instance` | text | Its mDNS instance (`ear-<node, first 50 bytes>-<client id, first 8>`, or what probing renamed it to: [its listing](#its-listing)) once its listing is announced, while it listens and advertises; `""` otherwise, probing included |
| `serverName` | text | The connected server's name, made safe by the framework, at most 64 bytes; `""` with no server |
| `paired` | flag | The connected server is paired: only a paired one gets roles and audio. Written before `connection`, as `serverName` is, so a reader that sees `connected` has both |
| `pairingCode` | text, a callout | The code to type into Music Assistant (`123-456`), until the library clears it or pairing succeeds; `""` otherwise |
| `pairingHeld` | flag, a callout | 20 wrong rounds: attempts held back until a new client ([pairing](#pairing)) |
| `stream` | `none`, `flac`, `pcm` or `opus`; `none` at first | The codec of the stream the server plays to it. A format ear did not list leaves the sink full and silent, and the library closes the connection when its ring pins |
| `streamRate`, `streamChannels`, `streamBits` | numbers | The stream's format as the server announced it; 0 with no stream |
| `sending` | flag | The server asked for what is routed to `to`. While the node is stopped nothing reaches it all the same ([stop, restart, disable](#stop-restart-disable)) |
| `sendingRate` | number | What it sends at, the graph frequency, while `sending`; 0 otherwise |

| Event | Severity | Sentence |
|---|---|---|
| `paired` | `info` | `paired with server {server}`, the server's id made safe |
| `pairing-failed` | `warn` | `pairing failed: {reason}`, the reason `attempt-timeout`, `concurrent-attempt`, `method-not-supported`, `pairing-code-mismatch`, `user-cancelled` or `unknown`; a mismatch the library ended at its round limit also sets `pairingHeld` |
| `key-write-failed` | `error` | `its key file was not written, so the pairing holds for this run only: {detail}`: fix the folder and pair again. Raised on the thread that wrote, the worker's or one of the library's |
| `advertise-failed` | `warn` | `listening but not advertised over mDNS: {detail}`: give the server `ws://<address>:<port>/sendspin` |
| `renamed` | `info` | `listed over mDNS as {published}, as another responder holds {asked}` ([its listing](#its-listing)) |

### Failures

| What | The node | What to do |
|---|---|---|
| No server, or the server gone | `running`, outputs silent, inputs dropped; `connection` back to `dialling` or `listening` | Nothing: it redials |
| The listening port is held by another program or another `sendspin` node | `failed start-failed: cannot listen on port <p>: held by node <n>` or `: <reason>` | `node.update` to a free port. A program taking the port just after the check is not caught: the library only logs, and retries every 5 s |
| A key file it cannot trust | `failed start-failed: sendspin-<node>.key: <detail>`, before it ran, then `recovering` | Fix or delete the file: it tries again by itself after each [wait](architecture.md#recovery) for a node that never rested; `node.restart` or `node.start` (or a change of settings) tries at once |
| The library dying | `failed lost: the Sendspin client died: <what>` (or `the Sendspin client did not start`), then `recovering` | Nothing: it tries again by itself after the [wait](architecture.md#recovery) for a node that had rested; `node.restart` tries at once |
| The mDNS socket cannot open | Listening, not advertising; the `advertise-failed` event | Give the server the URL |
| A later key write fails | The `key-write-failed` event | Fix the folder; pair again |

### Stop, restart, disable

**A stopped `sendspin` node stays connected to Music Assistant** (the maintainer's decision): a stop
silences its audio and keeps its connection, pairing and library running, so Music Assistant still
lists the player with its roles, and `node.start` plays again at once, with no code asked. The
client lives as long as the node's configuration, not its run: a node restarted while stopped
connects again and rests stopped.

- **What Music Assistant sends while stopped** is not played. The stop drops what the node's
  source held, unplayed (the source's rule), and for the clock's undrained bound ([clock](#clock))
  the library waits on the stopped source as through a stall; after that its writes are played into
  nothing at the graph's rate and told to the library, so a stream goes on for as long as the stop
  lasts and the connection holds. At the start the stream plays from where it has got to. A stop
  shorter than the bound starts on what the library writes next: what the stop dropped is told
  played at the start (as a stop past the bound counts it with everything written), so the library
  corrects once, for the time it was held back, and is on the server's stamps after.
- **What is routed to `to` while stopped** does not reach the server: the node's code does not
  run, so nothing reaches its sink and the source role sends nothing (a server listening to it
  hears it go quiet; its stream is not ended). It resumes at the start.

| | Connection | Pairing | Port and key file |
|---|---|---|---|
| `node.stop`, `node.start` | Kept | Kept, and a held pairing stays held | Kept |
| `node.restart` | Goodbye (`shutdown`), then a new client from the key file, which dials or listens again | Kept in the key file; a held pairing is released | Released, then claimed and opened again |
| A change of `name`, `port` or `server` ([in place](#changes-in-place)) | Goodbye (`shutdown`), then a new client in the same configuration, which dials or listens again | Kept, from the key store's memory; a held pairing is released | A new port claimed first, the old one released once the change is made; the key file not read again |
| `node.disable`, `node.remove` | Goodbye (`shutdown`), dropped | Kept in the key file | Released: a disabled node holds no port and no connection |

`node.enable` builds a new client from the key file, as a restart does. A name added back waits for
its old node to go.

After a change of settings or a `node.restart` the goodbye is `shutdown`, and a server that dialled by hand
(`aiosendspin`'s `connect_to_client`) did not redial within 30 s in tests, though the spec has a
server reconnect on that reason; one browsing mDNS comes back by itself.

### Changes in place

Every setting, `name`, `port` and `server`, changes in place, the switch between listening and
dialling included ([architecture.md](architecture.md#changes-in-place)): the node is
`reconfiguring` and back to `running` (or `stopped`), never `stopping`, and keeps its
configuration (its worker and notifier, its source, sink and clock, its key store, its state).
The library fixes its settings when a client is made, so every change makes a new client on the
worker:

1. A new listening port is [claimed](writing-a-node-type.md#claims-in-a-change) as the change
   begins, and the old one is held until the change is made, then released; the same port, a
   new name, stays the node's. A port another node holds falls the change back to a restart,
   which fails as a start on it would (`failed start-failed: cannot listen on port 8929: held by
   node porch`); one held by a node still closing is waited for against the change's 10 s.
2. Once that is granted, the worker [pauses](writing-a-node-type.md#pausing-a-sink) the sink to
   the server (what reaches `to` meanwhile is discarded), cuts the notifier off from the player,
   says the mDNS goodbye, and stops and destroys the client as a teardown does: the Sendspin
   goodbye (`shutdown`), the library's threads joined, its stream ended (`stream` back to
   `none`), so the source fades out and the old sync thread, the source's one writer, is gone
   before the new one starts. What the old client told goes with it: `instance`, `serverName`
   and `pairingCode` back to `""`, `paired` and `pairingHeld` to false.
3. It makes a client of the new settings over the same key store, which reads the identity and
   pairings from what it holds in memory, not from the file: the same client id (so `clientId`
   writes no record) and the same pairings, so a server it was paired with connects paired, with
   no code. It writes `url` and `listenPort`; a listening client listens and advertises
   (`connection` `listening`, then `instance` once announced), a dialling one dials (`connection` `dialling`). Then
   the sink resumes and the change is made.

What the operator sees for `kitchen`, connected paired, moving from 8928 to 8929: `node kitchen
reconfiguring: port`; what the old client told cleared, `node kitchen instance ear-kitchen-<id> ->
""`, `node kitchen serverName "Music Assistant" -> ""` and `node kitchen paired true -> false`; the
new client's `node kitchen listenPort 8928 -> 8929` and `node kitchen connection connected ->
listening`; `node kitchen running after reconfiguring for 302 ms`; `node kitchen instance "" ->
ear-kitchen-<id>` once its listing is announced again; then a server finds it again.

- **The audio drops either way.** The connection and the stream end with the old client; the
  server streams again once it is connected to the new one.
- **A server that dialled by hand** gets `shutdown` and may not dial again (as after a restart,
  [above](#stop-restart-disable)); one browsing mDNS hears the new announcement. A held pairing is
  released, as a new client's round count starts at 0 ([pairing](#pairing)).
- **A new client that does not start** fails the change, which falls back to a restart with the
  new settings (`the Sendspin client did not start`); the sink stays paused until the teardown.
- **How long.** The swap took 1 to 3 ms with a dialled server connected and streaming, about 300
  ms listening with a server dialled in (its WebSocket close), and 1 ms dialling a peer that took
  the socket and never answered the upgrade (`swap_test.cpp`, against the real server; the
  system tests saw the same). The library bounds a stop by its transports' close: a raw inbound
  socket that never upgraded holds the join for its 3 s handshake timeout, the longest known, so
  the change's default 10 s deadline stands.
- **A server change redials nothing.** A new `server` with the same name is a new client too,
  not `connect_to` on the old one: the connection watch reads `is_connected()`, which reads the
  old session until the library's protocol task has taken the disconnect, so it could not tell
  the new server's connection from the old; a new client starts with a new watch.

### Its listing

A listening node's listing is `_sendspin._tcp` on its port, its TXT `path=/sendspin` and `name=<name>`, kept
by `ear_mdns`'s `Advertiser` in the worker's state, which turns it on its 10 ms turn ([the advertiser's
rules](#mdns)): probed first, then announced, about 0.5 to 1 s after `connection` `listening`.
`instance` is written only then, so it never names an instance another responder holds.

- The instance name is `ear-<first 50 bytes of node>-<first 8 of client id>`, a DNS label's 63 bytes at
  most, stable, and unique wherever client ids are; its host label is the same made a DNS host label
  (`mdns::hostLabelOf`: each `_` a `-`, no `-` at either end). Should another responder hold it,
  probing renames it: the `renamed` event, and `instance` the published name (the instance's
  `(2)`, `(3)`, ...); a renamed host label is not said. Music Assistant shows `name`, from the hello.
- A goodbye goes out when the worker's state goes (a restart, a disable or a removal, never a
  stop); a crash leaves the record until its TTL.

### On an untrusted network

A listening node has no address setting: port 8928 and mDNS's 5353 are on every interface. Dial
instead, or filter both, if that matters. What a peer can and cannot do:

- An upgrade carrying an `Origin` header is closed before any Sendspin message (the spec says a
  client MUST reject it; a carried patch does it). The peer sees 101, then the close.
- A frame or message over 1 MiB, or over 1024 fragments, is refused before it costs anything.
- **Sockets that prove nothing give way to newcomers**, so holding them keeps no server out: an
  address holds at most 8 sockets still to upgrade and the node at most 32, both counting only
  sockets whose peer has not closed (a burst of connects closed at once refuses no one after it,
  unless it outruns the 64-thread bound, which every address shares), and the transport at most
  64 threads, closed or not; in the upgraded room, the newcomer's own
  address's oldest goes first, then one with its Noise handshake unfinished, then the oldest. A
  connection that proved a long-term pairing never gives way.
- **A sustained flood keeps servers out for as long as it lasts** (measured on loopback: about 16k
  connects a second from 4 addresses, or 9.6k from the server's own; slower floods cost a server a
  few seconds), and only stopping it lets them in. The maintainer accepted this cost.
- **A peer that finishes the published Sentinel handshake and activates nothing** holds the node
  from an unpaired server, and from a paired one that has never played (the spec's rule). The owner
  accepted this cost too.
- A peer behind the server's own address (NAT) can knock it off while it is still in its handshake,
  which costs it a reconnect.
- The protocol library and `mdns.h` parse what any peer sends, unfuzzed, inside the audio process:
  a crash silences every node.

### Clock

- Audio time is the graph's. The node tells the library when frames play from the cycle's start on
  the raw clock (`GraphCycle::startRawNs`) plus the latency downstream of its outputs (a following
  card's buffer, carried back by the framework), never from when the thread woke. *Why:* wake time
  failed the spike, 52% of cycles within 1 ms against 100% from the cycle's start.
- The finish it tells is where the library's next frame plays, the end of the telling cycle: the
  library puts its next audio at the finish plus what it still holds, and a cycle the source left
  short played zeros to its end.
- The audio sent to the server (`to`) is dated by when it entered the graph: each piece from its
  own chunk's cycle start by its frames, less the capture latency upstream of `to` that the sink's
  chunk carries (`Chunk::upstreamFrames`, [engine.md](engine.md#dating)), so a card's capture is
  dated by when the card took it, its buffer counted.
  - The stamp follows the latency the block was last told. A card routed into a node that is
    already streaming is counted only once its latency is told, so the stamps step back by the
    card's latency at that point.
  - A bank fed by paths of different latency is dated by the most of them: one stamp dates the
    whole chunk.
  - **A chunk of a catch-up's burst is dated the same way**, from its cycle's start on the
    driver's time, never from when the burst ran it (the chunk's stamp carries no other time).
    Whether that is true depends on what lies upstream, and none of it is measured. Behind an RTP
    receiver it holds while the socket's buffer holds the stall, and behind a pipe receiver roughly
    (its writer blocks). Behind a card it is suspected wrong once a stall outlasts what the
    follower tolerates: the follower resyncs and drops the backlog, or the device overruns, so the
    burst's cycles carry fresh audio or silence stamped up to the stall's length early. That is a
    short passage misplaced inside the stall's gap, not a lasting offset: stamps are true again
    once the burst ends. The check on the MOTU, and the likely remedy, are in
    [cards-and-clock.md](design/cards-and-clock.md).
- **The node's clock is an honest sink with a local skip** ([the timing model](architecture.md#the-timing-model),
  rule 3): it plays every frame the library wrote, in order, and tells the library what played and
  when, true when told. It keeps no debt and no model of the library: what it could not skip of lost
  time, the library sees in the next finish it is told and corrects once, on its own.
- **One owner of the played timeline.** The library's audio reaches `from` through a
  [source](writing-a-node-type.md#sources) on the inside bank `from_server`, whose clock,
  `SendspinClock` (`sendspin_clock.hpp`), owns the one timeline the library is told: one played
  count and one finish. Each tick advances it while the graph drains the source; while nothing
  drains it, the library's own writes do, and which side may is one atomic owner word, so a
  hand-over either way is a single compare-and-swap and no frame is counted by both. The library's
  sync thread writes through the clock (`SendspinClock::write`), never the source's writer directly.
- **It never holds the library back for long.** The clock counts as drained when it is made (a node
  configured during a stream buffers its first chunks for its first tick). When no tick has run for
  its bound (a stop, or a host stall the graph does not come back from in that time), the next write
  takes the timeline over from a tick that is done (one between its skip and its play holds it):
  everything the library wrote of its stream counts played then (what the source still holds, and
  what a stop dropped), dated now, and from then on what it writes is played into nothing at the
  graph's rate, up to now and never ahead, so the library runs on its
  own time and its inbound ring never pins behind audio no tick will read (which closes the
  connection). Each step is told at once, dated by when the next frame would be heard at that rate
  plus what lies downstream of the outputs, the same downstream the ticks add, so it is one timeline.
  It must be told: the library needs a report to leave a stream's priming silence, and puts its next
  frame at the finish told plus what it wrote and was not told. A stream that ends while paced starts
  its count afresh, the time going on; a writer away for longer than the ring lasts gets no credit
  for the time it missed.
- **The hand-over back is one step.** The first tick, overdue or not, swaps the timeline back and
  reads the pacer's anchor and count, written whole before the owner word named them, so it is
  never half read. It skips what the source holds of the stream, uncounted (the pacer counted it and
  wrote nothing into the source), nothing for its jump (the pacer covered it), and then, as late,
  what the library wrote since that is heard by the tick's run on the pacer's timeline (the graph's
  tick comes later by up to a block and its wait), counted played, so the stream plays on from the
  pacer's time with nothing for the library to correct. That holds until a tick reads with nothing
  late left, and for a ring's worth of ticks at most: a library that keeps pace has written every
  late frame by then, so what is still late is a gap of its own (a network gap, a server that
  underran), which it corrects itself as it does outside a hand-over rather than ear skipping the
  gap's length of fresh audio. A stream end applied by that tick with nothing of the next stream
  paced ends it too: the next stream is the library's to place.
- **Why the late skip is ear's, not left to the library.** The honest sink leaves lost time to the
  library's one correction, but that correction is a hard sync, which the library makes only past
  5 ms off; under it, it moves one frame a chunk (21 us each 96 ms). The lateness at a hand-over
  back is under a block plus the tick's wait, so left to the library the stream would sit milliseconds
  off for tens of seconds after each, and past 5 ms it would be an audible step at every start. It is
  also ear's own making (the graph's tick against the pacer's phase), not time the library lost, so
  ear skips it; the window ends by the rule above, never by a model of the library.
- **Never a step back across a hand-over, by construction.** Back from the pacer, a tick tells only
  once its own finish, what lies downstream included, is at or past the pacer's last finish, so
  neither the tick's phase nor a graph edited while stopped (a following card gone, its latency
  shrunk) can step it back; the reports it leaves wait for the next tick, which counts their frames
  too (no clamp: nothing told is moved). *Why not a block behind now, which would need no waiting:*
  the library hard-syncs when its playtime is 5 ms off, and a pacer telling it a block (5.3 ms)
  behind now made it drop and add silence in turn, a correction each chunk. What the library must
  correct is only the time it was held back first, the bound, which it does once.
- **Who tells is the owner word alone.** Each owner writes its own report box (one writer each, its
  own sequence), and a reader takes the box the word names: the takeover fills the pacer's box before
  its swap, and the tick that takes the timeline back copies the pacer's last report into its own at
  once. A report the pacer finishes after the tick took the timeline back lands in a box nobody reads
  (its frames are in the tick's count), so neither owner waits on the other, and a reader waits only
  while the owner itself is mid-write.
- **Streams.** The source tells the clock which stream it plays (the clears it applied,
  `SourceHeld::clears`), and the clock's `clear()` (the worker's `on_stream_end`) counts the
  library's. A tick tells only while both agree: the library zeroed its count at the stream's end.
  The report carries its stream and where its count began (`base`); the notifier tells only frames
  above the base, and nothing of a report whose stream is no longer the library's, judged and told
  under the lock the worker's `on_stream_end` clears the clock under (`PlayerSlot`), so no frame of an
  ended stream lands in the next one's count. (The library itself resets its count when its sync
  task goes idle, before it calls `on_stream_end`; a report told in that window is the library's.)
- **The bound is derived from what it protects** (`undrainedBoundFor`, `worker.hpp`): a server that
  fills the player's advertised buffer (two thirds of its 1 MB quota in the library's inbound ring)
  leaves a third for what arrives while nothing is taken; at the stream's worst-case byte rate
  (FLAC's verbatim frames, as large as 24-bit stereo PCM at the graph's rate) that lasts
  `room / rate`, less the library's 100 ms wait for ring room before it closes the connection; and
  never less than two rings' worth (about 85 ms), so a scheduling hiccup never paces. About 1.06 s
  at 48 kHz, 0.48 s at 96 kHz and 0.19 s at 192 kHz. The clock tests' 200 ms and 700 ms stalls stay
  under it at 48 kHz by a clear margin with their catch-up burst (a `static_assert` holds the 700 ms
  one to it), so they keep the rules below exactly, and one more stalls for twice it, so its
  hand-over is judged on every run ([testing.md](testing.md#the-cycle-judge)).
- **It skips only the graph's lost time.** On the cycle that states a catch-up or a pause
  (`GraphCycle::facts`: cycles missed, the position moved by exactly their frames, cut or not;
  [writing-a-node-type.md](writing-a-node-type.md#lost-cycles)) with a jump above 0, overdue or not,
  it skips min(jump, what the source holds now): that audio is stale. Every other cause (a
  reposition, a driver change, a drive, a first cycle, the cycle after an oversized one) is a new
  clock and skips nothing, and nothing of a stream is skipped on the cycle that applies a clear
  (the clear ended the stream the jump was lost from). A cycle the source leaves short plays zeros (an underrun's
  decay, the source's fade),
  which are not counted.
- **It counts every frame.** The frames told played grow by exactly what was skipped and read, and
  what a stop dropped of the stream, never the zeros of a short cycle nor anything of a cleared
  stream: the library takes what it is told played from what it wrote (clamping at zero with a
  warning), so a frame it did not write, told played, would be taken from audio still to play, and
  one it wrote and is never told stays in its count, which puts its next audio that far late in its
  own reckoning and so plays it that far early.
- **What a stop drops** is told, one rule for both kinds of stop. The source drops its ring at a
  stop's silence (and what a writer slipped in during it at the first tick back), unplayed and not at
  the clock's word, and tells the clock at the stop's first tick what it dropped of the stream it
  plays (`SourceHeld::dropped`; none of a stream a clear ended). Shorter than the bound, that tick
  counts it played and tells it at its report; past the bound the takeover already counted it with
  everything written, so the tick back counts nothing again. A stop empties the ring, so at its first
  tick (`SourceHeld::stopEnded`) the clock also ends what it kept about the ring's frames: stale
  frames the pacer counted that a clearing tick back left in the ring are among the drop, so that
  much of it is not counted again and nothing stale is left to skip; and, unless that tick takes the
  timeline back, the pacer's timeline ends, so the library's writes after a short stop are never
  skipped as late by the stop's length.
- **It tells only from a cycle that began on time** (`GraphCycle::overdueNs` 0). *Why:* the driver
  catches a stall up in a burst of timeouts, of which the block runs as many as the host lets it,
  from none to every one ([engine.md](engine.md#the-internal-clock)). A burst's cycle starts on the
  driver's own time, behind now by the graph's lag until the burst ends, and it runs at now; neither
  is where the library's next frame plays while the burst runs. Told the nominal start, the library
  would see its playtime behind now and, without the floor patch, floor it at now mid-burst; told
  the run time, in a burst that runs every cycle and loses nothing it would find its next chunk late
  by the lag, drop it, run that far ahead once the burst ended and add it back as silence: two
  corrections where nothing was lost. Its frames are told with the first on-time cycle's report,
  dated by that cycle's start, which is then true. A cycle on time tells even if it lost frames.
- **The deferral has one bound**, `untoldBound`: when the library has gone untold for 2 s of the
  graph's nominal time (the cycles' `startRawNs`, so a burst of short cycles does not stretch it),
  it is told from the next cycle even if that one is overdue, so a host that never runs a cycle on
  time does not leave it untold for good. That report is dated by when the cycle really ran
  (`GraphCycle::ranRawNs()`, [engine.md](engine.md#graphcycle)), and the report after it is clamped
  to it: dated by its own nominal start, earlier than the forced report's run time by up to its
  overdue time, it would step back. The clamp has no other case: reports from on-time cycles follow
  one another by their nominal starts, and a unit row holds it idle otherwise. **A finish may step
  back when what lies downstream shrinks** (a following card's latency told smaller): that is
  intended, since the finish is true and the library re-anchors on every report. The library may correct after a forced report: the bound's
  price.
- **While ear defers, the library's playtime runs open loop** (the last finish plus what it wrote
  since), trailing now through a burst of either shape with frames still buffered; upstream's floor
  would take that for an underrun and realign mid-burst, so the floor patch, which floors only when
  nothing is buffered, is carried with the deferral ([below](#library-facts-and-carried-patches)).
- **After a stall past the source's ring** the library corrects once what the ring did not hold (the stall's
  lost frames less the skip) and the zeros ear played meanwhile (a skip that empties the ring leaves
  its cycle to read nothing), at the next chunk it syncs: until then, what it had already written
  (the ring and the rest of its chunk) plays late by that much, and ear's own silence after the
  burst is at most a block, while the library refills the ring. *Why not pay it locally:* a node
  that owed the rest kept a model of the library to know when it could, and the library corrected
  the same time again whenever the model was wrong. The trade, accepted by the maintainer: up to about a
  chunk played late where the old wrapper played ear's silence. A stall the ring holds (a missed
  cycle or two) is skipped exactly and the library corrects nothing. A burst that runs every cycle
  loses nothing, so it needs no correction and plays no silence. The clock tests prove each on the
  real server with stalls of the data thread of 200 ms and 1 s and a 1.5-cycle hiccup, made
  upstream of the block so it misses the stall and its burst on any host, and the same stalls made
  inside the block, judged in whichever shape the host gives and recorded
  (`out/Testing/sendspin-stall-shapes.txt`, which CI prints): with frames lost, one correction of what was not
  skipped and the zeros, within the library's 500 us settle threshold, and at most one settle step
  of up to two blocks after it, only where a cycle between was dry or began with the ring empty
  (its next write landing late, as after a network gap); with none, no correction, no silence and nothing told from an overdue cycle. Every report's frames and finish are checked
  against the rule, and a finish behind the last fails.
- The source's ring (the library's decoded audio waiting for the block) is about 43 ms at 48 kHz,
  small on purpose: with 2.7 s a correction lands 2.7 s late. It is the source's latency beyond
  `from_server`, which `from` tells through the pass-through
  ([sources](writing-a-node-type.md#sources)). The source fades at its edges: after an underrun the
  audio decays, and fades in over 5 ms when it comes back.
- Only routed paths count toward the downstream latency (unrouted, or routed to a `file` node, it
  is 0). A resampler before the card and anything past the card are left to the output delay in
  Music Assistant, which the library keeps in the key file.
- Measured: within 1 ms on the dummy driver and through a following (clockless) test card. A
  correction is one frame per chunk at most (-0.084% over 150 ms against the spec's ±0.5%). On real
  hardware it is a check in the `ear-on-talos` skill, not yet run.

### Threads

The library never touches a realtime thread or the main loop (`notify_audio_played` and
`write_audio` take mutexes; `stop()` and the destructor can wait).

The node's own threads are its two dedicated [loops](writing-a-node-type.md#loops), whose states
the framework makes in `configure`, starts once the key store is open, and destroys on their own
threads at teardown; the node writes no thread.

| Thread | Runs |
|---|---|
| Data loop | The block plays the source on `from_server` by its clock (skip, count, tell, ring the clock wake), then the node's pass-through: `from_server` to `from`, `to` to the sink's bank `to_server` |
| Worker loop `ear-sendspin <node>` | Its state is the library's "main loop": on a 10 ms tick, the client's making (the key record read, start, listen or dial) at its first run, then `loop()`, the connection watch and mDNS; every listener callback but `on_audio_write`; the key store's writes; a change's client swap ([changes in place](#changes-in-place)); at teardown, stop and destruction |
| Notifier loop `ear-notify <node>` | Its state watches the source's clock wake, then calls `notify_audio_played` with the frames counted since its last report of the stream (apart from the worker, whose disk writes would delay it), through a slot the worker clears before it stops the client |
| The sink's thread | `ToServer`, a member of the worker's state: `write_audio` |
| The library's own | Protocol, sync (`on_audio_write`, writing through the clock, which paces there while no tick drains), source, IXWebSocket's |

Teardown, by the framework's steps ([architecture.md](architecture.md#teardown-by-dependency)): the
block goes silent, the sink drains into `ToServer` and finishes, then each loop runs what was posted
and destroys its state: the notifier's watch goes, and the worker's state sends the mDNS goodbye,
cuts the notifier off from the player, says the Sendspin goodbye, stops and destroys the client,
never waiting on the main loop. A dial in flight cancels within a tick; a half-open inbound socket
takes up to 3 s.

### Library facts and carried patches

- sendspin-cpp is pinned at a master commit, not a tag: `accept_inbound_connections` came after
  v0.9.5. The pins and patches are in `cmake/SendspinDeps.cmake`; a patch that will not apply, or a
  tree without all of it, stops configure.
- `cmake/sendspin-listener.patch`: refuses an upgrade carrying `Origin`; makes an unproved
  connection give way in the nursery; lengthens the listen queue (its 5 dropped a server's SYN under
  a burst). The worker's `server_max_connections` is 32 (the library's default is 4).
  IXWebSocket's client always sends `Origin` (its own `ws://<host>:<port>` when none is given), so
  a server written on it cannot reach a listening node, and the library's own suite, whose fake
  servers are IXWebSocket clients, fails wherever one dials in (82 of its tests, which pass with
  the refusal alone taken out); two more assume the nursery's old refusal of a newcomer. No product
  bug: `aiosendspin`, Music Assistant's server, sends no `Origin`, and a server gets in beside a
  port scan's sockets held open (`test/system/sendspin_floods_test.cpp`).
- `cmake/sendspin-starved-floor.patch`: floors the playtime at now only when nothing is buffered
  (`starved_playtime_floor`), the spec's underrun recovery. Without it a playtime trailing now with
  frames still buffered is taken for an underrun: the library's open-loop playtime does so while ear
  defers its reports through a catch-up's burst ([above](#clock)). Kept with the deferral; whether
  it can go is a separate step, gated on evidence from both burst shapes.
- `cmake/sendspin-late-chunk.patch`: skips a chunk as too late only once its last frame is, so a
  chunk whose front is late is decoded and its front dropped by the hard sync. Without it every
  chunk whose start was late was skipped whole, overshooting the timeline by up to a chunk, which
  the next hard sync filled with silence. Both carry tests in the library's own suite
  (`PlayerHardSync.*`), which ear's build does not compile; the `sendspin` skill says how to run it.
  The late chunk's is also proven through ear: a network gap that starves the library (the test
  server holds the audio it sends past its own late check, then sends it at once, the release
  placed inside a chunk) is corrected in one step, the late chunk's front dropped, with no silence
  added; with the patch's change reverted the same test adds silence every run. The floor puts the
  next frame at now, and the block plays it from the first cycle to start after the library wrote
  it, so the stream comes back late by up to a block, or two when its decode outlasts the cycle it
  floored in, which the next chunk's sync may drop once more (a settle step).
- `cmake/ixwebsocket-limits.patch`: refuses frames over 1 MiB and messages over 1024 fragments;
  lets one transport log line through every 10 s; makes a socket still to upgrade give way (8 per
  address and 32 in all, both counting only sockets whose peer has not closed); keeps a close
  racing a peer's reset from ending the process; ends a connection whose socket closes while it is
  open (a stop landing as an upgrade was answered left its thread spinning, and the stop never
  returned).
- The library has no log hook: its lines (and IXWebSocket's) are a bare `fprintf(stderr, ...)`, so
  they reach standard output as unattributed `log` records from `stderr` at `warn`. ear fixes its
  level at WARN.
- The library has no retry after a lost dial (hence the connection watch) and only logs a port it
  cannot take (hence the check at start).
- A client made again in the same process over the same persistence provider, after the first
  was stopped and destroyed, has the same client id and pairings: `start()` builds its identity
  and record store from the provider (`client.cpp`, `load_or_generate_identity` and the
  `RecordStore` made in `start()`), and the node's key store serves them from memory
  (`swap_test.cpp`). An outbound attempt still upgrading does not hold a stop or a destruction:
  IXWebSocket's close cancels the handshake (`_requestInitCancellation`). `stop()` takes under 10 ms and the destructor 1 ms, even
  while dialling a dead address.
- One format, FLAC 24. *Why:* the library hands audio over with no format beside it, and a
  `stream/start` reaches the worker out of step with the audio, so a server changing depth mid-stream
  would turn it to noise if a second depth were listed.
- Opus is off: libsndfile pulls in `libopus.so`, and micro-opus's static C symbols would interpose on
  it.
- The library's clock correction averages two frames, at most once a chunk (4608 frames): adding a
  frame gives `n-1`, the blend of `n-1` and `n`, `n`; dropping one gives `n-1`, the blend of `n` and
  `n+1`, `n+2` (a step of 3). A recorded ramp is exact but for those, which the system tests' ramp
  check (`checkRamp`) allows and counts. At the low word's wrap the blends are not `k + 0.5`, because
  each channel is a signed sample. The node's source fades its own edges (an underrun's decay, the
  fade-in after it, a clear's 5 ms tail): `checkRamp` reads each such frame as the ramp frame it
  fades, at gain `g/240`, against the exact ramp around it, and counts it apart (`fades`).
- What Music Assistant does was read in its source (`providers/sendspin/{provider,player}.py`), never
  run: **pairing with a real Music Assistant has not been tested.** Every test runs against
  `aiosendspin`, Music Assistant's pinned server.

Not built: actions (forgetting one server's pairing waits on the protocol library, which has no
way to forget one pairing: [control-plane.md](design/control-plane.md#sendspins-first-action)),
volume and mute, line sense, IPv6, `wss://`,
several servers at once, more than stereo; a
pairing hold that survives a restart (the 20 rounds are counted in the library's memory, so any
restart, a crash a peer caused included, gives another 20 guesses at the 6-digit code). Not
planned: Opus, the protocol's other roles.

Not yet sent upstream: the `Origin` refusal; unproved sockets giving way, in the library and in
IXWebSocket; IXWebSocket's unbounded frames and fragments and its close racing a reset; connection
lost and dial failed events (which would retire the connection watch's timers); `on_audio_write`
carrying the chunk's format; a persisted round count; mjansson/mdns's `mdns_socket_listen` reading
a question's type and class past the buffer.

Not yet checked: a real Music Assistant (above); real hardware, and so a real card's latency in
the clock; realtime scheduling; a pod with a CPU limit (the library's unprioritised threads refill
a 43 ms ring); a real `fsGroup` mount; an off-link mDNS query from a real other subnet.
Operating it is also the `sendspin` skill's (`.claude/skills/sendspin/SKILL.md`), and running it in
a pod the `ear-on-talos` skill's.

## `airplay`

An AirPlay 1 or AirPlay 2 speaker: phones and Macs on ear's network list it and play to it, and its
outputs carry what they play. Each node runs its own shairport-sync (5.6.3, built from source with
AirPlay 2 in the images: `docker/Dockerfile`'s `shairport-sync` stage, its pin's one home; no Avahi, no
D-Bus, no ALSA). AirPlay 2 also needs nqptp, which the operator runs beside ear
([AirPlay 2 and nqptp](#airplay-2-and-nqptp)).

```conf
node airplay kitchen { name "Kitchen"; }
node airplay den { name "Den"; airplay2 true; volumeRangeDb 60; }
route kitchen:out.1 desk:play.1;
route kitchen:out.2 desk:play.2;
```

| Key | Kind | Rule | Default | Refused with |
|---|---|---|---|---|
| `name` | text | The speaker name a sender's list shows: 1 to 50 bytes of UTF-8, no control character, no `%` (shairport-sync expands `%h`, `%H`, `%v` and `%V` in a name), no `@` (a RAOP instance is `<device id>@<name>`) and no `.` (the advertiser's instance rule, [below](#mdns)) | the node's name, cut to its first 50 bytes | `name: must be a speaker name: 1 to 50 bytes, no control characters, no %, @ or dot` |
| `airplay2` | boolean | AirPlay 2 instead of AirPlay 1, set outright in shairport-sync's config (its `auto`, which falls back to AirPlay 1 silently whenever nqptp is not running, is never written); needs nqptp on ear's machine | `false` | `airplay2: must be true or false` |
| `volumeRangeDb` | whole number | The range in dB from the sender's lowest volume to its highest, 30 to 150 (the sender's volume, below): shairport-sync's `volume_range_db`, which takes only a whole number in that range | `50` | `volumeRangeDb: must be a whole number of dB, 30-150` |

- Outputs `out.1` (left) and `out.2` (right); no inputs. The node is three things the framework
  makes and a type only asks for ([writing-a-node-type.md](writing-a-node-type.md#programs)): a pipe
  receiver, `<node>.pipe`, on the inside bank `from_airplay`, passed straight through to `out`; a TCP
  port nobody types (`claim::AnyTcp`), shairport-sync's RTSP port; and shairport-sync itself, the
  configuration's program, its config file naming the receiver's FIFO and its report feed (and in
  AirPlay 2 its device id and nqptp channel).
- **The audio** is AirPlay 1's, 16-bit at 44.1 kHz, or with `airplay2` AirPlay 2's, 32-bit at 48 kHz,
  pinned in shairport-sync's config and in the receiver's shape (never shairport-sync's defaults),
  resampled to the graph frequency by the receiver when the two differ
  ([engine.md](engine.md#pipe-receivers)). Its clock is the sender's, kept by shairport-sync (in
  AirPlay 2 with nqptp's timing); two `airplay` nodes keep independent clocks and are never aligned
  with each other.
- **Delay:** about 0.19 s from the pipe module's fixed buffer (8192 frames at 44.1 kHz; about 0.17 s
  at AirPlay 2's 48 kHz), carried to `out` as latency beyond `from_airplay`, on top of AirPlay's own
  (about 2 s between a sender and what shairport-sync writes, which the sender allows for). Not
  compensated.
- **The sender's volume** is applied by shairport-sync, so `out` follows the phone's slider: its
  config sets `ignore_volume_control = "no"` and `volume_range_db` to `volumeRangeDb`, and its software
  mixer attenuates the audio by its standard volume curve over that range (the slider's top is 0 dB,
  its bottom `-volumeRangeDb`, and mute silence) before it writes the pipe.
  At a sender's AirPlay volume of -24 dB (pyatv's 20 of 100) the curve gives -28.5 dB over the default
  50 dB, -17.1 dB over 30. *Why:* the owner, 2026-12-02: "the audio that [shairport] emits should be
  relative to what the AirPlay sender sends", and "Build the volume feature with an optional range
  setting, but default it to a larger 50db range"; the range is always written, so shairport-sync's
  native one (its software mixer's 96.3 dB) is never used. ear neither reads nor reports the level: no
  setting, status field or event says where the slider is, and the node has no level of its own.
- **Health is shairport-sync alive.** The node is `running` once the pipe receiver is ready and
  shairport-sync has started (in AirPlay 2, and its nqptp channel exists). Its end fails the node with
  its words, `start-failed` before the node first rested and `lost` after: `node kitchen failed lost:
  shairport-sync exited with status 1: <its last line on standard error>`. In AirPlay 2 the channel's
  removal ends it too (shairport-sync never notices nqptp leaving: it would read the dead channel and
  stay silent): `node den failed lost: shairport-sync was ended: shared memory /ear-den, which it
  needs, was removed` ([writing-a-node-type.md](writing-a-node-type.md#programs)). Its standard output
  and error lines are the node's `log` records, source `shairport-sync`.
- **A stop keeps it running and listed**: a stopped node's speaker is still in senders' lists, and
  what a sender plays to it is not heard until `node.start`. A restart, a change of settings, a
  disable or a removal stops shairport-sync (`SIGTERM`, `SIGKILL` 3 s later), reaps it, removes its
  FIFO, feed and config from ear's runtime folder (`--runtime-dir`), withdraws its listing and
  releases its port.
- **A change of `name`, `airplay2` or `volumeRangeDb` restarts the node**: shairport-sync reads each
  only at start, which is the reason the type schema gives beside each (`restartReason`,
  [control-port.md](control-port.md#type-schemas)).
- **ear must be on the senders' network**, the same link, for its listing to reach them (and port
  7777, which has no login, is then on it too).
- **Ports outside ear's claims:** shairport-sync's audio, control and timing ports, UDP, each picked
  by the kernel (its `udp_port_base` is 0), so many `airplay` nodes never collide and none takes a
  port an `rtp` node named; and nqptp's UDP 319, 320 and 9000, which are the operator's (an `rtp`
  node on one of them fails to start).
- **Identity.** In AirPlay 1 the RAOP instance is shairport-sync's own, `<device id>@<name>`, the
  device id an MD5 of the speaker name and the host's first MAC address: stable across restarts, and
  the same for two nodes of one speaker name on one host, which probing tells apart by renaming one
  (`<device id>@<name> (2)`, [below](#mdns)). In AirPlay 2 the node sets it: the device id is FNV-1a
  64 of `<host name>/<node>` (the host name `gethostname` gives, read at each start), its low 48 bits
  made locally administered and unicast, so it stays the same across restarts while both names do,
  differs between two nodes, and is unique on the network wherever host names are; its nqptp channel
  is `/ear-<node>` (for a node name over 58 bytes, `/ear-<its first 41 bytes>-<16 hex digits of
  FNV-1a 64 of it>`), so no two nodes share one. shairport-sync writes no file of its own for either
  (its pairing keys come from the device id).

**Status and events:** where it is listed, whether a sender plays to it, a rename and a failure to advertise
([below](#airplays-status-and-events)).

**Failures:**

| What | The node | What to do |
|---|---|---|
| shairport-sync ends | `failed start-failed:` or `lost: shairport-sync exited with status <n>[: <line>]` (or `was killed by signal <n> (SIG<abbrev>)`), then `recovering` | Read its `log` lines; it tries again by itself after its [wait](architecture.md#recovery), or `node.restart` now |
| shairport-sync cannot start (missing, not executable) | `failed start-failed: cannot start shairport-sync: <why>` | Run the image ear ships in |
| AirPlay 2 with no nqptp running | `failed start-failed: shairport-sync exited with status 1: fatal error: The NQPTP service can not be found. NQPTP must be installed and running to provide AirPlay 2 service.`, then `recovering` | Start nqptp ([below](#airplay-2-and-nqptp)): the node tries again by itself after its [wait](architecture.md#recovery), or `node.restart` it now |
| AirPlay 2, nqptp stopped or restarted while the node runs | `failed lost: shairport-sync was ended: shared memory /ear-<node>, which it needs, was removed`, then `recovering` | Start nqptp: it tries again by itself ([below](#airplay-2-and-nqptp)); or `node.restart` it once nqptp runs |
| AirPlay 2, shairport-sync up but its channel never appears | `failed start-failed: shairport-sync did not start, or find /ear-<node>, within 5 s` | Check that nqptp shares ear's `/dev/shm` |
| The pipe receiver never runs | `failed engine-refused: ...` ([engine.md](engine.md#readiness-deadlines)), then `recovering` | It tries again by itself after each [wait](architecture.md#recovery); `node.restart` tries at once |
| No free TCP port | `failed start-failed: cannot find a free TCP port: <why>` | Free some |
| The mDNS socket cannot open | `running`; the `advertise-failed` event, its instance field `""` | A sender must be given the address |

**mDNS.** shairport-sync advertises nothing itself: its `metadata` mDNS backend (new in 5.6.3) hands
each listing to the report feed as an `ssnc`/`svrg` item (lines `service=`, `name=`, `port=`, then
`txt=` per record), and the node's report loop announces it with `ear_mdns`
([the advertiser's rules](#mdns): one socket per listing on port 5353, one
interface, probed and renamed on a clash, answers by multicast, a goodbye at teardown). AirPlay 1 lists
`_raop._tcp`, the instance shairport-sync's `<device id>@<name>`; AirPlay 2 lists that and
`_airplay._tcp`, the instance the speaker name alone, its TXT `deviceid` the device id with colons. The
report loop keeps one listing, with its own advertiser, per service. The host is `ear-<node>` made a host label
(`mdns::hostLabelOf`: each `_` a `-`, at most 63 bytes, no `-` at its end). A later listing of a
service's instance shairport-sync asked for (its busy flag in `sf` as a session starts and ends), whatever probing renamed it to, updates its TXT records; one of
another instance of the service withdraws the first, then is probed and announced anew. The
listings are withdrawn after shairport-sync was reaped, when the report loop's state goes. The feed's
items are read incrementally: one past 64 KiB or one that does not parse is dropped up
to the next item. Cover art is never asked for (`include_cover_art = "no"`): nothing reads it, and a
sender's images would only cross the feed to be dropped.

### AirPlay's status and events

The node reports through the framework
([writing-a-node-type.md](writing-a-node-type.md#status-and-events)), as `sendspin` does
([its status and events](#status-and-events)): its status fields are on the wire (a node's `status`,
`node.statusChanged`) and on standard output as `status` records, one per change of a field, paced per
field ([output-records.md](output-records.md#status)); its events are `node.eventRaised` and `event`
records. Every field is the report loop's, from shairport-sync's feed and the node's advertisers. They
belong to the configuration: a restart, a failure, a disable or a removal resets them (`node <n> status
reset`), its listing withdrawn then anyway; a stop and a start keep them, shairport-sync and its listing
still running. The node writes no `note` records.

| Field | Kind | Means |
|---|---|---|
| `session` | `idle` or `playing`; `idle` at first | On the node's box. `playing` from a sender's `pbeg` to its `pend`: shairport-sync's sessions, never the node's state. A stopped node is still listed, so it may say `playing` while nothing of it is heard |
| `rtspPort` | number | The port senders connect to, written as a listing is announced; 0 until then |
| `raopInstance` | text | Its `_raop._tcp` instance (`<device id>@<name>`, or what probing renamed it to) once announced; `""` while probing, after an advertise failure, or before shairport-sync reported its listing |
| `airplayInstance` | text | AirPlay 2 only: its `_airplay._tcp` instance (the speaker name, or its rename) once announced; `""` otherwise |

| Event | Severity | Sentence |
|---|---|---|
| `renamed` | `info` | `listed {service} as {published}, as another responder holds {asked}`: `service` `raop` or `airplay`, `asked` the instance shairport-sync named, `published` the one probing found free (`<device id>@<name> (2)`, [mDNS](#mdns)). Raised just before the instance field holds `published` |
| `advertise-failed` | `warn` | `not advertised over mDNS, so senders cannot find it; one given its address can still play: {detail}`, the advertiser's words (the mDNS socket's, a TXT update's) or the listing's (a missing line, a bad port, a service other than `_raop._tcp` and `_airplay._tcp`) |

A listing writes `rtspPort`, then its instance field, once probing found its names free (about 0.5 to
1 s after shairport-sync reported it): once per service, so AirPlay 2 writes both instance fields. A
later listing of the instance shairport-sync asked for (a TXT update as a session starts and ends)
writes nothing; one of another instance writes the field `""` until it is announced. `session` changes
with each sender's start and end; its flapping threshold is the default (`ear.status-flapping` past 10
changes in 10 s, [architecture.md](architecture.md#rates-and-bounds)), so a sender skipping tracks fast
may raise it (whether a skip is a `pend` and `pbeg` pair or one flush is not yet checked on a real
sender). *Why fields, not notes:* a listing and a session each have a value now, which is what a field
is for ([writing-a-node-type.md](writing-a-node-type.md#status-and-events)); standard output's `status`
records keep their history, and a client draws them from the type's schema with no type's name in it
([editor.md](editor.md#status-events-and-diagnostics)). `sendspin`'s `instance` and `renamed` are the
same model, so the two types read alike.

### AirPlay 2 and nqptp

AirPlay 2 times its audio with nqptp, a service that keeps a PTP clock for the senders and hands
each speaker its timing through a shared-memory channel. ear never starts nqptp, and the image it
ships in does not hold it: you run it beside ear.

- **Which nqptp:** the commit `docker/Dockerfile`'s `nqptp` stage pins (its `NQPTP_COMMIT`; tag 1.2.9,
  shared-memory version 11, the one the pinned shairport-sync reads). Each release publishes it as
  `ghcr.io/mcurcio/ear-nqptp` at the run image's tag ([architecture.md](architecture.md#the-container-image)):
  run that tag beside the same tag of ear. Elsewhere, build it the way that stage does
  (`autoreconf -fi`, `./configure`, `make`); `nqptp -V` must say `smi11`.
- **Where:** on ear's machine, sharing ear's `/dev/shm` (where its channels are) and its network
  namespace (it talks to shairport-sync over localhost, and senders reach its 319 and 320 at the address
  ear's listing announces: the `--mdns-interface` one, [above](#mdns), when it is named).
- **What it needs:** UDP ports 319 and 320 on the senders' network, which are below 1024, so root or
  `CAP_NET_BIND_SERVICE`; and localhost UDP 9000, its control port. No `rtp` node may name any of them.
- **Start it before ear.** An AirPlay 2 node started without it fails `start-failed` in
  shairport-sync's words: `shairport-sync exited with status 1: fatal error: The NQPTP service can not
  be found. NQPTP must be installed and running to provide AirPlay 2 service.`
- **Restarting or stopping nqptp** removes every channel it made, which fails every AirPlay 2 node
  `lost`: `shairport-sync was ended: shared memory /ear-<node>, which it needs, was removed`. Each
  tries again by itself, after the [wait](architecture.md#recovery) for a node that had rested, then, while nqptp is
  still down, the longer wait for one that never rested after each attempt; `node.restart` once nqptp runs again
  brings it back at once.
- **An nqptp killed by `SIGKILL`** leaves its channels in `/dev/shm`. ear cannot see that: its AirPlay
  2 nodes stay `running` and silent. Start nqptp again and `node.restart` each.
- **At most 16 AirPlay 2 node names per nqptp run:** nqptp keeps a channel until it exits, so renaming
  and removing nodes uses up its 16 places; restart nqptp (and then the nodes) to free them.

Tested end to end in `ear_system_tests` ([testing.md](testing.md#the-airplay-sender)): a scripted
AirPlay 1 sender finds the speaker by a multicast browse on the port its `rtspPort` says, plays a tone
a `file` node records at the level shairport-sync's curve gives the sender's volume (20 of 100 over
the default 50 dB range), `session` going `playing` then
`idle` on the control port, and sees the listing go when the node is removed; two nodes of one speaker
name are told apart (one renamed, raising `renamed`), each found by its own name, and play at once into
their own `file` nodes, one at the sender's full volume (0 dB) and one at 20 of 100 over a
`volumeRangeDb` of 30. With `airplay2` and a test-run nqptp ([testing.md](testing.md#nqptp)): both
listings (`raopInstance` and `airplayInstance`) under one device id, the same after a restart, found by an `_airplay._tcp` browse; nqptp
missing fails `start-failed`, nqptp stopping fails `lost`. AirPlay 2's sound from a real sender is
checked by hand ([testing.md](testing.md#what-ci-does-not-prove)).

**Why it is built this way** (the maintainer's answers of 2026-11-14, all general guidance, not requirements):

- *Independent clocks.* "different Airplay nodes in ear have no requirement to align with one another.
  they will maintain their own independent clocks, as all nodes do". So the receiver keeps its own
  clock and nothing aligns two `airplay` nodes.
- *Pure subprocess.* "ear shouldnt know anything about kubernetes. So if there are aspects that cant
  be handled as pure subprocess, then ear cant do it." Hence shairport-sync runs as ear's own
  subprocess, and nqptp, which cannot be one (it is one per machine, shared by every room, and needs
  low ports), is the operator's, run from the written instructions above; ear only reads whether its
  channel exists. AirPlay 2 is therefore a setting on the same node, not a second type.
- *The join is PipeWire's pipe module* (the maintainer picked it over ear's own tracked converter): ear
  already tests it, and it keeps the receiver's clock tracking. It costs a fixed delay, about 0.19 s
  a speaker ([above](#airplay)), uncompensated and adjustable only by a converter of ear's own, which
  waits for another first user ([design/slice-3c-remainder.md](design/slice-3c-remainder.md)).
- *AirPlay 2 ships with its sound checked by hand*, no scripted AirPlay 2 sender being known: an
  exception to testing.md's rule that audio is verified in tests, for that one path
  ([testing.md](testing.md#what-ci-does-not-prove)).
- Several speakers on one machine ("i will want multiple shairport instances", 2026-10-29) is why each
  node runs its own program, with its own ports, identity and listing; a node that fails fails alone
  ("some node stopping/reconfiguring/failing does not effect the graph globally", the maintainer, 2026-11-08).

**Costs.** A young upstream: shairport-sync's `metadata` mDNS hand-off is first in 5.6.3 (2026-11-10),
in no Debian release, so ear builds it from source, and the images are bigger. A listing puts ear on
the senders' network. Each node is a process and its ports (UDP picked by the kernel; nqptp's
319, 320 and 9000 outside ear's claims). nqptp keeps at most 16 AirPlay 2 node names a run.

**Prior art.** shairport-sync is the one maintained Linux receiver with AirPlay 2 and many
instances; nqptp is its timing service; PipeWire's pipe module is the join. pyatv is the test sender
([testing.md](testing.md#the-airplay-sender)). Rejected: UxPlay (screen mirroring), RPiPlay and
shairplay (AirPlay 1 only, unmaintained), an in-process receiver, a container per speaker, and ear
starting nqptp.

**Not built:** the sender's volume as a value ear knows (a status field, or a live row the editor
could move: [live-follow-ons.md](design/live-follow-ons.md#values-a-node-learns-itself)), passwords, track information, Home app pairing,
remote control, 96 and 192 kHz, multichannel, arm64, a lip-sync offset; a test pinning the pipe module's 8192 frames; ear's
probe of the RTSP port racing shairport-sync's bind (another process may take the port between the
two, failing the node).

## mDNS

A node type that waits for senders to find it lists itself on the network with `ear_mdns`'s `Advertiser`
(`src/mdns`, [architecture.md](architecture.md#packages)): `sendspin` ([its listing](#its-listing)) and
`airplay` ([its mDNS](#airplay)). The type makes the listing and keeps the advertiser in the state of one
of its loops, which turns it whenever its descriptor is readable: the advertiser starts no thread and arms
none of the loop's timers. Its descriptor is an epoll over its socket and a timerfd of its own
(`CLOCK_MONOTONIC`), which holds probing's and announcing's waits. *Why a timer:* those waits are RFC 6762's
protocol time; no event says "nobody objected".

- One socket per listing on port 5353 (shared with `SO_REUSEPORT`), one interface: the one
  `--mdns-interface` names ([architecture.md](architecture.md#running-it)), else the one the kernel routes
  224.0.0.251 through, its IPv4 address read once at the listing's start (the A record's). The group is
  joined on that interface and every multicast goes out through it (`IP_MULTICAST_IF`). A named interface
  that has gone or lost its address since boot fails the listing (`advertise-failed`, in the same words as
  the boot's refusal). A container whose routed interface is an overlay network cannot advertise unless an
  interface on the senders' network is named.
- Answers go by multicast whatever a question's unicast bit; only a querier on another port than
  5353 gets a unicast answer. *Why:* the kernel hands a unicast datagram to one socket of a shared
  port, so it could reach a neighbour's.
- Limits, so it reflects nothing: queries only (a response is only ever heard for a clash), from this link only
  (from its interface's subnet or this host; with an interface named, also only what arrived on it, read from
  `IP_PKTINFO`, since a socket on port 5353 is handed the group's datagrams from every interface anything on the
  host joined it on), each answer
  once per datagram, by multicast at most once a second, by unicast at most 16 a second. A querier
  that asks again within the second is answered the next time it asks.
- **Probing** (RFC 6762 section 8): before anything is announced, the unique records (the SRV and TXT
  at `<instance>.<service>.local.`, the A at `<host>.local.`; the PTR is shared and never probed) are
  probed: a random wait of 0 to 250 ms, three probes 250 ms apart, 250 ms more, then the announcement
  (the cache-flush bit on all but the PTR) and a second one a second later. A probe is a query asking
  both names, type ANY, the unicast bit never set, its authority section the proposed records. Nothing
  is answered while probing.
- **A clash renames.** A response from this link holding a record of a name it probes, of the same
  type and class with other rdata, renames that name: the instance to `<asked> (2)`, `(3)`, ... (cut on
  a UTF-8 character's boundary to 63 bytes), the host to `<asked>-2`, `-3`, ...; then it probes again.
  More than 15 clashes in 10 s and each further round waits 5 s first. Identical rdata is never a clash
  (its own probes and announcements heard back, two listings sharing a host label and address), nor is a
  goodbye, nor a TXT it sent itself before an update. Its owner says the instance's rename
  ([sendspin](#its-listing), [airplay](#airplay)).
- **Two probing at once** (section 8.2): when another host's probe names a name it probes, each side's
  records at that name are sorted and compared, class, type, then rdata byte by byte; the later set
  wins, and the loser waits a second, then probes the same names again (and so hears the winner's
  answer, and renames).
- **Once announced**, a probe for a name it holds is answered by multicast at once (at most every
  250 ms per record set, beside the once-a-second rule), and a response holding one of its names with
  other rdata sends it back to probing under the same names (section 9); if it then loses, it says a
  goodbye for what it announced and renames.
- **Instance names** are 1 to 63 bytes of UTF-8 with no control character and no `.`: mjansson/mdns
  splits names at dots, so a dot would go out as two labels.
- **Host labels** are a DNS host name's label (RFC 1123): 1 to 63 of letters, digits and `-`, not
  starting or ending with `-`; `_` belongs to service and instance names only. `mdns::hostLabelOf`
  makes one from any text (each other character a `-`), the one place a type's host label is made.
- A listing's TXT strings can be replaced: while probing they go into the later probes and the
  announcement, once announced they are announced at once. A goodbye (every record again with TTL 0)
  goes out when the advertiser is destroyed, only if it announced, under the names it holds.
