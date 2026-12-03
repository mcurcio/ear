// The add-node form's structured side, pure (docs/editor.md#adding-a-node): the name it starts from, the drafts a new
// type keeps, and where ear's refusal of node.add is placed. The fields themselves are form.ts's, drawn from the type's
// schema alone; ear judges every value.
import { rowOfKey, type Draft, type Drafts } from "./form";
import type { RpcErrorObject, TypeSchema } from "./protocol";

/** Where a refusal of node.add is shown: under the name, under a setting's field, or at the form's top. */
export type AddRefusal =
  | { at: "name"; detail: string }
  | { at: "key"; key: string; detail: string }
  | { at: "form"; code: string; detail: string };

/** A refusal's words without its leading code (`invalid-settings p: path: missing` -> `p: path: missing`). */
export function refusalWords(error: { message: string }, code: string): string {
  const message = error.message.trim();
  return message.startsWith(code) ? message.slice(code.length).trim() : message;
}

/**
 * Where ear's refusal of node.add lands (docs/control-port.md#error-codes): a name ear will not take
 * (`invalid-name`, `duplicate-node`) under the name, in words saying why, `invalid-settings` with a `key` under that key's field in
 * `data.detail`'s words, anything else at the form's top. The message is never parsed for a key.
 */
export function placeAddRefusal(error: { code: number; message: string; data?: RpcErrorObject["data"] }): AddRefusal {
  const code = error.data?.code ?? String(error.code);
  // ear's message is the code and the name alone, so the field says what is wrong with it.
  if (code === "invalid-name") return { at: "name", detail: "must be 1 to 64 letters, digits, - or _" };
  if (code === "duplicate-node") return { at: "name", detail: "another node has this name" };
  if (code === "invalid-settings" && error.data?.key !== undefined)
    return { at: "key", key: error.data.key, detail: error.data.detail ?? refusalWords(error, code) };
  return { at: "form", code, detail: refusalWords(error, code) };
}

/** The drafts a newly chosen type keeps: those its schema reads (`channels` from one type to another); the rest go. */
export function draftsFor(schema: TypeSchema | undefined, drafts: Drafts): Map<string, Draft> {
  const kept = new Map<string, Draft>();
  if (schema === undefined) return kept;
  for (const [key, draft] of drafts) if (rowOfKey(schema, key) !== undefined) kept.set(key, draft);
  return kept;
}
