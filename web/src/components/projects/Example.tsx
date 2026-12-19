import { useState } from "react";
import { api, notifyProjectsChanged, type Project } from "../../api";
import { useT } from "../../i18n";
import { go } from "../../router";
import { useToast } from "../ui/Toast";

/** Use the same repair queue, project and review controls as an ordinary recording. */
export function TryExample() {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState(false);
  const create = async () => {
    setBusy(true);
    try {
      const p = await api.example();
      notifyProjectsChanged();
      go({ name: "project", id: p.id });
    } catch (e) {
      toast.error(e);
      setBusy(false);
    }
  };
  return <div className="demo-launch">
    <button type="button" disabled={busy} onClick={create}>
      <svg aria-hidden="true" viewBox="0 0 20 20" width="18" height="18" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round">
        <path d="M2 9v2 M6 6v8 M10 2v16 M14 5v10 M18 8v4" />
      </svg>
      {t(busy ? "example.starting" : "example.try")}
    </button>
    <small className="muted">{t("example.hint")}</small>
  </div>;
}

export function ExamplePositions({ project, seek }: { project: Project; seek(t: number): void }) {
  const { t } = useT();
  const [selected, setSelected] = useState(-1);
  const sr = project.sr;
  if (!project.example || !sr) return null;
  const { positions, gap } = project.example;
  return <details className="creator-panel demo-positions">
    <summary>{t("example.positions", { count: positions.length })}</summary>
    <p>{t("example.about", { gap })}</p>
    <div className="demo-spots">
      {positions.map((sample, i) => {
        const at = sample / sr;
        const label = t("example.jump", { index: i+1, sample, time: at.toFixed(4) });
        return <button key={sample} type="button" className="mono" aria-pressed={selected === i}
          title={label} aria-label={label} onClick={() => { setSelected(i); seek(at); }}>{at.toFixed(3)} s</button>;
      })}
    </div>
  </details>;
}
