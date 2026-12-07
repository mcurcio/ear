// The words a person reads for a node and its ports (feature naming, docs/editor.md#titles-and-labels), pure: a node's
// title, else its name; a port's label, else its id. The ids stay what requests, handle ids and routes name, and stay
// visible beside a title or label, smaller. A title or label is free text with no rules of ear's (empty, repeated or
// long are all kept); one that is empty or only spaces shows nothing, so the id stands in its place. And the one rule
// for what an edit of either sends.
import type { GraphNode, Graph, PortRef } from "./protocol";

type Named = Pick<GraphNode, "name" | "type" | "title" | "labels">;

/** The text when it has something to show; undefined when absent, empty or only spaces. */
function shown(text: string | undefined): string | undefined {
  return text !== undefined && text.trim() !== "" ? text : undefined;
}

/** The node box's and the inspector's title: the node's title, else its name. */
export function nodeTitle(node: Named): string {
  return shown(node.title) ?? node.name;
}

/** The line under the title: `FamilyRoom · mix` when titled, else the type alone (the name is the title then). */
export function nodeSubtitle(node: Named): string {
  return shown(node.title) !== undefined ? `${node.name} · ${node.type}` : node.type;
}

/**
 * A node in one line of words where several are listed (the palette, the several subject's list): `Family Room
 * (FamilyRoom)` when titled, so a repeated title is still told apart, else `FamilyRoom`.
 */
export function nodeText(node: Named): string {
  return shown(node.title) !== undefined ? `${node.title} (${node.name})` : node.name;
}

/** A port's words: its label with its id, else its id alone. */
export function portWords(node: Named, port: string): { label: string; id?: string } {
  const label = shown(node.labels?.[port]);
  return label !== undefined ? { label, id: port } : { label: port };
}

/** A port in one line of words: `TV left (in1.1)` when labelled, else `in1.1`. */
export function portText(node: Named, port: string): string {
  const words = portWords(node, port);
  return words.id !== undefined ? `${words.label} (${words.id})` : words.label;
}

/**
 * One end of a route in words, with the ids whenever a title or label stands in for them: `Family Room: TV left
 * (FamilyRoom:in1.1)`, else `FamilyRoom:in1.1` as routes write it. A node the graph does not hold shows its ids.
 */
export function portRefText(graph: Pick<Graph, "nodes">, ref: PortRef): string {
  const ids = `${ref.node}:${ref.port}`;
  const node = graph.nodes.find((n) => n.name === ref.node);
  if (node === undefined) return ids;
  const words = `${nodeTitle(node)}: ${portWords(node, ref.port).label}`;
  return words === `${ref.node}: ${ref.port}` ? ids : `${words} (${ids})`;
}

/**
 * What an edit of a title or label sends (node.setTitle's title, node.setLabel's label), from the field that shows
 * ear's text as it is written: the text typed, trimmed, and null (cleared) when that leaves nothing; undefined when the
 * field is untouched or reads as what ear holds (spaces at its ends aside), so leaving a field never rewrites a
 * hand-written text. A text of only spaces reads as nothing only when ear holds none, so emptying a field showing one
 * clears it.
 */
export function editedText(draft: string, current: string | undefined): string | null | undefined {
  const held = current ?? "";
  if (draft === held) return undefined;
  const trimmed = draft.trim();
  if (trimmed === held.trim() && (trimmed !== "" || held === "")) return undefined;
  return trimmed === "" ? null : trimmed;
}
