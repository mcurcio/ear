// The inspector's Node subject (docs/editor.md#the-inspector), under the heading the shell draws (the node's title, its
// name and type): with feature naming its Title field first (NameInput, docs/editor.md#titles-and-labels), its state
// pill as the box draws it and its line (health.ts, docs/editor.md#a-nodes-health), the lifecycle bar (Start, Stop,
// Restart, Disable and Enable when ear has the lifecycle feature, each enabled by health.ts, in patchbay's
// ButtonGroup), how long it has been in its phase (patchbay's RelativeTime of its since), its type's actions after it
// (with the actions feature and the type's schema held: ActionBar, docs/editor.md#actions), its settings form (with the
// types and node.set features and the type's schema held, docs/editor.md#the-settings-form) or, by the Form/Text
// choice, its text in knobly (with the node-text feature, docs/editor.md#the-node-panels-text; else its settings as
// JSON), its status, its ports with a "Connect to" choice each (PortConnect), its counters, its companions in words,
// its diagnostics and activity (docs/editor.md#status-events-and-diagnostics) and Delete. Every change is a request to
// ear; the canvas changes only when ear announces it. A lifecycle button is busy while its own request is on its way,
// and a refusal shows under the bar as well as in a toast (docs/editor.md#where-a-refusal-lands).
import { Button, ButtonGroup, Field, RadioGroup, RelativeTime } from "@mcurcio/patchbay/primitives";
import { useEffect, useState } from "react";
import { describeHealth, type ActionAvailability, type HealthView } from "../health";
import { refusalParts, type RefusalParts } from "../notices";
import {
  actionsFeature,
  dryRunFeature,
  gesturesFeature,
  soundCardsFeature,
  lifecycleFeature,
  namingFeature,
  nodeSetFeature,
  nodeTextFeature,
  type Graph,
  type GraphNode,
  type TypeSchema,
} from "../protocol";
import { isAsking, lifecycleAsked, lifecycleLabels, type LifecycleMethod } from "../requests";
import { parseSettings } from "../settings";
import { ActionBar } from "./ActionBar";
import { CompanionList } from "./CompanionStrip";
import { NodeActivity, NodeDiagnostics, NodeStatus } from "./NodeActivity";
import { CounterTable } from "./Counters";
import {
  useCompanionBadges,
  useEditor,
  useGraphFile,
  useNodeCounters,
  useRequests,
  useRetryLeft,
} from "./hooks";
import { NameInput } from "./NameInput";
import { NodeTextBox } from "./NodeTextBox";
import { PortConnect } from "./PortConnect";
import { SettingsForm } from "./SettingsForm";
import { StatePill } from "./StatePill";

/** The lifecycle bar's buttons, in order, each enabled by its action in health.ts. */
const lifecycleButtons: { method: LifecycleMethod; action: keyof HealthView["actions"] }[] = [
  { method: "node.start", action: "start" },
  { method: "node.stop", action: "stop" },
  { method: "node.restart", action: "restart" },
  { method: "node.disable", action: "disable" },
  { method: "node.enable", action: "enable" },
];

function LifecycleButton({
  label,
  availability,
  busy,
  onClick,
}: {
  label: string;
  availability: ActionAvailability;
  /** Its own request is on its way. */
  busy: boolean;
  onClick: () => void;
}) {
  return (
    // Busy: the spinner over the word, which keeps the width and the name; still focusable, presses ignored.
    <Button busy={busy} disabled={!busy && !availability.enabled} title={availability.why} onClick={onClick}>
      {label}
    </Button>
  );
}

export function NodePanel({
  graph,
  node,
  features,
  schema,
  onRemove,
}: {
  graph: Graph;
  node: GraphNode;
  features: string[];
  /** The node's type's schema, when ear has the types feature and the editor holds the set the Graph names. */
  schema?: TypeSchema;
  onRemove: (name: string) => void;
}) {
  const editor = useEditor();
  const requests = useRequests();
  const asked = lifecycleAsked(requests, node.name);
  // The panel is keyed by the node's name, so another node starts with no refusal shown.
  const [refusal, setRefusal] = useState<{ label: string; parts: RefusalParts } | null>(null);
  // A starting line shows at once here (Infinity); a recovering node's countdown is the graph store's, the box's too.
  const health = describeHealth(node, Infinity, useRetryLeft(node));
  const companions = useCompanionBadges(node);
  const counters = useNodeCounters(node);
  const lifecycle = features.includes(lifecycleFeature);
  const file = useGraphFile();
  // A person edits knobly; JSON is the machine API: the JSON box is only for an ear without node-text.
  const knobly = features.includes(nodeTextFeature) && file !== null;
  // The form needs node.set; the toggle shows the node's text instead (docs/editor.md#the-settings-form).
  const formable = schema !== undefined && features.includes(nodeSetFeature);
  const [asText, setAsText] = useState(false);
  const shown = JSON.stringify(node.settings, null, 2);
  const [settings, setSettings] = useState(shown);
  // A new node selected, or its settings changed on the server: show what the server has.
  useEffect(() => setSettings(shown), [node.name, shown]);

  const save = () => {
    const parsed = parseSettings(settings);
    if (typeof parsed === "string") return editor.report({ method: "node.update", node: node.name }, new Error(parsed));
    editor.send("node.update", { name: node.name, settings: parsed });
  };

  const ask = (method: LifecycleMethod) => {
    setRefusal(null);
    // The toast comes from ask itself; the line under the bar keeps the refusal beside the button that asked.
    editor
      .ask(method, { name: node.name })
      .catch((error: unknown) => setRefusal({ label: lifecycleLabels[method], parts: refusalParts(error) }));
  };

  return (
    <section className="inspector-section">
      {features.includes(namingFeature) && (
        <NameInput
          label="Title"
          value={node.title}
          placeholder={node.name}
          saving={isAsking(requests, "node.setTitle", node.name)}
          onCommit={(title) => editor.send("node.setTitle", { name: node.name, title })}
        />
      )}
      <header className="inspector-node">
        <StatePill node={node} health={health} />
        {/* How long it has been in its phase ("for 3 minutes"), patchbay's words, the absolute time its title. */}
        {node.since !== undefined && <RelativeTime className="inspector-since" time={node.since} mode="for" />}
        {health.line !== "" && <p className="inspector-line">{health.line}</p>}
        {/* Feature recovery: the newest failure, once the node is past it (while failed or recovering, the line says
            it). */}
        {node.lastFailure !== undefined && node.phase !== "failed" && node.phase !== "recovering" && (
          <p className="inspector-last-failure">
            last failed: <code>{node.lastFailure.code}</code> {node.lastFailure.detail}
            {node.lastFailure.t !== undefined && (
              <>
                {", "}
                <RelativeTime time={node.lastFailure.t} />
              </>
            )}
          </p>
        )}
      </header>
      {lifecycle && (
        <ButtonGroup className="lifecycle-buttons" label="lifecycle">
          {lifecycleButtons.map(({ method, action }) => (
            <LifecycleButton
              key={method}
              label={lifecycleLabels[method]}
              availability={health.actions[action]}
              busy={asked.has(method)}
              onClick={() => ask(method)}
            />
          ))}
        </ButtonGroup>
      )}
      {lifecycle && refusal !== null && (
        // No live role: the toast announces it.
        <p className="lifecycle-refusal">
          {refusal.label} {refusal.parts.verb}: <code>{refusal.parts.code}</code>
          {refusal.parts.detail !== "" && ` ${refusal.parts.detail}`}
        </p>
      )}
      {features.includes(actionsFeature) && schema?.actions !== undefined && (
        <ActionBar node={node} actions={schema.actions} />
      )}
      {formable && (
        <RadioGroup
          className="settings-toggle"
          legend="Settings as"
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
      {formable && !asText && schema !== undefined ? (
        <SettingsForm
          key={node.name}
          node={node}
          schema={schema}
          dryRun={features.includes(dryRunFeature)}
          gestures={features.includes(gesturesFeature)}
          soundCards={features.includes(soundCardsFeature)}
        />
      ) : knobly ? (
        <NodeTextBox key={node.name} node={node.name} file={file.file} />
      ) : (
        <>
          <Field label="Settings (JSON)">
            <textarea rows={5} value={settings} onChange={(event) => setSettings(event.target.value)} />
          </Field>
          <Button disabled={settings === shown} onClick={save}>
            Save settings
          </Button>
        </>
      )}
      <NodeStatus node={node} schema={schema} />
      <PortConnect graph={graph} node={node} naming={features.includes(namingFeature)} />
      <CounterTable heading="Counters since it was added" rows={counters.rows} />
      <CompanionList badges={companions} />
      <NodeDiagnostics node={node} />
      <NodeActivity node={node.name} />
      <Button tone="danger" className="inspector-delete" onClick={() => onRemove(node.name)}>
        Delete node
      </Button>
    </section>
  );
}
