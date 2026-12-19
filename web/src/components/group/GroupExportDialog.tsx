import { type RefObject, useEffect, useRef, useState } from "react";
import { createPortal } from "react-dom";
import { api, type AppSettings, type GroupDetail, type GroupExportResult } from "../../api";
import { useT } from "../../i18n";
import { href } from "../../router";
import { OutputInfo } from "../project/OutputInfo";
import { OutputChoice, peaksOver } from "../project/OutputChoice";
import { useToast } from "../ui/Toast";

const FOCUSABLE = 'a[href], button:not(:disabled), input:not(:disabled), select:not(:disabled), [tabindex="0"]';

/**
 * Export every track of a multitrack project: per-track gain, the repaired files only
 * unless extras are asked for, saved together in a folder named after the project.
 */
export function GroupExportDialog({ group, open, onClose, anchorRef }: {
  group: GroupDetail; open: boolean; onClose: () => void; anchorRef: RefObject<HTMLElement>;
}) {
  const { t } = useT();
  const toast = useToast();
  const [busy, setBusy] = useState(false);
  const [res, setRes] = useState<GroupExportResult | null>(null);
  const [settings, setSettings] = useState<AppSettings | null>(null);
  const [float, setFloat] = useState(true);
  const [extras, setExtras] = useState(false);
  const box = useRef<HTMLDivElement>(null);

  useEffect(() => { setRes(null); }, [float, extras]);
  useEffect(() => {
    if (!open) return;
    let live = true;
    api.settings().then((s) => { if (live) setSettings(s); }, () => { if (live) setSettings(null); });
    return () => { live = false; };
  }, [open]);
  useEffect(() => {
    if (!open) return;
    const back = anchorRef.current;
    box.current?.focus();
    return () => { back?.focus(); };
  }, [open, anchorRef]);
  useEffect(() => {
    if (!open) return;
    const onKey = (e: KeyboardEvent) => {
      if (e.key === "Escape") { onClose(); return; }
      if (e.key !== "Tab" || !box.current) return;
      const f = [...box.current.querySelectorAll<HTMLElement>(FOCUSABLE)];
      if (!f.length) return;
      const first = f[0], last = f[f.length - 1], at = document.activeElement;
      if (e.shiftKey && (at === first || at === box.current)) { e.preventDefault(); last.focus(); }
      else if (!e.shiftKey && at === last) { e.preventDefault(); first.focus(); }
    };
    document.addEventListener("keydown", onKey);
    return () => document.removeEventListener("keydown", onKey);
  }, [open, onClose]);

  if (!open) return null;
  // a track that goes over full scale offers the 32-bit float choice for the set
  const batch = group.kind === "batch";
  const finished = group.tracks.filter((p) => p.state === "done");
  const over = (batch ? finished : group.tracks).find(peaksOver);
  const useFloat = !!over && float;
  const dest = settings?.export_dir ?? null;

  async function go() {
    setBusy(true);
    try {
      const r = await api.exportGroup(group.id, useFloat, extras);
      setRes(r);
      if (r.save_error) toast.error(new Error(r.save_error));
    } catch (e) {
      toast.error(e);
    } finally {
      setBusy(false);
    }
  }
  async function openFolder() {
    try { await api.openGroupExports(group.id); } catch (e) { toast.error(e); }
  }

  return createPortal(
    <div className="dialog-backdrop export-backdrop" onMouseDown={(e) => { if (e.target === e.currentTarget) onClose(); }}>
      <div ref={box} tabIndex={-1} className="export-modal" role="dialog" aria-modal="true" aria-label={t(batch ? "batch.export" : "group.export.title")}>
        <header className="exm-head">
          <div className="exm-title">
            <h2>{t(batch ? "batch.export" : "group.export.title")}</h2>
            <p className="muted" title={group.name}>{batch ? t("batch.progress", { n: finished.length, total: group.tracks.length }) : t("group.export.sub", { name: group.name, n: group.tracks.length })}</p>
          </div>
          <button type="button" className="exm-close" aria-label={t("common.close")} onClick={onClose}>×</button>
        </header>

        <div className="exm-body">
          <section>
            <h3 className="exm-label">{t("export.destination")}</h3>
            <div className="exm-dest">
              <div className="exm-dest-text">
                <div className="exm-dest-path mono" title={dest ?? undefined}>
                  {dest ? t("group.export.folder", { dir: dest, name: group.name }) : t("export.downloadOnly")}
                </div>
                <div className="exm-dest-note muted">
                  {dest ? t("group.export.folderNote") : t("group.export.noFolder")}{" "}
                  <a href={href({ name: "settings" })} onClick={onClose}>{t("group.export.change")}</a>
                </div>
              </div>
            </div>
          </section>

          <p className="muted">{t(batch ? "batch.exportHint" : "export.byTrack")}</p>
          {over ? <section><OutputChoice project={over} float={float} onFloat={setFloat} /></section> : null}

          <section>
            <label className="check-row">
              <input type="checkbox" checked={extras} onChange={(e) => setExtras(e.target.checked)} />
              <span>{t("group.export.extras")}</span>
            </label>
          </section>

          {res ? (
            <section className="exm-result" aria-live="polite">
              <div className="exm-done-text">
                <strong>{t("export.done")}</strong>
                {res.saved.length ? <span className="export-folder">{t("export.savedTo", { n: res.saved.length, folder: res.target ?? "" })}</span> : null}
              </div>
              {res.save_error ? <p className="export-folder err">{res.save_error}</p> : null}
              {batch && !!res.skipped?.length && <p role="status">{t("batch.skipped", { n: res.skipped.length })}</p>}
              {res.tracks.map((tr) => (
                <div key={tr.id} className="exm-track">
                  <div className="exm-track-name">{t(batch ? "batch.fileN" : "group.trackN", { n: (tr.track ?? 0) + 1 })} · {tr.name}
                    {tr.gain_db < 0 ? <span className="muted exm-track-gain"> · {t("group.export.trackGain", { db: Math.abs(tr.gain_db).toFixed(1) })}</span> : null}
                  </div>
                  <OutputInfo project={group.tracks.find((p) => p.id === tr.id)!} float={useFloat} result={tr} />
                  <ul className="exm-files">
                    {tr.files.map((f) => (
                      <li key={f.url}>
                        <span className="exm-kind muted">{t(`export.${f.kind}`)}</span>
                        <a href={f.url} download={f.name}>{f.name}</a>
                      </li>
                    ))}
                  </ul>
                </div>
              ))}
            </section>
          ) : null}
        </div>

        <footer className="exm-foot">
          {res ? <a className="btn" href={res.zip_url} download>{t("export.downloadAll")}</a> : null}
          {res?.can_open_folder && res.saved.length ? <button type="button" onClick={openFolder}>{t("export.openFolder")}</button> : null}
          <span className="spacer" />
          <button type="button" onClick={onClose}>{t("common.close")}</button>
          <button type="button" className="primary exm-go" disabled={busy} onClick={go}>{busy ? t("export.working") : t(batch ? "batch.export" : "group.export.go")}</button>
        </footer>
      </div>
    </div>,
    document.body,
  );
}
