import { useCallback, useEffect, useRef, useState } from "react";
import { api, notifyProjectsChanged, upload, type Project } from "../api";
import { TryExample } from "../components/projects/Example";
import { DropOverlay } from "../components/projects/DropOverlay";
import { Topbar } from "../components/shell/Topbar";
import { useToast } from "../components/ui/Toast";
import { fmtBytes } from "../format";
import { useT } from "../i18n";
import { commonName, takeHandedFiles } from "../multiUpload";
import { go } from "../router";
import { ApiError } from "../api";

type Row = {
  key: number; file: File; status: "queued" | "uploading" | "done" | "failed";
  pct: number; project?: Project; error?: string;
};

const ACCEPT = "audio/*,video/*,.wav,.flac,.mp3,.m4a,.mp4,.mkv,.mov";

/**
 * Start a project (OAF-9): one file, or one file per microphone. Each file uploads as soon as it is added, one at a
 * time, as a plain project; Next opens it, or for several files first puts them together as one multitrack project.
 */
export function NewProjectPage() {
  const { t } = useT();
  const toast = useToast();
  const [rows, setRows] = useState<Row[]>([]);
  const [name, setName] = useState("");
  const [batch, setBatch] = useState(false);
  const [named, setNamed] = useState(false); // the person typed a name: stop following the file names
  const [going, setGoing] = useState(false);
  const seq = useRef(0);
  const alive = useRef(true);
  const fileInput = useRef<HTMLInputElement>(null);

  const add = useCallback((files: File[]) => {
    if (!files.length) return;
    setRows((r) => [...r, ...files.map((file) => ({ key: ++seq.current, file, status: "queued" as const, pct: 0 }))]);
  }, []);
  const patch = (key: number, p: Partial<Row>) => setRows((r) => r.map((x) => (x.key === key ? { ...x, ...p } : x)));

  useEffect(() => {
    alive.current = true;
    add(takeHandedFiles()); // dropped on the Projects page
    return () => { alive.current = false; };
  }, [add]);

  // one upload at a time, in the order added
  const uploading = rows.some((r) => r.status === "uploading");
  const next = rows.find((r) => r.status === "queued");
  useEffect(() => {
    if (uploading || !next) return;
    const { key, file } = next;
    patch(key, { status: "uploading", pct: 0, error: undefined });
    upload(file, (pct) => { if (alive.current) patch(key, { pct }); })
      .then((project) => {
        notifyProjectsChanged();
        if (alive.current) patch(key, { status: "done", pct: 100, project });
      })
      .catch((e) => {
        if (!alive.current) return;
        const msg = e instanceof ApiError ? (t(`error.${e.code}`) !== `error.${e.code}` ? t(`error.${e.code}`) : e.message) : String(e);
        patch(key, { status: "failed", error: msg });
      });
  }, [uploading, next, t]);

  // closing the tab mid-upload loses the file being sent
  const pending = rows.some((r) => r.status === "uploading" || r.status === "queued");
  useEffect(() => {
    if (!pending) return;
    const warn = (e: BeforeUnloadEvent) => { e.preventDefault(); e.returnValue = ""; };
    addEventListener("beforeunload", warn);
    return () => removeEventListener("beforeunload", warn);
  }, [pending]);

  const done = rows.filter((r) => r.status === "done" && r.project);
  const multi = rows.filter((r) => r.status !== "failed").length > 1 || done.length > 1;
  const suggested = commonName(rows.map((r) => r.file.name)) ?? t("group.defaultName", { date: new Date().toLocaleDateString() });
  const groupName = named ? name : suggested;

  async function remove(r: Row) {
    if (r.project) {
      try { await api.remove(r.project.id); notifyProjectsChanged(); } catch (e) { toast.error(e); return; }
    }
    setRows((l) => l.filter((x) => x.key !== r.key));
  }

  async function goOn() {
    if (done.length === 1) { go({ name: "project", id: done[0].project!.id }); return; }
    setGoing(true);
    try {
      const ids = done.map((r) => r.project!.id);
      const g = batch ? await api.createGroup(groupName.trim(), ids, "batch") : await api.createGroup(groupName.trim(), ids);
      notifyProjectsChanged();
      go({ name: "group", id: g.id });
    } catch (e) { toast.error(e); if (alive.current) setGoing(false); }
  }

  const canGo = done.length > 0 && !pending && !going && (done.length === 1 || groupName.trim().length > 0);
  const choose = () => fileInput.current?.click();
  const back = <a key="back" href="#/">{t("nav.projects")}</a>;

  return (
    <>
      <Topbar crumbs={[back, t("newp.title")]} />
      <input ref={fileInput} type="file" hidden multiple data-testid="file-input" accept={ACCEPT}
             onChange={(e) => { add(Array.from(e.target.files ?? [])); e.target.value = ""; }} />
      <DropOverlay onFiles={add} />
      <div className="newp">
        {rows.length === 0 ? (
          <>
            <button type="button" className="newp-zone" onClick={choose}>
              <span className="newp-ic" aria-hidden="true">
                <svg viewBox="0 0 24 24" width="28" height="28" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round">
                  <path d="M12 16V4m0 0-4.5 4.5M12 4l4.5 4.5" /><path d="M4 15v3a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2v-3" />
                </svg>
              </span>
              <strong className="newp-zone-title">{t("newp.drop")}</strong>
              <span className="newp-zone-sub">{t("newp.dropSub")}</span>
              <span className="newp-choose">{t("newp.choose")}</span>
              <span className="newp-formats">{t("newp.formats")}</span>
            </button>
            <TryExample />
          </>
        ) : (
          <>
            {multi && <div className="ws-seg import-mode" role="group" aria-label={t("batch.mode")}>
              <button type="button" aria-pressed={!batch} onClick={() => setBatch(false)}>{t("batch.tracks")}</button>
              <button type="button" aria-pressed={batch} onClick={() => setBatch(true)}>{t("batch.title")}</button>
            </div>}
            <div className="newp-head">
              <div>
                <h2 className="newp-summary">
                  {multi ? t(batch ? "batch.files" : "newp.summaryMulti", { n: rows.filter((r) => r.status !== "failed").length }) : t("newp.summaryOne")}
                </h2>
                <p className="muted newp-summary-sub">{multi ? t(batch ? "batch.hint" : "newp.multiHint") : t("newp.oneHint")}</p>
              </div>
              {multi && (
                <label className="newp-name">
                  <span>{t(batch ? "batch.name" : "newp.name")}</span>
                  <input className="rename-input" value={groupName} maxLength={200}
                         onChange={(e) => { setNamed(true); setName(e.target.value); }} />
                </label>
              )}
            </div>
            <ol className="newp-list" aria-label={t("newp.files")}>
              {rows.map((r, i) => (
                <li key={r.key} className={`newp-row ${r.status}`}>
                  <span className="track-num mono" aria-hidden="true">{i + 1}</span>
                  <div className="newp-file">
                    <span className="newp-fname" title={r.file.name}>{r.file.name}</span>
                    <span className="psub">{fmtBytes(r.file.size)}</span>
                  </div>
                  <div className="newp-state">
                    {r.status === "uploading" && (<>
                      <span className="bar" role="progressbar" aria-label={t("newp.progress", { name: r.file.name })}
                            aria-valuemin={0} aria-valuemax={100} aria-valuenow={r.pct}><i style={{ width: `${r.pct}%` }} /></span>
                      <span className="muted mono newp-pct">{r.pct}%</span>
                    </>)}
                    {r.status === "queued" && <span className="muted">{t("newp.queued")}</span>}
                    {r.status === "done" && <span className="newp-ok">✓ {t("newp.uploaded")}</span>}
                    {r.status === "failed" && (<>
                      <span className="error newp-err" title={r.error}>{r.error}</span>
                      <button type="button" onClick={() => patch(r.key, { status: "queued", pct: 0 })}>{t("newp.retry")}</button>
                    </>)}
                  </div>
                  {r.status !== "uploading" ? (
                    <button type="button" className="newp-remove" aria-label={t("newp.remove", { name: r.file.name })}
                            onClick={() => void remove(r)}>✕</button>
                  ) : <span className="newp-remove" aria-hidden="true" />}
                </li>
              ))}
            </ol>
            <button type="button" className="track-add" onClick={choose}>
              + {t("newp.addMore")}<span className="muted"> · {t("newp.addMoreHint")}</span>
            </button>
          </>
        )}
        <div className="newp-foot">
          <span className="muted">{pending ? t("newp.waiting") : done.length ? t("newp.ready") : ""}</span>
          <button type="button" className="primary" disabled={!canGo} onClick={() => void goOn()}>{t("newp.next")} →</button>
        </div>
      </div>
    </>
  );
}
