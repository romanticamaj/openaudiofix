"""Optional long microphone test. Generates temporary decoded sources and verifies the real mix queue.

    python -m tests.check_long_mix --minutes 60

Allow 16 GB of free temporary storage for one hour or 31 GB for two hours.
No input files, network or GPU required.
"""
import argparse
import io
import json
import os
import shutil
import tempfile
import time
import zipfile
from contextlib import ExitStack
from pathlib import Path
from unittest.mock import patch

import numpy as np
import soundfile as sf
from fastapi.testclient import TestClient
from scipy import signal

from openaudiofix import mix
from server import db
from server.app import create_app
from server.storage import Storage
from server.worker import Worker

OFFSET = -0.1286
DRIFT = 136.75
GID = "abcd00000001"


def sources(folder, conn, seconds):
    """Seed the decoded source layer. Use a shared, non-periodic signal on two sample clocks."""
    st = Storage(folder)
    db.create_group(conn, GID, "Long microphones")
    rng = np.random.default_rng(20261219)
    sr = 8000
    sound = signal.sosfilt(signal.butter(4, [200, 2300], fs=sr, btype="bandpass", output="sos"),
                           rng.normal(0, .09, sr * (seconds + 4)))
    ids = []
    for index, (rate, offset, ppm, level) in enumerate([(48000, 0, 0, 1), (44100, OFFSET, DRIFT, .22)]):
        pid = st.create()
        ids.append(pid)
        frames = seconds * rate
        data = np.lib.format.open_memmap(st.source_path(pid), mode="w+", dtype="float64", shape=(frames, 1))
        for first in range(0, frames, rate * 4):
            last = min(first + rate * 4, frames)
            pos = (np.arange(first, last) * ((1 + ppm / 1e6) / rate) + offset + 1) * sr
            a = pos.astype(np.int64)
            x = sound[a] + (pos - a) * (sound[a + 1] - sound[a])
            data[first:last, 0] = level * x * (.65 + .35 * np.sin(pos * .0017))
        data.flush()
        del data
        db.create_project(conn, pid, f"mic-{index}.wav", state="ready", sr=rate, duration_s=seconds, channels=1,
                          samples=frames, group_id=GID, track=index)
    return ids


def check(folder, seconds):
    metrics = dict(seconds=seconds)
    started = time.perf_counter()

    def step(label):
        nonlocal started
        now = time.perf_counter()
        metrics[label] = round(now - started, 3)
        started = now
        print(label, metrics[label], flush=True)

    with ExitStack() as stack:
        connect = db.connect

        def tracked(path):
            conn = connect(path)
            stack.callback(conn.close)
            return conn

        stack.enter_context(patch.object(db, "connect", tracked))
        app = create_app(folder)
        worker = Worker(folder, "cpu", "long-mix", poll=0)
        ids = sources(folder, worker.conn, seconds)
        step("generate_s")
        client = stack.enter_context(TestClient(app, base_url="http://127.0.0.1:8765"))
        url = "/api/groups/" + GID
        waves = client.get(url + "/mix/waveforms").raise_for_status().json()["tracks"]
        assert len(waves) == 2 and all(len(row["peaks"]) == 640 and max(row["peaks"]) > 0 for row in waves)
        step("waveforms_s")
        result = client.post(url + "/sync").raise_for_status().json()["tracks"][1]
        assert result["status"] == "matched" and result["drift_ppm"] is not None, result
        off, drift = result["offset_s"], result["drift_ppm"]
        metrics.update(offset_s=off, drift_ppm=drift, anchors=len(result["anchors"]))
        start_error = off - OFFSET
        end_error = start_error + seconds * (drift - DRIFT) / 1e6
        metrics.update(start_error_ms=round(start_error * 1e3, 6), end_error_ms=round(end_error * 1e3, 6))
        assert max(abs(start_error), abs(end_error)) < .00025, metrics
        step("sync_s")
        settings = dict(source="original", tracks=[
            dict(id=ids[0]),
            dict(id=ids[1], offset_s=off, drift_ppm=drift, bleed_db=9),
        ])
        previews = []
        for start in [0, seconds / 2 + .125, seconds - 2]:
            response = client.post(url + "/mix/preview", json=dict(settings, start_s=start, duration_s=3))
            response.raise_for_status()
            meta = json.loads(response.headers["X-Mix-Info"])
            assert meta["gain_db"] == 0 and meta["leak_seconds"][1] > 1.5, meta
            audio, sr = sf.read(io.BytesIO(response.content), dtype="int32")
            assert sr == mix.RATE and audio.shape == (meta["frames"], 2)
            previews.append((round(start * sr), audio))
        step("three_previews_s")
        task = client.post(url + "/mix", json=settings).raise_for_status().json()["id"]
        assert worker.run_once()
        job = client.get(url + "/mix").raise_for_status().json()["render"]
        assert job["state"] == "done" and job["id"] == task and not job["stale"], job
        assert 0 < job["peak"] <= mix.PEAK_LIMIT and job["gain_db"] == 0
        assert seconds - .5 < job["leak_seconds"][1] <= seconds
        step("render_and_zip_s")
        st = Storage(folder)
        exports = st.pdir(task) / "exports"
        urls = {item["name"]: item["url"] for item in job["files"]}
        for name in ("mix.wav", "mix.zip"):
            byte_range = client.get(urls[name], headers={"Range": "bytes=0-31"})
            assert byte_range.status_code == 206 and len(byte_range.content) == 32
        with zipfile.ZipFile(exports / "mix.zip") as archive:
            assert archive.testzip() is None and set(archive.namelist()) == set(urls) - {"mix.zip"}
            manifest = json.loads(archive.read("manifest.json"))
            assert manifest["frames"] == job["frames"] and manifest["rate"] == mix.RATE
            # The later end is the first track on short takes. Clock drift can
            # reverse the end ordering in a long take.
            duration = max(seconds, off + seconds * (1 + drift / 1e6)) - min(0, off)
            assert abs(job["frames"] / mix.RATE - duration) < 2 / mix.RATE
        for name in ("mic-01.wav", "mic-02.wav", "mix.wav"):
            with sf.SoundFile(exports / name) as audio:
                assert audio.channels == 2 and audio.samplerate == mix.RATE and len(audio) == job["frames"]
                assert audio.subtype == ("PCM_24" if name == "mix.wav" else "FLOAT")
                if name == "mix.wav":
                    for start, expected in previews:
                        audio.seek(start)
                        np.testing.assert_array_equal(audio.read(len(expected), dtype="int32"), expected)
        metrics.update(frames=job["frames"], zip_bytes=(exports / "mix.zip").stat().st_size,
                       preview_frames_checked=sum(len(audio) for _, audio in previews))
        step("verify_s")
        assert client.delete(url).is_success
        assert not any((folder / "projects").iterdir())
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--minutes", type=int, choices=range(1, 121), default=60, metavar="1..120")
    seconds = parser.parse_args().minutes * 60
    with tempfile.TemporaryDirectory(prefix="afix-long-") as tmp:
        directory = Path(tmp)
        if shutil.disk_usage(tmp).free < (seconds + 1) * 4_100_000 + 1024**3:
            raise SystemExit("Insufficient space on the temporary volume.")
        with patch.dict(os.environ, AFIX_CONFIG_DIR=str(directory / "config"), AFIX_MODELS=str(directory / "models"),
                        AFIX_DEFAULT_EXPORT="", AFIX_GPU_INSTALL="0"):
            metrics = check(directory / "data", seconds)
    print(json.dumps(metrics, sort_keys=True))


if __name__ == "__main__":
    main()
