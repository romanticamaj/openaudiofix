import { useId } from "react";
import type { Project } from "../../api";
import { useT } from "../../i18n";

export const DEPTH: Record<string, string> = { PCM_16: "16-bit", PCM_24: "24-bit", PCM_32: "32-bit", FLOAT: "32-bit float", DOUBLE: "64-bit float", PCM_U8: "8-bit" };

/** Older reports predate the whole_file flag. */
export function wholeFilePass(p: Project) {
  return p.result?.whole_file ?? p.modules?.some((id) => id === "denoise" || id === "hum") ?? false;
}

/** True when the repaired audio peaks over full scale, the one case where the export has a real choice. */
export function peaksOver(p: Project) {
  if (p.state !== "done") return false;
  if ((p.result?.export_gain_db ?? 0) < 0) return true;
  return (p.result?.final_peak ?? 0) > 1 && !["FLOAT", "DOUBLE"].includes(p.subtype ?? "");
}

/**
 * The one export decision: repaired peaks over full scale cannot keep both the level and the bit depth. Anywhere else
 * there is nothing to decide, so nothing is shown. Render it only when peaksOver(project).
 */
export function OutputChoice({ project: p, float, onFloat }: {
  project: Project; float: boolean; onFloat: (float: boolean) => void;
}) {
  const { t } = useT();
  const group = useId(); // this choice shows in two places at once; each needs its own radio group
  const depth = DEPTH[p.subtype ?? ""] ?? "24-bit";
  const whole = wholeFilePass(p);
  const peak = p.result?.final_peak ?? 0;
  const amount = peak > 1 ? 20 * Math.log10(peak) : Math.abs(p.result?.export_gain_db ?? 0);
  const db = amount < 0.05 ? "<0.05" : amount.toFixed(1);
  const lowers = (p.result?.export_gain_db ?? 0) < 0 || p.modules?.some((m) => !["glitch", "speech"].includes(m));
  const card = (value: boolean, title: string, desc: string) => (
    <label className={float === value ? "fmt-card on" : "fmt-card"}>
      <input type="radio" name={group} checked={float === value} onChange={() => onFloat(value)} />
      <span className="fmt-text">
        <span className="fmt-title">{title}</span>
        <span className="fmt-desc">{desc}</span>
      </span>
    </label>
  );
  return (
    <div className="out-choice">
      <div className="out-note wait">
        <strong>{t("output.over.title", { db })}</strong>
        <span>{t("output.over.desc")}</span>
      </div>
      <div className="fmt-grid">
        {card(true, t("output.keepLevel"), t(whole ? "output.keepLevelWholeDesc" : "output.keepLevelDesc"))}
        {card(false, t("output.keepDepth", { depth }), lowers ? t(whole ? "output.keepDepthWholeDesc" : "output.keepDepthDesc", { db }) : t("output.clip"))}
      </div>
    </div>
  );
}
