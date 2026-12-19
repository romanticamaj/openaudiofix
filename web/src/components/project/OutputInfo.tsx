import type { ExportResult, Project } from "../../api";
import { useT } from "../../i18n";
import { DEPTH, wholeFilePass } from "./OutputChoice";

export function OutputInfo({ project, float, result }: {
  project: Project; float: boolean; result?: Pick<ExportResult, "subtype" | "byte_exact" | "gain_db"> | null;
}) {
  const { t } = useT();
  const format = result?.subtype ?? (float ? "FLOAT" : project.subtype ?? "PCM_24");
  const gain = result?.gain_db ?? (float ? 0 : project.result?.export_gain_db ?? 0);
  const whole = wholeFilePass(project);
  return (
    <div className="output-info">
      <strong>WAV · {DEPTH[format] ?? format}</strong>
      <span>{t("export.details", { sr: project.sr ?? "–", channels: project.channels ?? "–", gain: gain.toFixed(2) })}</span>
      {whole && <span>{t("export.whole")}</span>}
      {project.modules?.includes("speech") && <span>{t("export.speechNote")}</span>}
      {result && <span>{t(result.byte_exact && !whole ? "export.exact" : "export.encoded")}</span>}
    </div>
  );
}
