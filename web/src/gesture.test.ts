// A fader's gesture against a fake client (docs/editor.md#gestures-in-the-editor): every edge of the state table, driven
// as patchbay's Fader and Knob drive it (onBegin a press, onChange a move, onEnd a release, onCancel Escape), blur and a
// hidden window letting go, a reset as one gesture and one queued behind an end, a lost connection freezing it and the
// reconnect ending it by its id, and the notices.
import { describe, expect, it } from "vitest";
import { GestureControls, keepAliveMs, noticeWaitMs, pendingMs, type BeginAnswer } from "./gesture";
import { findShortcut } from "@mcurcio/patchbay/hooks";
import { shortcutTable } from "./keys";
import type { NoticeInput } from "./notices";
import type { Graph, GraphNode, Notifications, SettingSchema } from "./protocol";
import { ConnectionClosedError, RpcError } from "./rpc";
import { fixtures, messagesOf } from "./testFixtures";

const gainDb: SettingSchema = {
  key: "gainDb",
  kind: "decimal",
  required: false,
  change: "live",
  live: { transition: "ramp", ms: 20 },
  default: 0,
  min: -90,
  max: 24,
  unit: "dB",
  decimals: 1,
  taper: "db",
  minIsSilence: true,
};

interface Deferred<T> {
  promise: Promise<T>;
  resolve(value: T): void;
  reject(error: unknown): void;
}

function deferred<T>(): Deferred<T> {
  let resolve!: (value: T) => void;
  let reject!: (error: unknown) => void;
  const promise = new Promise<T>((yes, no) => {
    resolve = yes;
    reject = no;
  });
  return { promise, resolve, reject };
}

/** Lets every settled promise's handlers run. */
const settle = () => new Promise<void>((done) => setTimeout(done, 0));

const refusal = (code: string, message: string, data: Record<string, unknown> = {}) =>
  new RpcError({ code: -32000, message, data: { code, ...data } as never });

/** A session's controls over a fake client, fake timers and frames, and a graph the test sets. */
function harness() {
  const sent: Array<{ method: string; params: Record<string, unknown> }> = [];
  const begins: Deferred<BeginAnswer>[] = [];
  const ends: Deferred<{ value: number }>[] = [];
  const cancels: Deferred<unknown>[] = [];
  const timers: Array<{ at: number; run: () => void; live: boolean }> = [];
  const frames: Array<{ run: () => void; live: boolean }> = [];
  const notices: NoticeInput[] = [];
  const instead: Array<{ name: string; key: string; value: number }> = [];
  let now = 0;
  const node: GraphNode = {
    name: "amp",
    type: "gain",
    settings: { gainDb: -6 },
    inputs: [],
    outputs: [],
    phase: "running",
    gestures: [],
  } as unknown as GraphNode;
  let graph: Graph = { nodes: [node], routes: [] } as unknown as Graph;
  const controls = new GestureControls(
    {
      begin: (name, key) => {
        sent.push({ method: "gesture.begin", params: { name, key } });
        const call = deferred<BeginAnswer>();
        begins.push(call);
        return call.promise;
      },
      change: (gesture, seq, value) => void sent.push({ method: "gesture.change", params: { gesture, seq, value } }),
      end: (gesture, value) => {
        sent.push({ method: "gesture.end", params: value === undefined ? { gesture } : { gesture, value } });
        const call = deferred<{ value: number }>();
        ends.push(call);
        return call.promise;
      },
      cancel: (gesture) => {
        sent.push({ method: "gesture.cancel", params: { gesture } });
        const call = deferred<unknown>();
        cancels.push(call);
        return call.promise;
      },
    },
    {
      after: (ms, run) => {
        const timer = { at: now + ms, run, live: true };
        timers.push(timer);
        return () => void (timer.live = false);
      },
      frame: (run) => {
        const frame = { run, live: true };
        frames.push(frame);
        return () => void (frame.live = false);
      },
    },
    {
      graph: () => graph,
      countRowOf: (_name, key) => (key.startsWith("trimDb.") ? { by: "channels", default: 2 } : undefined),
    },
    (notice) => notices.push(notice),
    (name, key, value) => instead.push({ name, key, value }),
  );
  const control = controls.control("amp", "gainDb", gainDb);
  const answer = (value = -6, gesture = "g1"): BeginAnswer => ({ gesture, value, min: -90, max: 24, decimals: 1 });
  return {
    controls,
    control,
    sent,
    begins,
    ends,
    cancels,
    notices,
    instead,
    answer,
    methods: () => sent.map((one) => one.method),
    /** Moves the clock by `ms`, running each timer due. */
    advance(ms: number) {
      now += ms;
      for (const timer of [...timers]) {
        if (timer.live && timer.at <= now) {
          timer.live = false;
          timer.run();
        }
      }
    },
    /** Runs the animation frames requested so far. */
    frame() {
      for (const frame of frames.splice(0)) if (frame.live) frame.run();
    },
    setGraph(change: (node: GraphNode) => GraphNode) {
      graph = { ...graph, nodes: [change(graph.nodes[0]!)] };
    },
    changed(params: Notifications["gesture.changed"]) {
      controls.apply({ jsonrpc: "2.0", method: "gesture.changed", params } as never);
    },
  };
}

/** A harness whose gesture g1 is active, begun from -6. */
async function active() {
  const h = harness();
  h.control.press();
  h.begins[0]!.resolve(h.answer());
  await settle();
  expect(h.control.get().state).toBe("active");
  return h;
}

describe("a gesture", () => {
  it("idle: a press begins it, showing the node's value", () => {
    const h = harness();
    h.control.press();
    expect(h.sent).toEqual([{ method: "gesture.begin", params: { name: "amp", key: "gainDb" } }]);
    expect(h.control.get()).toMatchObject({ state: "beginning", value: -6, pending: false });
  });

  it("idle: a first key begins it too (the control's onBegin, then its onChange)", () => {
    const h = harness();
    h.control.press();
    h.control.move(-5);
    expect(h.methods()).toEqual(["gesture.begin"]);
    expect(h.control.get()).toMatchObject({ state: "beginning", value: -5 });
  });

  it("beginning: shown pending after 200 ms with no answer", () => {
    const h = harness();
    h.control.press();
    h.advance(pendingMs - 1);
    expect(h.control.get().pending).toBe(false);
    h.advance(1);
    expect(h.control.get()).toMatchObject({ state: "beginning", pending: true });
  });

  it("beginning: a move keeps the newest and sends nothing, then the answer sends it as tick 1", async () => {
    const h = harness();
    h.control.press();
    h.control.move(-5);
    h.control.move(-4);
    expect(h.methods()).toEqual(["gesture.begin"]);
    h.begins[0]!.resolve(h.answer());
    await settle();
    expect(h.sent[1]).toEqual({ method: "gesture.change", params: { gesture: "g1", seq: 1, value: -4 } });
    expect(h.control.get()).toMatchObject({ state: "active", id: "g1", value: -4, range: { min: -90, max: 24, decimals: 1 } });
  });

  it("beginning: an answer with no move sends no tick", async () => {
    const h = await active();
    expect(h.methods()).toEqual(["gesture.begin"]);
    expect(h.control.get().value).toBe(-6);
  });

  it("beginning: a release before the answer ends at the shown value once answered", async () => {
    const h = harness();
    h.control.press();
    h.control.move(-3.5);
    h.control.release();
    expect(h.control.get().state).toBe("beginning");
    h.begins[0]!.resolve(h.answer());
    await settle();
    expect(h.sent[1]).toEqual({ method: "gesture.end", params: { gesture: "g1", value: -3.5 } });
    expect(h.control.get().state).toBe("ending");
  });

  it("beginning: Escape before the answer cancels once answered", async () => {
    const h = harness();
    h.control.press();
    h.control.move(-3.5);
    h.control.escape();
    h.begins[0]!.resolve(h.answer());
    await settle();
    expect(h.sent[1]).toEqual({ method: "gesture.cancel", params: { gesture: "g1" } });
    expect(h.control.get().state).toBe("idle");
  });

  it("beginning: a refusal goes idle, snaps back and names the code", async () => {
    const h = harness();
    h.control.press();
    h.control.move(-1);
    h.begins[0]!.reject(refusal("parameter-held", "parameter-held amp gainDb", { gesture: "g9", key: "gainDb", silentMs: 12000 }));
    await settle();
    expect(h.control.get()).toEqual({ state: "idle", pending: false });
    expect(h.notices).toHaveLength(1);
    expect(h.notices[0]).toMatchObject({
      code: "parameter-held",
      what: "amp gainDb",
      verb: "could not be held",
      detail: "another editor holds it, silent for 12 s",
      subject: { kind: "node", node: "amp" },
    });
  });

  it("beginning: not-live with change live sends the field's node.set instead", async () => {
    const h = harness();
    h.control.press();
    h.control.move(-2);
    h.control.release();
    h.begins[0]!.reject(refusal("not-live", "not-live amp gainDb", { key: "gainDb", change: "live" }));
    await settle();
    expect(h.instead).toEqual([{ name: "amp", key: "gainDb", value: -2 }]);
    expect(h.notices).toEqual([]);
    expect(h.control.get().state).toBe("idle");
  });

  it("active: moves send at most one tick per animation frame, the newest, seq counting up", async () => {
    const h = await active();
    h.control.move(-5);
    h.control.move(-4.5);
    expect(h.methods()).toEqual(["gesture.begin"]);
    h.frame();
    h.control.move(-4);
    h.frame();
    h.frame();
    expect(h.sent.slice(1)).toEqual([
      { method: "gesture.change", params: { gesture: "g1", seq: 1, value: -4.5 } },
      { method: "gesture.change", params: { gesture: "g1", seq: 2, value: -4 } },
    ]);
  });

  it("active: 10 s with no move sends the last tick again", async () => {
    const h = await active();
    h.control.move(-5);
    h.frame();
    h.advance(keepAliveMs - 1);
    expect(h.sent).toHaveLength(2);
    h.advance(1);
    expect(h.sent[2]).toEqual({ method: "gesture.change", params: { gesture: "g1", seq: 2, value: -5 } });
    h.advance(keepAliveMs);
    expect(h.sent[3]).toEqual({ method: "gesture.change", params: { gesture: "g1", seq: 3, value: -5 } });
  });

  it("active: a still hand that never moved keeps ear hearing it with the begin's value", async () => {
    const h = await active();
    h.advance(keepAliveMs);
    expect(h.sent[1]).toEqual({ method: "gesture.change", params: { gesture: "g1", seq: 1, value: -6 } });
  });

  it("active: a release ends at the shown value; the answer goes idle", async () => {
    const h = await active();
    h.control.move(-3.5);
    h.control.release();
    expect(h.sent[1]).toEqual({ method: "gesture.end", params: { gesture: "g1", value: -3.5 } });
    expect(h.control.get().state).toBe("ending");
    // The frame it had asked for sends nothing now.
    h.frame();
    expect(h.sent).toHaveLength(2);
    h.ends[0]!.resolve({ value: -3.5 });
    await settle();
    expect(h.control.get()).toEqual({ state: "idle", pending: false });
    expect(h.controls.holding("g1")).toBeUndefined();
  });

  it("active: a release with no move ends with no value (ear keeps what it holds)", async () => {
    const h = await active();
    h.control.release();
    expect(h.sent[1]).toEqual({ method: "gesture.end", params: { gesture: "g1" } });
  });

  it("active: Escape cancels at once", async () => {
    const h = await active();
    h.control.move(-1);
    h.control.escape();
    expect(h.sent[1]).toEqual({ method: "gesture.cancel", params: { gesture: "g1" } });
    expect(h.control.get().state).toBe("idle");
    // ear's aborted cancelled for its own cancel finds no control holding g1.
    h.changed({ gesture: "g1", phase: "aborted", reason: "cancelled", value: -6 });
    expect(h.notices).toEqual([]);
  });

  it("window blur and a hidden page let go of every held control: its end at the shown value", async () => {
    const h = await active();
    h.control.move(-2);
    h.controls.releaseAll();
    expect(h.sent[1]).toEqual({ method: "gesture.end", params: { gesture: "g1", value: -2 } });
  });

  it("inside a control (in .nokey) a single key is no shortcut, so its own keys send only the gesture", () => {
    // Pressed in a knob's or fader's range input, inside .nokey, `m` is no shortcut (docs/editor.md#shortcuts).
    const knobInput = { tagName: "INPUT", type: "range", closest: (selector: string) => (selector === ".nokey" ? {} : null) };
    const m = {
      key: "m",
      code: "KeyM",
      metaKey: false,
      ctrlKey: false,
      altKey: false,
      shiftKey: false,
      repeat: false,
      isComposing: false,
      defaultPrevented: false,
      target: knobInput,
    } as unknown as KeyboardEvent;
    expect(findShortcut(m, shortcutTable(() => {}, { palette: false }), "other")).toBeUndefined();
  });

  it("a reset (double-click, Delete) is one gesture: begun, moved to the default and ended", async () => {
    const h = harness();
    h.control.press();
    h.control.move(0);
    h.control.release();
    h.begins[0]!.resolve(h.answer());
    await settle();
    expect(h.sent[1]).toEqual({ method: "gesture.end", params: { gesture: "g1", value: 0 } });
  });

  it("a reset while the last end is on its way is begun once that end is answered", async () => {
    const h = await active();
    h.control.release();
    h.control.press();
    h.control.move(0);
    h.control.release();
    expect(h.methods()).toEqual(["gesture.begin", "gesture.end"]);
    h.ends[0]!.resolve({ value: -6 });
    await settle();
    expect(h.methods()).toEqual(["gesture.begin", "gesture.end", "gesture.begin"]);
    h.begins[1]!.resolve(h.answer(-6, "g2"));
    await settle();
    expect(h.sent.at(-1)).toEqual({ method: "gesture.end", params: { gesture: "g2", value: 0 } });
  });

  it("a press still held when the last end is answered begins a gesture it holds on", async () => {
    const h = await active();
    h.control.release();
    h.control.press();
    h.control.move(-2);
    h.ends[0]!.resolve({ value: -6 });
    await settle();
    h.begins[1]!.resolve(h.answer(-6, "g2"));
    await settle();
    expect(h.control.get()).toMatchObject({ state: "active", id: "g2", value: -2 });
    expect(h.sent.at(-1)).toMatchObject({ method: "gesture.change", params: { gesture: "g2", seq: 1, value: -2 } });
  });

  it("ending: a refusal goes idle with ear's committed value and a notice", async () => {
    const h = await active();
    h.control.move(30);
    h.control.release();
    // ear tells the abort (refused) before the reply; the reply's notice says why.
    h.changed({ gesture: "g1", phase: "aborted", reason: "refused", value: -6 });
    expect(h.notices).toEqual([]);
    h.ends[0]!.reject(refusal("invalid-settings", "invalid-settings amp: gainDb: must be a number of dB from -90 to 24"));
    await settle();
    expect(h.control.get().state).toBe("idle");
    expect(h.notices).toHaveLength(1);
    expect(h.notices[0]).toMatchObject({ code: "refused", severity: "error", what: "amp gainDb" });
    expect(h.notices[0]!.detail).toContain("it stays -6.0 dB");
  });

  it("any: aborted for its id waits for the release, then idle, with a notice and Set again", async () => {
    const h = await active();
    h.control.move(-3.5);
    h.frame();
    h.changed({ gesture: "g1", phase: "aborted", reason: "hand-edit" });
    expect(h.control.get().state).toBe("aborted");
    // The words need ear's new value: they wait for the node's node.updated.
    expect(h.notices).toEqual([]);
    h.setGraph((node) => ({ ...node, settings: { gainDb: -10 } }));
    h.controls.apply({ jsonrpc: "2.0", method: "node.updated", params: { name: "amp" } } as never);
    expect(h.notices).toHaveLength(1);
    expect(h.notices[0]).toMatchObject({
      code: "hand-edit",
      detail: "ear.conf was edited by hand and changed amp gainDb while you held it; it now says -10.0 dB.",
      again: { label: "Set -3.5 dB again", name: "amp", settings: { gainDb: -3.5 } },
    });
    h.control.move(-1);
    h.frame();
    expect(h.methods().filter((method) => method === "gesture.change")).toHaveLength(1);
    h.control.release();
    expect(h.control.get().state).toBe("idle");
    expect(h.methods().at(-1)).toBe("gesture.change");
  });

  it("active: a refused tick lets go with no value, so ear commits what it kept; one toast; ear's value shown", async () => {
    const h = await active();
    h.control.move(30);
    h.frame();
    const refused = messagesOf(fixtures.gestures.messages).find(
      (message) => "method" in message && message.method === "gesture.changed" && (message.params as { phase: string }).phase === "tick-refused",
    ) as unknown as { params: Notifications["gesture.changed"] };
    h.changed({ ...refused.params, gesture: "g1" });
    expect(h.sent.at(-1)).toEqual({ method: "gesture.end", params: { gesture: "g1" } });
    // While its end is on its way it shows ear's value, not the hand's.
    expect(h.control.get().state).toBe("ending");
    expect(h.control.get().value).toBeUndefined();
    expect(h.notices).toHaveLength(1);
    expect(h.notices[0]).toMatchObject({ severity: "warning", code: "invalid-settings", what: "amp gainDb", verb: "was let go" });
    expect(h.notices[0]!.detail).toContain("must be a number of dB from -90 to 24");
    // A second refusal (ear tells at most one a second) is no second toast and no second end.
    h.changed({ ...refused.params, gesture: "g1" });
    expect(h.notices).toHaveLength(1);
    expect(h.methods().filter((method) => method === "gesture.end")).toHaveLength(1);
    h.ends[0]!.resolve({ value: -6 });
    await settle();
    // Still held: let go until the control's end, its moves sending nothing, the words under it saying why.
    expect(h.control.get()).toMatchObject({ state: "aborted" });
    expect(h.control.get().refused).toBe("ear refused gainDb: must be a number of dB from -90 to 24; it keeps the last value it took.");
    expect(h.control.get().value).toBeUndefined();
    h.control.move(28);
    h.frame();
    expect(h.methods().filter((method) => method === "gesture.change")).toHaveLength(1);
    h.control.release();
    expect(h.control.get().state).toBe("idle");
    expect(h.methods().at(-1)).toBe("gesture.end");
  });

  it("a refused tick of a gesture already let go goes idle at its end's reply", async () => {
    const h = await active();
    h.control.move(30);
    h.frame();
    h.changed({ gesture: "g1", phase: "tick-refused", code: "invalid-settings", key: "gainDb", detail: "too loud" });
    h.control.release();
    h.ends[0]!.resolve({ value: -6 });
    await settle();
    expect(h.control.get().state).toBe("idle");
  });

  it("any: a notice waiting for ear's value is told after 1 s at the latest", async () => {
    const h = await active();
    h.changed({ gesture: "g1", phase: "aborted", reason: "file-saved" });
    h.control.release();
    expect(h.notices).toEqual([]);
    h.advance(noticeWaitMs);
    expect(h.notices[0]).toMatchObject({ code: "file-saved" });
    expect(h.notices[0]!.detail).toContain("was saved from the text pane");
  });

  it("any: key-removed says the count row's new value", async () => {
    const h = harness();
    const trim = h.controls.control("amp", "trimDb.3", { ...gainDb, min: -24, max: 24, taper: "linear" as const });
    trim.press();
    h.begins[0]!.resolve(h.answer(0));
    await settle();
    h.changed({ gesture: "g1", phase: "aborted", reason: "key-removed", value: 0 });
    h.setGraph((node) => ({ ...node, settings: { channels: 2 } }));
    h.controls.apply({ jsonrpc: "2.0", method: "node.updated", params: { name: "amp" } } as never);
    expect(h.notices[0]!.detail).toBe("amp's channels is now 2, so trimDb.3, which you held, is not used.");
  });

  it("any: end with a reason (stale) goes idle with ear's kept value", async () => {
    const h = await active();
    h.changed({ gesture: "g1", phase: "end", value: -3.5, reason: "stale" });
    expect(h.control.get().state).toBe("idle");
    expect(h.notices[0]).toMatchObject({
      code: "stale",
      detail: "ear heard nothing about amp gainDb for 30 s and kept -3.5 dB.",
    });
  });

  it("any: end with no reason (another session ended it by its id) goes idle with ear's kept value", async () => {
    const h = await active();
    h.control.move(-3.5);
    h.frame();
    h.changed({ gesture: "g1", phase: "end", value: -3.5 });
    expect(h.control.get().state).toBe("idle");
    expect(h.controls.holding("g1")).toBeUndefined();
    expect(h.notices[0]).toMatchObject({ code: "ended", detail: "Another connection ended it; ear kept -3.5 dB." });
  });

  it("ending: its own end's note waits for the reply", async () => {
    const h = await active();
    h.control.move(-3.5);
    h.control.release();
    h.changed({ gesture: "g1", phase: "end", value: -3.5 });
    expect(h.control.get().state).toBe("ending");
    h.ends[0]!.resolve({ value: -3.5 });
    await settle();
    expect(h.control.get()).toEqual({ state: "idle", pending: false });
    expect(h.notices).toHaveLength(0);
  });

  it("any: crossed says another change left it outside what the node allows", async () => {
    const h = await active();
    h.changed({ gesture: "g1", phase: "aborted", reason: "crossed", value: -6 });
    expect(h.control.get().state).toBe("aborted");
    expect(h.notices[0]).toMatchObject({
      code: "crossed",
      detail: "Another change left it outside what amp allows beside its other values; it stays -6.0 dB.",
    });
  });

  it("any: another gesture's id changes nothing", async () => {
    const h = await active();
    h.changed({ gesture: "g2", phase: "aborted", reason: "hand-edit" });
    expect(h.control.get().state).toBe("active");
  });

  it("a lost connection freezes it with its id and shown value; the reconnect ends it by that id", async () => {
    const h = await active();
    h.control.move(-3.5);
    h.frame();
    h.controls.connection("closed");
    expect(h.control.get()).toMatchObject({ state: "frozen", id: "g1", value: -3.5 });
    expect(h.control.get().lost).toBe(
      "Connection lost while you held amp gainDb; ear keeps the last value it heard.",
    );
    // A move or release while frozen sends nothing.
    h.control.move(0);
    h.control.release();
    h.frame();
    h.advance(keepAliveMs);
    expect(h.sent).toHaveLength(2);
    h.controls.connection("connecting");
    h.controls.connection("open");
    expect(h.sent[2]).toEqual({ method: "gesture.end", params: { gesture: "g1", value: -3.5 } });
    expect(h.control.get().state).toBe("ending");
    h.ends[0]!.resolve({ value: -3.5 });
    await settle();
    expect(h.control.get()).toEqual({ state: "idle", pending: false });
  });

  it("a connection lost while ending freezes it too, and the end is sent again", async () => {
    const h = await active();
    h.control.move(-2);
    h.control.release();
    h.controls.connection("closed");
    h.ends[0]!.reject(new ConnectionClosedError());
    await settle();
    expect(h.control.get().state).toBe("frozen");
    h.controls.connection("open");
    expect(h.sent.at(-1)).toEqual({ method: "gesture.end", params: { gesture: "g1", value: -2 } });
  });

  it("the reconnect's end finding the gesture already let go says ear kept its value", async () => {
    const h = await active();
    h.controls.connection("closed");
    h.setGraph((node) => ({ ...node, settings: { gainDb: -6 } }));
    h.controls.connection("open");
    h.ends[0]!.reject(refusal("unknown-gesture", "unknown-gesture g1"));
    await settle();
    expect(h.control.get().state).toBe("idle");
    expect(h.notices[0]).toMatchObject({ code: "unknown-gesture", severity: "info" });
    expect(h.notices[0]!.detail).toBe("ear had already let go of it, keeping -6.0 dB.");
  });

  it("a connection lost during a begin goes idle; a late answer is cancelled", async () => {
    const h = harness();
    h.control.press();
    h.controls.connection("closed");
    expect(h.control.get().state).toBe("idle");
    h.begins[0]!.reject(new ConnectionClosedError());
    await settle();
    expect(h.notices).toEqual([]);
    const late = harness();
    late.control.press();
    late.controls.connection("closed");
    late.begins[0]!.resolve(late.answer());
    await settle();
    expect(late.methods()).toEqual(["gesture.begin", "gesture.cancel"]);
  });
});
