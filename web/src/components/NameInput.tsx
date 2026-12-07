// A title or label field (feature naming, docs/editor.md#titles-and-labels): patchbay's Field around its TextInput,
// showing what ear holds (names.ts's fieldText: empty, its placeholder the id that stands in, when ear's text shows
// nothing), its placeholder the id. Enter, leaving the field or the field going away (the panel unmounting, which
// fires no blur) sends what was typed when it differs (names.ts's editedText: trimmed, empty clears); Escape puts back
// what ear holds. The field follows ear: when ear's text changes it shows the new one, unless the person is typing
// something else there. The request, its spinner word and a refusal's toast are the caller's, through the editor
// (docs/editor.md#where-a-refusal-lands).
import { Field, TextInput } from "@mcurcio/patchbay/primitives";
import { useEffect, useRef, useState } from "react";
import { editedText, fieldText } from "../names";

export function NameInput({
  label,
  value,
  placeholder,
  saving,
  onCommit,
}: {
  label: string;
  /** What ear holds now; undefined when none. */
  value: string | undefined;
  placeholder: string;
  /** Its own request is on its way. */
  saving: boolean;
  onCommit: (next: string | null) => void;
}) {
  const held = fieldText(value);
  const [draft, setDraft] = useState(held);
  // ear's text the draft was last set from: when ear's changes, an untouched draft (or one already reading as the new
  // text) follows it, and an edit in progress is kept (React's state adjusted while rendering, not in an effect).
  const [base, setBase] = useState(held);
  if (held !== base) {
    setBase(held);
    if (draft === base || editedText(draft, held) === undefined) setDraft(held);
  }
  // The text sent and not answered yet, so Enter and then leaving the field send it once.
  const sent = useRef<string | null>(null);
  useEffect(() => {
    if (!saving) sent.current = null;
  }, [saving]);
  const commit = () => {
    const next = editedText(draft, value);
    if (next === undefined || draft === sent.current) return;
    sent.current = draft;
    onCommit(next);
  };
  // The field going away sends an edit not sent yet, as leaving it would.
  const latest = useRef(commit);
  useEffect(() => {
    latest.current = commit;
  });
  useEffect(() => () => latest.current(), []);
  return (
    <Field label={label} hint={saving ? "Saving…" : undefined}>
      <TextInput
        type="text"
        spellCheck={false}
        placeholder={placeholder}
        value={draft}
        onChange={(event) => setDraft(event.target.value)}
        onBlur={commit}
        onKeyDown={(event) => {
          if (event.key === "Enter") {
            event.preventDefault();
            commit();
          } else if (event.key === "Escape" && draft !== held) {
            // Only an edit is undone here; an untouched field lets Escape reach the shell (closing a sheet).
            event.stopPropagation();
            setDraft(held);
          }
        }}
      />
    </Field>
  );
}
