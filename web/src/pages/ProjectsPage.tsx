import { useCallback, useEffect, useMemo, useState } from "react";
import { api, notifyProjectsChanged, type Group, type ModuleInfo, type Project } from "../api";
import { TryExample } from "../components/projects/Example";
import { DropOverlay } from "../components/projects/DropOverlay";
import { ProjectTable } from "../components/projects/ProjectTable";
import { RenameDialog } from "../components/projects/RenameDialog";
import { StatCards } from "../components/projects/StatCards";
import { Topbar } from "../components/shell/Topbar";
import { useToast } from "../components/ui/Toast";
import { fmtBytes } from "../format";
import { handOffFiles } from "../multiUpload";
import { useT } from "../i18n";
import { go } from "../router";
import { filterProjects, groupCounts, sortProjects, type GroupFilter, type Sort } from "../projectFilter";
import { gpuSummary, projectFixCount, stateGroup } from "../status";

const FILTERS: GroupFilter[] = ["all", "done", "busy", "waiting", "failed"];
const SORT_KEY = "afix.projectSort";

function loadSort(): Sort {
  try {
    const s = JSON.parse(localStorage.getItem(SORT_KEY) ?? "null");
    if (s && typeof s.key === "string" && (s.dir === "asc" || s.dir === "desc")) return s;
  } catch { /* default */ }
  return { key: "created", dir: "desc" };
}

export function ProjectsPage() {
  const { t } = useT();
  const toast = useToast();
  const [list, setList] = useState<Project[]>([]);
  const [groups, setGroups] = useState<Group[]>([]);
  const [loaded, setLoaded] = useState(false);
  const [usage, setUsage] = useState({ total: 0, free: 0 });
  const [gpu, setGpu] = useState<ModuleInfo | undefined>();
  const [q, setQ] = useState("");
  const [group, setGroup] = useState<GroupFilter>("all");
  const [sort, setSortState] = useState<Sort>(loadSort);
  const setSort = (s: Sort) => {
    setSortState(s);
    try { localStorage.setItem(SORT_KEY, JSON.stringify(s)); } catch { /* not kept */ }
  };
  const [renaming, setRenaming] = useState<Project | null>(null);
  const [renamingGroup, setRenamingGroup] = useState<Group | null>(null);

  // silent: background polling never toasts, so a down server cannot stack errors every 3 s.
  const load = useCallback(async (silent = false) => {
    try {
      const r = await api.projects();
      setList(r.projects);
      setGroups(r.groups ?? []);
      setUsage({ total: r.total_bytes, free: r.free_bytes });
      setLoaded(true);
    } catch (e) { if (!silent) toast.error(e); }
  }, [toast]);
  useEffect(() => { load(); }, [load]);
  useEffect(() => {
    api.modules().then((r) => setGpu(r.modules.find((m) => m.device === "gpu"))).catch(() => {});
  }, []);
  useEffect(() => {
    if (!list.some((p) => stateGroup(p.state) === "busy")) return;
    const id = setInterval(() => load(true), 3000);
    return () => clearInterval(id);
  }, [list, load]);

  // every upload goes through the New project page; files dropped here are handed over to it
  const startNew = useCallback((files: File[] = []) => { handOffFiles(files); go({ name: "new" }); }, []);

  async function rename(p: Project, name: string) {
    try {
      await api.rename(p.id, name);
      setRenaming(null);
      await load();
      notifyProjectsChanged();
    } catch (e) { toast.error(e); }
  }

  async function renameGroup(g: Group, name: string) {
    try {
      await api.renameGroup(g.id, name);
      setRenamingGroup(null);
      await load();
      notifyProjectsChanged();
    } catch (e) { toast.error(e); }
  }

  async function removeGroup(g: Group) {
    try { await api.removeGroup(g.id); await load(); notifyProjectsChanged(); } catch (e) { toast.error(e); }
  }

  async function remove(p: Project) {
    try { await api.remove(p.id); await load(); notifyProjectsChanged(); } catch (e) { toast.error(e); }
  }

  const counts = useMemo(() => groupCounts(list), [list]);
  const shown = useMemo(() => sortProjects(filterProjects(list, q, group), sort, projectFixCount), [list, q, group, sort]);
  const fixes = useMemo(
    () => list.filter((p) => p.state === "done").reduce((a, p) => a + projectFixCount(p), 0),
    [list],
  );
  const g = gpuSummary(gpu);

  return (
    <>
      <Topbar
        crumbs={[t("nav.projects")]}
        actions={
          <button type="button" className="primary" onClick={() => startNew()}>
            {t("projects.new")}
          </button>
        }
      />
      <DropOverlay onFiles={startNew} label={t("projects.dropNew")} />
      <StatCards
        stats={[
          // a multitrack project counts once, as in the sidebar
          { key: "projects", label: t("projects.stat.projects"), value: list.filter((p) => !p.group_id).length + groups.length },
          { key: "fixes", label: t("projects.stat.fixes"), value: fixes },
          { key: "busy", label: t("projects.stat.busy"), value: counts.busy },
          { key: "gpu", label: t("projects.stat.gpu"), value: t(g.key, g.vars), text: true },
        ]}
      />
      <div className="toolbar">
        <input
          type="search"
          className="search"
          aria-label={t("projects.search")}
          placeholder={t("projects.search")}
          value={q}
          onChange={(e) => setQ(e.target.value)}
        />
        <div className="row">
          {FILTERS.map((f) => (
            <button key={f} type="button" className="chip" aria-pressed={group === f} onClick={() => setGroup(f)}>
              {t(`projects.filter.${f}`)} <span className="mono">{counts[f]}</span>
            </button>
          ))}
        </div>
      </div>
      {loaded && list.length === 0 ? (
        <div className="empty-drop">
          <p className="empty-title">{t("projects.emptyTitle")}</p>
          <p>{t("projects.emptyHint")}</p>
          <button type="button" className="primary" onClick={() => startNew()}>{t("projects.new")}</button>
          <TryExample />
        </div>
      ) : (
        <ProjectTable projects={shown} groups={groups} noMatch={list.length > 0 && shown.length === 0} onRename={setRenaming} onDelete={remove}
                      onRenameGroup={setRenamingGroup} onDeleteGroup={removeGroup}
                      sort={sort} onSort={setSort} />
      )}
      <p className="muted footer-line">{t("projects.usage", { used: fmtBytes(usage.total), free: fmtBytes(usage.free) })}</p>
      {renamingGroup && (
        <RenameDialog initial={renamingGroup.name} onSave={(name) => renameGroup(renamingGroup, name)} onCancel={() => setRenamingGroup(null)} />
      )}
      {renaming && (
        <RenameDialog initial={renaming.name} onSave={(name) => rename(renaming, name)} onCancel={() => setRenaming(null)} />
      )}
    </>
  );
}
