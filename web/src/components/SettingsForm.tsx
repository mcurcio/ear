// The inspector's settings form (docs/editor.md#the-settings-form): one field per row of the node type's schema, each
// with its draft, its hints from the schema alone and ear's refusal placed under the key it names; Apply sends the
// drafts as one node.set, asking first when the dry run says the node restarts, reshapes or loses routes. A live flag or
// select is sent at once by its own node.set, with no draft (a flag patchbay's Switch), and says which other nodes the same
// edit changed; a live number is patchbay's Fader with a NumberStepper, or a NumberStepper alone (LiveControls.tsx); a row marked valuesFrom "soundCards" is the card pick
// (SoundCardPick.tsx), whose choice is a draft as a typed value is. The logic is form.ts; ear judges every value. Each row
// is patchbay's Field around its control (Select, TextInput, Checkbox, or a live control); families that share a count
// row are one patchbay DataTable, a cell per member holding the same control, and above 8 members a group is behind
// patchbay's Disclosure; the question Apply asks is a warning Banner, and
// Apply and Discard patchbay's Buttons.
import { Banner, DataTable, type DataTableColumn } from "@mcurcio/patchbay/composites";
import { Button, Checkbox, Disclosure, Field, Select, Switch, TextInput } from "@mcurcio/patchbay/primitives";
import { useEffect, useMemo, useState, type ReactNode } from "react";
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
  tableCaption,
  takeEar,
  type ApplyStep,
  type Draft,
  type FamilyRow,
  type FamilyTable,
  type FieldView,
} from "../form";
import { refusalParts } from "../notices";
import type { GraphNode, JsonObject, TypeSchema } from "../protocol";
import { RpcError } from "../rpc";
import { useEditor } from "./hooks";
import { Fader, LiveNumber, useLiveDisabled } from "./LiveControls";
import { SoundCardPick } from "./SoundCardPick";

function SettingField({
  field,
  name,
  node,
  liveDisabled,
  cell = false,
  onChange,
  onLive,
  onTakeEar,
}: {
  field: FieldView;
  /** The node's name: a new node's in the add-node form, which has no node yet. */
  name: string;
  /** The node, when it exists; its live controls and "applies after this change" need it. */
  node: GraphNode | undefined;
  /** Drawn in a family table's cell: its column's header says the key, unit and hints, so the cell says only its own. */
  cell?: boolean;
  /** Why the live controls are disabled now, if they are. */
  liveDisabled: string | undefined;
  onChange: (value: string | boolean) => void;
  onLive: (key: string, patch: JsonObject) => void;
  onTakeEar: () => void;
}) {
  const id = `setting-${name}-${field.key}`;
  const isLive = field.atOnce === true || field.live !== undefined;
  const disabled = field.disabledBy !== undefined || (isLive && liveDisabled !== undefined);
  // A fader says why it is disabled itself; every other live control says it here.
  const liveWhy = isLive && field.live !== "fader" ? liveDisabled : undefined;
  const words = [...field.hints];
  if (field.drafted && node !== undefined && appliesAfter(node, field.key)) words.push("applies after this change");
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
  // A cell has no Field to mark its control invalid and point it at its problem, so it does that itself.
  const problemId = `${id}-cell-problem`;
  const cellAria =
    cell && field.problem !== undefined ? { "aria-describedby": problemId, "aria-invalid": true as const } : {};
  const control = (() => {
    // A live flag is sent at once, so it is a switch (patchbay's model: a switch acts now, a checkbox waits for Apply).
    if (field.control === "flag" && field.atOnce === true)
      return (
        <Switch
          id={id}
          {...cellAria}
          {...(cell ? { "aria-label": field.key } : { label })}
          checked={field.value === true}
          disabled={disabled}
          onChange={(checked) => onChange(checked)}
        />
      );
    if (cell && field.control === "flag" && field.live === undefined)
      return (
        <Checkbox
          id={id} {...cellAria}
          aria-label={field.key}
          checked={field.value === true}
          disabled={disabled}
          onChange={(event) => onChange(event.target.checked)}
        />
      );
    if (field.live === "fader" && node !== undefined)
      return <Fader id={id} {...cellAria} node={node} field={field} disabledReason={liveDisabled} onCommit={onLive} />;
    if (field.live === "enter" && node !== undefined)
      return <LiveNumber id={id} {...cellAria} node={node} field={field} disabledReason={liveDisabled} onCommit={onLive} />;
    if (field.soundCards === true)
      return <SoundCardPick id={id} field={field} self={name} disabled={disabled} onChange={onChange} />;
    switch (field.control) {
      case "flag":
        return (
          <Checkbox
            id={id} {...cellAria}
            label={label}
            checked={field.value === true}
            disabled={disabled}
            onChange={(event) => onChange(event.target.checked)}
          />
        );
      case "select":
        return (
          <Select
            id={id} {...cellAria}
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
            id={id} {...cellAria}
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
            id={id} {...cellAria}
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
            id={id} {...cellAria}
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
  const changed = field.changedOnEar && (
    <p className="settings-hint settings-changed" role="status">
      changed on ear{" "}
      <Button size="sm" onClick={onTakeEar}>
        Take ear&apos;s value
      </Button>
    </p>
  );
  if (cell) {
    // The column's header names the family; each cell's control is named by its own key, for screen readers.
    return (
      <div className={`settings-cell${field.drafted ? " settings-field-drafted" : ""}`}>
        {field.control !== "flag" && (
          <label htmlFor={id} className="visually-hidden">
            {field.key}
          </label>
        )}
        {control}
        {field.drafted && node !== undefined && appliesAfter(node, field.key) && <span className="settings-hint">applies after this change</span>}
        {field.problem !== undefined && (
          <p id={problemId} className="settings-problem" role="alert">
            {field.problem}
          </p>
        )}
        {changed}
      </div>
    );
  }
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
      {changed}
    </div>
  );
}

/**
 * Families sharing a count row as one table (docs/editor.md#the-settings-form): patchbay's DataTable, a column per
 * family, its header the family's key, unit and hints; a row per member, its header the member's number, muted with the
 * "kept" words above the count; each cell the member's own control.
 */
function FamilyTableView({
  table,
  liveDisabled,
  cell,
}: {
  table: FamilyTable;
  liveDisabled: string | undefined;
  cell: (field: FieldView) => ReactNode;
}) {
  const columns: DataTableColumn<FamilyRow>[] = [
    {
      // The count row's key, which no family's key is.
      key: table.by,
      header: table.by,
      cell: (row) => (
        <>
          {row.member}
          {row.kept !== undefined && <span className="settings-hint">{row.kept}</span>}
        </>
      ),
    },
    ...table.columns.map(
      (column, index): DataTableColumn<FamilyRow> => ({
        key: column.family,
        header: (
          <>
            <span className="settings-table-key">{column.family}</span>
            {column.unit !== undefined && <span className="settings-unit"> ({column.unit})</span>}
            {column.required && <span className="settings-required"> required</span>}
            {column.disabledBy !== undefined && <span className="settings-hint">only without {column.disabledBy}</span>}
            {column.live && liveDisabled !== undefined && <span className="settings-hint">{liveDisabled}</span>}
            {column.hints.length > 0 && <span className="settings-hint">{column.hints.join(" · ")}</span>}
            {column.help !== undefined && <span className="settings-hint">{column.help}</span>}
          </>
        ),
        cell: (row) => {
          const field = row.cells[index];
          return field !== undefined ? cell(field) : null;
        },
      }),
    ),
  ];
  return (
    <DataTable
      className="settings-table"
      size="sm"
      caption={tableCaption(table)}
      captionHidden
      columns={columns}
      rows={table.rows}
      rowKey={(row) => String(row.member)}
      rowHeader={table.by}
      muted={(row) => row.inactive}
    />
  );
}

/**
 * The fields in their groups (form.ts's groupsOf): each alone, a family's members as a list, families sharing a count
 * row as one table, and above 8 members a strip behind a disclosure (docs/editor.md#the-settings-form). The node panel's
 * settings form and the add-node form both draw them.
 */
export function SettingsFields({
  fields,
  name,
  node,
  liveDisabled,
  onChange,
  onLive,
  onTakeEar,
}: {
  fields: FieldView[];
  name: string;
  /** The node, when it exists (the node panel); undefined in the add-node form, whose fields are all drafts. */
  node: GraphNode | undefined;
  liveDisabled: string | undefined;
  onChange: (field: FieldView, value: string | boolean) => void;
  onLive: (key: string, patch: JsonObject) => void;
  onTakeEar: (key: string) => void;
}) {
  return (
    <>
      {groupsOf(fields).map((group) => {
        const fieldOf = (field: FieldView, cell: boolean) => (
          <SettingField
            key={field.key}
            field={field}
            name={name}
            node={node}
            liveDisabled={liveDisabled}
            cell={cell}
            onChange={(value) => onChange(field, value)}
            onLive={onLive}
            onTakeEar={() => onTakeEar(field.key)}
          />
        );
        const drawn =
          group.table !== undefined ? (
            <FamilyTableView
              key={`table-${group.table.by}`}
              table={group.table}
              liveDisabled={liveDisabled}
              cell={(field) => fieldOf(field, true)}
            />
          ) : (
            group.fields.map((field) => fieldOf(field, false))
          );
        if (!group.strip) return drawn;
        // Above 8 members a family is a compact strip behind a disclosure (docs/editor.md#the-settings-form).
        return (
          <Disclosure key={`strip-${group.family ?? group.table?.by ?? ""}`} className="settings-strip" title={stripSummary(group)}>
            <div className="settings-strip-fields">{drawn}</div>
          </Disclosure>
        );
      })}
    </>
  );
}

export function SettingsForm({
  node,
  schema,
  dryRun,
  gestures = false,
  soundCards = false,
}: {
  node: GraphNode;
  schema: TypeSchema;
  dryRun: boolean;
  /** Feature gestures: live ramped decimals are faders. */
  gestures?: boolean;
  /** Feature sound-cards: a row marked valuesFrom "soundCards" is the card pick. */
  soundCards?: boolean;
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
  const fields = fieldsOf(schema, node.settings, drafts, refusal, { gestures, soundCards });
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
      <SettingsFields
        fields={fields}
        name={node.name}
        node={node}
        liveDisabled={liveDisabled}
        onChange={(field, value) =>
          field.atOnce === true
            ? commitLive(field.key, value)
            : setDrafts((now) => edit(schema, node.settings, now, field.key, value))
        }
        onLive={sendLive}
        onTakeEar={(key) => setDrafts((now) => takeEar(now, key))}
      />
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
