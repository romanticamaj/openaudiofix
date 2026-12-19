import { useCallback, useRef, useState } from "react";
import { api, type Group, type Project } from "../../api";

/** Slow disk scans may finish out of order. Keep the newest successful
 * inventory, including its storage totals, in both project lists. */
export function useProjectList() {
  const [data, setData] = useState({
    projects: [] as Project[], groups: [] as Group[], loaded: false, usage: { total: 0, free: 0 },
  });
  const sequence = useRef({ sent: 0, shown: 0 });
  const refresh = useCallback(async () => {
    const request = ++sequence.current.sent;
    const r = await api.projects();
    if (request <= sequence.current.shown) return;
    sequence.current.shown = request;
    setData({ projects: r.projects, groups: r.groups ?? [], loaded: true,
      usage: { total: r.total_bytes, free: r.free_bytes } });
  }, []);
  return { ...data, refresh };
}
