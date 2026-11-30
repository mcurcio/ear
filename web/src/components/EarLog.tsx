// The Graph subject's ear-wide diagnostics and ear's log (logs.ts, docs/editor.md#ears-log-and-diagnostics): every
// diagnostic ear told that no node carries, with its count and when it last changed (patchbay's ConditionList), and
// the log of this run of ear, its lines and the diagnostics told, newest first, filtered by severity and by node or
// source (patchbay's EventLog, scrolling in a box of its own), each under patchbay's SectionTitle. Neither is drawn
// without its feature; the log says "No log lines" while it holds none.
import { ConditionList, EventLog } from "@mcurcio/patchbay/composites";
import { SectionTitle } from "@mcurcio/patchbay/primitives";
import { useState } from "react";
import { graphConditions } from "../logs";
import { graphDiagnosticsFeature, logsFeature, type Graph } from "../protocol";
import { useLog } from "./hooks";

export function EarDiagnostics({ graph }: { graph: Graph }) {
  if (!(graph.features ?? []).includes(graphDiagnosticsFeature)) return null;
  const conditions = graphConditions(graph);
  return (
    <section className="ear-diagnostics">
      <SectionTitle level={3}>ear's diagnostics</SectionTitle>
      <ConditionList conditions={conditions} labels={{ list: "ear's diagnostics", empty: "No diagnostics" }} />
    </section>
  );
}

export function EarLog({ graph }: { graph: Graph }) {
  const log = useLog();
  const [severity, setSeverity] = useState("");
  const [subject, setSubject] = useState("");
  if (!(graph.features ?? []).includes(logsFeature)) return null;
  return (
    <section className="ear-log">
      <SectionTitle level={3}>Log</SectionTitle>
      <EventLog
        maxBlockSize="24rem"
        severity={severity}
        subject={subject}
        onSeverityChange={setSeverity}
        onSubjectChange={setSubject}
        labels={{
          list: "ear's log",
          count: (shown, total) => (shown === total ? `${total} lines` : `${shown} of ${total} lines`),
          empty: "No log lines",
          noMatch: "No log lines match the filters",
          subjectFilter: "Node or source",
          allSubjects: "All nodes and sources",
        }}
        // Newest first as given, so lines of one microsecond keep that order too (EventLog keeps a tie's order).
        entries={[...log.entries].reverse().map((entry) => ({
          id: entry.id,
          time: entry.t,
          severity: entry.severity,
          subject: entry.subject,
          message: entry.message,
        }))}
      />
    </section>
  );
}
