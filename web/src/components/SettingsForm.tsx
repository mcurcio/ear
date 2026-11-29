// The inspector's settings form (docs/editor.md#the-settings-form): one field per row of the node type's schema, each
// with its draft, its hints from the schema alone and ear's refusal placed under the key it names; Apply sends the
// drafts as one node.set, asking first when the dry run says the node restarts, reshapes or loses routes. A live flag or
// select is sent at once by its own node.set, with no draft, and says which other nodes the same edit changed; a live
// number is a fader or a field sent on Enter (LiveControls.tsx). The logic is form.ts; ear judges every value. Each row
// is patchbay's Field around its control (Select, TextInput, Checkbox, or a live control), the question Apply asks a
// warning Banner, and Apply and Discard patchbay's Buttons.
import { Banner } from "@mcurcio/patchbay/composites";
import { Button, Checkbox, Field, Select, TextInput } from "@mcurcio/patchbay/primitives";
import { useEffect, useMemo, useState } from "react";
import {
  alsoChangedWords,
  appliesAfter,
  ApplyFlow,
  atOncePatch,
  edit,
  fieldsOf,
  groupsOf,
  patchOf,
  stripSummary,
  takeEar,
  type ApplyStep,
  type Draft,
  type FieldView,
} from "../form";
import { refusalParts } from "../notices";
import type { GraphNode, JsonObject, TypeSchema } from "../protocol";
import { RpcError } from "../rpc";
import { useEditor } from "./hooks";
import { Fader, LiveNumber, useLiveDisabled } from "./LiveControls";

function SettingField({
  field,
  node,
  liveDisabled,
  onChange,
  onLive,
  onTakeEar,
}: {
  field: FieldView;
  node: GraphNode;
  /** Why the live controls are disabled now, if they are. */
  liveDisabled: string | undefined;
  onChange: (value: string | boolean) => void;
  onLive: (key: string, patch: JsonObject) => void;
  onTakeEar: () => void;
}) {
  const id = `setting-${node.name}-${field.key}`;
  const isLive = field.atOnce === true || field.live !== undefined;
  const disabled = field.disabledBy !== undefined || (isLive && liveDisabled !== undefined);
  // A fader says why it is disabled itself; every other live control says it here.
  const liveWhy = isLive && field.live !== "fader" ? liveDisabled : undefined;
  const words = [...field.hints];
  if (field.drafted && appliesAfter(node, field.key)) words.push("applies after this change");
  const label = (
    <>
      {field.key}
      {field.unit !== undefined && <span className="settings-unit"> ({field.unit})</span>}
      {field.required && <span className="settings-required"> required</span>}
    </>
  );
  const hint =
    field.disabledBy === undefined && liveWhy === undefined && words.length === 0 && field.help === undefined ? undefined : (
    <>
      {field.disabledBy !== undefined && <span className="settings-hint">only without {field.disabledBy}</span>}
      {liveWhy !== undefined && <span className="settings-hint">{liveWhy}</span>}
      {words.length > 0 && <span className="settings-hint">{words.join(" · ")}</span>}
      {field.help !== undefined && <span className="settings-hint">{field.help}</span>}
    </>
  );
  const control = (() => {
    if (field.live === "fader")
      return <Fader id={id} node={node} field={field} disabledReason={liveDisabled} onCommit={onLive} />;
    if (field.live === "enter")
      return <LiveNumber id={id} node={node} field={field} disabledReason={liveDisabled} onCommit={onLive} />;
    switch (field.control) {
      case "flag":
        return (
          <Checkbox
            id={id}
            label={label}
            checked={field.value === true}
            disabled={disabled}
            onChange={(event) => onChange(event.target.checked)}
          />
        );
      case "select":
        return (
          <Select
            id={id}
            font="code"
            value={String(field.value)}
            disabled={disabled}
            onChange={(event) => onChange(event.target.value)}
          >
            {(field.options ?? []).map((option) => (
              <option key={option} value={option}>
                {option === "" ? `(${field.placeholder})` : option}
              </option>
            ))}
          </Select>
        );
      case "number":
        return (
          <TextInput
            id={id}
            type="number"
            font="code"
            inputMode="numeric"
            step={1}
            min={field.min}
            max={field.max}
            placeholder={field.placeholder}
            value={String(field.value)}
            disabled={disabled}
            onChange={(event) => onChange(event.target.value)}
          />
        );
      case "decimal":
        return (
          <TextInput
            id={id}
            type="number"
            font="code"
            inputMode="decimal"
            step="any"
            min={field.min}
            max={field.max}
            placeholder={field.placeholder}
            value={String(field.value)}
            disabled={disabled}
            onChange={(event) => onChange(event.target.value)}
          />
        );
      default:
        return (
          <TextInput
            id={id}
            type="text"
            font="code"
            spellCheck={false}
            placeholder={field.placeholder}
            value={String(field.value)}
            disabled={disabled}
            onChange={(event) => onChange(event.target.value)}
          />
        );
    }
  })();
  return (
    <div
      className={`settings-field${field.drafted ? " settings-field-drafted" : ""}${field.inactive === true ? " settings-field-inactive" : ""}`}
    >
      {field.control === "flag" ? (
        <>
          {control}
          {hint}
          {field.problem !== undefined && <p className="settings-problem">{field.problem}</p>}
        </>
      ) : (
        <Field label={label} error={field.problem ?? ""} hint={hint}>
          {control}
        </Field>
      )}
      {field.changedOnEar && (
        <p className="settings-hint settings-changed" role="status">
          changed on ear{" "}
          <Button size="sm" onClick={onTakeEar}>
            Take ear&apos;s value
          </Button>
        </p>
      )}
    </div>
  );
}

export function SettingsForm({
  node,
  schema,
  dryRun,
  gestures = false,
}: {
  node: GraphNode;
  schema: TypeSchema;
  dryRun: boolean;
  /** Feature gestures: live ramped decimals are faders. */
  gestures?: boolean;
}) {
  const editor = useEditor();
  const liveDisabled = useLiveDisabled();
  const [drafts, setDrafts] = useState<ReadonlyMap<string, Draft>>(new Map());
  const [step, setStep] = useState<ApplyStep>({ kind: "idle" });
  // Refusals are placed here, under their key or at the top, so only a lost answer is also a toast.
  const flow = useMemo(
    () =>
      new ApplyFlow(
        node.name,
        { set: (params) => editor.ask("node.set", params, { placed: (error) => error instanceof RpcError }) },
        dryRun,
        setStep,
      ),
    [editor, node.name, dryRun],
  );
  // Once ear applied the drafts, the fields show ear's values: the next Graph carries them.
  useEffect(() => {
    if (step.kind === "applied") setDrafts(new Map());
  }, [step]);

  // A live switch or select (feature live): its own node.set at once; ear retunes it with no restart.
  const [liveNotice, setLiveNotice] = useState<string | undefined>(undefined);
  const [liveRefusal, setLiveRefusal] = useState<{ key: string; detail: string } | undefined>(undefined);
  const commitLive = (key: string, value: string | boolean) => {
    const made = atOncePatch(schema, node.settings, key, value);
    if (made === undefined) return;
    if ("problem" in made) return setLiveRefusal({ key, detail: made.problem });
    sendLive(key, made.patch);
  };
  // A live change from the form leaves the other fields' drafts as they are (docs/editor.md#the-settings-form).
  const sendLive = (key: string, patch: JsonObject) => {
    setLiveRefusal(undefined);
    setLiveNotice(undefined);
    editor
      .ask("node.set", { name: node.name, settings: patch }, { placed: (error) => error instanceof RpcError })
      .then((result) => setLiveNotice(alsoChangedWords(result)))
      .catch((error: unknown) => {
        const data = error instanceof RpcError ? error.data : undefined;
        setLiveRefusal({ key: data?.key ?? key, detail: data?.detail ?? (error instanceof Error ? error.message : String(error)) });
      });
  };

  const refusal =
    step.kind === "refused" && step.key !== undefined ? { key: step.key, detail: step.detail } : liveRefusal;
  const fields = fieldsOf(schema, node.settings, drafts, refusal, { gestures });
  const busy = step.kind === "checking" || step.kind === "sending";
  const made = patchOf(schema, node.settings, drafts);
  const canApply = drafts.size > 0 && "patch" in made && !busy && step.kind !== "confirm";

  const apply = () => {
    if ("patch" in made) void flow.apply(made.patch);
  };

  if (schema.settings.length === 0) return <p className="settings-none">{node.type} takes no settings.</p>;
  return (
    <form
      className="settings-form"
      aria-label={`${node.name}'s settings`}
      onSubmit={(event) => {
        event.preventDefault();
        if (canApply) apply();
      }}
    >
      {step.kind === "refused" && step.key === undefined && (
        <p className="settings-problem">
          {(() => {
            const parts = refusalParts(step.error);
            return `${parts.verb}: ${parts.code}${parts.detail !== "" ? ` ${parts.detail}` : ""}`;
          })()}
        </p>
      )}
      {liveNotice !== undefined && (
        <p className="settings-hint settings-changed" role="status">
          {liveNotice}
        </p>
      )}
      {groupsOf(fields).map((group) => {
        const drawn = group.fields.map((field) => (
          <SettingField
            key={field.key}
            field={field}
            node={node}
            liveDisabled={liveDisabled}
            onChange={(value) =>
              field.atOnce === true
                ? commitLive(field.key, value)
                : setDrafts((now) => edit(schema, node.settings, now, field.key, value))
            }
            onLive={sendLive}
            onTakeEar={() => setDrafts((now) => takeEar(now, field.key))}
          />
        ));
        if (!group.strip) return drawn;
        // Above 8 members a family is a compact strip behind a disclosure (docs/editor.md#the-settings-form).
        return (
          <details key={`strip-${group.family ?? ""}`} className="settings-strip">
            <summary>{stripSummary(group)}</summary>
            <div className="settings-strip-fields">{drawn}</div>
          </details>
        );
      })}
      {step.kind === "confirm" ? (
        <Banner
          tone="warn"
          className="settings-confirm"
          aria-label="Apply asks first"
          actions={
            <>
              <Button size="sm" tone="primary" onClick={() => void flow.confirm()}>
                Apply
              </Button>
              <Button size="sm" onClick={() => flow.cancel()}>
                Cancel
              </Button>
            </>
          }
        >
          {step.words}
        </Banner>
      ) : (
        <div className="settings-actions">
          <Button
            type="submit"
            tone="primary"
            disabled={!busy && !canApply}
            busy={busy}
            busyLabel={step.kind === "checking" ? "Checking…" : "Applying…"}
          >
            Apply
          </Button>
          <Button disabled={drafts.size === 0 || busy} onClick={() => setDrafts(new Map())}>
            Discard
          </Button>
        </div>
      )}
    </form>
  );
}
