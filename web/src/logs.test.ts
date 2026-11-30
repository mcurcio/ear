// ear's log and its ear-wide diagnostics (logs.ts, docs/editor.md#ears-log-and-diagnostics): the logs and
// graph-diagnostics fixtures replayed through the log store and the reducer, a reconnect to the same run and to a new
// one, a level the editor does not know drawn as info, and the Graph's conditions and banners.
import { describe, expect, it } from "vitest";
import { reduce, type GraphState } from "./graph";
import { graphBanners, graphConditions, logLineMessage, logLineSeverity, LogStore, logsKept } from "./logs";
import type { Graph, LogLine, LogsResult, ServerMessage } from "./protocol";
import { fixtures, messagesOf } from "./testFixtures";

/** Every message of a fixture through the store, a logs.subscribe answer as the editor hands it on. */
function replayLogs(messages: ServerMessage[], store = new LogStore()): LogStore {
  for (const message of messages) {
    if ("result" in message && typeof message.result === "object" && message.result !== null && "epoch" in message.result)
      store.subscribed(message.result as unknown as LogsResult);
    else store.apply(message);
  }
  return store;
}

function graphOf(messages: ServerMessage[]): GraphState {
  return messages.reduce<GraphState>((graph, message) => reduce(graph, message), null);
}

const line = (seq: number, level = "info", text = `line ${seq}`): LogLine => ({
  seq,
  t: `2026-11-29T10:00:${String(seq % 60).padStart(2, "0")}.000000Z`,
  level,
  source: "stderr",
  text,
});

describe("the log", () => {
  it("holds logs.json's lines from the last answer on, its flood's heldBack and its missed lines in words", () => {
    const { entries, missed } = replayLogs(messagesOf(fixtures.logs.messages)).get();
    expect(missed).toBe(180);
    // The first answer's lines, then the second answer's seen again (not repeated), then each logs'.
    expect(entries.map((entry) => entry.subject)).toEqual(["ear", "pipewire", "kitchen", "stderr", "alsa-lib", "kitchen", "ear"]);
    expect(entries[1]).toMatchObject({
      severity: "error",
      message: "spa.alsa: 'hw:CARD=D24Ao,DEV=0': playback open failed: No such device",
    });
    expect(entries[2]!.severity).toBe("warning");
    expect(entries[5]!.message).toBe("stderr: warning: lost sync (8 more held back before this)");
    expect(entries[6]).toMatchObject({ severity: "warning", message: "180 lines were dropped before this editor took them" });
    expect(new Set(entries.map((entry) => entry.id)).size).toBe(entries.length);
  });

  it("keeps what it holds on a reconnect to the same run, and starts afresh for a new one", () => {
    const store = new LogStore();
    store.subscribed({ epoch: "a", lines: [line(1), line(2)] });
    store.apply({ jsonrpc: "2.0", method: "logs", params: { lines: [line(3)] } });
    store.subscribed({ epoch: "a", lines: [line(2), line(3), line(4)] });
    expect(store.get().entries.map((entry) => entry.id)).toEqual(["a:1", "a:2", "a:3", "a:4"]);
    store.subscribed({ epoch: "b", lines: [line(1)] });
    expect(store.get().entries.map((entry) => entry.id)).toEqual(["b:1"]);
  });

  it("ignores lines before an answer says which run they are of, and keeps the newest logsKept", () => {
    const store = new LogStore();
    store.apply({ jsonrpc: "2.0", method: "logs", params: { lines: [line(1)] } });
    expect(store.get().entries).toEqual([]);
    store.subscribed({ epoch: "a", lines: [] });
    const many = Array.from({ length: logsKept + 20 }, (_, at) => line(at + 1));
    store.apply({ jsonrpc: "2.0", method: "logs", params: { lines: many } });
    const { entries } = store.get();
    expect(entries.length).toBe(logsKept);
    expect(entries[0]!.id).toBe("a:21");
  });

  it("draws a level it does not know as info, and keeps unknown-values.json's line", () => {
    expect(logLineSeverity("warn")).toBe("warning");
    expect(logLineSeverity("debug")).toBe("debug");
    expect(logLineSeverity("trace")).toBe("info");
    expect(logLineMessage({ ...line(1), cut: true })).toBe("line 1 (cut short)");
    const store = new LogStore();
    store.subscribed({ epoch: "a", lines: [] });
    replayLogs(messagesOf(fixtures.unknownValues.messages), store);
    const traced = store.get().entries.find((entry) => entry.message.startsWith("T sendspin.client"));
    expect(traced?.severity).toBe("info");
  });

  it("joins each graph.diagnostic told as an entry: active a warning, settled info, a gone node's by its name", () => {
    const store = new LogStore();
    replayLogs(messagesOf(fixtures.graphDiagnostics.messages), store);
    const entries = store.get().entries;
    expect(entries.length).toBe(7);
    expect(entries[0]).toMatchObject({ severity: "warning", subject: "ear" });
    expect(entries[1]).toMatchObject({ severity: "info", message: expect.stringMatching(/^ear\.main-loop-resumed/) });
    expect(entries[4]).toMatchObject({ severity: "warning", subject: "porch" });
  });
});

describe("ear's diagnostics", () => {
  it("lists graph-diagnostics.json's entries as conditions, a wedge an error", () => {
    const graph = graphOf(messagesOf(fixtures.graphDiagnostics.messages)) as Graph;
    expect(graph).toStrictEqual(fixtures.graphDiagnostics.graph);
    const conditions = graphConditions(graph);
    expect(conditions.map((one) => [one.code, one.active, one.count, one.severity])).toEqual([
      ["ear.data-loop-wedged", true, 1, "error"],
      ["ear.main-loop-stalled", false, 1, "warning"],
      ["ear.graph-lost-cycles", false, 2, "warning"],
      ["ear.close-overdue", false, 1, "warning"],
      ["ear.cosmic-flux", true, 1, "warning"],
    ]);
    expect(conditions[3]!.subject).toBe("porch");
    expect(conditions[4]!.message).toBe("a code this client does not know");
  });

  it("banners each active condition above the canvas in its severity's tone, by its msg, and none once settled", () => {
    const messages = messagesOf(fixtures.graphDiagnostics.messages);
    const graph = graphOf(messages) as Graph;
    const banners = graphBanners(graph);
    expect(banners.map((banner) => banner.tone)).toEqual(["err", "warn"]);
    expect(banners[0]!.text).toBe(graph.diagnostics![0]!.msg);
    // While the stall held, it was bannered too.
    expect(graphBanners(graphOf(messages.slice(0, 2))).map((banner) => banner.key)).toEqual([
      "ear.data-loop-wedged\n",
      "ear.main-loop-stalled\n",
    ]);
    expect(graphBanners(null)).toEqual([]);
  });

  it("draws unknown-values.json's severity it does not know as a warning", () => {
    const graph = graphOf(messagesOf(fixtures.unknownValues.messages)) as Graph;
    const flux = graph.diagnostics!.find((diagnostic) => diagnostic.code === "ear.cosmic-flux")!;
    expect(flux.severity).toBe("dire");
    expect(graphConditions(graph).find((one) => one.code === "ear.cosmic-flux")!.severity).toBe("warning");
    expect(graphBanners(graph).map((banner) => [banner.tone, banner.text])).toEqual([
      ["warn", "ear.cosmic-flux: a code this client does not know"],
    ]);
  });
});
