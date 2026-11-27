// web/src/multiUpload.ts: several files dropped at once become one multitrack project.
import { upload, type Project, type UploadInto } from "./api";

const EXT = /\.[a-z0-9]{1,5}$/i;
const EDGE = /^[\s._\-–—()[\]]+|[\s._\-–—([]+$/g;

/** The name the files share at the start ("Ep12_host.wav", "Ep12_guest.wav" -> "Ep12"); null when too short. */
export function commonName(names: string[]): string | null {
  const stems = names.map((n) => n.replace(EXT, ""));
  if (stems.length < 2) return null;
  let pre = stems[0];
  for (const s of stems.slice(1)) {
    let i = 0;
    while (i < pre.length && i < s.length && pre[i].toLowerCase() === s[i].toLowerCase()) i++;
    pre = pre.slice(0, i);
  }
  pre = pre.replace(EDGE, "");
  return pre.length >= 3 ? pre : null;
}

export type UploadStep = { name: string; index: number; total: number; pct: number };
export type UploadAllResult = { group: string | null; projects: Project[]; failed: { name: string; error: unknown }[] };

/**
 * Upload the files one after another into one group. The first upload that succeeds creates the group
 * (`groupName`); the rest join it. A failed file does not stop the others.
 */
export async function uploadAll(files: File[], groupName: string, onStep: (s: UploadStep) => void,
                                into: UploadInto = {}): Promise<UploadAllResult> {
  let group = into.group ?? null;
  const projects: Project[] = [];
  const failed: UploadAllResult["failed"] = [];
  for (const [index, f] of files.entries()) {
    onStep({ name: f.name, index, total: files.length, pct: 0 });
    try {
      const p = await upload(f, (pct) => onStep({ name: f.name, index, total: files.length, pct }),
                             group ? { group } : { groupName });
      group = group ?? p.group_id ?? null;
      projects.push(p);
    } catch (error) {
      failed.push({ name: f.name, error });
    }
  }
  return { group, projects, failed };
}

let handed: File[] = [];
/** Files dropped on another page, picked up once by the New project page (not kept in the URL). */
export function handOffFiles(files: File[]): void { handed = files; }
export function takeHandedFiles(): File[] { const f = handed; handed = []; return f; }
