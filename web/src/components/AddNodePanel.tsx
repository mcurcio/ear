// The inspector's add-node form (docs/editor.md#adding-a-node), its own area of the Graph subject: the type list, then,
// by the Form/Text choice as the node panel has it, the type's settings as a form made from its schema (AddNodeForm,
// node.add) or the node's statement in knobly (AddNodeText, node.addText; JSON settings for an ear without the
// node-text feature). Without the type's schema only the text is offered. Both sides stay drawn while hidden, so the
// choice drops neither draft. Every change is a request to ear; the canvas changes only when ear announces it, and Add
// says Adding… while its request is on its way (docs/editor.md#requests-in-flight).
import { Button, Field, RadioGroup, Select, TextInput } from "@mcurcio/patchbay/primitives";
import { useEffect, useRef, useState } from "react";
import { draftsFor, placeAddRefusal, type AddRefusal } from "../addNode";
import { freeName } from "../addText";
import { edit, fieldsOf, newNodeSettings, takeEar, withProblems, type Drafts } from "../form";
import { nodeTextFeature, soundCardsFeature, type TypeSchema } from "../protocol";
import { isAsking } from "../requests";
import { RpcError } from "../rpc";
import { parseSettings } from "../settings";
import { AddNodeText } from "./AddNodeText";
import { useEditor, useGraphFile, useRequests } from "./hooks";
import type { AddIntent } from "./Inspector";
import { InspectorArea } from "./InspectorArea";
import { SettingsFields } from "./SettingsForm";

export function AddNodePanel({
  types,
  names,
  features,
  schemaOf,
  intent,
}: {
  types: string[];
  names: string[];
  features: string[];
  /** A type's schema, when ear has the types feature and the editor holds the set the Graph names. */
  schemaOf: (type: string) => TypeSchema | undefined;
  /** An Add command's type (docs/editor.md#the-palette): chosen, and the form focused. */
  intent: AddIntent | null;
}) {
  const file = useGraphFile();
  // A person edits knobly; JSON is the machine API: the JSON box is only for an ear without node-text.
  const knobly = features.includes(nodeTextFeature) && file !== null;
  const [type, setType] = useState(intent?.type ?? "");
  const chosenType = types.includes(type) ? type : (types[0] ?? "");
  const schema = chosenType === "" ? undefined : schemaOf(chosenType);
  const [asText, setAsText] = useState(false);
  const formable = schema !== undefined;
  const showForm = formable && !asText;

  useEffect(() => {
    if (intent !== null) setType(intent.type);
  }, [intent?.nonce]);

  return (
    <InspectorArea title="Add a node" className="add-node">
      <Field label="Type">
        <Select font="code" value={chosenType} onChange={(event) => setType(event.target.value)}>
          {types.map((t) => (
            <option key={t}>{t}</option>
          ))}
        </Select>
      </Field>
      {formable && (
        <RadioGroup
          className="settings-toggle"
          legend="New node as"
          legendHidden
          layout="inline"
          options={[
            { value: "form", label: "Form" },
            { value: "text", label: knobly ? "Text" : "JSON" },
          ]}
          value={asText ? "text" : "form"}
          onChange={(value) => setAsText(value === "text")}
        />
      )}
      {schema !== undefined && (
        <div hidden={!showForm}>
          <AddNodeForm
            type={chosenType}
            schema={schema}
            names={names}
            soundCards={features.includes(soundCardsFeature)}
            intent={showForm ? intent : null}
          />
        </div>
      )}
      <div hidden={showForm}>
        {knobly ? (
          <AddNodeText type={chosenType} names={names} file={file.file} intent={showForm ? null : intent} />
        ) : (
          <AddNodeJson type={chosenType} names={names} intent={showForm ? null : intent} />
        )}
      </div>
    </InspectorArea>
  );
}

/**
 * The structured side (docs/editor.md#adding-a-node): the name, then one field per row of the type's schema, drawn as
 * the node panel's settings form draws them (SettingsFields), every field a draft. Add checks the required rows first,
 * then sends node.add; ear's refusal is placed under the name, under the field its key names, or at the form's top.
 */
function AddNodeForm({
  type,
  schema,
  names,
  soundCards,
  intent,
}: {
  type: string;
  schema: TypeSchema;
  names: string[];
  soundCards: boolean;
  intent: AddIntent | null;
}) {
  const editor = useEditor();
  const adding = isAsking(useRequests(), "node.add");
  // The name follows the type and the nodes, as the template's does, until the person types one.
  const [typedName, setTypedName] = useState<string | null>(null);
  const name = typedName ?? freeName(type, names);
  const [drafts, setDrafts] = useState<Drafts>(new Map());
  // Add was pressed: a required row left empty now says so.
  const [tried, setTried] = useState(false);
  const [refusal, setRefusal] = useState<AddRefusal | null>(null);
  const nameInput = useRef<HTMLInputElement>(null);

  // Another type: the drafts its schema reads stay, the rest go; what Add said is about the type before.
  useEffect(() => {
    setDrafts((now) => draftsFor(schema, now));
    setTried(false);
    setRefusal(null);
  }, [type]);

  // An Add command: the name focused and selected, ready to keep or type over.
  useEffect(() => {
    if (intent === null) return;
    nameInput.current?.focus();
    nameInput.current?.select();
  }, [intent?.nonce]);

  const made = newNodeSettings(schema, drafts);
  const keyRefusal = refusal?.at === "key" ? { key: refusal.key, detail: refusal.detail } : undefined;
  const drawn = fieldsOf(schema, {}, drafts, keyRefusal, { newNode: true, soundCards });
  const fields = tried && "problems" in made ? withProblems(drawn, made.problems) : drawn;
  // A key no field shows (ear knows a row this schema does not) is said at the top, so it is never lost.
  const topRefusal =
    refusal?.at === "form" || (refusal?.at === "key" && !fields.some((field) => field.key === refusal.key))
      ? refusal
      : null;
  const nameProblem = name.trim() === "" ? (tried ? "required" : "") : refusal?.at === "name" ? refusal.detail : "";

  const add = () => {
    setTried(true);
    setRefusal(null);
    if (name.trim() === "" || "problems" in made) return;
    // Refusals are placed in the form, so only a lost answer is also a toast.
    editor
      .ask("node.add", { name, type, settings: made.settings }, { placed: (error) => error instanceof RpcError })
      .then(() => {
        setTypedName(null);
        setDrafts(new Map());
        setTried(false);
      })
      .catch((error: unknown) => {
        if (error instanceof RpcError) setRefusal(placeAddRefusal(error));
      });
  };

  const missing = tried && "problems" in made ? made.problems.size : 0;
  return (
    <form
      className="settings-form add-node-form"
      aria-label={`New ${type} node`}
      noValidate
      onSubmit={(event) => {
        event.preventDefault();
        if (!adding) add();
      }}
    >
      <div className={`settings-field${typedName !== null ? " settings-field-drafted" : ""}`}>
        <Field label="Name" error={nameProblem}>
          <TextInput
            ref={nameInput}
            font="code"
            spellCheck={false}
            value={name}
            onChange={(event) => {
              setTypedName(event.target.value);
              if (refusal?.at === "name") setRefusal(null);
            }}
          />
        </Field>
      </div>
      {schema.settings.length === 0 ? (
        <p className="settings-none">{type} takes no settings.</p>
      ) : (
        <SettingsFields
          fields={fields}
          name={name}
          node={undefined}
          liveDisabled={undefined}
          onChange={(field, value) => {
            setDrafts((now) => edit(schema, {}, now, field.key, value));
            if (refusal?.at === "key" && refusal.key === field.key) setRefusal(null);
          }}
          onLive={() => {}}
          onTakeEar={(key) => setDrafts((now) => takeEar(now, key))}
        />
      )}
      {topRefusal !== null && (
        <p className="settings-problem" role="alert">
          refused: {topRefusal.at === "form" ? topRefusal.code : "invalid-settings"} {topRefusal.detail}
        </p>
      )}
      {missing > 0 && (
        <p className="settings-problem" role="alert">
          {missing === 1 ? "1 setting needs a value" : `${missing} settings need a value`}
        </p>
      )}
      <div className="settings-actions">
        {/* Busy stays focusable and ignores presses (docs/editor.md#requests-in-flight). */}
        <Button type="submit" tone="primary" busy={adding} busyLabel="Adding…">
          Add
        </Button>
        <Button
          disabled={drafts.size === 0 && typedName === null}
          onClick={() => {
            setTypedName(null);
            setDrafts(new Map());
            setTried(false);
            setRefusal(null);
          }}
        >
          Clear
        </Button>
      </div>
    </form>
  );
}

/** An ear without node-text: the name and the settings as JSON, sent by node.add. */
function AddNodeJson({ type, names, intent }: { type: string; names: string[]; intent: AddIntent | null }) {
  const editor = useEditor();
  const adding = isAsking(useRequests(), "node.add");
  const [typedName, setTypedName] = useState<string | null>(null);
  const name = typedName ?? freeName(type, names);
  const nameInput = useRef<HTMLInputElement>(null);
  useEffect(() => {
    if (intent === null) return;
    nameInput.current?.focus();
    nameInput.current?.select();
  }, [intent?.nonce]);
  const [settings, setSettings] = useState("{}");

  const add = () => {
    const parsed = parseSettings(settings);
    if (typeof parsed === "string") return editor.report({ method: "node.add", node: name }, new Error(parsed));
    // A refusal is a toast (ask's own); the name is kept to fix.
    editor
      .ask("node.add", { name, type, settings: parsed })
      .then(() => setTypedName(null))
      .catch(() => {});
  };

  return (
    <>
      <Field label="Name">
        <TextInput ref={nameInput} font="code" value={name} onChange={(event) => setTypedName(event.target.value)} />
      </Field>
      <Field label="Settings (JSON)">
        <textarea rows={3} value={settings} onChange={(event) => setSettings(event.target.value)} />
      </Field>
      {/* Busy stays focusable and ignores presses (docs/editor.md#requests-in-flight), so it is disabled only idle. */}
      <Button busy={adding} busyLabel="Adding…" disabled={!adding && (name === "" || type === "")} onClick={add}>
        Add
      </Button>
    </>
  );
}
