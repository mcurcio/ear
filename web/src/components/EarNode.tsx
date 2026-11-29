// A node box (docs/editor.md#the-node-box): patchbay's NodeBox, its stripe and its state pill in the state's tone
// (health.ts's stateTone), with the counters' mark after the pill while a loss counter of its own rose in the last
// minute (counters.ts, docs/editor.md#counters); its name with its type under it, as sent; the line that says why it is
// silent or what it waits for (health.ts, docs/editor.md#a-nodes-health), its box status fields after it (activity.ts,
// docs/editor.md#status-events-and-diagnostics); then its ports stacked (layout.ts's nodePorts), the inputs' rows with
// their handles on the left and then the outputs' on the right, each a PortRow with its handle (connect.ts's handle id)
// and its level meter in the trailing slot, in every phase; with feature meters a MeterRow per meter its type declares,
// its reading patchbay's ReductionMeter or Lamp (TypeMeter.tsx, docs/editor.md#type-meters); and in the footer, with the gestures feature, a knob for
// each live ramped decimal outside a family when the type has one or two (docs/editor.md#live-numbers-faders-and-knobs),
// then its callouts' badges (a pairing code), its active diagnostics' badges and the strip of its companions' badges
// (companions.ts, docs/editor.md#companions), outside every handle. While a wire is drawn each PortRow takes its hint
// from the canvas's ConnectHints (patchbay's useConnectHints over connect.ts's connectRule, the drop rule itself).
import { NodeBox, type PortSpec } from "@mcurcio/patchbay/graph";
import { Badge, WarnMark } from "@mcurcio/patchbay/primitives";
import type { Node, NodeProps } from "@xyflow/react";
import { useEffect, useState } from "react";
import { boxLine, boxStatus, diagnosticBadges, type BoxStatus, type DiagnosticBadge } from "../activity";
import { handleId, type Direction } from "../connect";
import { describeHealth, startingLineDelayMs, stateTone } from "../health";
import { boxMeters, nodePorts } from "../layout";
import { boxKnobRows } from "../live";
import { gesturesFeature, type GraphNode } from "../protocol";
import { CompanionStrip } from "./CompanionStrip";
import { NodeCounterMark } from "./Counters";
import { useCompanionBadges, useGraph, useNodeCounters, useNodeSchema } from "./hooks";
import { Knob, useLiveDisabled } from "./LiveControls";
import { PortMeter } from "./Meter";
import { StatePill } from "./StatePill";
import { TypeMeter, useMetersEmpty } from "./TypeMeter";

/**
 * How long this box has shown the node in its phase, on the browser's clock from when the phase (or a new since,
 * a phase entered again) arrived; the box is drawn again once a starting phase's hidden line is due.
 */
function usePhaseSeen(phase: string, since: string | undefined): number {
  const [seen, setSeen] = useState(() => ({ phase, since, at: Date.now() }));
  const [, redraw] = useState(0);
  const current = seen.phase === phase && seen.since === since ? seen : { phase, since, at: Date.now() };
  useEffect(() => {
    if (current !== seen) setSeen(current);
    const due = current.at + startingLineDelayMs - Date.now();
    if (!(due > 0)) return undefined;
    const timer = setTimeout(() => redraw((n) => n + 1), due);
    return () => clearTimeout(timer);
  }, [current, seen]);
  return Date.now() - current.at;
}

export type EarNodeData = { node: GraphNode };
export type EarFlowNode = Node<EarNodeData, "ear">;

function ports(node: GraphNode, direction: Direction): PortSpec[] {
  return (direction === "in" ? node.inputs : node.outputs).map((port) => {
    const id = handleId(direction, port);
    return {
      id,
      label: port,
      trailing: <PortMeter node={node.name} port={port} label={`${port} level`} />,
    };
  });
}

/** A badge per callout field while it is not at its initial value (a pairing code), first in the footer; polite, so a
 * reader hears it change. */
function Callouts({ callouts }: { callouts: BoxStatus["callouts"] }) {
  if (callouts.length === 0) return null;
  return (
    <div className="box-callouts" role="status">
      {callouts.map((callout) => (
        <Badge key={callout.name} tone="accent" variant="filled" title={`${callout.name}: ${callout.text}`}>
          <span className="box-callout-name">{callout.name}</span> {callout.text}
        </Badge>
      ))}
    </div>
  );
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
  const health = describeHealth(node, usePhaseSeen(node.phase, node.since));
  const companions = useCompanionBadges(node);
  const { mark } = useNodeCounters(node);
  const schema = useNodeSchema(node);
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
  const knobs = graph?.features?.includes(gesturesFeature) === true ? boxKnobRows(schema) : [];
  const liveDisabled = useLiveDisabled();
  const line = boxLine(health.line, status.line);
  const footer = knobs.length > 0 || status.callouts.length > 0 || badges.length > 0 || companions.length > 0;
  // A change of ports redraws the same box (docs/editor.md#the-node-box): NodeBox has React Flow measure its handles
  // again, so a surviving port's wires stay on it and a new port's handle takes wires.
  return (
    <NodeBox
      title={node.name}
      subtitle={node.type}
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
      inputs={ports(node, "in")}
      outputs={ports(node, "out")}
      ports={nodePorts}
      meters={meters.map((meter) => ({
        id: meter.name,
        label: <span title={meter.help}>{meter.name}</span>,
        muted: empty.has(meter.name),
        trailing: <TypeMeter node={node.name} meter={meter} />,
      }))}
      footer={
        footer ? (
          <>
            {knobs.length > 0 && (
              <div className="ear-node-knobs nodrag nowheel nopan nokey">
                {knobs.map((row) => (
                  <Knob key={row.key} node={node} row={row} disabledReason={liveDisabled} />
                ))}
              </div>
            )}
            <Callouts callouts={status.callouts} />
            <DiagnosticBadges badges={badges} />
            <CompanionStrip badges={companions} />
          </>
        ) : undefined
      }
      selected={selected}
      className={knobs.length > 0 ? "ear-node-knobbed" : undefined}
    />
  );
}
