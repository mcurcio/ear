# The editor draws the type meters

Status: designed; waits on the patchbay release that has the components it draws with (the request to patchbay
below). Everything under it is built: a type declares its meters and writes them from its code
([writing-a-node-type.md](../writing-a-node-type.md#meters)), the control port carries each schema's `meters` and the
`levels` notification's readings under the feature `meters` ([control-port.md](../control-port.md#levels)), and the
editor's level store keeps the readings ([editor.md](../editor.md#meters)). `limiter`, `compressor` and `gate` write
them ([node-types.md](../node-types.md#limiter), [#compressor](../node-types.md#compressor),
[#gate](../node-types.md#gate)). What is left is drawing them, which nothing in the editor does yet.

## The owner's words

| # | The owner's words | Date | What it means here |
|---|---|---|---|
| M4 | Asked whether the gain-reduction readout for `limiter` and `compressor`, and the open light for `gate`, are in the processing types' set or a later slice: "In this set" | 2026-11-29 | The readouts are type meters on the levels channel, never status; their framework and wire are built, and the editor draws them (this page) |
| M5 | Asked who draws the type meters' bar and lamp in the editor, patchbay or ear: "Patchbay adds them" | 2026-11-29 | Patchbay gains a reduction meter, a lamp, a meter row in the node box and its size (the request below); this page uses the patchbay release that has them and waits for it, and ear draws neither itself (D1). It follows the owner's earlier choice that patchbay's `Meter` owns the dB scale and that ear takes patchbay's model where it has the concept (2026-11-26, [editor.md](../editor.md#meters)) |

## The design

Drawn from the schema alone, nothing naming a type: each meter is a row of the node box below every port row, its
name toward the left and its reading where a port row's meter is. Patchbay stacks a box's ports (its inputs' rows,
then its outputs', each the box's width: [editor.md](../editor.md#the-node-box)), so the meter rows come after the
last output row and before the box's line and footer, and never sit beside an input, however many inputs a node has
(`compressor` with `key` on, `mix`).

- A `reduction` is a bar hanging from its right end (0 dB) toward the left over 0 to `max` on a linear dB scale,
  with its largest held 1.5 s as the level meter's peak is.
- A `light` is a lamp, `--pb-ok` while on, `--pb-quiet` while off.
- A meter with no reading draws its row empty and muted.
- The tooltip and the inspector say the reading in words ("reduction 4.2 dB", "open", "closed", "no reading").
- The level store keeps the readings with the levels, its listeners per node and meter as per port, so a reading
  redraws its row alone, and a closed connection clears them with the levels (built:
  [editor.md](../editor.md#meters)).
- Patchbay draws the bar, the lamp and the meter rows (M5): `EarNode.tsx` hands NodeBox a meter row per declared
  meter, and the box's height is patchbay's `nodeBoxSize` given the meter count, so `layout.ts` adds nothing of its
  own. ear gives the words (the tooltip's and the inspector's, as `meters.ts` does for the level meter) and the
  readings through the level store; nothing of the drawing is ear's.

## What patchbay must provide (the request to patchbay's maintainer, M5)

None of it exists in patchbay 0.14.0, whose `Meter` draws only a dBFS level from a floor up to 0 and whose NodeBox
has no row but its ports'. This page waits on the patchbay release that has all four, and takes it by the
`build(deps)` bump that pins it:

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

## Tests

They follow [testing.md](../testing.md)'s rules, run by `make web-test`:

| What | Proved by |
|---|---|
| The type meters drawn | `levels.test.ts`: a snapshot without a node's reading reads "no reading", its listener told only when its row changed; the bar's fraction over 0 to `max`, its 1.5 s hold, the lamp's on and off, and a kind not known drawn as text, from `rows.json`'s `rows`; `layout.test.ts`: the box's height is `nodeBoxSize`'s plus one row per meter, with a case of more inputs than outputs (three inputs, one output, two meters) whose meter rows start below the last port row |

## What it changes in the built system

`web/package.json` and `web/package-lock.json` take the patchbay release by a `build(deps)` bump; `EarNode.tsx` hands
NodeBox the meter rows; `layout.ts` sizes the box by `nodeBoxSize` given the meter count; `meters.ts` gains the
words. `docs/editor.md#meters` and `#the-node-box` say what is drawn, and `#meters` drops "Nothing draws them yet".
The wire does not change: the feature `meters` is built, and every kind is open on it
([control-port.md](../control-port.md#levels)). Nothing in `web/` names a type.

## Step

One step, the editor's (it runs `make web-test` as well as `make test`), in one or a few green commits, once the
patchbay release is out: the bump, the drawing, its tests and the two `editor.md` sections, and this page deleted with
its row in [README.md](README.md).

## Decisions

| # | Decision | Why |
|---|---|---|
| D1 | The editor draws each declared meter as a row below every port row (after the stacked outputs): a `reduction` as a bar hanging from 0 dB over 0 to `max`, a `light` as a lamp, "no reading" muted, from the schema alone | Beside the level meters, on their rows' geometry, so the box grows by a row per meter and nothing in `web/` names a type; below every port row, so no meter sits beside an input whatever the counts. Settled 2026-11-29 (M5): patchbay's components draw them, so ear keeps taking patchbay's model where it has the concept |

**Open for the owner:** none.
