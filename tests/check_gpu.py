"""Optional native GPU validation. Run in an isolated GPU environment from the repository root.

    python -m tests.check_gpu

Uses only docs/demo/before.mp3, the installed GPU packages, model cache and a temporary output.
"""
from contextlib import ExitStack
import json
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf

from openaudiofix import gpu, io, modules
from server.gpu_selftest import evaluate_output, run


def check_trial(recording, self_test):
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
            assert c.delete(url).status_code == 200
            return {"frames": spec["samples"], "preview_bytes": len(b.content)}
        finally:
            c.close()


def main():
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
    trial = check_trial(recording, result)
    print(json.dumps(dict(result, trial=trial, versions=gpu.installed_versions(), sample_rate=sr,
                          frames=len(y), channels=y.shape[1], export=info)))


if __name__ == "__main__":
    main()
