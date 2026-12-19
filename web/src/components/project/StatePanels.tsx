import type { ModuleInfo, Project } from "../../api";
import { useT } from "../../i18n";
import { ProgressView } from "../ProgressView";
import { ModuleIcon } from "./ModuleCards";
import { foundText, rank } from "./useModuleChoice";

/** The project bar holds Cancel on all screen sizes. */
export function ScanCard({ project }: { project: Project }) {
  const { t } = useT();
  const job = (project.jobs ?? []).filter((j) => j.kind === "scan").at(-1);
  const code = job?.message;
  const key = code === "decode" ? "scan.decode" : code === "done" ? "progress.done" : `module.${code}`;
  const label = code ? t(key) : null;
  return (
    <section className="card state-card">
      <h3>{t("scan.title")}</h3>
      {code && <p className="muted">{label === key ? code : label}</p>}
      <div className="bar" role="progressbar" aria-label={t("scan.title")}><i className="indeterminate" /></div>
    </section>
  );
}

/** Ready (or reprocessing): what the scan found per module, plus how to go on. No waveform yet. */
export function DetectionSummary({ project, modules, compact }: { project: Project; modules: ModuleInfo[]; compact?: boolean }) {
  const { t, lang } = useT();
  const entries = Object.values(project.scan ?? {}).sort((a, b) => rank(a.module) - rank(b.module));
  const checked = entries.filter((s) => s.module !== "denoise" && s.module !== "speech"
    && !s.summary.min_rate_hz && !s.summary.min_duration_s);
  const nothing = checked.length > 0 && !checked.some((s) => s.detected);
  const options = modules.filter((m) => m.state === "installed" && m.device === "cpu"
    && checked.some((s) => s.module === m.id && s.detected));
  const suggested = options.filter((m) => !m.opt_in).map((m) => t(`module.${m.id}`));
  const hint = suggested.length
    ? t("detect.hint", { names: suggested.join(lang === "zh-TW" ? "、" : " + ") })
    : options.length ? t("detect.optional") : null;
  const list = (
    <ul className="detect-list">
      {entries.map((s) => (
        <li key={s.module}>
          <ModuleIcon id={s.module} />
          <b>{t(`module.${s.module}`)}</b>
          <span className="muted">{foundText(t, project, s.module)}</span>
        </li>
      ))}
    </ul>
  );
  return (
    <section className="card state-card">
      <h3>{t("detect.title")}</h3>
      {project.lossy ? <p className="error" role="note">{t("choose.lossy", { codec: project.codec ?? "?" })}</p> : null}
      {nothing ? <p className="muted">{t("choose.nothing")}</p> : null}
      {hint && <p className="detect-hint">{hint}</p>}
      {compact ? (
        <details className="scan-all">
          <summary>{t("detect.all")}</summary>
          {list}
        </details>
      ) : list}
    </section>
  );
}

/** Failed or cancelled: the progress card (it shows project.error; Try again is in the top bar), with a note when cancelled. */
export function FailedCard({ project }: { project: Project }) {
  const { t } = useT();
  return (
    <>
      {project.state === "cancelled" ? <p className="card state-card muted">{t("project.cancelledNote")}</p> : null}
      <ProgressView project={project} />
    </>
  );
}
