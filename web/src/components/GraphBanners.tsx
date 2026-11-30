// The banners above the canvas (logs.ts, docs/editor.md#ears-log-and-diagnostics): one patchbay Banner per active
// ear-wide condition, in the tone of its severity (an error's in the error tone, every other's in the warning tone),
// saying its msg; each goes when its condition settles. Patchbay's Banner reads its words through its own live regions.
import { Banner } from "@mcurcio/patchbay/composites";
import { graphBanners } from "../logs";
import type { GraphState } from "../graph";

export function GraphBanners({ graph }: { graph: GraphState }) {
  const banners = graphBanners(graph);
  if (banners.length === 0) return null;
  return (
    <div className="graph-banners">
      {banners.map((banner) => (
        <Banner key={banner.key} tone={banner.tone}>
          {banner.text}
        </Banner>
      ))}
    </div>
  );
}
