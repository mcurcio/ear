// The inspector (docs/editor.md#the-inspector): one subject, chosen by the selection (selection.ts): the Graph (the
// engine facts in full, the graph's counters, ear's diagnostics, the add-node form and ear's log), one Node, one Route, or several with Delete for them
// all. It is the body of AppShell's inspector, under the heading the shell draws from InspectorTitle; the shell docks
// and resizes it, or below the narrow width puts it in a sheet (docs/editor.md#narrow-windows). Every change is a request to ear. An Add command (docs/editor.md#the-palette)
// reaches the add-node form as an intent: its type chosen and the form focused.
import { Button } from "@mcurcio/patchbay/primitives";
import { nodeSubtitle, nodeText, nodeTitle } from "../names";
import type { Graph, RouteEnds } from "../protocol";
import { subjectTitle, type InspectorSubject, type Selection } from "../selection";
import { wireEnds } from "../wires";
import { AddNodePanel } from "./AddNodePanel";
import { EarDiagnostics, EarLog } from "./EarLog";
import { EngineFactsSection } from "./EngineFacts";
import { useEditor, useTypeSchemas } from "./hooks";
import { NodePanel } from "./NodePanel";
import { RoutePanel } from "./RoutePanel";

/** An Add command's type for the add-node form; a new nonce each time, so the same type asked twice acts twice. */
export interface AddIntent {
  type: string;
  nonce: number;
}

function Subject({
  graph,
  subject,
  onSelect,
  onRemove,
  addIntent,
}: {
  graph: Graph;
  subject: InspectorSubject;
  addIntent: AddIntent | null;
  onSelect: (selection: Selection) => void;
  onRemove: (nodes: readonly string[], routes: readonly RouteEnds[]) => void;
}) {
  const { types } = useEditor();
  useTypeSchemas(); // a new set of schemas draws the form
  switch (subject.kind) {
    case "graph":
      return (
        <>
          <EngineFactsSection graph={graph} />
          <EarDiagnostics graph={graph} />
          <AddNodePanel
            types={graph.types}
            names={graph.nodes.map((node) => node.name)}
            features={graph.features ?? []}
            schemaOf={(type) => types.schemaOf(graph, type)}
            intent={addIntent}
          />
          <EarLog graph={graph} />
        </>
      );
    case "node":
      return (
        <NodePanel
          key={subject.node.name}
          graph={graph}
          node={subject.node}
          features={graph.features ?? []}
          schema={types.schemaOf(graph, subject.node.type)}
          onRemove={(name) => onRemove([name], [])}
        />
      );
    case "route":
      return (
        <RoutePanel
          graph={graph}
          route={subject.route}
          onSelect={onSelect}
          onRemove={(route) => onRemove([], [route])}
        />
      );
    case "several":
      return (
        <section className="inspector-section">
          <ul className="inspector-list">
            {subject.nodes.map((node) => (
              <li key={`node ${node.name}`}>{nodeText(node)}</li>
            ))}
            {subject.routes.map((route) => {
              const ends = wireEnds(route);
              return (
                <li key={`route ${ends}`} className="port-ref">
                  {ends}
                </li>
              );
            })}
          </ul>
          <Button
            tone="danger"
            className="inspector-delete"
            onClick={() =>
              onRemove(
                subject.nodes.map((node) => node.name),
                subject.routes,
              )
            }
          >
            Delete all
          </Button>
        </section>
      );
  }
}

export function Inspector({
  graph,
  subject,
  onSelect,
  onRemove,
  addIntent,
}: {
  graph: Graph;
  subject: InspectorSubject;
  addIntent: AddIntent | null;
  onSelect: (selection: Selection) => void;
  onRemove: (nodes: readonly string[], routes: readonly RouteEnds[]) => void;
}) {
  // The body under the shell's one header row (InspectorTitle): a Panel's body when docked, the sheet's when narrow.
  // The top bar's Inspector button names it in its aria-controls.
  return (
    <div id="inspector" className="inspector-body">
      <Subject graph={graph} subject={subject} onSelect={onSelect} onRemove={onRemove} addIntent={addIntent} />
    </div>
  );
}

/**
 * The inspector's heading, which AppShell draws as its one header row: the subject's title, a node's with the line its
 * box has under its title (names.ts: its name and type when titled, else its type).
 */
export function InspectorTitle({ subject }: { subject: InspectorSubject }) {
  if (subject.kind !== "node") return subjectTitle(subject);
  return (
    <>
      {nodeTitle(subject.node)} <span className="ear-node-type">{nodeSubtitle(subject.node)}</span>
    </>
  );
}
