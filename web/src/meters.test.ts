// A meter's words and scale (docs/editor.md#meters): the tooltip ear gives patchbay's Meter, and the defaults of the
// scale it draws on, which docs/editor.md states. The hold, the fall and the lamp are patchbay's Meter's, tested there.
import { defaultMeterScale, toDb } from "@mcurcio/patchbay/graph";
import { describe, expect, it } from "vitest";
import { floorDb } from "./levels";
import { lightReading, meterDrawing, meterText, meterTitle, reductionReading } from "./meters";

describe("the meter", () => {
  it("draws on patchbay's scale: -60 dBFS, zones at -18 and -6, a 1.5 s hold falling at 20 dB/s, a 2 s lamp", () => {
    expect(defaultMeterScale).toStrictEqual({
      floor: -60,
      zones: [-18, -6],
      holdMs: 1500,
      fallDbPerS: 20,
      clipAt: 1,
      clipHoldMs: 2000,
    });
    // The wires' scale (levels.ts) is the meters'.
    expect(floorDb).toBe(defaultMeterScale.floor);
  });

  it("says the peak and rms in dBFS, silent or clipped with nothing above the floor", () => {
    expect(meterTitle(-Infinity, -Infinity, false)).toBe("silent");
    expect(meterTitle(-70, -80, false)).toBe("silent");
    expect(meterTitle(toDb(0.5), toDb(0.25), false)).toBe("peak -6.0 dBFS, rms -12.0 dBFS");
    expect(meterTitle(toDb(1), toDb(0.5), true)).toBe("peak 0.0 dBFS, rms -6.0 dBFS; clipped");
    expect(meterTitle(toDb(0.5), -Infinity, false)).toBe("peak -6.0 dBFS, rms -60.0 dBFS");
    expect(meterTitle(-Infinity, -Infinity, true)).toBe("clipped");
  });
});

// The type meters' rows (docs/editor.md#type-meters): patchbay draws a reduction and a light; ear picks which and hands
// each the reading, and says a kind it does not know in text.
describe("a type meter", () => {
  it("is a reduction's bar, a light's lamp, and any other kind its value in text", () => {
    expect(meterDrawing("reduction")).toBe("reduction");
    expect(meterDrawing("light")).toBe("light");
    expect(meterDrawing("tilt")).toBe("text");
    expect(meterText(null)).toBe("no reading");
    expect(meterText(3.25)).toBe("3.25");
    expect(meterText(true)).toBe("on");
  });

  it("reads no reading for none or a value of the other kind", () => {
    expect(reductionReading(4.2)).toBe(4.2);
    expect(reductionReading(null)).toBeNull();
    expect(reductionReading(true)).toBeNull();
    expect(lightReading(false)).toBe(false);
    expect(lightReading(null)).toBeNull();
    expect(lightReading(0)).toBeNull();
  });
});
