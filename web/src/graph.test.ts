// The reducer turns every fixture's messages into its graph exactly; events
// naming unknown nodes are ignored; a snapshot replaces the state.
import { describe, expect, it } from "vitest";
import { GraphStore, rateLabel, reduce, type GraphState } from "./graph";
import type { Graph, JsonValue, ServerMessage } from "./protocol";
import { fixtures, messagesOf } from "./testFixtures";

function replay(messages: ServerMessage[], start: GraphState = null): GraphState {
  return messages.reduce<GraphState>(reduce, start);
}

const editsMessages = messagesOf(fixtures.edits.messages);
const snapshotMessage = editsMessages[0]!;

describe("the graph reducer", () => {
  for (const [name, fixture] of Object.entries(fixtures)) {
    it(`turns the ${name} fixture's messages into its graph`, () => {
      expect(replay(messagesOf(fixture.messages))).toStrictEqual(fixture.graph);
    });
  }

  it("ignores events before the first snapshot", () => {
    expect(replay(editsMessages.slice(1))).toBeNull();
  });

  it("ignores events naming a node or route it does not know", () => {
    const start = replay([snapshotMessage]);
    const ghostly: ServerMessage[] = [
      { jsonrpc: "2.0", method: "node.state", params: { name: "ghost", state: "running" } },
      { jsonrpc: "2.0", method: "node.updated", params: { name: "ghost", settings: { a: 1 } } },
      { jsonrpc: "2.0", method: "node.removed", params: { name: "ghost" } },
      { jsonrpc: "2.0", method: "node.stopped", params: { name: "ghost", droppedFrames: 3 } },
      {
        jsonrpc: "2.0",
        method: "route.added",
        params: { from: { node: "ghost", port: "noise.mono" }, to: { node: "rec", port: "record.right" } },
      },
      {
        jsonrpc: "2.0",
        method: "route.status",
        params: { from: { node: "noise", port: "noise.mono" }, to: { node: "rec", port: "record.right" }, status: "linked" },
      },
      {
        jsonrpc: "2.0",
        method: "route.removed",
        params: { from: { node: "noise", port: "noise.mono" }, to: { node: "rec", port: "record.right" } },
      },
      {
        jsonrpc: "2.0",
        method: "node.companionsChanged",
        params: { name: "ghost", companions: [{ name: "ghost.rtp", kind: "rtp-receiver", bank: "from_rtp", ready: true }] },
      },
    ];
    expect(replay(ghostly, start)).toBe(start);
  });

  it("replaces a node's whole companion list, one held without a list (an ear without the feature) included", () => {
    const start = replay([snapshotMessage]);
    const { companions: _none, ...withoutList } = start!.nodes.find((node) => node.name === "rec")!;
    const older = { ...start!, nodes: start!.nodes.map((node) => (node.name === "rec" ? withoutList : node)) };
    const sink = { name: "rec.writer", kind: "sink", bank: "writer", ready: true, dropped: 4096 };
    const told: ServerMessage = {
      jsonrpc: "2.0",
      method: "node.companionsChanged",
      params: { name: "rec", companions: [sink] },
    };
    expect(replay([told], older)!.nodes.find((node) => node.name === "rec")!.companions).toStrictEqual([sink]);
    const emptied: ServerMessage = { jsonrpc: "2.0", method: "node.companionsChanged", params: { name: "rec", companions: [] } };
    expect(replay([told, emptied], start)!.nodes.find((node) => node.name === "rec")!.companions).toStrictEqual([]);
  });

  it("replaces everything with a snapshot", () => {
    const edited = replay(editsMessages);
    const fresh = fixtures.snapshot.graph;
    const result = fresh as unknown as JsonValue;
    expect(replay([{ jsonrpc: "2.0", id: 9, result }], edited)).toStrictEqual(fresh);
  });

  it("is unchanged by results that are not a graph and by errors", () => {
    const start = replay([snapshotMessage]);
    expect(reduce(start, { jsonrpc: "2.0", id: 2, result: {} })).toBe(start);
    expect(reduce(start, { jsonrpc: "2.0", id: 3, result: { windowsPerSecond: 30 } })).toBe(start);
    expect(reduce(start, { jsonrpc: "2.0", id: 4, error: { code: -32601, message: "Method not found" } })).toBe(
      start,
    );
  });

  it("replaces every health member on node.state: one absent is absent now, one unknown is not kept", () => {
    const start = replay(messagesOf(fixtures.lifecycle.messages).slice(0, 1));
    const waiting: ServerMessage = {
      jsonrpc: "2.0",
      method: "node.state",
      params: {
        name: "desk",
        state: "starting",
        phase: "configuring",
        since: "2026-11-09T10:00:01.000000Z",
        wanted: "running",
        blockLost: false,
        cause: { kind: "action" },
        waitingFor: [{ kind: "companion", name: "desk.playback" }],
      },
    };
    const running: ServerMessage = {
      jsonrpc: "2.0",
      method: "node.state",
      params: {
        name: "desk",
        state: "running",
        phase: "running",
        since: "2026-11-09T10:00:02.000000Z",
        wanted: "running",
        blockLost: false,
        unheardOf: 3,
      } as unknown as Extract<ServerMessage, { method: "node.state" }>["params"],
    };
    const desk = replay([waiting, running], start)!.nodes.find((node) => node.name === "desk")!;
    expect(desk.phase).toBe("running");
    expect(desk.cause).toBeUndefined();
    expect(desk.waitingFor).toBeUndefined();
    expect("unheardOf" in desk).toBe(false);
    expect(desk.settings).toStrictEqual({ card: "MOTU", playback: 2 });
  });

  it("keeps a snapshot node's spec and the health members it knows, so an unknown one never goes stale", () => {
    const snapshot = messagesOf(fixtures.lifecycle.messages)[0] as unknown as { jsonrpc: "2.0"; id: number; result: Graph };
    const withExtra = structuredClone(snapshot);
    (withExtra.result.nodes[0] as unknown as Record<string, unknown>).unheardOf = 3;
    const desk = replay([withExtra as unknown as ServerMessage])!.nodes[0]!;
    expect("unheardOf" in desk).toBe(false);
    expect(desk).toStrictEqual(snapshot.result.nodes[0]);
  });

  it("takes node.updated's disabled, and drops it when an update leaves it out", () => {
    const start = replay(messagesOf(fixtures.lifecycle.messages).slice(0, 1));
    const disabled = replay(
      [{ jsonrpc: "2.0", method: "node.updated", params: { name: "porch", settings: {}, applied: "disable", disabled: true } }],
      start,
    );
    expect(disabled!.nodes.find((node) => node.name === "porch")!.disabled).toBe(true);
    const enabled = replay(
      [{ jsonrpc: "2.0", method: "node.updated", params: { name: "porch", settings: {}, applied: "enable" } }],
      disabled,
    );
    expect("disabled" in enabled!.nodes.find((node) => node.name === "porch")!).toBe(false);
  });

  it("takes node.updated's title and labels whole, and drops each an update leaves out (naming.json)", () => {
    const start = replay(messagesOf(fixtures.naming.messages).slice(0, 2));
    const rec = (state: GraphState) => state!.nodes.find((node) => node.name === "rec")!;
    expect(rec(start).labels).toStrictEqual({ "record.left": "Left in" });
    const titled = replay(
      [
        {
          jsonrpc: "2.0",
          method: "node.updated",
          params: { name: "rec", settings: { path: "take1.wav" }, applied: "unchanged", title: "The take", labels: { "record.right": "R" } },
        },
      ],
      start,
    );
    expect(rec(titled).title).toBe("The take");
    expect(rec(titled).labels).toStrictEqual({ "record.right": "R" });
    const cleared = replay(
      [{ jsonrpc: "2.0", method: "node.updated", params: { name: "rec", settings: { path: "take1.wav" }, applied: "unchanged" } }],
      titled,
    );
    expect("title" in rec(cleared)).toBe(false);
    expect("labels" in rec(cleared)).toBe(false);
  });

  it("keeps a recovering node's attempt, wait and failure, and only its last failure once it runs (lifecycle.json)", () => {
    const messages = messagesOf(fixtures.lifecycle.messages);
    const recovering = messages.findIndex((message) => {
      if (!("method" in message) || message.method !== "node.state") return false;
      const { name, phase } = message.params as { name: string; phase?: string };
      return name === "drop" && phase === "recovering";
    });
    expect(recovering).toBeGreaterThan(0);
    const waiting = replay(messages.slice(0, recovering + 1))!.nodes.find((node) => node.name === "drop")!;
    expect(waiting).toMatchObject({
      state: "recovering",
      attempt: 1,
      retryInMs: 60000,
      reason: { code: "start-failed" },
      lastFailure: { code: "start-failed", t: "2026-11-09T10:00:00.670000Z" },
    });
    const running = replay(messages)!.nodes.find((node) => node.name === "drop")!;
    expect(running.phase).toBe("running");
    expect("attempt" in running).toBe(false);
    expect("retryInMs" in running).toBe(false);
    expect("reason" in running).toBe(false);
    expect(running.lastFailure).toStrictEqual({
      code: "start-failed",
      detail: "cannot open nope/u.wav: No such file or directory",
      t: "2026-11-09T10:00:00.710000Z",
    });
  });

  it("tells the store's listeners only when the graph changed", () => {
    const store = new GraphStore();
    let told = 0;
    store.subscribe(() => told++);
    store.apply(snapshotMessage);
    store.apply({ jsonrpc: "2.0", method: "node.state", params: { name: "ghost", state: "running" } });
    expect(told).toBe(1);
    expect(store.get()).toStrictEqual(replay([snapshotMessage]));
  });
});

describe("rateLabel", () => {
  it("shows the wire's hertz in kHz, as many decimals as the rate has", () => {
    expect(rateLabel(48000)).toBe("48 kHz");
    expect(rateLabel(44100)).toBe("44.1 kHz");
    expect(rateLabel(11025)).toBe("11.025 kHz");
    expect(rateLabel(768000)).toBe("768 kHz");
  });
});

describe("a recovering node's wait in the graph store", () => {
  // The snapshot fixture's drop is 40 s into a 60 s wait when ear sends it: retryInMs is what was left then.
  const snapshot = messagesOf(fixtures.snapshot.messages)[0]!;

  it("is stamped once, as the message that brought it arrives, and counts down from there", () => {
    const store = new GraphStore();
    store.apply(snapshot, 1_000);
    expect(store.retryLeftMs("drop", 1_000)).toBe(20_000);
    expect(store.retryLeftMs("drop", 6_000)).toBe(15_000);
    expect(store.retryLeftMs("drop", 30_000)).toBe(0); // due: never below zero
    expect(store.retryLeftMs("noise", 6_000)).toBeUndefined(); // it does not wait
  });

  it("keeps its stamp through a message about another node, and takes a new one from a message about it", () => {
    const store = new GraphStore();
    store.apply(snapshot, 0);
    store.apply(
      {
        jsonrpc: "2.0",
        method: "node.state",
        params: { name: "noise", state: "stopped", phase: "stopped", wanted: "stopped", blockLost: false },
      } as ServerMessage,
      5_000,
    );
    expect(store.retryLeftMs("drop", 5_000)).toBe(15_000);
    store.apply(
      {
        jsonrpc: "2.0",
        method: "node.state",
        params: {
          name: "drop",
          state: "recovering",
          phase: "recovering",
          wanted: "stopped",
          blockLost: false,
          attempt: 1,
          retryInMs: 14_000, // left when ear sent it, a second later than the browser thought
        },
      } as ServerMessage,
      5_000,
    );
    expect(store.retryLeftMs("drop", 5_000)).toBe(14_000);
  });

  // Every message that touches a waiting node without telling its wait copies the node's old retryInMs, which is stale
  // by the time it arrives: the countdown keeps its stamp through each.
  const touching: [string, unknown][] = [
    ["counters.changed", { graph: {}, nodes: { drop: { xruns: 1 } } }],
    ["node.diagnostic", { name: "drop", code: "ear.health-flapping", subject: "drop", severity: "warn", active: false }],
    ["node.statusChanged", { name: "drop", fields: { receiving: false } }],
    ["node.companionsChanged", { name: "drop", companions: [] }],
    ["node.updated", { name: "drop", settings: { path: "other.wav" } }],
    ["gesture.changed", { gesture: "g1", phase: "begin", value: -3, reach: [{ name: "drop", key: "gainDb" }] }],
  ];
  it.each(touching)("keeps its stamp through %s about it, which does not tell the wait", (method, params) => {
    const store = new GraphStore();
    store.apply(snapshot, 0);
    const before = store.get();
    store.apply({ jsonrpc: "2.0", method, params } as ServerMessage, 10_000);
    expect(store.get()).not.toBe(before); // the message did change the node
    expect(store.retryLeftMs("drop", 10_000)).toBe(10_000);
  });

  it("takes a new stamp from a node.state about it even when it says the same retryInMs", () => {
    const store = new GraphStore();
    store.apply(snapshot, 0);
    const drop = store.get()!.nodes.find((node) => node.name === "drop")!;
    store.apply(
      {
        jsonrpc: "2.0",
        method: "node.state",
        params: {
          name: "drop",
          state: "recovering",
          phase: "recovering",
          wanted: drop.wanted,
          blockLost: false,
          attempt: drop.attempt,
          retryInMs: drop.retryInMs,
          ...(drop.since !== undefined ? { since: drop.since } : {}),
        },
      } as ServerMessage,
      5_000,
    );
    expect(store.retryLeftMs("drop", 5_000)).toBe(drop.retryInMs);
  });

  it("forgets it once the node no longer waits", () => {
    const store = new GraphStore();
    store.apply(snapshot, 0);
    store.apply(
      {
        jsonrpc: "2.0",
        method: "node.state",
        params: { name: "drop", state: "starting", phase: "configuring", wanted: "running", blockLost: false },
      } as ServerMessage,
      20_000,
    );
    expect(store.retryLeftMs("drop", 20_000)).toBeUndefined();
  });
});
