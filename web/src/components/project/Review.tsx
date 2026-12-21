import { useEffect, useRef, useState } from "react";
import { api, notifyProjectsChanged, type Decision, type FixRow, type Project } from "../../api";
import { fmtDate, fmtTime } from "../../format";
import { useT } from "../../i18n";
import type { Transport } from "../../transport";
import { useToast } from "../ui/Toast";
import type { ResultsTransport } from "./useResultsTransport";
import type { Pending } from "./usePending";

type Props = { project: Project; update: (p: Project) => void };

/** Several waiting decisions, sent together so the chain is rebuilt once. */
export function PendingBar({ project, update, pending }: Props & { pending: Pending }) {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState(false);
  const n = pending.changes.length;
  if (!n) return null;
  async function send() {
    setBusy(true);
    try {
      const next = await api.reviewBatch(project.id, project.result?.rev ?? 0, pending.changes);
      notifyProjectsChanged();
      update(next);
    } catch (e) { toast.error(e); } finally { setBusy(false); }
  }
  return (
    <div className="review-actions review-pending" role="status">
      <strong>{t("review.pendingCount", { n })}</strong>
      <div className="review-buttons">
        <button type="button" className="primary" disabled={busy} onClick={send}>{t("review.applyAll", { n })}</button>
        <button type="button" disabled={busy} onClick={pending.clear}>{t("review.cancelAll")}</button>
      </div>
      <div className="muted">{t("review.pendingNote")}</div>
    </div>
  );
}

export function Review({ project, update, rt, row, clear, pending }: Props & {
  rt: ResultsTransport; row: FixRow; clear: () => void; pending?: Pending;
}) {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState(false);
  if (!row.key) return null;
  async function decide(action: Decision) {
    setBusy(true);
    try {
      const next = await api.review(project.id, project.result?.rev ?? 0, row.key!, action);
      if (action === "keep" || action === "apply") {
        notifyProjectsChanged();
        update(next);
      } else {
        rt.mark(row, action === "clear" ? undefined : action);
        if (rt.order === "flag" || rt.order === "listened") clear();
      }
    } catch (e) { toast.error(e); } finally { setBusy(false); }
  }
  return (
    <div className="review-actions">
      <div>
        <strong className="mono">{fmtTime(row.seconds)}</strong> · {t("module." + row.module)}
        {row.channel >= 0 && " · " + t("review.channel", { n: row.channel + 1 })}
      </div>
      {rt.order === "priority" && <div className="muted">
        {row.module === "speech" || row.energy == null
          ? t("review.duration", { ms: ((row.end - row.start) * 1000 / (project.sr ?? 48000)).toFixed(1) })
          : t("review.energy", { energy: row.energy.toPrecision(3) })}
      </div>}
      <div className="review-buttons">
        {(["listened", "flag"] as const).map((k) => (
          <button type="button" key={k} disabled={busy} aria-pressed={row.mark === k}
            onClick={() => decide(row.mark === k ? "clear" : k)}>{t("review." + k)}</button>
        ))}
      </div>
      {row.editable && <>
        <button type="button" disabled={busy} onClick={() => decide(row.kept ? "apply" : "keep")}>
          {t(row.kept ? "review.apply" : "review.keep")}
        </button>
        {pending && <button type="button" disabled={busy} aria-pressed={pending.keys.has(row.key)}
          onClick={() => pending.toggle(row)}>
          {t(pending.keys.has(row.key) ? "review.unqueue" : row.kept ? "review.queueApply" : "review.queueKeep")}
        </button>}
        <div className="muted">{t("review.note")}</div>
      </>}
    </div>
  );
}

export function VersionHistory({ project, update, transport }: Props & { transport?: Transport }) {
  const { lang, t } = useT();
  const toast = useToast();
  const [pending, setPending] = useState("");
  const [busy, setBusy] = useState(false);
  const player = useRef<HTMLAudioElement>();
  const versions = project.versions ?? [];
  useEffect(() => transport?.subscribe(() => {
    if (transport.playing && player.current && !player.current.paused) player.current.pause();
  }), [transport]);
  if (!versions.length) return null;
  const canRestore = ["done", "cancelled", "failed"].includes(project.state);
  async function act(vid: string, remove = false) {
    setBusy(true);
    player.current?.pause();
    try {
      const next = remove ? await api.dropVersion(project.id, vid) : await api.restore(project, vid);
      update(next);
      notifyProjectsChanged();
      setPending("");
    } catch (e) { toast.error(e); } finally { setBusy(false); }
  }
  return (
    <details className="version-history" open={project.state !== "done"}>
      <summary>{t("versions.title", { n: versions.length })}</summary>
      {versions.map((v) => {
        const url = `/api/projects/${project.id}/versions/${v.id}`;
        return (
          <div className="version-row" key={v.id}>
            <strong>{fmtDate(v.created, lang)} · {v.modules.map((m) => t("module." + m)).join(" → ")}</strong>
            <div className="muted">{t("versions.details", { n: v.kept, version: v.engine ?? "—" })}</div>
            <audio controls preload="none" src={url + "/preview"} aria-label={t("versions.preview")}
              onError={() => toast.error(new Error(t("listen.failed")))}
              onPlay={(e) => {
                if (transport?.playing) transport.toggle();
                if (player.current !== e.currentTarget) player.current?.pause();
                player.current = e.currentTarget;
              }} />
            <div className="review-buttons">
              <a href={url + "/download.wav"} download>{t("versions.download")}</a>
              <button type="button" disabled={busy || !canRestore} onClick={() => act(v.id)}>{t("versions.restore")}</button>
              <button type="button" disabled={busy} onClick={() => pending === v.id ? act(v.id, true) : setPending(v.id)}>
                {t(pending === v.id ? "versions.confirm" : "versions.delete")}
              </button>
              {pending === v.id && <button type="button" onClick={() => setPending("")}>{t("common.cancel")}</button>}
            </div>
            <details><summary>{t("versions.settings")}</summary>
              <pre>{JSON.stringify({ ...v.params, models: v.models }, null, 2)}</pre>
            </details>
          </div>
        );
      })}
    </details>
  );
}
