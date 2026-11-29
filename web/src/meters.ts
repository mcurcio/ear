// A meter's words (docs/editor.md#meters): the tooltip patchbay's Meter shows for a port, in dBFS, "silent" at or below
// its floor and "clipped" while its lamp is lit, its numbers written by patchbay's formatMeterDb as Meter's own tooltip
// writes them. The scale, the zones, the hold, the fall and the lamp are patchbay's Meter's, at its defaults (the owner
// chose that patchbay's Meter owns the dB scale).
import { defaultMeterScale, formatMeterDb, type MeterTitle } from "@mcurcio/patchbay/graph";

/** "peak -6.0 dBFS, rms -12.0 dBFS", "; clipped" while the lamp is lit; "silent" or "clipped" with nothing above the floor. */
export const meterTitle: MeterTitle = (peakDb, rmsDb, clipped) => {
  const { floor } = defaultMeterScale;
  if (!(peakDb > floor)) return clipped ? "clipped" : "silent";
  const rms = Math.max(floor, rmsDb);
  return `peak ${formatMeterDb(peakDb)} dBFS, rms ${formatMeterDb(rms)} dBFS${clipped ? "; clipped" : ""}`;
};

/**
 * A type meter's reading as a row of the box draws it (docs/editor.md#type-meters): a `reduction` as patchbay's
 * ReductionMeter, a `light` as its Lamp, and any other kind as its value in text, so a kind this editor does not know
 * is still shown.
 */
export type MeterDrawing = "reduction" | "light" | "text";

export function meterDrawing(kind: string): MeterDrawing {
  return kind === "reduction" || kind === "light" ? kind : "text";
}

/** A reading of a kind this editor does not know, in words: its value as sent, "no reading" for none. */
export function meterText(value: number | boolean | null): string {
  if (value === null) return "no reading";
  if (typeof value === "boolean") return value ? "on" : "off";
  return String(value);
}

/** A reduction's reading for patchbay's ReductionMeter: its dB, or null when there is none or it is no number. */
export function reductionReading(value: number | boolean | null): number | null {
  return typeof value === "number" ? value : null;
}

/** A light's reading for patchbay's Lamp: its state, or null when there is none or it is no flag. */
export function lightReading(value: number | boolean | null): boolean | null {
  return typeof value === "boolean" ? value : null;
}
