// The card pick (docs/editor.md#the-card-pick): a settings row marked valuesFrom "soundCards" drawn as patchbay's Select
// of the cards soundCards.get lists, asked when the select opens (takes focus or is pressed) and on Refresh, with a
// "Type a card id…" option that swaps it for patchbay's TextInput, for a card not listed, and "Pick from list" to swap
// back. patchbay 0.17.0's Select is a native select, which takes no free text, so the swap is how free text stays
// possible. The options and the list's loader are soundCards.ts; which node uses a card comes from the Graph held.
import { Button, Select, TextInput } from "@mcurcio/patchbay/primitives";
import { useMemo, useState } from "react";
import type { FieldView } from "../form";
import { CardList, cardOptions, cardUsers, pickWords, typeCardOption, type CardListState } from "../soundCards";
import { useEditor, useGraph } from "./hooks";

export function SoundCardPick({
  id,
  field,
  self,
  disabled,
  onChange,
}: {
  id: string;
  field: FieldView;
  /** The node the pick is for (a new node's name in the add-node form): it is not among a card's other users. */
  self: string;
  disabled: boolean;
  onChange: (value: string) => void;
}) {
  const editor = useEditor();
  const graph = useGraph();
  const [state, setState] = useState<CardListState>({ asking: false });
  const list = useMemo(() => new CardList(() => editor.soundCards(), setState), [editor]);
  const [typing, setTyping] = useState(false);
  const value = String(field.value);
  const users = (card: string) =>
    graph === null ? [] : cardUsers(graph, (type) => editor.types.schemaOf(graph, type), card, self);
  const words = pickWords(state);
  const status = words !== undefined && (
    <span className="settings-hint" role="status">
      {words}
    </span>
  );
  if (typing)
    return (
      <div className="card-pick">
        <TextInput
          id={id}
          type="text"
          font="code"
          spellCheck={false}
          autoFocus
          maxLength={field.maxLength}
          placeholder="a card id, as in /proc/asound/cards"
          value={value}
          disabled={disabled}
          onChange={(event) => onChange(event.target.value)}
        />
        <Button size="sm" disabled={disabled} onClick={() => setTyping(false)}>
          Pick from list
        </Button>
      </div>
    );
  return (
    <div className="card-pick">
      <Select
        id={id}
        font="code"
        value={value}
        disabled={disabled}
        aria-busy={state.asking}
        onFocus={() => list.ask()}
        onMouseDown={() => list.ask()}
        onChange={(event) => {
          if (event.target.value === typeCardOption) setTyping(true);
          else onChange(event.target.value);
        }}
      >
        {cardOptions(state.list, value, users).map((option) => (
          <option key={option.value} value={option.value} disabled={option.disabled}>
            {option.label}
          </option>
        ))}
      </Select>
      <Button size="sm" disabled={disabled} busy={state.asking} busyLabel="Reading…" onClick={() => list.ask()}>
        Refresh
      </Button>
      {status}
    </div>
  );
}
