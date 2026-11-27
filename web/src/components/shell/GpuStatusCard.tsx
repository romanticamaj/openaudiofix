import { useT } from "../../i18n";
import type { ModuleInfo } from "../../api";
import { gpuSummary } from "../../status";

export function GpuStatusCard({ module, onClick }: { module?: ModuleInfo; onClick?: () => void }) {
  const { t } = useT();
  const s = gpuSummary(module);
  const d = module?.detail ?? {};
  const showDetail = module?.state === "installed" && d.gpu;
  const busy = module?.state === "checking" || module?.state === "downloading" || module?.state === "verifying";
  const pct = module?.state === "downloading" && d.phase !== "weights" && d.phase !== "installing" ? Number(d.pct ?? 0) : null;
  return (
    <a className="gpu-card" href="#/modules" onClick={onClick}>
      <span className={`dot ${s.tone}`} />
      <span className="gpu-card-text">
        <span>{t(s.key, s.vars)}</span>
        {showDetail && <span className="muted gpu-card-detail">{t("gpu.card.readyDetail", { gpu: d.gpu, speed: d.speed_x ?? "" })}</span>}
        {busy && (
          <span className="bar thin gpu-card-bar" role="progressbar" aria-label={t("gpu.card.progress")}
            aria-valuemin={0} aria-valuemax={100} aria-valuenow={pct ?? undefined}>
            {pct === null ? <i className="indeterminate" /> : <i style={{ width: `${pct}%` }} />}
          </span>
        )}
      </span>
    </a>
  );
}
