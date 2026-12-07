// The Node subject's ports, each with a "Connect to" choice (docs/editor.md#the-inspector): the keyboard's way to draw
// a route, listing the ports on the other side that the canvas's own rule accepts (connect.ts's portTargets over
// patchbay's connectTargets and connectRule), so the choice never offers what a drag would refuse, a route already held
// among it. Choosing one sends route.add, as a drop does; the route appears when ear announces it, and its ghost wire
// shows while it is on its way. Ports and choices read in names.ts's words, the ids beside a label or title, the
// choices in the code face as every one shows its ids. With feature naming each port has a Label field before its choice (NameInput, docs/editor.md#titles-and-labels), which
// sends node.setLabel.
import { Field, SectionTitle, Select } from "@mcurcio/patchbay/primitives";
import { portTargets, type Direction } from "../connect";
import { portRefText, portText } from "../names";
import type { Graph, GraphNode } from "../protocol";
import { isLabelling } from "../requests";
import { useEditor, useRequests } from "./hooks";
import { NameInput } from "./NameInput";

function PortChoice({
  graph,
  node,
  direction,
  port,
  naming,
}: {
  graph: Graph;
  node: GraphNode;
  direction: Direction;
  port: string;
  naming: boolean;
}) {
  const editor = useEditor();
  const requests = useRequests();
  const targets = portTargets(graph, node.name, direction, port);
  const side = direction === "in" ? "input" : "output";
  const words = portText(node, port);
  return (
    <>
      {naming && (
        <NameInput
          label={`Label of ${side} ${port}`}
          value={node.labels?.[port]}
          placeholder={port}
          saving={isLabelling(requests, node.name, port)}
          onCommit={(label) => editor.send("node.setLabel", { name: node.name, port, label })}
        />
      )}
      <Field label={`Connect ${side} ${words} to`}>
        <Select
          font="code"
          value=""
          disabled={targets.length === 0}
          onChange={(event) => {
            const target = targets.find((t) => t.key === event.target.value);
            if (target !== undefined) editor.send("route.add", target.ends);
          }}
        >
          <option value="">{targets.length === 0 ? "Nothing to connect to" : "Connect to…"}</option>
          {targets.map((target) => (
            <option key={target.key} value={target.key}>
              {portRefText(graph, direction === "in" ? target.ends.from : target.ends.to)}
            </option>
          ))}
        </Select>
      </Field>
    </>
  );
}

export function PortConnect({ graph, node, naming }: { graph: Graph; node: GraphNode; naming: boolean }) {
  if (node.inputs.length === 0 && node.outputs.length === 0) return null;
  return (
    <div className="port-connect">
      <SectionTitle level={3}>Ports</SectionTitle>
      {node.inputs.map((port) => (
        <PortChoice key={`in ${port}`} graph={graph} node={node} direction="in" port={port} naming={naming} />
      ))}
      {node.outputs.map((port) => (
        <PortChoice key={`out ${port}`} graph={graph} node={node} direction="out" port={port} naming={naming} />
      ))}
    </div>
  );
}
