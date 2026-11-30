// A live decimal's taper and words, by its row (docs/editor.md#faders-and-knobs): the row's range, taper, places, unit
// and silent min as patchbay's RangeSpec, which its Fader and Knob map travel by, and the words a control and a notice
// show ("-3.5 dB", "-inf dB"). The mapping is patchbay's (rangeValueAt and rangeTravelOf); ear says only which taper a
// row is drawn with, as ear allows it. ear never sees travel: the wire carries the row's own unit.
import { rangeRounded, rangeValueText, type RangeSpec } from "@mcurcio/patchbay/primitives";
import type { SettingSchema } from "./protocol";

/** What the mapping reads of a row: its range, taper, unit, places and whether its min is silence. */
export type TaperRow = Pick<SettingSchema, "min" | "max" | "taper" | "unit" | "decimals" | "minIsSilence">;

/** The word a silent min is shown as, before the unit: ear's, given to patchbay's controls as their `silence`. */
export const silenceWord = "-inf";

/** The taper a row is mapped by: db only from -60 dB or lower to 0 dB or higher, as ear allows; log only above zero;
 * else linear. */
export function taperOf(row: TaperRow): "linear" | "log" | "db" {
  const min = row.min ?? 0;
  const max = row.max ?? 1;
  if (row.taper === "db" && min <= -60 && max >= 0) return "db";
  if (row.taper === "log" && min > 0 && max > min) return "log";
  return "linear";
}

/** The row as patchbay's range controls read it. */
export function rangeSpecOf(row: TaperRow): RangeSpec {
  return {
    min: row.min ?? 0,
    max: row.max ?? 1,
    taper: taperOf(row),
    decimals: row.decimals ?? 2,
    ...(row.unit !== undefined ? { unit: row.unit } : {}),
    ...(row.minIsSilence === true ? { minIsSilence: true } : {}),
  };
}

/** `value` rounded to the row's places (as ear rounds an end: half away from zero), clamped to its range. */
export function roundedValue(row: TaperRow, value: number): number {
  return rangeRounded(rangeSpecOf(row), value);
}

/** The value a control shows: "-3.5 dB", "-inf dB" at a silent min, with the row's places. */
export function valueText(row: TaperRow, value: number): string {
  return rangeValueText(rangeSpecOf(row), value, silenceWord);
}
