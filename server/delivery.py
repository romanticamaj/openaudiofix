"""Delivery copies. Never modify a source, a stage, or the ordinary WAV export."""
import json
import math
import os
import subprocess
import tempfile
from pathlib import Path
from urllib.parse import quote

import numpy as np
import soundfile as sf
from pydantic import BaseModel

from openaudiofix import io as aio
from . import fsbrowse
from .errors import ApiError
from .storage import write_text_atomic

CHUNK = 65536


def stream(audio, sr, args, inputs=()):
    """Pipe interleaved samples into ffmpeg without a second full-sized array or blocking on stderr."""
    cmd = ["ffmpeg", "-nostdin", "-hide_banner", "-nostats", "-y", *inputs, "-f", "f64le", "-ar", str(sr),
           "-ac", str(audio.shape[1]), "-i", "pipe:0", *args]
    with tempfile.TemporaryFile() as err:
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=err) as proc:
            try:
                with proc.stdin as pipe:
                    for i in range(0, len(audio), CHUNK):
                        pipe.write(np.asarray(audio[i:i+CHUNK], dtype="<f8").tobytes())
            except BrokenPipeError:
                pass
            proc.wait()
        err.seek(0)
        log = err.read().decode("utf-8", "replace")
        if proc.returncode:
            raise ApiError(422, "media_export_failed", "FFmpeg could not process this combination.", log[-450:])
        return log


class WavBlocks:
    """Slice an open SoundFile like an array, so a long take is metered without loading it."""

    def __init__(self, wav):
        self.wav = wav
        self.shape = (len(wav), wav.channels)

    def __len__(self):
        return self.shape[0]

    def __getitem__(self, key):
        start = min(key.start or 0, len(self))
        self.wav.seek(start)
        return self.wav.read(max(0, min(key.stop, len(self)) - start), always_2d=True)


def measure(audio, sr):
    """Integrated loudness and intersample peak from FFmpeg, RMS silence in 50 ms blocks."""
    log = stream(audio, sr, ["-af", "loudnorm=I=-16:TP=-1:LRA=11:print_format=json", "-f", "null", "-"])
    try:
        raw = json.loads(log[log.rindex("{"):log.rindex("}") + 1])
        loud, true = float(raw["input_i"]), float(raw["input_tp"])
    except (ValueError, KeyError) as e:
        raise ApiError(422, "media_export_failed", "Loudness metering is unavailable in this FFmpeg build.") from e
    step = max(1, round(.05 * sr))
    peak = silent = 0
    for i in range(0, len(audio), step * 100):
        x = audio[i:i + step * 100]
        peak = max(peak, float(np.abs(x).max(initial=0)))
        complete = len(x) // step * step
        if complete:
            powers = np.mean(x[:complete].reshape(-1, step * x.shape[1]) ** 2, axis=1)
            silent += int(np.count_nonzero(powers < 1e-6)) * step
        if complete < len(x) and np.mean(x[complete:]**2) < 1e-6:
            silent += len(x) - complete
    return dict(lufs=loud if math.isfinite(loud) and len(audio) >= .4 * sr else None,
                true_peak_dbtp=true if math.isfinite(true) and peak else None,
                peak_dbfs=round(20 * math.log10(peak), 3) if peak else None,
                silent_ratio=round(silent / max(1, len(audio)), 6))


def level(audio, sr, dst, target, ceiling, measurement=None):
    """Static gain only. Respect the ceiling before the LUFS target and verify the written PCM."""
    if not -36 <= target <= -9 or not -6 <= ceiling <= -0.1:
        raise ApiError(400, "bad_request", "Choose a target from -36 to -9 LUFS and a ceiling from -6 to -0.1 dBTP.")
    stats = measurement or measure(audio, sr)
    if stats["lufs"] is None or stats["true_peak_dbtp"] is None:
        raise ApiError(422, "no_loudness", "Cannot set integrated loudness for silence or a very short clip.")
    wanted = target - stats["lufs"]
    gain = min(wanted, ceiling - max(stats["true_peak_dbtp"], stats["peak_dbfs"]) - .05)
    tmp = Path(aio.tmp_path_for(dst))
    try:
        with sf.SoundFile(tmp, "w", sr, audio.shape[1], format="WAV", subtype="PCM_24") as out:
            for i in range(0, len(audio), CHUNK):
                out.write(audio[i:i+CHUNK] * (10 ** (gain / 20)))
        # Read the quantized output in chunks for the second FFmpeg pass.
        with sf.SoundFile(tmp) as wav:
            checked = measure(WavBlocks(wav), sr)
        if checked["true_peak_dbtp"] is None or checked["true_peak_dbtp"] > ceiling:
            raise ApiError(422, "media_export_failed", "The measured copy exceeded the peak ceiling.")
        os.replace(tmp, dst)
        limited = gain < wanted - .001
        # Name the reading that stopped the gain, so the shortfall can be explained.
        by = "true_peak" if stats["true_peak_dbtp"] >= stats["peak_dbfs"] else "sample_peak"
        return dict(gain_db=round(gain, 4), limited=limited, limited_by=by if limited else None,
                    measurement=checked, target=target, ceiling=ceiling)
    finally:
        tmp.unlink(missing_ok=True)


def probe_video(path):
    proc = subprocess.run(["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", str(path)],
                          capture_output=True)
    if proc.returncode:
        raise ApiError(422, "video_unsupported", "Could not read the video streams.")
    return json.loads(proc.stdout)


def remux(source, selected, audio, sr, dst):
    """Map all streams in the original order. Only the chosen audio stream uses the AAC encoder."""
    meta = probe_video(source)
    streams = meta["streams"]
    tracks = [s for s in streams if s["codec_type"] == "audio"]
    if not 0 <= selected < len(tracks) or audio.shape[1] > 6:
        raise ApiError(422, "video_unsupported", "Select an audio stream with up to six channels.")
    chosen = tracks[selected]
    offset = float(chosen.get("start_time") or 0)
    n = len(audio)
    if chosen.get("duration"):
        n = min(n, round(float(chosen["duration"]) * sr))
    if n <= 0:
        raise ApiError(422, "video_unsupported", "The selected audio track is empty.")
    tmp = Path(aio.tmp_path_for(dst))
    inputs = ["-v", "error", "-copyts", "-i", str(source), "-itsoffset", f"{offset:.9f}"]
    args = []
    # An explicit map_metadata for a single audio stream disables implicit stream tags
    # on the others. Map all of them, including languages and subtitle metadata.
    for i, s in enumerate(streams):
        args.extend(["-map", "1:a:0" if s is chosen else f"0:{s['index']}",
                     f"-map_metadata:s:{i}", f"0:s:{s['index']}"])
    ai = f"a:{selected}"
    disp = "+".join(k for k, v in chosen.get("disposition", {}).items() if v) or "0"
    peak = max(float(np.max(np.abs(audio[i:i+CHUNK]))) for i in range(0, n, CHUNK))
    gain = min(1., .98 / max(peak, 1e-12))
    args += ["-map_metadata", "0", "-map_chapters", "0",
             "-c", "copy", "-c:" + ai, "aac", "-b:" + ai, "256k", "-filter:" + ai, f"volume={gain}",
             "-disposition:" + ai, disp, "-avoid_negative_ts", "disabled", "-movflags", "+faststart",
             "-f", dst.suffix[1:], str(tmp)]
    try:
        stream(audio[:n], sr, args, inputs)
        output = probe_video(tmp)["streams"]
        if len(streams) != len(output):
            raise ApiError(422, "video_unsupported", "The video container changed its stream layout.")
        for a, b in zip(streams, output):
            tolerance = 1.05 * 1024 / sr if a is chosen else .002
            def rotations(s):
                return [d["rotation"] for d in s.get("side_data_list", []) if "rotation" in d]

            def flags(s):
                return {k for k, value in s.get("disposition", {}).items() if value}

            if (a["codec_type"] != b["codec_type"] or (a is not chosen and a["codec_name"] != b["codec_name"])
                    or (a is chosen and b.get("codec_name") != "aac")
                    or a.get("tags", {}).get("language") != b.get("tags", {}).get("language")
                    or flags(a) != flags(b) or rotations(a) != rotations(b)
                    or abs(float(a.get("start_time", 0)) - float(b.get("start_time", 0))) > tolerance
                    or (a.get("duration") and
                        abs(float(a["duration"]) - float(b.get("duration", 0))) > tolerance + .002)):
                raise ApiError(422, "video_unsupported", "Could not preserve stream timing or codec.")
        os.replace(tmp, dst)
        return dict(stream=selected, codec="aac", gain_db=round(20 * math.log10(gain), 3))
    finally:
        tmp.unlink(missing_ok=True)


class LevelBody(BaseModel):
    target: float = -16
    ceiling: float = -1


def mount(app, st, done_or_409, final_audio, export_stem, export_target, disk_full):
    def loudness(p):
        pid, sr = p["id"], p["sr"]
        cache = st.for_project(p).out_dir(pid) / "cache" / "loudness.json"
        if cache.is_file():
            return json.loads(cache.read_text(encoding="utf-8"))
        data = {"original": measure(st.load(st.source_path(pid)), sr), "processed": measure(final_audio(p), sr)}
        write_text_atomic(cache, json.dumps(data, allow_nan=False))
        return data

    @app.get("/api/projects/{pid}/loudness")
    def meters(pid: str):
        return loudness(done_or_409(pid))

    def response(p, dst, data):
        target, _ = export_target(p)
        saved = error = None
        if target:
            try:
                saved = fsbrowse.copy_into([dst], target)[0]
            except OSError as e:
                error = str(e)
        return dict(data, name=dst.name, url=f"/api/projects/{p['id']}/files/exports/{quote(dst.name)}",
                    saved=saved, save_error=error)

    @app.post("/api/projects/{pid}/level")
    def publish(pid: str, body: LevelBody):
        p = done_or_409(pid)
        audio = final_audio(p)
        need = int(audio.size * 3.2) + 4096
        if st.free_bytes() < need:
            raise disk_full(need)
        name = f"{export_stem(p['name'])}_afix_{body.target:g}LUFS_{body.ceiling:g}dBTP.wav"
        dst = st.for_project(p).out_dir(pid) / "exports" / name
        data = level(audio, p["sr"], dst, body.target, body.ceiling, loudness(p)["processed"])
        return response(p, dst, data)

    @app.post("/api/projects/{pid}/video")
    def video(pid: str):
        p = done_or_409(pid)
        src = st.pdir(pid) / p["original_file"]
        ext = src.suffix.lower()
        if ext not in (".mp4", ".mov") or not p["has_video"]:
            raise ApiError(422, "video_unsupported", "Choose an MP4 or MOV with video and a supported audio stream.")
        need = src.stat().st_size + int(40000 * p["duration_s"])
        if st.free_bytes() < need:
            raise disk_full(need)
        dst = st.for_project(p).out_dir(pid) / "exports" / (export_stem(p["name"]) + "_afix" + ext)
        data = remux(src, p["stream"], final_audio(p), p["sr"], dst)
        return response(p, dst, data)
