// The tapers and their inverses (docs/editor.md#faders-and-knobs): patchbay's Fader and Knob map travel to a value and
// back by the row as taper.ts gives it, and these pin that mapping to what the page says (linear, log and db, the db
// points, the stretch on a range that ends at 0 dB); a dB unit does not imply the db taper; the words a control shows.
import { DB_TAPER_POINTS, rangeTravelOf, rangeValueAt } from "@mcurcio/patchbay/primitives";
import { describe, expect, it } from "vitest";
import { rangeSpecOf, roundedValue, taperOf, valueText, type TaperRow } from "./taper";

const valueAt = (row: TaperRow, t: number) => rangeValueAt(rangeSpecOf(row), t);
const travelOf = (row: TaperRow, value: number) => rangeTravelOf(rangeSpecOf(row), value);
const dbPoints = DB_TAPER_POINTS;

const gainDb: TaperRow = { min: -90, max: 24, taper: "db", unit: "dB", decimals: 1, minIsSilence: true };
// Ranges that end at 0 dB: a threshold (-90 to 0) and one from -60 exactly, as ear allows.
const floorDb: TaperRow = { min: -90, max: 0, taper: "db", unit: "dB", decimals: 1 };
const sixtyDb: TaperRow = { min: -60, max: 0, taper: "db", unit: "dB", decimals: 1 };
const trimDb: TaperRow = { min: -24, max: 24, taper: "linear", unit: "dB", decimals: 1 };
const freqHz: TaperRow = { min: 20, max: 20000, taper: "log", unit: "Hz", decimals: 0 };

describe("the tapers", () => {
  it("linear is min + t × (max − min)", () => {
    expect(valueAt(trimDb, 0)).toBe(-24);
    expect(valueAt(trimDb, 0.5)).toBe(0);
    expect(valueAt(trimDb, 1)).toBe(24);
    expect(valueAt(trimDb, 0.25)).toBe(-12);
  });

  it("log is min × (max / min)^t", () => {
    expect(valueAt(freqHz, 0)).toBeCloseTo(20, 9);
    expect(valueAt(freqHz, 1)).toBeCloseTo(20000, 6);
    expect(valueAt(freqHz, 0.5)).toBeCloseTo(Math.sqrt(20 * 20000), 6);
  });

  it("db goes through the page's points, min at 0 and max at 1", () => {
    expect(dbPoints).toStrictEqual([
      [0.1, -60],
      [0.25, -40],
      [0.45, -20],
      [0.6, -10],
      [0.75, 0],
    ]);
    expect(valueAt(gainDb, 0)).toBe(-90);
    expect(valueAt(gainDb, 1)).toBe(24);
    for (const [t, db] of dbPoints) expect(valueAt(gainDb, t)).toBeCloseTo(db, 9);
    // Linear between two points.
    expect(valueAt(gainDb, 0.675)).toBeCloseTo(-5, 9);
    expect(valueAt(gainDb, 0.05)).toBeCloseTo(-75, 9);
  });

  it("db on a range that ends at 0 dB stretches its points up to 0 dB over the whole travel", () => {
    expect(taperOf(floorDb)).toBe("db");
    expect(valueAt(floorDb, 0)).toBe(-90);
    expect(valueAt(floorDb, 1)).toBe(0);
    for (const [t, db] of dbPoints) expect(valueAt(floorDb, t / 0.75)).toBeCloseTo(db, 9);
    expect(valueAt(floorDb, 0.6)).toBeCloseTo(-20, 9);
    expect(valueAt(floorDb, 0.9)).toBeCloseTo(-5, 9);
    expect(travelOf(floorDb, -10)).toBeCloseTo(0.8, 9);
  });

  it("db from -60 exactly starts at -60 and drops the point it shares with min", () => {
    expect(taperOf(sixtyDb)).toBe("db");
    expect(valueAt(sixtyDb, 0)).toBe(-60);
    expect(valueAt(sixtyDb, 1)).toBe(0);
    expect(valueAt(sixtyDb, 0.25 / 0.75)).toBeCloseTo(-40, 9);
    expect(valueAt(sixtyDb, 0.8)).toBeCloseTo(-10, 9);
    expect(travelOf(sixtyDb, -60)).toBe(0);
    expect(travelOf(sixtyDb, -50)).toBeCloseTo(0.5 * (0.25 / 0.75), 9);
    // From -60 to above 0 the other points stay where they are.
    const toTwelve: TaperRow = { ...sixtyDb, max: 12 };
    expect(valueAt(toTwelve, 0)).toBe(-60);
    expect(valueAt(toTwelve, 0.25)).toBeCloseTo(-40, 9);
    expect(valueAt(toTwelve, 0.75)).toBeCloseTo(0, 9);
    expect(valueAt(toTwelve, 1)).toBe(12);
  });

  it("the db travel rises with the value on every range it draws", () => {
    for (const row of [gainDb, floorDb, sixtyDb, { ...sixtyDb, max: 0.5 }]) {
      let last = -Infinity;
      for (let i = 0; i <= 1000; ++i) {
        const v = valueAt(row, i / 1000);
        expect(Number.isFinite(v)).toBe(true);
        expect(v).toBeGreaterThan(last);
        last = v;
      }
    }
  });

  it("each inverse gives back the travel, and clamps outside the range", () => {
    for (const row of [gainDb, floorDb, sixtyDb, trimDb, freqHz]) {
      for (let i = 0; i <= 100; ++i) expect(travelOf(row, valueAt(row, i / 100))).toBeCloseTo(i / 100, 9);
    }
    expect(travelOf(gainDb, -200)).toBe(0);
    expect(travelOf(gainDb, 99)).toBe(1);
    expect(valueAt(trimDb, -1)).toBe(-24);
    expect(valueAt(trimDb, 2)).toBe(24);
  });

  it("a dB unit does not imply the db taper, nor a range that does not hold its points", () => {
    expect(taperOf(trimDb)).toBe("linear");
    expect(taperOf({ ...trimDb, taper: "db" })).toBe("linear");
    expect(taperOf({ min: -40, max: 12, taper: "db" })).toBe("linear");
    expect(taperOf({ min: -59.9, max: 0, taper: "db" })).toBe("linear");
    expect(taperOf({ min: -90, max: -0.1, taper: "db" })).toBe("linear");
    expect(taperOf(gainDb)).toBe("db");
    expect(taperOf({ min: 0, max: 10, taper: "log" })).toBe("linear");
    expect(taperOf(freqHz)).toBe("log");
    expect(taperOf({ min: 0, max: 1 })).toBe("linear");
    // patchbay is given the taper ear draws, so a db row whose range does not hold the points maps evenly.
    expect(valueAt({ min: -40, max: 12, taper: "db" }, 0.5)).toBeCloseTo(-14, 9);
  });

  it("shows the row's places and unit, and -inf at a silent min", () => {
    expect(valueText(gainDb, -3.5)).toBe("-3.5 dB");
    expect(valueText(gainDb, -3.46)).toBe("-3.5 dB");
    expect(valueText(gainDb, -90)).toBe("-inf dB");
    expect(valueText(trimDb, -24)).toBe("-24.0 dB");
    expect(valueText(trimDb, -0.04)).toBe("0.0 dB");
    expect(valueText(freqHz, 1000.4)).toBe("1000 Hz");
    expect(roundedValue(gainDb, -3.45)).toBe(-3.5);
    expect(roundedValue(gainDb, 3.45)).toBe(3.5);
    expect(roundedValue(gainDb, 30)).toBe(24);
  });
});
