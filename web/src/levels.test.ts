// dBFS conversion and clamp; a wire's level is its from port's; a port update
// notifies only that port's listeners; a node missing from the next message reads silent. The type meters' readings
// (feature meters) from levels.json and unknown-values.json: a reading per node and meter, "no reading" when a snapshot
// lacks it, and a listener told only when its meter changed.
import { describe, expect, it } from "vitest";
import { LevelStore, floorDb, fractionOfDb, meterFraction, toDbfs, wireLevel } from "./levels";
import type { Notifications } from "./protocol";
import rowsFixture from "../../test/protocol/rows.json";
import { fixtures } from "./testFixtures";

const levelParams = fixtures.levels.messages
  .filter((message) => "method" in message && message.method === "levels")
  .map((message) => (message as { params: Notifications["levels"] }).params);
const levelMessages = levelParams.map((params) => params.nodes);

describe("dBFS", () => {
  it("converts linear levels and clamps at -60", () => {
    expect(toDbfs(1)).toBe(0);
    expect(toDbfs(0.5)).toBeCloseTo(-6.0206, 4);
    expect(toDbfs(0.001)).toBeCloseTo(-60, 10);
    expect(toDbfs(0.0001)).toBe(floorDb);
    expect(toDbfs(0)).toBe(floorDb);
    expect(meterFraction(0)).toBe(0);
    expect(meterFraction(1)).toBe(1);
    expect(meterFraction(2)).toBe(1);
    expect(meterFraction(0.5)).toBeCloseTo(1 - 6.0206 / 60, 4);
  });

  it("places a dBFS value on the meter's scale, clamped at both ends", () => {
    expect(fractionOfDb(-90)).toBe(0);
    expect(fractionOfDb(-60)).toBe(0);
    expect(fractionOfDb(-18)).toBeCloseTo(0.7, 10);
    expect(fractionOfDb(-6)).toBeCloseTo(0.9, 10);
    expect(fractionOfDb(0)).toBe(1);
    expect(fractionOfDb(6)).toBe(1);
    for (const linear of [0, 0.001, 0.5, 1]) expect(meterFraction(linear)).toBe(fractionOfDb(toDbfs(linear)));
  });
});

describe("the level store", () => {
  it("draws a wire with its from port's level", () => {
    const store = new LevelStore();
    store.replace(levelMessages[0]!);
    const route = { from: { node: "noise", port: "noise.mono" }, to: { node: "rec", port: "record.right" } };
    expect(wireLevel(store, route)).toEqual([0.9998, 0.5771]);
  });

  it("is replaced by each levels message: a node missing from it reads silent", () => {
    const store = new LevelStore();
    store.replace(levelMessages[0]!);
    expect(store.get("noise", "noise.mono")).toEqual([0.9998, 0.5771]);
    store.replace(levelMessages[1]!);
    expect(store.get("noise", "noise.mono")).toEqual([0, 0]);
    expect(store.get("rec", "record.left")).toEqual([0.9991, 0.5779]);
    expect(store.get("nobody", "X")).toEqual([0, 0]);
  });

  it("tells only the listeners of a port whose level changed", () => {
    const store = new LevelStore();
    const told: string[] = [];
    store.subscribe("noise", "noise.mono", () => told.push("noise:noise.mono"));
    store.subscribe("rec", "record.left", () => told.push("rec:record.left"));
    store.subscribe("rec", "record.right", () => told.push("rec:record.right"));
    store.replace({ noise: { "noise.mono": [0.5, 0.25] }, rec: { "record.left": [0.5, 0.25], "record.right": [0, 0] } });
    expect(told.sort()).toEqual(["noise:noise.mono", "rec:record.left"]);
    told.length = 0;
    store.replace({ noise: { "noise.mono": [0.5, 0.25] }, rec: { "record.left": [0.4, 0.2], "record.right": [0, 0] } });
    expect(told).toEqual(["rec:record.left"]);
    told.length = 0;
    // noise is gone from the next message: its meter goes silent and is told so.
    store.replace({ rec: { "record.left": [0.4, 0.2], "record.right": [0, 0] } });
    expect(told).toEqual(["noise:noise.mono"]);
  });

  it("stops telling a listener after it unsubscribes", () => {
    const store = new LevelStore();
    let told = 0;
    const unsubscribe = store.subscribe("noise", "noise.mono", () => told++);
    unsubscribe();
    store.replace({ noise: { "noise.mono": [0.5, 0.25] } });
    expect(told).toBe(0);
  });
});

describe("the level store's meters", () => {
  const rows = rowsFixture.typeSchemas[0]!;

  it("keeps each declared meter's reading of the window and reads no reading once a snapshot lacks it", () => {
    const store = new LevelStore();
    const names = rows.meters.map((meter) => meter.name);
    expect(names).toEqual(["reduction", "open"]);
    store.replace(levelParams[0]!.nodes, levelParams[0]!.meters);
    for (const name of names) expect(store.meter("probe", name)).toBeNull();
    store.replace(levelParams[2]!.nodes, levelParams[2]!.meters);
    expect(store.meter("probe", "reduction")).toBe(4.2);
    expect(store.meter("probe", "open")).toBe(true);
    // probe stopped: its ports still have levels, its meters no reading, never their last value.
    store.replace(levelParams[3]!.nodes, levelParams[3]!.meters);
    expect(store.get("probe", "out.mono")).toEqual([0, 0]);
    expect(store.meter("probe", "reduction")).toBeNull();
    expect(store.meter("probe", "open")).toBeNull();
  });

  it("reads no meter from an ear without the feature, and none after the connection closed", () => {
    const store = new LevelStore();
    store.replace(levelParams[2]!.nodes);
    expect(store.meter("probe", "reduction")).toBeNull();
    store.replace(levelParams[2]!.nodes, levelParams[2]!.meters);
    store.clear();
    expect(store.meter("probe", "open")).toBeNull();
    expect(store.get("probe", "out.mono")).toEqual([0, 0]);
  });

  it("tells a meter's listener only when its reading changed, no reading included", () => {
    const store = new LevelStore();
    const told: string[] = [];
    store.subscribeMeter("probe", "reduction", () => told.push("reduction"));
    const unsubscribe = store.subscribeMeter("probe", "open", () => told.push("open"));
    store.replace({}, { probe: { reduction: 3, open: true } });
    expect(told.sort()).toEqual(["open", "reduction"]);
    told.length = 0;
    store.replace({}, { probe: { reduction: 4.2, open: true } });
    expect(told).toEqual(["reduction"]);
    told.length = 0;
    store.replace({}, { probe: { reduction: 4.2 } });
    expect(told).toEqual(["open"]);
    told.length = 0;
    unsubscribe();
    store.replace({}, {});
    expect(told).toEqual(["reduction"]);
  });

  it("keeps a reading no schema declares as sent, which nothing asks for", () => {
    const message = fixtures.unknownValues.messages.find(
      (one) => "method" in one && (one as { method: string }).method === "levels",
    ) as { params: Notifications["levels"] } | undefined;
    expect(message).toBeDefined();
    const store = new LevelStore();
    expect(() => store.replace(message!.params.nodes, message!.params.meters)).not.toThrow();
    expect(store.meter("noise", "tilt")).toBe(3.5);
    expect(store.meter("noise", "reduction")).toBeNull();
  });
});
