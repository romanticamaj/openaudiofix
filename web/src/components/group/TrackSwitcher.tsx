import { useEffect } from "react";
import type { GroupDetail } from "../../api";
import { useT } from "../../i18n";
import { href } from "../../router";
import type { Transport } from "../../transport";

const key = (gid: string) => `afix.trackTime.${gid}`;

export function readTrackTime(gid: string): number | null {
  try {
    const v = Number(sessionStorage.getItem(key(gid)));
    return Number.isFinite(v) && v > 0 ? v : null;
  } catch { return null; }
}

function writeTrackTime(gid: string, t: number) {
  try { sessionStorage.setItem(key(gid), String(Math.round(t * 100) / 100)); } catch { /* not kept */ }
}

/**
 * The tracks of one group share a playhead: opening another track starts where the last one was, so the same
 * moment can be compared across microphones.
 */
export function useSharedPlayhead(gid: string | null | undefined, tp: Transport) {
  useEffect(() => {
    if (!gid) return;
    const start = readTrackTime(gid);
    if (start != null) tp.seek(start);
    let last = start ?? 0;
    return tp.subscribe(() => {
      if (Math.abs(tp.t - last) < 0.25) return;
      last = tp.t;
      writeTrackTime(gid, tp.t);
    });
  }, [gid, tp]);
}

/** One button per track of the group; the current one is marked. */
export function TrackSwitcher({ group, current }: { group: GroupDetail; current: string }) {
  const { t } = useT();
  return (
    <nav className="track-switch" aria-label={t("group.tracksLabel")}>
      {group.tracks.map((p) => (
        <a key={p.id} href={href({ name: "project", id: p.id })} aria-current={p.id === current ? "page" : undefined}
           title={p.name}>
          <span className="mono">{(p.track ?? 0) + 1}</span>
          <span className="track-switch-name">{p.name}</span>
        </a>
      ))}
    </nav>
  );
}
