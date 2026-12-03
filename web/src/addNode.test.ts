// The add-node form's structured side (docs/editor.md#adding-a-node), on the real schemas in types.json and the
// refusals in errors.json: every field a draft for a node not made yet, a required row left empty said before Add asks,
// node.add's settings without emptied keys, ear's refusal placed under the name, under its key's field or at the top,
// and the drafts a new type keeps.
import { describe, expect, it } from "vitest";
import { draftsFor, placeAddRefusal, refusalWords } from "./addNode";
import { edit, fieldsOf, newNodeSettings, withProblems, type Drafts } from "./form";
import type { RpcErrorObject, ServerMessage } from "./protocol";
import { fixtures, messagesOf, typeSchema } from "./testFixtures";

const errors = messagesOf(fixtures.errors.messages);

function reply(id: number): RpcErrorObject {
  const found = errors.find((m: ServerMessage) => "error" in m && m.id === id);
  if (found === undefined || !("error" in found)) throw new Error(`no error reply ${id}`);
  return found.error;
}

const player = typeSchema("player"); // path (required), loop, crossfadeS
const gain = typeSchema("gain"); // channels, then live gainDb, mute and the trimDb and invert families

function typed(schema: typeof player, entries: Array<[string, string | boolean]>): Drafts {
  let drafts: Drafts = new Map();
  for (const [key, value] of entries) drafts = edit(schema, {}, drafts, key, value);
  return drafts;
}

describe("the add-node form's fields", () => {
  it("draws every row of the type as a draft: no live control, nothing sent at once, no words about a change", () => {
    const fields = fieldsOf(gain, {}, new Map(), undefined, { newNode: true, gestures: true });
    expect(fields.map((field) => field.key).slice(0, 3)).toEqual(["channels", "gainDb", "mute"]);
    for (const field of fields) {
      expect(field.atOnce).toBeUndefined();
      expect(field.live).toBeUndefined();
      expect(field.hints.filter((hint) => !hint.startsWith("kept"))).toEqual([]);
    }
    // The node panel's form still draws them live.
    const panel = fieldsOf(gain, {}, new Map(), undefined, { gestures: true });
    expect(panel.find((field) => field.key === "gainDb")?.live).toBe("fader");
    expect(panel.find((field) => field.key === "mute")?.atOnce).toBe(true);
  });

  it("says a required row is missing before Add asks, and names it under its field", () => {
    const made = newNodeSettings(player, new Map());
    expect(made).toEqual({ problems: new Map([["path", "required"]]) });
    if (!("problems" in made)) throw new Error("expected problems");
    const fields = withProblems(fieldsOf(player, {}, new Map(), undefined, { newNode: true }), made.problems);
    const path = fields.find((field) => field.key === "path");
    expect(path?.required).toBe(true);
    expect(path?.problem).toBe("required");
    // An emptied draft is as missing as no draft.
    expect(newNodeSettings(player, typed(player, [["path", "x.wav"], ["path", ""]]))).toEqual({
      problems: new Map([["path", "required"]]),
    });
  });

  it("sends only what was given, typed as the schema says, an emptied optional row left out", () => {
    const drafts = typed(player, [
      ["path", "music"],
      ["crossfadeS", "2.5"],
      ["loop", true],
    ]);
    expect(newNodeSettings(player, drafts)).toEqual({ settings: { path: "music", crossfadeS: 2.5, loop: true } });
    const emptied = edit(player, {}, drafts, "crossfadeS", "");
    expect(newNodeSettings(player, emptied)).toEqual({ settings: { path: "music", loop: true } });
    // A flag set back to its default is no draft, so absence keeps the default.
    expect(newNodeSettings(player, edit(player, {}, drafts, "loop", false))).toEqual({
      settings: { path: "music", crossfadeS: 2.5 },
    });
    // A value outside the hints is its field's problem, and nothing is sent.
    expect(newNodeSettings(gain, typed(gain, [["channels", "two"]]))).toEqual({
      problems: new Map([["channels", "must be a whole number from 1 to 64"]]),
    });
  });

  it("keeps a field's own problem over a placed one", () => {
    const drafts = typed(gain, [["channels", "two"]]);
    const fields = withProblems(fieldsOf(gain, {}, drafts, undefined, { newNode: true }), new Map([["channels", "x"]]));
    expect(fields.find((field) => field.key === "channels")?.problem).toBe("must be a whole number from 1 to 64");
  });
});

describe("where ear's refusal of node.add lands", () => {
  it("puts invalid-settings under the field its key names, in data.detail's words", () => {
    expect(placeAddRefusal(reply(4))).toEqual({ at: "key", key: "path", detail: "missing" });
    const fields = fieldsOf(player, {}, new Map(), { key: "path", detail: "missing" }, { newNode: true });
    expect(fields.find((field) => field.key === "path")?.problem).toBe("missing");
  });

  it("puts a name ear will not take under the name, saying why", () => {
    expect(placeAddRefusal(reply(2))).toEqual({ at: "name", detail: "must be 1 to 64 letters, digits, - or _" });
    expect(placeAddRefusal(reply(5))).toEqual({ at: "name", detail: "another node has this name" });
  });

  it("puts any other refusal at the form's top, its code and words", () => {
    expect(placeAddRefusal(reply(3))).toEqual({ at: "form", code: "unknown-node-type", detail: "pink" });
    expect(refusalWords({ message: "invalid-settings tape: path: missing" }, "invalid-settings")).toBe(
      "tape: path: missing",
    );
  });
});

describe("another type chosen", () => {
  it("keeps the drafts its schema reads and drops the rest", () => {
    const drafts = typed(gain, [
      ["channels", "4"],
      ["gainDb", "-6"],
    ]);
    const kept = draftsFor(typeSchema("delay"), drafts); // delay has channels, no gainDb
    expect([...kept.keys()]).toEqual(["channels"]);
    expect(draftsFor(undefined, drafts).size).toBe(0);
  });
});
