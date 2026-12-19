"""Optional native GPU validation. Run in an isolated GPU environment from the repository root.

    python -m tests.check_gpu

Uses only docs/demo/before.mp3, the installed GPU packages, model cache and a temporary output.
Add --full-chain to exercise all eight modules and verify a two-rate group after cleanup.
The extra check also requires the pinned Silero VAD model in AFIX_MODELS.
"""
import argparse
from contextlib import ExitStack
from io import BytesIO
import json
import os
import tempfile
import zipfile
from pathlib import Path

import numpy as np
import soundfile as sf

from openaudiofix import gpu, io, modules
from server.gpu_selftest import evaluate_output, run


def check_full_chain(client, cpu, cuda, recording, pid):
    """Run both microphones through real inference, then clean and reopen with a fresh API."""
    from fastapi.testclient import TestClient
    from scipy.signal import resample_poly

    from server.app import create_app

    def ok(response):
        assert response.status_code == 200, response.text
        return response.json()

    src = io.decode(recording)
    assert src.sr == 48000 and src.audio.shape == (480000, 1)
    # A second sample clock and a mains pair on only that track.
    samples = .6 * resample_poly(src.audio[:, 0], 147, 160)
    times = np.arange(len(samples)) / 44100
    samples += .026 * np.sin(2*np.pi*60*times) + .014 * np.sin(2*np.pi*120*times)
    data = BytesIO()
    sf.write(data, samples, 44100, format="WAV", subtype="PCM_24")
    other = ok(client.post("/api/projects", files={"file": ("副麥克風.wav", data.getvalue())}))["id"]
    assert cpu.run_once() and not cuda.run_once()
    ids = [pid, other]
    group = ok(client.post("/api/groups", json={"projects": ids, "name": "GPU 訪談"}))
    url = "/api/groups/" + group["id"]
    steps = ["declip", "glitch", "hum", "mouth", "plosive", "denoise", "sibilance", "speech"]
    ok(client.post(url + "/run", json={"modules": steps[::-1]}))
    for _ in range(2 * len(steps) + 4):
        if not (cpu.run_once() or cuda.run_once()):
            break
    tracks = ok(client.get(url))["tracks"]
    assert [p["id"] for p in tracks] == ids
    before_speech = {}
    for p in tracks:
        assert p["state"] == "done" and p["modules"] == steps, p.get("error")
        assert any(j.get("module") == "denoise" and j["device"] == "gpu" and j["state"] == "done"
                   for j in p["jobs"])
        assert p["result"]["whole_file"] and not p["result"]["byte_exact_possible"]
        st = cpu.st.for_project(p)
        before_speech[p["id"]] = np.array(st.load(st.stage_path(p["id"], len(steps)-2, steps[-2])))

    def read_zip(c, floating):
        result = ok(c.post(url + "/export", json={"float": floating, "extras": True}))
        assert len(result["tracks"]) == 2
        body = c.get(result["zip_url"]).raise_for_status().content
        with zipfile.ZipFile(BytesIO(body)) as archive:
            assert archive.testzip() is None
            out = {}
            for track in result["tracks"]:
                files = {f["kind"]: archive.read(f["name"]) for f in track["files"]}
                assert {"speech", "removed", "labels", "csv", "report"} <= files.keys()
                assert not track["byte_exact"]
                out[track["id"]] = files
            return out

    initial = read_zip(client, False)
    for p in tracks:
        for _ in range(2):
            ok(client.post("/api/projects/" + p["id"] + "/clean"))
        st = cpu.st.for_project(p)
        assert not st.stage_path(p["id"], 0, "declip").exists()
        assert st.stage_path(p["id"], len(steps)-2, "sibilance").exists()
    reopened = TestClient(create_app(cpu.st.root), base_url="http://127.0.0.1:8765")
    try:
        assert read_zip(reopened, False) == initial
        floating = read_zip(reopened, True)
        errors = []
        for track_id, sr in zip(ids, (48000, 44100)):
            outputs = []
            for kind in ("speech", "removed"):
                audio, rate = sf.read(BytesIO(floating[track_id][kind]), always_2d=True)
                assert rate == sr and audio.shape == (sr * 10, 1) and np.isfinite(audio).all()
                outputs.append(audio)
            assert np.any(outputs[0])
            error = float(np.max(np.abs(outputs[0] + outputs[1] - before_speech[track_id])))
            assert error < 2e-7, error
            errors.append(error)
        return {"modules": steps, "max_error": errors, "identical_files": sum(map(len, initial.values()))}
    finally:
        reopened.close()


def check_trial(recording, self_test, full_chain=False):
    """Feed a real CPU → CUDA → CPU preview through the HTTP routes and worker queue."""
    from fastapi.testclient import TestClient

    from unittest.mock import patch
    from server import db
    from server.app import create_app
    from server.worker import Worker

    with tempfile.TemporaryDirectory() as tmp, ExitStack() as handles:
        # Keep the real SQLite connections. Explicitly close every endpoint and
        # worker thread's handle before Windows removes the temporary database.
        connect = db.connect

        def tracked(path):
            conn = connect(path)
            handles.callback(conn.close)
            return conn

        handles.enter_context(patch.object(db, "connect", tracked))
        handles.enter_context(patch.dict(os.environ, AFIX_DEFAULT_EXPORT="", AFIX_CONFIG_DIR=str(Path(tmp) / "config")))
        # No launcher or GPU auto-discovery: run both workers synchronously with the
        # same model, driver and isolated test result already checked in this process.
        app = create_app(tmp)
        c = TestClient(app, base_url="http://127.0.0.1:8765")
        cpu, cuda = Worker(tmp, "cpu"), Worker(tmp, "gpu")
        try:
            assert cuda.report_gpu_selftest(lambda: self_test) == "installed"
            res = c.post("/api/projects", files={"file": (recording.name, recording.read_bytes(), "audio/mpeg")})
            assert res.status_code == 200, res.text
            pid = res.json()["id"]
            url = "/api/projects/" + pid
            assert cpu.run_once()
            assert c.get(url).json()["state"] == "ready"
            body = {"modules": ["denoise", "glitch"], "start": 4, "end": 6}
            res = c.post(url + "/trial", json=body)
            assert res.status_code == 200, res.text
            spec = res.json()
            assert spec["modules"] == ["glitch", "denoise"] and spec["context_frames"] == 8 * spec["sr"]
            tid = spec["id"]
            assert cpu.run_once() and not cpu.run_once()
            assert cuda.run_once() and not cuda.run_once()
            assert cpu.run_once()
            path = url + "/trial/" + tid
            report = c.get(path).json()
            assert report["state"] == "done", report
            a, b = [c.get(path + "/" + src) for src in ("original", "final")]
            assert a.status_code == b.status_code == 200
            assert a.content != b.content and len(b.content) > 256
            inp = cpu.st.load(cpu.st.stage_path(tid, 0, "glitch"))
            out = cpu.st.load(cpu.st.stage_path(tid, 1, "denoise"))
            assert inp.shape == out.shape == (spec["context_frames"], 1)
            assert np.isfinite(out).all() and not np.array_equal(inp, out) and np.any(out)
            del inp, out
            assert c.get(url).json()["state"] == "ready"
            metrics = {"frames": spec["samples"], "preview_bytes": len(b.content)}
            if full_chain:
                metrics["full_chain"] = check_full_chain(c, cpu, cuda, recording, pid)
            assert c.delete(url).status_code == 200
            return metrics
        finally:
            c.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--full-chain", action="store_true")
    args = parser.parse_args()
    if args.full_chain:
        from openaudiofix import speech
        speech.ensure_model(download=False)
    if not gpu.packages_present():
        raise RuntimeError("Missing pinned packages. Run afix gpu install in the test environment first.")
    result = run()
    if not result["ok"]:
        raise RuntimeError(result["error"])
    recording = Path(__file__).resolve().parents[1] / "docs" / "demo" / "before.mp3"
    src = io.decode(recording)
    events = []
    stage = modules.get("denoise").repair(src.audio, src.sr, {}, lambda **event: events.append(event))
    assert events and stage.audio.shape == src.audio.shape
    assert np.isfinite(stage.audio).all() and not np.array_equal(stage.audio, src.audio)
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "denoised.wav"
        info = io.export(stage.audio, src.sr, out, src)
        y, sr = sf.read(out, always_2d=True)
        assert sr == src.sr and y.shape == src.audio.shape
        for channel in range(y.shape[1]):
            problems = evaluate_output(src.audio[:, channel], y[:, channel])
            assert not problems, problems
    trial = check_trial(recording, result, args.full_chain)
    print(json.dumps(dict(result, trial=trial, versions=gpu.installed_versions(), sample_rate=sr,
                          frames=len(y), channels=y.shape[1], export=info)))


if __name__ == "__main__":
    main()
