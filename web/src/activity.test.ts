// A node's status list, box fields, callouts and badges, and its activity and toasts (activity.ts,
// docs/editor.md#status-events-and-diagnostics), against the status and diagnostics fixtures.
import { describe, expect, it } from "vitest";
import {
  boxCallout,
  conditionsOf,
  logSeverity,
  Activity,
  activityCap,
  boxLine,
  boxStatus,
  diagnosticBadges,
  diagnosticSentence,
  diagnosticTitle,
  noticePerNodeMs,
  statusRows,
  valueWords,
} from "./activity";
import { reduce, type GraphState } from "./graph";
import type { GraphNode, NodeDiagnostic, ServerMessage, TypeSchema } from "./protocol";
import { fixtures, messagesOf, typeSchema } from "./testFixtures";

const schema: TypeSchema = {
  name: "sendspin",
  settings: [],
  inputs: [],
  outputs: [],
  reconfigureMs: 10000,
  status: [
    { name: "connection", kind: "choice", initial: null, display: "box", flapsAbove: { transitions: 10, windowMs: 10000 }, values: ["dialling", "connected"] },
    { name: "paired", kind: "flag", initial: false, display: "panel", flapsAbove: { transitions: 10, windowMs: 10000 } },
    { name: "pairingCode", kind: "text", initial: "", display: "callout", flapsAbove: { transitions: 10, windowMs: 10000 }, maxBytes: 16, help: "type it into Music Assistant" },
    { name: "streamRate", kind: "wholeNumber", initial: 0, display: "box", flapsAbove: { transitions: 10, windowMs: 10000 } },
  ],
  events: [],
};

function kitchenAfter(messages: ServerMessage[]): GraphNode {
  const graph = messages.reduce<GraphState>(reduce, null);
  const node = graph?.nodes.find((one) => one.name === "kitchen");
  if (node === undefined) throw new Error("no kitchen");
  return node;
}

describe("a node's status in the editor", () => {
  const messages = messagesOf(fixtures.status.messages);

  it("lists every field in words, in the schema's order, null as unknown and a flag as yes or no", () => {
    const node = kitchenAfter(messages.slice(0, 1));
    expect(statusRows(node, schema)).toStrictEqual([
      { name: "connection", text: "unknown" },
      { name: "paired", text: "no" },
      { name: "pairingCode", text: "", help: "type it into Music Assistant" },
      { name: "streamRate", text: "0" },
    ]);
    expect(valueWords(true)).toBe("yes");
  });

  it("writes a number at its field's decimals and with its unit, as its schema says", () => {
    expect(valueWords(48000, { unit: "Hz" })).toBe("48000 Hz");
    expect(valueWords(24, { unit: "bits" })).toBe("24 bits");
    expect(valueWords(-3.456, { decimals: 1, unit: "dB" })).toBe("-3.5 dB");
    expect(valueWords(2, { decimals: 2 })).toBe("2.00");
    expect(valueWords(7)).toBe("7");
    expect(valueWords(null, { unit: "Hz" })).toBe("unknown");
    expect(valueWords(true, { unit: "Hz" })).toBe("yes");
    // The real sendspin schema: its stream's rate and bits carry their units in the panel.
    const sendspin = typeSchema("sendspin");
    const node = { name: "ss", type: "sendspin", state: "running", status: { streamRate: 48000, streamBits: 24 } } as unknown as GraphNode;
    expect(statusRows(node, sendspin).map((row) => [row.name, row.text])).toStrictEqual([
      ["streamRate", "48000 Hz"],
      ["streamBits", "24 bits"],
    ]);
  });

  it("draws box fields and a callout not at its initial value, only while running, and never a null", () => {
    expect(boxStatus(kitchenAfter(messages.slice(0, 1)), schema)).toStrictEqual({ line: "0", callouts: [] });
    const pairing = kitchenAfter(messages.slice(0, 3));
    expect(boxStatus(pairing, schema)).toStrictEqual({
      line: "connected · 0",
      callouts: [{ name: "pairingCode", text: "123-456", kind: "text" }],
    });
    // The callout row: its name and value, and the text callout's value for its copy button.
    expect(boxCallout(boxStatus(pairing, schema))).toStrictEqual({ text: "pairingCode 123-456", copy: "123-456" });
    expect(
      boxCallout({
        line: "",
        callouts: [
          { name: "pairingHeld", text: "yes", kind: "flag" },
          { name: "pairingCode", text: "123-456", kind: "text" },
        ],
      }),
    ).toStrictEqual({ text: "pairingHeld yes · pairingCode 123-456", copy: "123-456" });
    expect(boxCallout({ line: "", callouts: [{ name: "pairingHeld", text: "yes", kind: "flag" }] })).toStrictEqual({
      text: "pairingHeld yes",
    });
    expect(boxCallout(boxStatus({ ...pairing, state: "failed" }, schema))).toBeUndefined();
    expect(boxStatus({ ...pairing, state: "failed" }, schema)).toStrictEqual({ line: "", callouts: [] });
    expect(boxStatus(pairing)).toStrictEqual({ line: "", callouts: [] }); // no schema held: none
  });

  it("puts the box fields after the health line on NodeBox's one line", () => {
    expect(boxLine("", "")).toBe("");
    expect(boxLine("", "connected · 0")).toBe("connected · 0");
    expect(boxLine("no input routed", "")).toBe("no input routed");
    expect(boxLine("no input routed", "connected · 0")).toBe("no input routed · connected · 0");
  });
});

describe("a node's diagnostics in the editor", () => {
  it("badges each active entry, never an observation, an unknown code by its own words", () => {
    const node = kitchenAfter(messagesOf(fixtures.diagnostics.messages));
    const badges = diagnosticBadges(node);
    expect(badges.map((badge) => badge.label)).toStrictEqual(["flapping: streamRate", "cosmic ray: left"]);
    expect(badges[0]!.title).toBe("streamRate flapping: 11 changes in 10s (2 times; 11 changes in 10 s)");
  });

  it("says ear.health-flapping's failures in its own words, never a status field's changes", () => {
    const flapping: NodeDiagnostic = {
      code: "ear.health-flapping",
      subject: "",
      active: true,
      count: 1,
      t: "2026-11-07T17:42:03.512094Z",
      transitions: 4,
      windowMs: 600000,
      detail: "failed after running 4 times in 10 min",
      msg: "node desk ear.health-flapping: failed after running 4 times in 10 min",
    };
    expect(diagnosticSentence(flapping)).toBe("failed after running 4 times in 10 min");
    expect(diagnosticTitle(flapping)).toBe("failed after running 4 times in 10 min (once)");
  });

  it("lists every diagnostic as a condition: active or settled, its count, last time, code, subject and sentence", () => {
    const node = kitchenAfter(messagesOf(fixtures.diagnostics.messages));
    const conditions = conditionsOf(node);
    const flapping = conditions.find((condition) => condition.code === "ear.status-flapping" && condition.active)!;
    expect(flapping).toMatchObject({
      active: true,
      count: 2,
      subject: "streamRate",
      message: "streamRate flapping: 11 changes in 10s; 11 changes in 10 s",
      severity: "warning",
    });
    expect(typeof flapping.last).toBe("string");
    expect(new Set(conditions.map((condition) => condition.id)).size).toBe(conditions.length);
    expect(conditions.length).toBe((node.diagnostics ?? []).length);
  });
});

describe("a node's activity", () => {
  it("keeps each event and diagnostic of its node, the newest last, at most activityCap", () => {
    const activity = new Activity(() => 0);
    for (const message of messagesOf(fixtures.status.messages)) activity.apply(message);
    for (const message of messagesOf(fixtures.diagnostics.messages)) activity.apply(message);
    expect(activity.of("kitchen").map((entry) => entry.code)).toStrictEqual([
      "pairing-failed",
      "ear.status-flapping",
      "ear.status-flapping",
      "ear.events-dropped",
      "ear.status-flapping",
      "ear.cosmic-ray",
    ]);
    expect(activity.of("ghost").length).toBe(2);
    for (let i = 0; i < activityCap + 5; ++i)
      activity.apply({
        jsonrpc: "2.0",
        method: "node.eventRaised",
        params: { name: "kitchen", code: "tick", severity: "info", t: "", args: {}, msg: `tick ${i}` },
      });
    expect(activity.of("kitchen").length).toBe(activityCap);
    expect(activity.of("kitchen").at(-1)!.msg).toBe(`tick ${activityCap + 4}`);
  });

  it("hands useSyncExternalStore the same list until a node's activity changes, empty included", () => {
    const activity = new Activity(() => 0);
    expect(activity.of("ghost")).toBe(activity.of("ghost"));
    expect(activity.of("ghost")).toStrictEqual([]);
    expect(Object.isFrozen(activity.of("ghost"))).toBe(true);
    activity.apply({
      jsonrpc: "2.0",
      method: "node.eventRaised",
      params: { name: "ghost", code: "paired", severity: "info", t: "", args: {}, msg: "" },
    });
    const after = activity.of("ghost");
    expect(after.map((entry) => entry.code)).toStrictEqual(["paired"]);
    expect(activity.of("ghost")).toBe(after);
  });

  it("numbers each entry per node, kept past the cap, and maps its severity onto patchbay's EventLog", () => {
    const activity = new Activity(() => 0);
    for (const message of messagesOf(fixtures.status.messages)) activity.apply(message);
    for (const message of messagesOf(fixtures.diagnostics.messages)) activity.apply(message);
    const kitchen = activity.of("kitchen");
    expect(kitchen.map((entry) => entry.seq)).toStrictEqual([1, 2, 3, 4, 5, 6]);
    const one = (kind: "event" | "diagnostic", severity: string) => ({ seq: 1, kind, code: "c", severity, t: "", msg: "" });
    expect(logSeverity(one("event", "warn"))).toBe("warning");
    expect(logSeverity(one("event", "error"))).toBe("error");
    expect(logSeverity(one("event", "info"))).toBe("info");
    expect(logSeverity(one("event", "loud"))).toBe("loud");
    expect(logSeverity(one("diagnostic", "active"))).toBe("warning");
    expect(logSeverity(one("diagnostic", "inactive"))).toBe("info");
  });

  it("toasts a warn or error event, at most one new toast per node per 5 s", () => {
    let now = 0;
    const activity = new Activity(() => now);
    const event = (severity: string, code: string): ServerMessage => ({
      jsonrpc: "2.0",
      method: "node.eventRaised",
      params: { name: "kitchen", code, severity, t: "", args: {}, msg: `${code} happened` },
    });
    expect(activity.apply(event("info", "paired"))).toBeUndefined();
    expect(activity.apply(event("warn", "pairing-failed"))).toStrictEqual({
      severity: "warning",
      code: "pairing-failed",
      what: "kitchen",
      verb: "says",
      detail: "pairing-failed happened",
      subject: { kind: "node", node: "kitchen" },
    });
    now = noticePerNodeMs - 1;
    expect(activity.apply(event("error", "key-write-failed"))).toBeUndefined();
    now = noticePerNodeMs;
    expect(activity.apply(event("error", "key-write-failed"))?.severity).toBe("error");
  });
});
