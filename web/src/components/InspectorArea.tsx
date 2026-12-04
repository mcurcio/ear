// One area of the inspector's body (docs/editor.md#the-inspector): a region named by its title (patchbay's
// SectionTitle), set apart from the areas around it by a rule and space, so each widget (the engine facts, ear's
// diagnostics, the add-node form, the log) reads as its own block and none runs into the next.
import { SectionTitle } from "@mcurcio/patchbay/primitives";
import type { ReactNode } from "react";

export function InspectorArea({
  title,
  className,
  children,
}: {
  /** The area's heading, which also names its region. */
  title: string;
  className?: string;
  children?: ReactNode;
}) {
  return (
    <section
      className={`inspector-section inspector-area${className !== undefined ? ` ${className}` : ""}`}
      aria-label={title}
    >
      <SectionTitle level={3} className="inspector-area-title">
        {title}
      </SectionTitle>
      <div className="inspector-area-body">{children}</div>
    </section>
  );
}
