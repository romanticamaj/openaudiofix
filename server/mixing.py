"""Microphone alignment, bounded previews and independent, queued mix exports."""
import io
import json
import math
import re
import shutil
import zipfile
from contextlib import ExitStack
from typing import Literal

import numpy as np
import soundfile as sf
from fastapi import Request, Response
from pydantic import BaseModel, ConfigDict, Field

from openaudiofix import __version__, mix, sync
from openaudiofix.errors import InputError
from . import db, delivery, mix_markers
from .errors import ApiError
from .ranges import content_disposition, file_response
from .storage import write_text_atomic


class Control(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)
    id: str
    offset_s: float = Field(default=0, ge=-300, le=300)
    drift_ppm: float = Field(default=0, ge=-sync.MAX_PPM, le=sync.MAX_PPM)
    gain_db: float = Field(default=0, ge=-60, le=12)
    mute: bool = False
    solo: bool = False
    invert: bool = False
    bleed_db: float = Field(default=0, ge=0, le=18)
    # None follows the mix-wide choice. A microphone that needs no repair can stay original.
    source: Literal["original", "processed"] | None = None


class Settings(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)
    source: Literal["original", "processed"] = "original"
    tracks: list[Control]


class Export(Settings):
    stems: bool = True


class Selection(Settings):
    start_s: float = Field(default=0, ge=0)
    duration_s: float = Field(default=15, gt=0, le=30)


def _jobs(conn, gid):
    ids = conn.execute("SELECT id FROM projects WHERE mix_group=? ORDER BY created DESC", (gid,)).fetchall()
    return [p for row in ids if (p := db.get_project(conn, row[0]))]


def discard(conn, st, gid):
    """Removing any member invalidates its copies, including those embedded in a mix."""
    for p in _jobs(conn, gid):
        db.request_cancel(conn, p["id"])
        db.delete_project(conn, p["id"])
        st.delete(p["id"])
    conn.execute("DELETE FROM mixers WHERE gid=?", (gid,))


def sources(settings, n=None):
    """The audio each microphone uses: its own choice, or the mix-wide one."""
    chosen = [t.get("source") or settings["source"] for t in settings["tracks"]]
    return chosen if n is None else (chosen + [settings["source"]] * n)[:n]


def _signature(members, source):
    """`source` is one name for every member, or one per member."""
    each = [source] * len(members) if isinstance(source, str) else source

    def revision(project):
        # Restoring a run renews the review token, not the actual audio.
        result = project.get("result") or {}
        return result.get("completed", result.get("rev", 0))

    return [dict(id=p["id"], sr=p.get("sr"), samples=p.get("samples"),
                 rev=revision(p) if source == "processed" else None,
                 run=p.get("run_id") if source == "processed" else None) for p, source in zip(members, each)]


def _fresh(request, members):
    each = sources(request["settings"], len(members))
    return all(p["state"] == "done" for p, source in zip(members, each) if source == "processed") and (
        request["inputs"] == _signature(members, each))


def _source(st, track, source):
    pid = track["id"]
    if source == "original":
        return st.load(st.source_path(pid))
    chain = track["modules"]
    return st.load(st.for_project(track).stage_path(pid, len(chain)-1, chain[-1]))


def _envelope(audio):
    """Peak magnitude across all channels, including out-of-phase stereo. Bound temporary memory."""
    edges = np.linspace(0, len(audio), min(640, len(audio)) + 1, dtype=np.int64)
    peaks = []
    for a, b in zip(edges[:-1], edges[1:]):
        peak = max(float(np.max(np.abs(audio[i:min(b, i+262144)]))) for i in range(a, b, 262144))
        peaks.append(round(peak, 6))
    return peaks


def _timeline(st, members, settings):
    return mix.Timeline([mix.Track(audio=_source(st, p, source), sr=p["sr"],
                                   **{k: v for k, v in control.items() if k != "source"})
                         for p, control, source in zip(members, settings["tracks"], sources(settings))])


def _open_wav(path, frames, subtype="FLOAT"):
    size = frames * 2 * {"DOUBLE": 8, "FLOAT": 4, "PCM_24": 3}[subtype]
    return sf.SoundFile(path, "w", samplerate=mix.RATE, channels=2, subtype=subtype,
                        format="RF64" if size > 2**32-4096 else "WAV")


def _master(path, dst, gain, progress):
    with sf.SoundFile(path) as src, _open_wav(dst, len(src), "PCM_24") as out:
        for block in src.blocks(blocksize=mix.RATE*5):
            out.write(block * gain)
            progress(pct=70 + 15*src.tell()/len(src), message="mix")


def _zip(paths, target, progress):
    size = sum(path.stat().st_size for path in paths)
    written = 0
    with zipfile.ZipFile(target, "w", zipfile.ZIP_STORED, allowZip64=True) as archive:
        for path in paths:
            with path.open("rb") as src, archive.open(path.name, "w", force_zip64=True) as dst:
                while block := src.read(1024 * 1024):
                    dst.write(block)
                    written += len(block)
                    progress(pct=85 + 14*written/size, message="zip")


COPY = re.compile(r"mix_-?\d+(\.\d+)?LUFS_-?\d+(\.\d+)?dBTP\.wav")


def need_bytes(tracks, frames, stems=True):
    """Peak disk use: float64 scratch and PCM24 mix, plus float stems and their stored ZIP copy."""
    return ((16 * tracks + 32) if stems else 22) * frames + 1024**2


def loudness(st, mid, compute=True):
    """Meter the published PCM24 mix once. The reading lives beside the job, outside the exports."""
    cache = st.pdir(mid) / "cache" / "loudness.json"
    if cache.is_file():
        return json.loads(cache.read_text(encoding="utf-8"))
    path = st.safe_file(mid, "exports/mix.wav")
    if not compute or path is None:
        return None
    with sf.SoundFile(path) as wav:
        data = delivery.measure(delivery.WavBlocks(wav), mix.RATE)
    cache.parent.mkdir(exist_ok=True)
    write_text_atomic(cache, json.dumps(data, allow_nan=False))
    return data


def copies(st, mid):
    """Levelled copies that still exist, in creation order."""
    found = []
    for note in sorted((st.pdir(mid) / "cache").glob("mix_*.wav.json"), key=lambda f: f.stat().st_mtime):
        if st.safe_file(mid, "exports/" + note.name[:-5]) is not None:
            found.append(json.loads(note.read_text(encoding="utf-8")))
    return found


def render(conn, st, p, progress):
    """Write inside a dedicated job directory. Only a committed result serves files."""
    pid, spec = p["id"], p["mix_request"]
    members = db.group_members(conn, p["mix_group"])
    if not _fresh(spec, members):
        raise InputError("Tracks changed before rendering.", code="mix_stale")
    progress(pct=0, message="align")
    timeline = _timeline(st, members, spec["settings"])
    folder = st.pdir(pid) / "exports"
    scratch = st.pdir(pid) / "cache" / "mix.wav"
    separate = spec.get("stems", True)
    names = [f"mic-{i+1:02d}.wav" if separate else None for i in range(len(members))]
    paths = [folder / "mix.wav", folder / "manifest.json"] + [folder / name for name in names if name]
    n = timeline.frames
    leak = np.zeros(len(members), dtype=np.int64)
    peak = written = 0
    try:
        with ExitStack() as stack:
            # Keep the preview's float64 computation through the final PCM quantization.
            temp = stack.enter_context(_open_wav(scratch, n, "DOUBLE"))
            stems = [stack.enter_context(_open_wav(path, n)) for path in paths[2:]]
            for block in timeline.blocks():
                temp.write(block.mix)
                peak = max(peak, float(np.max(abs(block.mix))))
                for stem, samples in zip(stems, block.stems):
                    stem.write(samples)
                leak += block.leak_frames
                written += len(block.mix)
                progress(pct=70 * written/n, message="align")
        gain = mix.headroom(peak)
        _master(scratch, paths[0], gain, progress)
        tracks = [dict(control, name=member["name"], file=name, source_rate=member["sr"],
                       leak_seconds=round(float(count)/mix.RATE, 5))
                  for control, member, name, count in zip(spec["settings"]["tracks"], members, names, leak)]
        info = dict(rate=mix.RATE, origin_s=timeline.origin_s, frames=n, gain_db=round(20*math.log10(gain), 5),
                    peak=peak*gain, leak_seconds=[t["leak_seconds"] for t in tracks])
        manifest = dict(info, schema_version=1, engine=__version__, source=spec["settings"]["source"],
                        inputs=spec["inputs"], tracks=tracks, mix="mix.wav",
                        stem_type="stereo_float_pre_fader" if separate else None)
        write_text_atomic(paths[1], json.dumps(manifest, ensure_ascii=False, allow_nan=False, indent=2))
        if separate:
            _zip(paths, folder / "mix.zip", progress)
        try:
            loudness(st, pid)
        except ApiError:
            pass  # this FFmpeg cannot meter; the mix itself is complete
        if not _fresh(spec, db.group_members(conn, p["mix_group"])):
            raise InputError("Tracks changed during rendering.", code="mix_stale")
        progress(pct=100, message="done")
        return dict(info, names=[path.name for path in paths] + ["mix.zip"] * separate, stems=names)
    except BaseException:
        shutil.rmtree(folder, ignore_errors=True)
        raise
    finally:
        scratch.unlink(missing_ok=True)


def _save_settings(conn, gid, controls):
    conn.execute("INSERT INTO mixers(gid, settings) VALUES(?,?) ON CONFLICT(gid) DO UPDATE SET settings=excluded.settings",
                 (gid, json.dumps(controls)))


def mount(app, cx, st, group_or_404, disk_full):
    def members(gid, ready=True):
        group = group_or_404(gid)
        if group["kind"] != "multitrack":
            raise ApiError(409, "invalid_state", "Independent batches do not share a timeline.")
        tracks = db.group_members(cx(), gid)
        if ready and (len(tracks) < 2 or any(not p.get("samples") for p in tracks)):
            raise ApiError(409, "invalid_state", "Wait for at least two microphones to finish scanning.")
        return tracks

    def check(gid, body):
        tracks = members(gid)
        if [p["id"] for p in tracks] != [t.id for t in body.tracks]:
            raise ApiError(409, "mix_stale", "The microphone list changed.")
        if all(t.mute for t in body.tracks):
            raise ApiError(400, "mix_muted", "Unmute a microphone before listening.")
        controls = body.model_dump(include={"source", "tracks"})
        for control in controls["tracks"]:
            if control["source"] is None:
                del control["source"]  # settings and manifests without a per-track choice keep their old shape
        if any(p["state"] != "done" for p, source in zip(tracks, sources(controls)) if source == "processed"):
            raise ApiError(409, "invalid_state", "Finish repairing every microphone that uses repaired audio first.")
        return tracks, controls

    def own(gid, mid):
        members(gid, ready=False)
        p = db.get_project(cx(), mid)
        if not p or p.get("mix_group") != gid:
            raise ApiError(404, "file_not_found", "No such mix.")
        return p

    def describe(p, tracks):
        gid, mid = p["mix_group"], p["id"]
        result = dict(p.get("result") or {})
        stale = not _fresh(p["mix_request"], tracks)
        files = [dict(name=name, url=f"/api/groups/{gid}/mix/{mid}/files/{name}")
                 for name in result.pop("names", []) if not stale]
        each = sources(p["mix_request"]["settings"], len(tracks))
        if not stale and p["state"] == "done" and "processed" in each:
            n = sum(mix_markers.count(track) for track, source in zip(tracks, each) if source == "processed")
            result["markers"] = dict(count=n, url=f"/api/groups/{gid}/mix/{mid}/markers.csv" if n else None)
        result.pop("stems", None)
        if not stale and p["state"] == "done":
            result["loudness"] = loudness(st, mid, compute=False)
            result["copies"] = [dict(c, url=f"/api/groups/{gid}/mix/{mid}/files/{c['name']}") for c in copies(st, mid)]
        jobs = db.jobs_for(cx(), mid)
        return dict(result, id=mid, stems=p["mix_request"].get("stems", True), state=p["state"], settings=p["mix_request"]["settings"], stale=stale,
                    created=p["created"], files=files, error=p.get("error"),
                    pct=(jobs[-1].get("pct") or 0) if jobs else 0)

    @app.get("/api/groups/{gid}/mix")
    def panel(gid: str):
        tracks = members(gid, ready=False)
        row = cx().execute("SELECT * FROM mixers WHERE gid=?", (gid,)).fetchone()
        ids = [p["id"] for p in tracks]

        def saved(key):
            if row and row[key]:
                value = json.loads(row[key])
                if ids == [t["id"] for t in value["tracks"]]:
                    return value
            return None

        jobs = _jobs(cx(), gid)
        return dict(settings=saved("settings"), analysis=saved("analysis"),
                    render=describe(jobs[0], tracks) if jobs else None,
                    previous=describe(jobs[1], tracks) if len(jobs) > 1 else None)

    @app.get("/api/groups/{gid}/mix/waveforms")
    def waveforms(gid: str, source: Literal["original", "processed"] = "original", each: str | None = None):
        """`each` optionally names one source per microphone, comma-separated, in track order."""
        tracks = members(gid)
        source = [source] * len(tracks) if each is None else each.split(",")
        if len(source) != len(tracks) or set(source) - {"original", "processed"}:
            raise ApiError(400, "bad_request", "Name one source for each microphone.")
        if any(p["state"] != "done" for p, name in zip(tracks, source) if name == "processed"):
            raise ApiError(409, "invalid_state", "Finish repairing every microphone first.")
        waves = [dict(id=p["id"], peaks=_envelope(_source(st, p, name))) for p, name in zip(tracks, source)]
        if _signature(tracks, source) != _signature(members(gid), source):
            raise ApiError(409, "mix_stale", "The microphone inputs have changed.")
        return dict(tracks=waves)

    @app.post("/api/groups/{gid}/sync")
    def analyze(gid: str):
        tracks = members(gid)
        first = tracks[0]
        ref = st.load(st.source_path(first["id"]))
        rows = [dict(id=first["id"], status="reference", offset_s=0, drift_ppm=0, inverted=False,
                     correlation=1., anchors=[])]
        for track in tracks[1:]:
            x = st.load(st.source_path(track["id"]))
            result = sync.estimate(ref, first["sr"], x, track["sr"])
            rows.append(dict(result, id=track["id"]))
        info = dict(tracks=rows, search_s=sync.SEARCH_S)
        with db.immediate(cx()):
            if _signature(tracks, "original") != _signature(members(gid), "original"):
                raise ApiError(409, "mix_stale", "The microphone list changed.")
            cx().execute("INSERT INTO mixers(gid, analysis) VALUES (?, ?) "
                         "ON CONFLICT(gid) DO UPDATE SET analysis=excluded.analysis", (gid, json.dumps(info)))
        return info

    @app.put("/api/groups/{gid}/mix/settings")
    def save(gid: str, body: Settings):
        with db.immediate(cx()):
            _, settings = check(gid, body)
            _save_settings(cx(), gid, settings)
        return settings

    @app.post("/api/groups/{gid}/mix/preview")
    def preview(gid: str, body: Selection):
        tracks, controls = check(gid, body)
        timeline = _timeline(st, tracks, controls)
        # Clamp before multiplication, including very large out-of-range timestamps.
        start = round(min(body.start_s, timeline.frames / mix.RATE) * mix.RATE)
        n = min(timeline.frames - start, round(body.duration_s * mix.RATE))
        if n < 1:
            del timeline  # never keep a source mmap alive through an exception traceback
            raise ApiError(400, "bad_request", "This preview is outside the common timeline.")
        leak = np.zeros(len(tracks), dtype=np.int64)
        samples = np.empty((n, 2))
        pos = 0
        for block in timeline.blocks(start, n):
            samples[pos:pos+len(block.mix)] = block.mix
            pos += len(block.mix)
            leak += block.leak_frames
        peak = float(np.max(abs(samples)))
        gain = mix.headroom(peak)
        meta = dict(rate=mix.RATE, frames=n, origin_s=timeline.origin_s, start_s=start/mix.RATE,
                    peak=peak*gain, gain_db=round(20*math.log10(gain), 5),
                    leak_seconds=(leak/mix.RATE).round(5).tolist())
        buf = io.BytesIO()
        sf.write(buf, samples * gain, mix.RATE, format="WAV", subtype="PCM_24")
        return Response(buf.getvalue(), media_type="audio/wav",
                        headers={"Cache-Control": "no-store", "X-Mix-Info": json.dumps(meta)})

    @app.post("/api/groups/{gid}/mix/estimate")
    def estimate(gid: str, body: Settings):
        tracks, controls = check(gid, body)
        frames = _timeline(st, tracks, controls).frames
        n = len(tracks)
        return dict(frames=frames, duration_s=frames/mix.RATE, free_bytes=st.free_bytes(),
                    full=dict(need_bytes=need_bytes(n, frames), download_bytes=(8*n + 6) * frames),
                    mix_only=dict(need_bytes=need_bytes(n, frames, False), download_bytes=6 * frames))

    @app.post("/api/groups/{gid}/mix")
    def enqueue(gid: str, body: Export):
        tracks, controls = check(gid, body)
        # Keep only the size for preflight. A rejected request must release every mmap.
        frames = _timeline(st, tracks, controls).frames
        need = need_bytes(len(tracks), frames, body.stems)
        if st.free_bytes() < need:
            raise disk_full(need)
        conn = cx()
        request = dict(settings=controls, inputs=_signature(tracks, sources(controls)))
        if not body.stems:
            request["stems"] = False
        mid = st.create()
        removed = []
        try:
            with db.immediate(conn):
                if not _fresh(request, members(gid)):
                    raise ApiError(409, "mix_stale", "Tracks changed before the export started.")
                jobs = _jobs(conn, gid)
                if any(p["state"] == "processing" for p in jobs):
                    raise ApiError(409, "busy", "Another mix is running.")
                # Retain the most recent success while a new export is running.
                last = next((p["id"] for p in jobs if p["state"] == "done"), None)
                for p in jobs:
                    if p["id"] != last:
                        db.clear_jobs(conn, p["id"])
                        conn.execute("DELETE FROM projects WHERE id=?", (p["id"],))
                        removed.append(p["id"])
                _save_settings(conn, gid, controls)
                db.create_project(conn, mid, "mix", mix_group=gid, mix_request=request, state="processing",
                                  sr=mix.RATE, channels=2, samples=frames, duration_s=frames/mix.RATE)
                db.enqueue(conn, mid, "mix", "cpu")
        except BaseException:
            st.delete(mid)
            raise
        for old in removed:
            st.delete(old)
        return describe(own(gid, mid), tracks)

    @app.post("/api/groups/{gid}/mix/{mid}/cancel")
    def cancel(gid: str, mid: str):
        own(gid, mid)
        db.request_cancel(cx(), mid)
        return describe(own(gid, mid), members(gid, ready=False))

    @app.delete("/api/groups/{gid}/mix/{mid}")
    def remove(gid: str, mid: str):
        p = own(gid, mid)
        if p["state"] == "processing":
            raise ApiError(409, "busy", "Cancel the running mix first.")
        db.delete_project(cx(), mid)
        st.delete(mid)
        return {"ok": True}

    @app.get("/api/groups/{gid}/mix/{mid}/markers.csv")
    def markers(gid: str, mid: str):
        p = own(gid, mid)
        if p["state"] != "done" or "processed" not in sources(p["mix_request"]["settings"]):
            raise ApiError(404, "file_not_found", "Only completed processed mixes have repair markers.")
        tracks = members(gid, ready=False)
        if not _fresh(p["mix_request"], tracks):
            raise ApiError(409, "mix_stale", "The microphone inputs have changed.")
        try:
            data = mix_markers.export_csv(st, p, tracks)
        except FileNotFoundError:
            raise ApiError(404, "file_not_found", "Mix files no longer available.") from None
        except (KeyError, ValueError, TypeError, OverflowError):
            raise ApiError(409, "integrity_failed", "Could not read the mix or its repair markers.") from None
        # A version change or a concurrent deletion must not expose stale review data.
        own(gid, mid)
        if not _fresh(p["mix_request"], members(gid, ready=False)):
            raise ApiError(409, "mix_stale", "The microphone inputs have changed.")
        headers = {"Cache-Control": "no-store"}
        if data is None:
            return Response(status_code=204, headers=headers)
        headers["Content-Disposition"] = content_disposition(f"mix-{mid}-markers.csv")
        return Response(data, media_type="text/csv", headers=headers)

    def finished(gid, mid):
        p = own(gid, mid)
        if p["state"] != "done":
            raise ApiError(409, "invalid_state", "This mix has not finished.")
        if not _fresh(p["mix_request"], members(gid, ready=False)):
            raise ApiError(409, "mix_stale", "The microphone inputs have changed.")
        return p

    @app.get("/api/groups/{gid}/mix/{mid}/loudness")
    def meters(gid: str, mid: str):
        finished(gid, mid)
        data = loudness(st, mid)
        if data is None:
            raise ApiError(404, "file_not_found", "Mix file unavailable.")
        return data

    @app.post("/api/groups/{gid}/mix/{mid}/level")
    def publish(gid: str, mid: str, body: delivery.LevelBody):
        p = finished(gid, mid)
        path = st.safe_file(mid, "exports/mix.wav")
        stats = loudness(st, mid)
        if path is None or stats is None:
            raise ApiError(404, "file_not_found", "Mix file unavailable.")
        need = 6 * p["samples"] + 1024**2
        if st.free_bytes() < need:
            raise disk_full(need)
        name = f"mix_{body.target:g}LUFS_{body.ceiling:g}dBTP.wav"
        # The mix and its ZIP stay as exported. Only this separate copy carries the extra gain.
        with sf.SoundFile(path) as wav:
            data = delivery.level(delivery.WavBlocks(wav), mix.RATE, path.with_name(name), body.target, body.ceiling, stats)
        data["name"] = name
        write_text_atomic(st.pdir(mid) / "cache" / (name + ".json"), json.dumps(data, allow_nan=False))
        return dict(data, url=f"/api/groups/{gid}/mix/{mid}/files/{name}")

    @app.get("/api/groups/{gid}/mix/{mid}/files/{name}")
    def file(gid: str, mid: str, name: str, request: Request):
        p = own(gid, mid)
        if p["state"] != "done" or (name not in p["result"]["names"] and not COPY.fullmatch(name)):
            raise ApiError(404, "file_not_found", "No such mix file.")
        if not _fresh(p["mix_request"], members(gid, ready=False)):
            raise ApiError(409, "mix_stale", "The microphone inputs have changed.")
        path = st.safe_file(mid, f"exports/{name}")
        if path is None:
            raise ApiError(404, "file_not_found", "Mix file unavailable.")
        return file_response(request, path, download_name=name)
