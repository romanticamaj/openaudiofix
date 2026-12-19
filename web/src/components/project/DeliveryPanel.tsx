import { useState } from "react";
import { api, type Comparison, type Delivery, type Meters, type Project } from "../../api";
import { useT } from "../../i18n";
import { useToast } from "../ui/Toast";

export function MeterTable({ comparison, copy }: { comparison: Comparison; copy?: Meters }) {
  const { t } = useT();
  const values = [comparison.original, comparison.processed, ...(copy ? [copy] : [])];
  return (
    <table className="meters">
      <thead><tr><th>{t("delivery.measurement")}</th><th>{t("results.original")}</th>
        <th>{t("workspace.repaired")}</th>{copy && <th>{t("delivery.copy")}</th>}
      </tr></thead>
      <tbody>
        {(["lufs", "true_peak_dbtp", "peak_dbfs", "silent_ratio"] as const).map((k) => (
          <tr key={k}>
            <th scope="row">{t("delivery." + k)}</th>
            {values.map((m, i) => (
              <td key={i} className={k === "true_peak_dbtp" && (m[k] ?? -1) > 0 ? "warn" : ""}>
                {m[k] == null ? "—" : k === "silent_ratio" ? (100 * m[k]).toFixed(1) + "%" : m[k].toFixed(2)}
              </td>
            ))}
          </tr>
        ))}
      </tbody>
    </table>
  );
}

function CopyLink({ copy }: { copy: Delivery }) {
  const { t } = useT();
  return <div className="delivery-link" role="status">
    <a href={copy.url} download>{copy.name}</a> · {t("delivery.gain", { db: copy.gain_db.toFixed(2) })}
    {copy.limited && <p className="warn">{t("delivery.limited")}</p>}
    {copy.saved && <p className="muted">{copy.saved}</p>}
    {copy.save_error && <p className="error">{copy.save_error}</p>}
  </div>;
}

export function DeliveryPanel({ project: p }: { project: Project }) {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState("");
  const [comparison, setComparison] = useState<Comparison>();
  const [copy, setCopy] = useState<Delivery>();
  const [movie, setMovie] = useState<Delivery>();
  const [target, setTarget] = useState("-16");
  const [limit, setLimit] = useState("-1");
  async function run(mode: string) {
    setBusy(mode);
    try {
      if (mode === "meter") setComparison(await api.loudness(p.id));
      if (mode === "level") setCopy(await api.level(p.id, Number(target), Number(limit)));
      if (mode === "video") setMovie(await api.video(p.id));
    } catch (e) { toast.error(e); } finally { setBusy(""); }
  }
  const valid = Number(target) >= -36 && Number(target) <= -9 && Number(limit) >= -6 && Number(limit) <= -0.1;
  return <>
    <details className="creator-panel">
      <summary>{t("delivery.title")}</summary>
      <div className="creator-fields">
        <p className="muted">{t("delivery.guide")}</p>
        {comparison ? <>
          <MeterTable comparison={comparison} copy={copy?.measurement} />
          {comparison.processed.lufs == null ? <p>{t("error.no_loudness")}</p> :
            <div className="trial-range">
              <label>{t("delivery.target")}<input type="number" min={-36} max={-9} step={0.1} value={target} disabled={!!busy}
                onChange={(e) => { setTarget(e.target.value); setCopy(undefined); }} /></label>
              <label>{t("delivery.ceiling")}<input type="number" min={-6} max={-0.1} step={0.1} value={limit} disabled={!!busy}
                onChange={(e) => { setLimit(e.target.value); setCopy(undefined); }} /></label>
              <button type="button" disabled={!!busy || !valid} onClick={() => run("level")}>
                {t(busy === "level" ? "export.working" : "delivery.level")}
              </button>
            </div>}
          {!valid && <p role="alert">{t("delivery.bounds")}</p>}
          {copy && <CopyLink copy={copy} />}
        </> : <button type="button" disabled={!!busy} onClick={() => run("meter")}>
          {t(busy === "meter" ? "delivery.measuring" : "delivery.measure")}
        </button>}
      </div>
    </details>
    {p.has_video && <section className="creator-panel creator-fields">
      <strong>{t("delivery.video")}</strong>
      <p className="muted">{t("delivery.videoGuide", { n: (p.stream ?? 0) + 1 })}</p>
      <button type="button" disabled={!!busy} onClick={() => run("video")}>
        {t(busy === "video" ? "export.working" : "delivery.remux")}
      </button>
      {movie && <CopyLink copy={movie} />}
    </section>}
  </>;
}
