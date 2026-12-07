// The conformance fixtures (test/protocol, docs/control-port.md) cover the whole wire
// format: every method, notification, command and file error code protocol.ts names appears in at least one
// fixture, so the server's and the UI's tests, which both run on these fixtures, exercise all of
// it. The reducer's checks against the same fixtures are in graph.test.ts.
import { describe, expect, it } from "vitest";
import {
  commandErrorCodes,
  controlErrorCodes,
  fileErrorCodes,
  metersFeature,
  methodNames,
  namingFeature,
  notificationNames,
  rpcErrorCodes,
} from "./protocol";
import type { Graph, MeterSchema, Notifications, TypesResult } from "./protocol";
import rowsFixture from "../../test/protocol/rows.json";
import { fixtures, messagesOf } from "./testFixtures";

const all = Object.values(fixtures);

/** The method of every request a fixture sends that parses as JSON-RPC. */
function requestMethods(): Set<string> {
  const methods = new Set<string>();
  for (const fixture of all) {
    for (const text of fixture.requests) {
      try {
        const parsed: unknown = JSON.parse(text);
        for (const request of Array.isArray(parsed) ? (parsed as unknown[]) : [parsed]) {
          if (typeof request === "object" && request !== null && "method" in request) {
            methods.add(String(request.method));
          }
        }
      } catch {
        // an unparseable request (the parse error case) names no method
      }
    }
  }
  return methods;
}

function notificationMethods(): Set<string> {
  const methods = new Set<string>();
  for (const fixture of all) {
    for (const message of messagesOf(fixture.messages)) {
      if ("method" in message && !("id" in message)) methods.add(message.method);
    }
  }
  return methods;
}

function errorCodesSeen(): { rpc: Set<number>; command: Set<string> } {
  const rpc = new Set<number>();
  const command = new Set<string>();
  for (const fixture of all) {
    for (const message of messagesOf(fixture.messages)) {
      if (!("error" in message)) continue;
      rpc.add(message.error.code);
      if (message.error.data?.code !== undefined) command.add(message.error.data.code);
    }
  }
  return { rpc, command };
}

describe("the protocol fixtures", () => {
  it("each has a description, requests, messages and the graph after them", () => {
    for (const [name, fixture] of Object.entries(fixtures)) {
      expect(typeof fixture.description, name).toBe("string");
      expect(Array.isArray(fixture.requests), name).toBe(true);
      expect(fixture.messages.length, name).toBeGreaterThan(0);
      expect(Array.isArray(fixture.graph.nodes), name).toBe(true);
      for (const message of messagesOf(fixture.messages)) expect(message.jsonrpc, name).toBe("2.0");
    }
  });

  it("send every method", () => {
    const sent = requestMethods();
    for (const method of methodNames) expect(sent, method).toContain(method);
  });

  it("receive every notification", () => {
    const received = notificationMethods();
    for (const method of notificationNames) expect(received, method).toContain(method);
  });

  it("carry the meters feature: rows.json's meters of each kind, and levels.json's readings of each", () => {
    expect(fixtures.levels.graph.features).toContain(metersFeature);
    const meters = rowsFixture.typeSchemas[0]!.meters as MeterSchema[];
    expect(meters.map((meter) => meter.kind)).toEqual(["reduction", "light"]);
    expect(meters[0]!.max).toBe(40);
    const readings = messagesOf(fixtures.levels.messages).flatMap((message) =>
      "method" in message && message.method === "levels" ? [(message.params as Notifications["levels"]).meters] : [],
    );
    expect(readings.every((one) => one !== undefined)).toBe(true);
    expect(readings).toContainEqual({ probe: { reduction: 4.2, open: true } });
    expect(readings).toContainEqual({});
    // Every built-in type's schema says its meters, none so far.
    for (const schema of fixtures.types.messages.flatMap((message) =>
      "result" in message && message.result !== null && typeof message.result === "object" && "typeSchemas" in message.result
        ? ((message.result as unknown as TypesResult).typeSchemas ?? [])
        : [],
    ))
      expect(schema.meters, schema.name).toBeDefined();
  });

  it("carry the naming feature: titles and labels in a snapshot, node.updated and node.added, absent when none", () => {
    expect(fixtures.naming.graph.features).toContain(namingFeature);
    const snapshot = fixtures.naming.messages[1] as unknown as { result: Graph };
    expect(snapshot.result.nodes.map((node) => [node.name, node.title, node.labels])).toEqual([
      ["noise", "Hiss", undefined],
      ["quiet", undefined, undefined],
      ["rec", undefined, { "record.left": "Left in" }],
    ]);
    const updated = messagesOf(fixtures.naming.messages).flatMap((message) =>
      "method" in message && message.method === "node.updated" ? [message.params as Notifications["node.updated"]] : [],
    );
    expect(updated.map((one) => [one.name, one.applied, one.title ?? null])).toEqual([
      ["rec", "unchanged", "The take"],
      ["rec", "unchanged", "The take"],
      ["rec", "unchanged", "The take"],
      ["noise", "unchanged", null],
      ["quiet", "stored", "Quiet one"],
    ]);
  });

  it("receive every command error code, every file error code and every JSON-RPC error code", () => {
    const { rpc, command } = errorCodesSeen();
    for (const code of [...commandErrorCodes, ...fileErrorCodes, ...controlErrorCodes])
      expect(command, code).toContain(code);
    for (const code of Object.values(rpcErrorCodes)) expect(rpc, String(code)).toContain(code);
  });
});
