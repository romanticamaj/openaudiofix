import { Fragment, useState } from "react";
import { ModuleIcon } from "../project/ModuleCards";
import type { Group, Project } from "../../api";
import { fmtBytes, fmtDate, fmtRelative, fmtTime } from "../../format";
import { useT } from "../../i18n";
import { go } from "../../router";
import { fmtDuration, overall } from "../../progress";
import type { Sort, SortKey } from "../../projectFilter";
import { groupState, projectFixCount } from "../../status";
import { Badge } from "../ui/Badge";
import { Menu } from "../ui/Menu";
import { Sparkline } from "../ui/Sparkline";


function subline(p: Project): string {
  const parts: string[] = [];
  if (p.codec) parts.push(p.codec);
  if (p.sr) parts.push(`${+(p.sr / 1000).toFixed(1)} kHz`);
  if (p.channels) parts.push(`${p.channels} ch`);
  return parts.join(" · ");
}

function BusyBar({ p }: { p: Project }) {
  // The list carries the jobs of busy projects; without them (an older server) the bar is indeterminate.
  const known = (p.jobs ?? []).length > 0;
  const o = overall(p);
  return (
    <>
      <div className="bar thin" aria-hidden="true">
        <i className={known ? undefined : "indeterminate"} style={known ? { width: `${Math.max(2, o.pct)}%` } : undefined} />
      </div>
      {known ? (
        <span className="muted mono busy-pct">
          {Math.floor(o.pct)}%{o.remaining != null ? ` · ${fmtDuration(o.remaining)}` : ""}
        </span>
      ) : null}
    </>
  );
}

function RowMenu({ onRename, onDelete }: { onRename: () => void; onDelete: () => void }) {
  const { t } = useT();
  const [confirm, setConfirm] = useState(false);
  return (
    <Menu
      label={t("projects.actions")}
      onOpenChange={(open) => { if (!open) setConfirm(false); }}
      items={[
        { label: t("projects.rename"), onSelect: onRename },
        {
          label: confirm ? t("projects.confirmDelete") : t("projects.delete"),
          danger: true,
          keepOpen: !confirm,
          onSelect: () => { if (confirm) onDelete(); else setConfirm(true); },
        },
      ]}
    />
  );
}

function Th({ k, label, sort, onSort }: { k: SortKey; label: string; sort?: Sort; onSort?: (s: Sort) => void }) {
  if (!onSort || !sort) return <th>{label}</th>;
  const on = sort.key === k;
  // numbers and dates start biggest/newest first, names and states A to Z
  const first = k === "name" || k === "state" ? "asc" : "desc";
  const next = on ? (sort.dir === "asc" ? "desc" : "asc") : first;
  return (
    <th aria-sort={on ? (sort.dir === "asc" ? "ascending" : "descending") : "none"}>
      <button type="button" className={on ? "th-sort on" : "th-sort"} onClick={() => onSort({ key: k, dir: next })}>
        {label}<span className="th-arrow" aria-hidden="true">{on ? (sort.dir === "asc" ? "\u25B2" : "\u25BC") : "\u2195"}</span>
      </button>
    </th>
  );
}

/** The table's rows in order: a single project, or a multitrack group at the place of its first shown track. */
type Row = { kind: "one"; p: Project } | { kind: "group"; g: Group; tracks: Project[] };

export function tableRows(projects: Project[], groups: Group[]): Row[] {
  const byId = new Map(groups.map((g) => [g.id, g]));
  const rows: Row[] = [];
  const seen = new Map<string, Project[]>();
  for (const p of projects) {
    const g = p.group_id ? byId.get(p.group_id) : undefined;
    if (!g) { rows.push({ kind: "one", p }); continue; }
    const have = seen.get(g.id);
    if (have) { have.push(p); continue; }
    const tracks = [p];
    seen.set(g.id, tracks);
    rows.push({ kind: "group", g, tracks });
  }
  for (const r of rows) if (r.kind === "group") r.tracks.sort((a, b) => (a.track ?? 0) - (b.track ?? 0));
  return rows;
}

function GroupBusyBar({ tracks }: { tracks: Project[] }) {
  const each = (p: Project) => (p.state === "done" ? 100 : p.state === "scanning" || p.state === "processing" ? overall(p).pct : 0);
  const pct = tracks.reduce((a, p) => a + each(p), 0) / Math.max(1, tracks.length);
  return (
    <>
      <div className="bar thin" aria-hidden="true"><i style={{ width: `${Math.max(2, pct)}%` }} /></div>
      <span className="muted mono busy-pct">{Math.floor(pct)}%</span>
    </>
  );
}

function Mods({ ids }: { ids: string[] }) {
  const { t } = useT();
  return (
    <div className="pmods">
      {ids.map((m) => (
        <span key={m} className="pmod">
          <ModuleIcon id={m} small />{t(`module.${m}`)}
        </span>
      ))}
      {ids.length ? null : <span className="muted">—</span>}
    </div>
  );
}

export function ProjectTable({ projects, groups = [], noMatch, onRename, onDelete, onRenameGroup, onDeleteGroup, sort, onSort }: {
  projects: Project[]; groups?: Group[]; noMatch?: boolean;
  onRename: (p: Project) => void; onDelete: (p: Project) => void;
  onRenameGroup?: (g: Group) => void; onDeleteGroup?: (g: Group) => void; sort?: Sort; onSort?: (s: Sort) => void;
}) {
  const { t, lang } = useT();
  const now = Date.now();
  const cols = 10;
  const [open, setOpen] = useState<Record<string, boolean>>({});

  const row = (p: Project, nested = false) => (
    <tr
      key={p.id}
      className={nested ? "prow nested" : "prow"}
      tabIndex={0}
      onClick={() => go({ name: "project", id: p.id })}
      onKeyDown={(e) => { if (e.key === "Enter" && e.target === e.currentTarget) go({ name: "project", id: p.id }); }}
    >
      <td>
        <div className="pname" title={p.name}>{p.name}</div>
        <div className="psub">{nested ? `${t("group.trackN", { n: (p.track ?? 0) + 1 })} · ` : ""}{subline(p)}</div>
      </td>
      <td><Sparkline projectId={p.id} enabled={p.state === "done"} /></td>
      <td>
        <Badge state={p.state} />
        {(p.state === "scanning" || p.state === "processing") && <BusyBar p={p} />}
      </td>
      <td><Mods ids={p.modules ?? []} /></td>
      <td className="mono">{p.duration_s != null ? fmtTime(p.duration_s) : "–"}</td>
      <td className="mono">{p.state === "done" ? projectFixCount(p) : "—"}</td>
      <td className="mono" title={p.run_s && p.duration_s ? t("inspector.speedValue", { x: (p.duration_s / p.run_s).toFixed(1) }) : undefined}>
        {p.run_s != null ? fmtDuration(p.run_s) : "—"}
      </td>
      <td className="mono">{p.size_bytes ? fmtBytes(p.size_bytes) : "—"}</td>
      <td title={fmtDate(p.created, lang)}>{fmtRelative(p.created, now, lang)}</td>
      <td className="pmenu" onClick={(e) => e.stopPropagation()}>
        <RowMenu onRename={() => onRename(p)} onDelete={() => onDelete(p)} />
      </td>
    </tr>
  );

  const groupRow = (g: Group, tracks: Project[]) => {
    const state = groupState(tracks);
    const allDone = state === "done";
    const dur = g.kind === "batch" ? tracks.reduce((n, p) => n + (p.duration_s ?? 0), 0) : Math.max(...tracks.map((p) => p.duration_s ?? 0));
    const run = tracks.reduce((a, p) => a + (p.run_s ?? 0), 0);
    const size = tracks.reduce((a, p) => a + (p.size_bytes ?? 0), g.mix_bytes ?? 0);
    const expanded = !!open[g.id];
    return (
      <Fragment key={`g-${g.id}`}>
        <tr className="prow group-row" tabIndex={0}
            onClick={() => go({ name: "group", id: g.id })}
            onKeyDown={(e) => { if (e.key === "Enter" && e.target === e.currentTarget) go({ name: "group", id: g.id }); }}>
          <td>
            <div className="pname-row">
              <button type="button" className="row-caret" aria-expanded={expanded}
                      aria-label={t(expanded ? "group.collapse" : "group.expand", { name: g.name })}
                      onClick={(e) => { e.stopPropagation(); setOpen((o) => ({ ...o, [g.id]: !expanded })); }}>
                <span aria-hidden="true">{expanded ? "\u25BE" : "\u25B8"}</span>
              </button>
              <div className="pname-text">
                <div className="pname" title={g.name}><span className="group-tag">{t(g.kind === "batch" ? "batch.tag" : "group.tag")}</span>{g.name}</div>
                <div className="psub">{t(g.kind === "batch" ? "batch.files" : "group.tracks", { n: tracks.length })}</div>
              </div>
            </div>
          </td>
          <td><span className="muted">—</span></td>
          <td>
            <Badge state={state} />
            {(state === "scanning" || state === "processing") && <GroupBusyBar tracks={tracks} />}
          </td>
          <td><Mods ids={[...new Set(tracks.flatMap((p) => p.modules ?? []))]} /></td>
          <td className="mono">{dur ? fmtTime(dur) : "–"}</td>
          <td className="mono">{allDone ? tracks.reduce((a, p) => a + projectFixCount(p), 0) : "—"}</td>
          <td className="mono">{allDone && run ? fmtDuration(run) : "—"}</td>
          <td className="mono">{size ? fmtBytes(size) : "—"}</td>
          <td title={fmtDate(g.created, lang)}>{fmtRelative(g.created, now, lang)}</td>
          <td className="pmenu" onClick={(e) => e.stopPropagation()}>
            {onRenameGroup && onDeleteGroup ? <RowMenu onRename={() => onRenameGroup(g)} onDelete={() => onDeleteGroup(g)} /> : null}
          </td>
        </tr>
        {expanded ? tracks.map((p) => row(p, true)) : null}
      </Fragment>
    );
  };
  return (
    <div className="table-wrap">
      <table className="ptable">
        <thead>
          <tr>
            <Th k="name" label={t("projects.name")} sort={sort} onSort={onSort} />
            <th>{t("projects.col.waveform")}</th>
            <Th k="state" label={t("projects.state")} sort={sort} onSort={onSort} />
            <th>{t("projects.col.modules")}</th>
            <Th k="duration" label={t("projects.duration")} sort={sort} onSort={onSort} />
            <Th k="fixes" label={t("projects.col.fixes")} sort={sort} onSort={onSort} />
            <Th k="run" label={t("projects.col.run")} sort={sort} onSort={onSort} />
            <Th k="size" label={t("projects.col.size")} sort={sort} onSort={onSort} />
            <Th k="created" label={t("projects.created")} sort={sort} onSort={onSort} />
            <th aria-hidden="true" />
          </tr>
        </thead>
        <tbody>
          {noMatch && (
            <tr><td colSpan={cols} className="muted">{t("projects.noMatch")}</td></tr>
          )}
          {tableRows(projects, groups).map((r) => (r.kind === "one" ? row(r.p) : groupRow(r.g, r.tracks)))}
        </tbody>
      </table>
    </div>
  );
}
