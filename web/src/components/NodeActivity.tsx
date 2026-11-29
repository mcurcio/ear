// The node panel's status list, its diagnostics and its activity (activity.ts, docs/editor.md#status-events-and-diagnostics):
// every status field in words (patchbay's KeyValue), every diagnostic the node was told with its count and when it
// last changed (patchbay's ConditionList), and the events and diagnostics since this page connected, newest first
// (patchbay's EventLog), each under patchbay's SectionTitle. None is drawn when there is nothing to list.
import { ConditionList, EventLog } from "@mcurcio/patchbay/composites";
import { KeyValue, SectionTitle } from "@mcurcio/patchbay/primitives";
import { conditionsOf, logSeverity, statusRows } from "../activity";
import type { GraphNode, TypeSchema } from "../protocol";
import { useActivity } from "./hooks";

export function NodeStatus({ node, schema }: { node: GraphNode; schema?: TypeSchema | undefined }) {
  const rows = statusRows(node, schema);
  if (rows.length === 0) return null;
  return (
    <section className="node-status">
      <SectionTitle level={3}>Status</SectionTitle>
      <KeyValue
        label="status"
        rows={rows.map((row) => ({ key: row.name, value: row.text, ...(row.help ? { title: row.help } : {}) }))}
      />
    </section>
  );
}

export function NodeDiagnostics({ node }: { node: GraphNode }) {
  const conditions = conditionsOf(node);
  if (conditions.length === 0) return null;
  return (
    <section className="node-diagnostics">
      <SectionTitle level={3}>Diagnostics</SectionTitle>
      <ConditionList conditions={conditions} labels={{ list: "diagnostics" }} />
    </section>
  );
}

export function NodeActivity({ node }: { node: string }) {
  const entries = useActivity(node);
  if (entries.length === 0) return null;
  return (
    <section className="node-activity">
      <SectionTitle level={3}>Activity</SectionTitle>
      <EventLog
        className="node-activity-log"
        labels={{ list: "activity" }}
        entries={entries.map((entry) => ({
          id: String(entry.seq),
          time: entry.t,
          severity: logSeverity(entry),
          message: entry.msg,
        }))}
      />
    </section>
  );
}
