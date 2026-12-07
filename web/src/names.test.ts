// The words a person reads for nodes and ports (docs/editor.md#titles-and-labels), over the naming fixture's graph as
// the reducer leaves it, and what an edit of a title or label sends.
import { describe, expect, it } from "vitest";
import { editedText, nodeSubtitle, nodeText, nodeTitle, portRefText, portText, portWords } from "./names";
import type { GraphNode } from "./protocol";
import { fixtures } from "./testFixtures";

const graph = fixtures.naming.graph;
const node = (name: string): GraphNode => graph.nodes.find((n) => n.name === name)!;

describe("a node's words", () => {
  it("shows a title with the name and type under it, and the name in its place when it has none", () => {
    expect(nodeTitle(node("hiss"))).toBe("Second hiss");
    expect(nodeSubtitle(node("hiss"))).toBe("hiss · white");
    expect(nodeTitle(node("noise"))).toBe("noise");
    expect(nodeSubtitle(node("noise"))).toBe("white");
  });

  it("shows the name for a title that is empty or only spaces, and keeps a repeated title as it is", () => {
    const base = node("noise");
    expect(nodeTitle({ ...base, title: "" })).toBe("noise");
    expect(nodeSubtitle({ ...base, title: "  " })).toBe("white");
    expect(nodeTitle({ ...base, title: "Second hiss" })).toBe(nodeTitle(node("hiss")));
  });

  it("lists a titled node with its name after the title, so a repeated title is told apart", () => {
    expect(nodeText(node("hiss"))).toBe("Second hiss (hiss)");
    expect(nodeText({ ...node("noise"), title: "Second hiss" })).toBe("Second hiss (noise)");
    expect(nodeText(node("noise"))).toBe("noise");
    expect(nodeText({ ...node("noise"), title: " " })).toBe("noise");
  });
});

describe("a port's words", () => {
  it("gives the label with its id, else the id alone", () => {
    expect(portWords(node("rec"), "record.right")).toStrictEqual({ label: "Right in", id: "record.right" });
    expect(portWords(node("rec"), "record.left")).toStrictEqual({ label: "record.left" });
    expect(portText(node("rec"), "record.right")).toBe("Right in (record.right)");
    expect(portText(node("rec"), "record.left")).toBe("record.left");
    expect(portWords({ ...node("rec"), labels: { "record.left": " " } }, "record.left")).toStrictEqual({
      label: "record.left",
    });
  });

  it("writes a route's end with its ids whenever words stand in for them", () => {
    expect(portRefText(graph, { node: "hiss", port: "noise.mono" })).toBe("Second hiss: Mono (hiss:noise.mono)");
    expect(portRefText(graph, { node: "rec", port: "record.right" })).toBe("The take: Right in (rec:record.right)");
    expect(portRefText(graph, { node: "noise", port: "noise.mono" })).toBe("noise:noise.mono");
    expect(portRefText(graph, { node: "rec", port: "record.left" })).toBe("The take: record.left (rec:record.left)");
    expect(portRefText(graph, { node: "gone", port: "x" })).toBe("gone:x");
  });
});

describe("what an edit sends", () => {
  it("sends the trimmed text, null for nothing, and nothing when it reads as ear's", () => {
    expect(editedText("  Family Room ", undefined)).toBe("Family Room");
    expect(editedText("Family Room", "Family Room")).toBeUndefined();
    expect(editedText(" Family Room", "Family Room ")).toBeUndefined();
    expect(editedText("", "Family Room")).toBeNull();
    expect(editedText("   ", "Family Room")).toBeNull();
    expect(editedText("", undefined)).toBeUndefined();
    expect(editedText("", "")).toBeUndefined();
    expect(editedText("Den", "Family Room")).toBe("Den");
  });

  it("clears a text of only spaces once its field is emptied, and leaves it when the field is untouched", () => {
    expect(editedText("   ", "   ")).toBeUndefined();
    expect(editedText("", "   ")).toBeNull();
    expect(editedText(" ", "   ")).toBeNull();
    expect(editedText("   ", undefined)).toBeUndefined();
    expect(editedText("   ", "")).toBeUndefined();
    expect(editedText(" Family Room ", " Family Room ")).toBeUndefined();
  });
});
