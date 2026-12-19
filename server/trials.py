"""One temporary, bounded repair per source. It uses the same CPU and GPU queues as the full chain."""
import json
import math

import numpy as np
from fastapi import Request
from pydantic import BaseModel

from openaudiofix import modules, speech
from openaudiofix.algorithms import declick_detect, declip
from openaudiofix.algorithms.wavio import jsonable
from openaudiofix.modules.base import channels_of, run_repair
from . import db, previews
from .errors import ApiError
from .ranges import file_response
from .storage import estimate_bytes, write_text_atomic

CONTEXT = 3
LIMIT = 30


class TrialBody(BaseModel):
    modules: list[str]
    params: dict[str, dict] = {}
    start: float
    end: float


def child(conn, pid):
    row = conn.execute("SELECT id FROM projects WHERE trial_parent=?", (pid,)).fetchone()
    return db.get_project(conn, row[0]) if row else None


def discard(conn, st, pid):
    previous = child(conn, pid)
    if previous:
        tid = previous["id"]
        db.request_cancel(conn, tid)
        db.delete_project(conn, tid)
        st.delete(tid)


def repair(st, project, module, audio, source, progress):
    mid, sr = module.id, project["sr"]
    params = project["params"].get(mid, {})
    parent = project["trial_parent"]
    if mid not in ("glitch", "declip", "speech"):
        return run_repair(module, audio, sr, params, progress, source)

    # The upload is immutable. Calculate decisions once, even for a pre-upgrade project.
    cache = st.pdir(parent) / f"trial-context-{mid}.json"
    if cache.is_file():
        values = json.loads(cache.read_text(encoding="utf-8"))
    else:
        progress(pct=0, message="analysing original")
        full = st.load(st.source_path(parent))
        if mid == "declip":
            values = [declip.estimate_threshold(full[:, i]) for i in range(full.shape[1])]
        elif mid == "glitch":
            values = declick_detect.detect_seams(channels_of(full), sr)
        else:
            values = speech.noise_floor(speech.frame_level(speech.mono(full), sr))
        write_text_atomic(cache, json.dumps(jsonable(values)))
        del full
    if mid == "declip":
        return module.repair(audio, sr, params, progress, thresholds=values)
    if mid == "speech":
        return module.repair(audio, sr, params, progress, floor_db=values)
    seams, grid = values
    offset = project["trial"]["offset"]
    local = {int(pos) - offset: dict(info, za=info["za"] - offset, zb=info["zb"] - offset)
             for pos, info in seams.items() if offset <= int(pos) < offset + len(audio)}
    if grid["L"]:
        grid["residues"] = sorted((r - offset) % grid["L"] for r in grid["residues"])
    return module.repair(audio, sr, params, progress, source=source, detected=(local, grid))


def finish(st, p, progress):
    pid, spec = p["id"], p["trial"]
    start = spec["first"] - spec["offset"]
    sel = slice(start, start + spec["samples"])
    a = st.load(st.source_path(pid))[sel]
    b = st.load(st.stage_path(pid, len(p["modules"]) - 1, p["modules"][-1]))[sel]
    gain = 1 / max(1., float(np.abs(a).max()), float(np.abs(b).max()))
    for i, (name, x) in enumerate((("original", a), ("final", b))):
        progress(pct=i * 50, message="preview " + name)
        previews.encode_preview(lambda l, r: x[l:r], len(x), p["sr"], p["channels"], st.preview_path(pid, name), gain=gain)
    return {"preview_gain_db": 20 * math.log10(gain)}


def describe(p):
    return dict(p["trial"], id=p["id"], state=p["state"], modules=p["modules"], params=p["params"],
                sr=p["sr"], error=p["error"], **(p["result"] or {}))


def mount(app, cx, st, project_or_404, check_chain, disk_full):
    @app.post("/api/projects/{pid}/trial")
    def start(pid: str, body: TrialBody):
        p = project_or_404(pid)
        if p["state"] not in ("ready", "done") or not p["sr"]:
            raise ApiError(409, "invalid_state", "Wait for scanning or processing to finish.")
        ordered, params = check_chain(body)
        sr = p["sr"]
        # An API error may retain this frame. Do not hold source memory maps in
        # the request frame, so a rejected trial cannot lock the upload on Windows.
        length = p.get("samples") or len(st.load(st.source_path(pid)))
        if not (0 <= body.start < body.end <= length / sr + 0.0005 and body.end - body.start <= LIMIT + 1e-9):
            raise ApiError(400, "bad_request", "Choose a section within the recording, up to 30 seconds.")
        a, b = round(sr * body.start), min(length, round(sr * body.end))
        if a >= b:
            raise ApiError(400, "bad_request", "The selection contains no samples.")
        lo, hi = max(0, a - CONTEXT * sr), min(length, b + CONTEXT * sr)
        need = estimate_bytes((hi - lo) / sr, sr, p["channels"], len(ordered))
        if need > st.free_bytes():
            raise disk_full(need)
        conn = cx()
        active = child(conn, pid)
        if active and active["state"] == "processing":
            raise ApiError(409, "busy", "Another trial is running.")
        spec = dict(first=a, samples=b - a, start=a / sr, end=b / sr, offset=lo, context_frames=hi - lo)
        tid = st.create()
        previous = None
        try:
            st.save_source(tid, st.load(st.source_path(pid))[lo:hi])
            with db.immediate(conn):
                if project_or_404(pid)["state"] not in ("ready", "done"):
                    raise ApiError(409, "invalid_state", "The project has changed.")
                previous = child(conn, pid)
                if previous:
                    if previous["state"] == "processing":
                        raise ApiError(409, "busy", "Another trial is running.")
                    db.clear_jobs(conn, previous["id"])
                    conn.execute("DELETE FROM projects WHERE id=?", (previous["id"],))
                db.create_project(conn, tid, p["name"], sr=sr, channels=p["channels"], duration_s=(hi-lo) / sr,
                                  modules=ordered, params=params, trial_parent=pid, trial=spec, state="processing")
                db.enqueue(conn, tid, "repair", modules.get(ordered[0]).device, ordered[0], 0)
        except BaseException:
            st.delete(tid)
            raise
        if previous:
            st.delete(previous["id"])
        return describe(db.get_project(conn, tid))

    def get(pid, tid):
        project_or_404(pid)
        p = child(cx(), pid)
        if not p or p["id"] != tid:
            raise ApiError(404, "file_not_found", "This trial has expired.")
        return p

    @app.get("/api/projects/{pid}/trial/{tid}")
    def status(pid: str, tid: str):
        return describe(get(pid, tid))

    @app.post("/api/projects/{pid}/trial/{tid}/cancel")
    def cancel(pid: str, tid: str):
        get(pid, tid)
        db.request_cancel(cx(), tid)
        return describe(get(pid, tid))

    @app.get("/api/projects/{pid}/trial/{tid}/{src}")
    def play(pid: str, tid: str, src: str, request: Request):
        p = get(pid, tid)
        if p["state"] != "done" or src not in ("original", "final"):
            raise ApiError(404, "file_not_found", "This preview is unavailable.")
        return file_response(request, st.preview_path(tid, src))
