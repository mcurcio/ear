// The add-node form's text side, in knobly (docs/editor.md#adding-a-node): the chosen type's template, the statement in
// the pane's CodeEditor, ear's diagnostics under it in patchbay's DiagnosticList once ear has placed any (a row's press
// puts the caret there), any other refusal of the last Add beside it, and Add (node.addText). The logic is addText.ts;
// ear judges every text. Add says Adding… while its request is on its way (docs/editor.md#requests-in-flight).
import { Banner, CodeEditor, DiagnosticList } from "@mcurcio/patchbay/composites";
import { Button } from "@mcurcio/patchbay/primitives";
import { useEffect, useReducer, useRef, useState } from "react";
import { addFrom, addReduce, addRequest, canAdd } from "../addText";
import type { GraphFile, RpcErrorCode } from "../protocol";
import { isAsking } from "../requests";
import { RpcError } from "../rpc";
import { useEditor, useRequests } from "./hooks";
import type { AddIntent } from "./Inspector";

export function AddNodeText({
  type,
  names,
  file,
  intent,
}: {
  /** The type chosen above (AddNodePanel): its template follows it while the text is untouched. */
  type: string;
  names: string[];
  file: GraphFile;
  /** An Add command (docs/editor.md#the-palette): the text focused, once its type's template is drawn. */
  intent: AddIntent | null;
}) {
  const editor = useEditor();
  const chosenType = type;
  const [form, dispatch] = useReducer(addReduce, undefined, () => addFrom(chosenType, names));
  const adding = isAsking(useRequests(), "node.addText");
  const text = useRef<HTMLTextAreaElement>(null);
  const namesKey = names.join("\n");

  // A type chosen, or the nodes changed (a name taken): the template follows while it is untouched.
  useEffect(() => dispatch({ kind: "type", type: chosenType, names }), [chosenType, namesKey]);

  // An Add command: its type is chosen above (the template follows only while the text is untouched, so a typed draft
  // is kept); once that text is drawn, the caret at the end of the first line, where the name is.
  const [focusFor, setFocusFor] = useState<number | null>(null);
  useEffect(() => {
    if (intent === null) return;
    dispatch({ kind: "type", type: intent.type, names });
    setFocusFor(intent.nonce);
  }, [intent?.nonce]);
  useEffect(() => {
    const area = text.current;
    if (focusFor === null || area === null) return;
    area.focus();
    const end = area.value.indexOf("\n");
    const at = end < 0 ? area.value.length : end;
    area.setSelectionRange(at, at);
  }, [focusFor]);

  // The form shows every refusal itself (the diagnostics, Add again, or the refusal's words), so only a lost answer is
  // a toast (docs/editor.md#where-a-refusal-lands).
  const add = () => {
    editor
      .ask("node.addText", addRequest(form, file), { placed: (error) => error instanceof RpcError })
      .then(() => dispatch({ kind: "added", type: chosenType, names }))
      .catch((error: unknown) => {
        if (!(error instanceof RpcError)) return;
        const refused = { code: error.code as RpcErrorCode, message: error.message, data: error.data };
        dispatch({ kind: "refused", error: refused });
      });
  };


  const lines = Math.min(12, Math.max(3, form.text.split("\n").length + 1));

  return (
    <div className="node-text">
      <label htmlFor="add-node-text">Its text in ear.conf</label>
      {form.raced && (
        <Banner tone="warn">ear.conf changed while adding; press Add again</Banner>
      )}
      <CodeEditor
        id="add-node-text"
        ref={text}
        rows={lines}
        language="knobly"
        value={form.text}
        onChange={(typed) => dispatch({ kind: "edit", text: typed })}
        diagnostics={form.errors}
      />
      {/* Only what ear found: before ear has read the text, an empty list would claim it has no problems. */}
      {form.errors.length > 0 && <DiagnosticList diagnostics={form.errors} editor={text} />}
      {form.refusal !== undefined && (
        <p className="settings-problem" role="alert">
          refused: {form.refusal.code} {form.refusal.detail}
        </p>
      )}
      <Button tone="primary" busy={adding} busyLabel="Adding…" disabled={!adding && !canAdd(form)} onClick={add}>
        Add
      </Button>
    </div>
  );
}
