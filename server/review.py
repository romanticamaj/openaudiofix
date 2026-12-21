"""Non-destructive review. A decision is scoped to one step, channel and half-open sample range."""
from __future__ import annotations

import json
import time
from dataclasses import asdict
from typing import Literal

import numpy as np
from fastapi import Request
from pydantic import BaseModel, Field

from openaudiofix.errors import StageCheckError
from . import db
from .errors import ApiError
from .ranges import file_response
from .storage import write_text_atomic


def identity(mid, fix):
    return f"{mid}:{fix.channel}:{fix.start}:{fix.end}:{fix.kind}"


def energy(before, after, f):
    """Sum of squared differences, without allocating a whole long silence as a temporary."""
    ch = slice(None) if f.channel < 0 else f.channel
    total = 0.
    for i in range(f.start, f.end, 65536):
        stop = min(f.end, i + 65536)
        delta = before[i:stop, ch] - after[i:stop, ch]
        total += float(np.sum(delta * delta))
    return total


def review_stage(st, project, seq, module, before, result):
    """Store ranking data apart from engine notes. Recompute later steps from this reviewed result."""
    pid, mid = project["id"], module.id
    review = project.get("review") or {}
    kept = {k for k, v in review.items() if v.get("kept") and k.startswith(mid + ":")}
    remaining, rows, labels = [], [], []
    original_labels = result.notes.get("labels") or []
    for i, f in enumerate(result.fixes):
        key = identity(mid, f)
        editable = not module.whole_file
        row = dict(asdict(f), key=key, editable=editable,
                   energy=energy(before, result.audio, f) if editable else None)
        rows.append(row)
        if key in kept and editable:
            channel = slice(None) if f.channel < 0 else f.channel
            result.audio[f.start:f.end, channel] = before[f.start:f.end, channel]
            kept.remove(key)
        else:
            remaining.append(f)
            if i < len(original_labels):
                labels.append(original_labels[i])
    if kept:
        raise StageCheckError("A reviewed region moved after an earlier change. Restore the previous version and review again.")
    if len(remaining) != len(rows):
        result.fixes = remaining
        result.notes["kept"] = len(rows) - len(remaining)
        if mid == "declip":
            peak = float(np.max(np.abs(result.audio), initial=0))
            gain = -20 * np.log10(peak) if peak > 1 else 0.
            result.notes.update(n_runs=len(remaining), peak=round(peak, 6), suggested_gain_db=round(gain, 2))
        if mid == "speech":
            result.notes.update(labels=labels, n_removed=len(remaining),
                                removed_s=round(sum(f.end - f.start for f in remaining) / project["sr"], 2))
    path = st.out_dir(pid) / "fixes" / f"{seq}_{mid}.review.json"
    write_text_atomic(path, json.dumps(rows, ensure_ascii=False))


def rows(st, project):
    pid = project["id"]
    review = project.get("review") or {}
    fs = st.for_project(project)
    out = []
    for i, mid in enumerate(project.get("modules") or []):
        root = fs.out_dir(pid) / "fixes"
        path = root / f"{i}_{mid}.review.json"
        if path.exists():
            entries = json.loads(path.read_text(encoding="utf-8"))
        elif (root / f"{i}_{mid}.json").exists():  # first open of a pre-review project
            fx, _ = fs.load_fixes(pid, i, mid)
            entries = [dict(asdict(f), key=identity(mid, f), editable=mid != "denoise", energy=None) for f in fx]
        else:
            continue
        out.extend(dict(row, module=mid, seconds=round(row["start"] / project["sr"], 4),
                        **review.get(row["key"], {})) for row in entries)
    return sorted(out, key=lambda r: r["start"])


class Decision(BaseModel):
    rev: float
    key: str
    action: str


class Change(BaseModel):
    key: str
    action: Literal["keep", "apply"]


class Batch(BaseModel):
    rev: float
    changes: list[Change] = Field(min_length=1, max_length=5000)


class Restore(BaseModel):
    run_id: str | None = None


def mount(app, cx, st, project_or_404, project_out, check_run, apply_run, write_exports):
    @app.patch("/api/projects/{pid}/review")
    def decide(pid: str, body: Decision):
        conn = cx()
        with db.immediate(conn):
            p = project_or_404(pid)
            if p["state"] != "done" or (p.get("result") or {}).get("rev", 0) != body.rev:
                raise ApiError(409, "stale_review", "The active version has changed.")
            row = next((r for r in rows(st, p) if r["key"] == body.key), None)
            if not row or body.action not in ("keep", "apply", "listened", "flag", "clear"):
                raise ApiError(400, "bad_request", "Choose a current repair and review action.")
            review = dict(p.get("review") or {})
            item = dict(review.get(body.key) or {})
            render = body.action in ("keep", "apply")
            if render:
                if not row["editable"] or bool(item.get("kept")) == (body.action == "keep"):
                    raise ApiError(400, "bad_request", "This edit is unavailable for this row.")
                if body.action == "keep":
                    item["kept"] = True
                else:
                    item.pop("kept")
            elif body.action == "clear":
                item.pop("mark", None)
            else:
                item["mark"] = body.action
            if item:
                review[body.key] = item
            else:
                review.pop(body.key, None)
            if render:
                ordered, params = check_run(p)
                apply_run(conn, p, ordered, params, review=review)
            else:
                db.update_project(conn, pid, review=review)
        return project_out(pid)

    @app.patch("/api/projects/{pid}/review/batch")
    def decide_many(pid: str, body: Batch):
        """All or nothing: every change is checked against one revision, then a single run rebuilds the chain."""
        conn = cx()
        with db.immediate(conn):
            p = project_or_404(pid)
            if p["state"] != "done" or (p.get("result") or {}).get("rev", 0) != body.rev:
                raise ApiError(409, "stale_review", "The active version has changed.")
            table = {r["key"]: r for r in rows(st, p)}
            review = dict(p.get("review") or {})
            seen = set()
            for change in body.changes:
                row = table.get(change.key)
                item = dict(review.get(change.key) or {})
                keep = change.action == "keep"
                if not row or change.key in seen or not row["editable"] or bool(item.get("kept")) == keep:
                    raise ApiError(400, "bad_request", "Choose current repairs, each with one new decision.")
                seen.add(change.key)
                if keep:
                    item["kept"] = True
                else:
                    item.pop("kept")
                if item:
                    review[change.key] = item
                else:
                    review.pop(change.key, None)
            ordered, params = check_run(p)
            apply_run(conn, p, ordered, params, review=review)
        return project_out(pid)

    def past(pid, vid):
        p = project_or_404(pid)
        previous = db.version(cx(), pid, vid)
        if not previous:
            raise ApiError(404, "file_not_found", "That version is no longer available.")
        return dict(p, **previous, state="done", error=None)

    @app.get("/api/projects/{pid}/versions/{vid}/preview")
    def preview(pid: str, vid: str, request: Request):
        p = past(pid, vid)
        path = st.for_project(p).preview_path(pid, "s" + str(len(p["modules"]) - 1))
        if not path.is_file():
            raise ApiError(404, "file_not_found", "Missing preview.")
        return file_response(request, path)

    @app.get("/api/projects/{pid}/versions/{vid}/download.wav")
    def download(pid: str, vid: str, request: Request):
        p = past(pid, vid)
        # The main WAV can still be recovered when old cleanup removed a speech input.
        files, _ = write_exports(p, True, extras=False, master_only=True)
        path = st.for_project(p).out_dir(pid) / "exports" / files[0]["name"]
        return file_response(request, path, download_name=f"{path.stem}_{vid}.wav")

    @app.post("/api/projects/{pid}/versions/{vid}/restore")
    def restore(pid: str, vid: str, body: Restore):
        conn = cx()
        with db.immediate(conn):
            current = project_or_404(pid)
            if current["state"] not in ("cancelled", "failed", "done") or current["run_id"] != body.run_id:
                raise ApiError(409, "stale_review", "Wait for the current repair or reload.")
            p = past(pid, vid)
            if not st.for_project(p).stage_path(pid, len(p["modules"]) - 1, p["modules"][-1]).is_file():
                raise ApiError(409, "invalid_state", "The selected version is missing its final audio.")
            db.archive(conn, current)
            db.drop_version(conn, pid, vid)
            db.restore_jobs(conn, pid, p["jobs"])
            res = dict(p["result"], rev=time.time())
            res.setdefault("completed", p["result"].get("rev", 0))
            db.update_project(conn, pid, state="done", error=None, run_id=p["run_id"], modules=p["modules"],
                              params=p["params"], review=p["review"], result=res)
        if current["state"] != "done" and current.get("run_id"):
            st.for_project(current).drop_outputs(pid)
        return project_out(pid)

    @app.delete("/api/projects/{pid}/versions/{vid}")
    def remove(pid: str, vid: str):
        with db.immediate(cx()):
            p = past(pid, vid)
            db.drop_version(cx(), pid, vid)
        st.for_project(p).drop_outputs(pid)
        return project_out(pid)
