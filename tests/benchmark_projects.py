"""Measure the local project list without opening real recordings or modifying user settings.

Run from the repository root with: python -m tests.benchmark_projects
These are measurements, not assertions on a particular computer's speed.
"""
import json
import statistics
import tempfile
import time
from contextlib import ExitStack
from unittest.mock import patch

from fastapi.testclient import TestClient

from server import db
from server.app import create_app


def measure(call, repeats=5):
    call()  # warm filesystem and SQLite caches
    samples = []
    for _ in range(repeats):
        t = time.perf_counter()
        call()
        samples.append((time.perf_counter() - t) * 1000)
    return round(statistics.median(samples), 2)


def main():
    with tempfile.TemporaryDirectory() as tmp, ExitStack() as closing:
        connect = db.connect

        def tracked(path):
            conn = connect(path)
            closing.callback(conn.close)
            return conn

        closing.enter_context(patch.object(db, "connect", tracked))
        app = create_app(tmp)
        st, conn = app.state.storage, app.state.db()
        client = closing.enter_context(TestClient(app, base_url="http://127.0.0.1:8765"))
        ids = []
        for n in (10, 100, 500):
            with db.immediate(conn):
                for i in range(len(ids), n):
                    pid = st.create()
                    ids.append(pid)
                    db.create_project(conn, pid, f"Show {i} 來賓.wav", original_file="original.wav",
                                      channels=1, sr=48000, samples=480000, duration_s=10, state="ready",
                                      scan={"glitch": {"detected": False, "count": 0, "summary": {}}})
                    # File names only. No decoding or payload reads in this benchmark.
                    for name in ("source.npy", "original.wav", "stages/0_glitch.npy", "preview/s0.webm",
                                 "fixes/0_glitch.json", "peaks/s0.json", "exports/episode.wav"):
                        (st.pdir(pid) / name).write_bytes(b"x" * 256)

            def listing():
                response = client.get("/api/projects")
                response.raise_for_status()
                return response

            data = listing().json()
            assert len(data["projects"]) == n and all(p["size_bytes"] == 7 * 256 for p in data["projects"])
            assert data["total_bytes"] >= n * 7 * 256

            def separate_walks():
                return st.total_size(), {pid: st.size(pid) for pid in ids}

            assert st.usage() == separate_walks()
            print(json.dumps(dict(projects=n, median_ms=dict(single_walk=measure(st.usage),
                               separate_walks=measure(separate_walks), api=measure(listing)))), flush=True)


if __name__ == "__main__":
    main()
