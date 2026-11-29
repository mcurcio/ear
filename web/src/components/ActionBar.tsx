// A node's type actions (docs/editor.md#actions): one button per action after the lifecycle bar, each enabled by
// actions.ts; a call with arguments opens a small form under the bar, drawn from its argument rows as the settings form
// draws a field, each patchbay's Field around its control (a flag its Checkbox, with its help and problem under it). A
// button is busy (patchbay's spinner over its words, presses ignored) while its own request is on its way; a refusal
// shows under the bar as well as in a toast (docs/editor.md#where-a-refusal-lands).
import { Button, Checkbox, Field, Select, TextInput } from "@mcurcio/patchbay/primitives";
import { useState } from "react";
import { actionAvailability, actionLabel, argFields, argsOf } from "../actions";
import type { FieldValue } from "../form";
import { refusalParts, type RefusalParts } from "../notices";
import type { ActionSchema, GraphNode } from "../protocol";
import { useEditor } from "./hooks";

function ArgsForm({
  action,
  onSend,
  onCancel,
}: {
  action: ActionSchema;
  onSend: (drafts: ReadonlyMap<string, FieldValue>) => void;
  onCancel: () => void;
}) {
  const [drafts, setDrafts] = useState<ReadonlyMap<string, FieldValue>>(new Map());
  const fields = argFields(action, drafts);
  const set = (key: string, value: FieldValue) => setDrafts(new Map(drafts).set(key, value));
  return (
    <form
      className="action-args"
      aria-label={`${actionLabel(action)} arguments`}
      onSubmit={(event) => {
        event.preventDefault();
        onSend(drafts);
      }}
    >
      {fields.map((field) => {
        const label = field.unit !== undefined ? `${field.key} (${field.unit})` : field.key;
        return field.control === "flag" ? (
          // A flag's row is its Checkbox with its help and problem under it, as the settings form draws a flag.
          <div key={field.key}>
            <Checkbox
              label={label}
              checked={field.value === true}
              onChange={(e) => set(field.key, e.target.checked)}
            />
            {field.help !== undefined && <span className="settings-hint">{field.help}</span>}
            {field.problem !== undefined && <p className="settings-problem">{field.problem}</p>}
          </div>
        ) : (
          <Field key={field.key} label={label} error={field.problem ?? ""} hint={field.help}>
            {field.control === "select" ? (
              <Select value={String(field.value)} onChange={(e) => set(field.key, e.target.value)}>
                {(field.options ?? []).map((option) => (
                  <option key={option} value={option}>
                    {option}
                  </option>
                ))}
              </Select>
            ) : (
              <TextInput
                type={field.control === "number" || field.control === "decimal" ? "number" : "text"}
                step={field.control === "decimal" ? "any" : undefined}
                min={field.min}
                max={field.max}
                value={String(field.value)}
                required={field.required}
                onChange={(e) => set(field.key, e.target.value)}
              />
            )}
          </Field>
        );
      })}
      <div className="action-args-buttons">
        <Button type="submit" size="sm" tone="primary" disabled={fields.some((field) => field.problem !== undefined)}>
          {actionLabel(action)}
        </Button>
        <Button size="sm" onClick={onCancel}>
          Cancel
        </Button>
      </div>
    </form>
  );
}

export function ActionBar({ node, actions }: { node: GraphNode; actions: ActionSchema[] }) {
  const editor = useEditor();
  const [inFlight, setInFlight] = useState<ReadonlySet<string>>(new Set());
  const [open, setOpen] = useState<string | null>(null);
  const [refusal, setRefusal] = useState<{ label: string; parts: RefusalParts } | null>(null);
  if (actions.length === 0) return null;

  const invoke = (action: ActionSchema, drafts?: ReadonlyMap<string, FieldValue>) => {
    let args: Record<string, unknown> | undefined;
    if (drafts !== undefined) {
      const made = argsOf(action, drafts);
      if ("problems" in made) return;
      args = made.args;
    }
    setRefusal(null);
    setOpen(null);
    setInFlight((now) => new Set(now).add(action.name));
    const params = args === undefined ? { name: node.name, action: action.name } : { name: node.name, action: action.name, args };
    editor
      .ask("node.invoke", params as never)
      .catch((error: unknown) => setRefusal({ label: actionLabel(action), parts: refusalParts(error) }))
      .finally(() =>
        setInFlight((now) => {
          const next = new Set(now);
          next.delete(action.name);
          return next;
        }),
      );
  };

  return (
    <>
      <div className="action-buttons" role="group" aria-label="actions">
        {actions.map((action) => {
          const availability = actionAvailability(node, action);
          const busy = inFlight.has(action.name);
          return (
            <Button
              key={action.name}
              size="sm"
              busy={busy}
              disabled={!busy && !availability.enabled}
              aria-expanded={action.args.length > 0 ? open === action.name : undefined}
              title={availability.why ?? action.help}
              onClick={() => (action.args.length > 0 ? setOpen(open === action.name ? null : action.name) : invoke(action))}
            >
              {actionLabel(action)}
            </Button>
          );
        })}
      </div>
      {open !== null &&
        actions
          .filter((action) => action.name === open)
          .map((action) => (
            <ArgsForm
              key={action.name}
              action={action}
              onSend={(drafts) => invoke(action, drafts)}
              onCancel={() => setOpen(null)}
            />
          ))}
      {refusal !== null && (
        // No live role: the toast announces it.
        <p className="lifecycle-refusal">
          {refusal.label} {refusal.parts.verb}: <code>{refusal.parts.code}</code>
          {refusal.parts.detail !== "" && ` ${refusal.parts.detail}`}
        </p>
      )}
    </>
  );
}
