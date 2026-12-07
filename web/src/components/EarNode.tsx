// A node box (docs/editor.md#the-node-box): patchbay's NodeBox, its stripe and its state pill in the state's tone
// (health.ts's stateTone), with the counters' mark after the pill while a loss counter of its own rose in the last
// minute (counters.ts, docs/editor.md#counters); its title (its name when it has none) with its name and type under it
// (names.ts, docs/editor.md#titles-and-labels); the line that says why it is silent or what it waits for (health.ts,
// docs/editor.md#a-nodes-health), its box status fields after it, and the callout row while a callout field is not at
// its initial value (a pairing code, with patchbay's copy button: activity.ts,
// docs/editor.md#status-events-and-diagnostics); then its ports stacked (layout.ts's nodePorts), the inputs' rows with
// their handles on the left and then the outputs' on the right, each a PortRow with its handle (connect.ts's handle
// id), its label with its id after it in the muted code face (or its id alone), and its level meter in the trailing
// slot, in every phase; with feature meters a MeterRow per meter its type declares, its reading patchbay's
// ReductionMeter or Lamp (TypeMeter.tsx, docs/editor.md#type-meters); with feature gestures NodeBox's controls row, a
// Knob for each live ramped decimal outside a family when the type has one or two
// (docs/editor.md#live-numbers-faders-and-knobs); and in the footer its active diagnostics' badges and the strip of its
// companions' badges (companions.ts, docs/editor.md#companions), outside every handle. While a wire is drawn each
// PortRow takes its hint from the canvas's ConnectHints (patchbay's useConnectHints over connect.ts's connectRule, the
// drop rule itself).
import { NodeBox, type PortSpec } from "@mcurcio/patchbay/graph";
import { Badge, WarnMark } from "@mcurcio/patchbay/primitives";
import type { Node, NodeProps } from "@xyflow/react";
import { boxCallout, boxLine, boxStatus, diagnosticBadges, type DiagnosticBadge } from "../activity";
import { handleId, type Direction } from "../connect";
import { describeHealth, stateTone } from "../health";
import { boxKnobs, boxMeters, nodePorts } from "../layout";
import { nodeSubtitle, nodeTitle, portText, portWords } from "../names";
import type { GraphNode } from "../protocol";
import { CompanionStrip } from "./CompanionStrip";
import { NodeCounterMark } from "./Counters";
import { useCompanionBadges, useGraph, useNodeCounters, useNodeSchema, usePhaseSeen, useRetryLeft } from "./hooks";
import { Knob, useLiveDisabled } from "./LiveControls";
import { PortMeter } from "./Meter";
import { StatePill } from "./StatePill";
import { TypeMeter, useMetersEmpty } from "./TypeMeter";

export type EarNodeData = { node: GraphNode };
export type EarFlowNode = Node<EarNodeData, "ear">;

function ports(node: GraphNode, direction: Direction): PortSpec[] {
  return (direction === "in" ? node.inputs : node.outputs).map((port) => {
    const id = handleId(direction, port);
    const words = portWords(node, port);
    return {
      id,
      label: words.label,
      ...(words.id !== undefined ? { typeLabel: words.id } : {}),
      trailing: <PortMeter node={node.name} port={port} label={`${portText(node, port)} level`} />,
    };
  });
}

/** A warn badge per active diagnostic, its words from its code and subject; the mark is hidden, the list labelled. */
function DiagnosticBadges({ badges }: { badges: DiagnosticBadge[] }) {
  if (badges.length === 0) return null;
  return (
    <ul className="box-diagnostics" aria-label="diagnostics">
      {badges.map((badge) => (
        <li key={badge.key}>
          <Badge tone="warn" title={badge.title}>
            <span aria-hidden="true">
              <WarnMark label="" />
            </span>{" "}
            {badge.label}
          </Badge>
        </li>
      ))}
    </ul>
  );
}

export function EarNode({ data: { node }, selected }: NodeProps<EarFlowNode>) {
  const schema = useNodeSchema(node);
  const health = describeHealth(node, usePhaseSeen(node), useRetryLeft(node));
  const companions = useCompanionBadges(node);
  const { mark } = useNodeCounters(node);
  const status = boxStatus(node, schema);
  const graph = useGraph();
  // Feature meters: a row of readings per meter the type declares, after every port row (docs/editor.md#type-meters).
  const meters = boxMeters(schema, graph?.features);
  const empty = useMetersEmpty(
    node.name,
    meters.map((meter) => meter.name),
  );
  const badges = diagnosticBadges(node);
  // Feature gestures: a knob for each live ramped decimal outside a family, when the type has one or two.
  const knobs = boxKnobs(schema, graph?.features);
  const liveDisabled = useLiveDisabled();
  const line = boxLine(health.line, status.line);
  const callout = boxCallout(status);
  const footer = badges.length > 0 || companions.length > 0;
  // A change of ports redraws the same box (docs/editor.md#the-node-box): NodeBox has React Flow measure its handles
  // again, so a surviving port's wires stay on it and a new port's handle takes wires.
  return (
    <NodeBox
      className="ear-node"
      title={nodeTitle(node)}
      subtitle={nodeSubtitle(node)}
      tone={stateTone(node)}
      disabled={node.state === "disabled"}
      failed={node.state === "failed"}
      status={
        <>
          <StatePill node={node} health={health} />
          <NodeCounterMark mark={mark} />
        </>
      }
      line={line === "" ? undefined : line}
      // Polite, so a reader hears a callout (a pairing code) come and change.
      callout={callout !== undefined ? <span role="status">{callout.text}</span> : undefined}
      {...(callout?.copy !== undefined ? { calloutCopy: callout.copy } : {})}
      inputs={ports(node, "in")}
      outputs={ports(node, "out")}
      ports={nodePorts}
      meters={meters.map((meter) => ({
        id: meter.name,
        label: <span title={meter.help}>{meter.name}</span>,
        muted: empty.has(meter.name),
        trailing: <TypeMeter node={node.name} meter={meter} />,
      }))}
      controls={
        knobs.length > 0
          ? knobs.map((row) => <Knob key={row.key} node={node} row={row} disabledReason={liveDisabled} />)
          : undefined
      }
      footer={
        footer ? (
          <>
            <DiagnosticBadges badges={badges} />
            <CompanionStrip badges={companions} />
          </>
        ) : undefined
      }
      selected={selected}
    />
  );
}
