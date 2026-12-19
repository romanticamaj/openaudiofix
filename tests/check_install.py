"""Optional smoke test for a CPU wheel installed with [server], outside the source tree.

Build the web app first. Run from the repository root with the *installed* interpreter:
    /path/to/venv/bin/python -I tests/check_install.py
"""
import io
import json
import os
import socket
import subprocess
import sysconfig
import tempfile
import threading
import time
import zipfile
from concurrent.futures import ThreadPoolExecutor
from importlib.metadata import distribution
from pathlib import Path
from urllib.request import Request, urlopen

import numpy as np
import soundfile as sf
import uvicorn

import openaudiofix
import server
from openaudiofix import modules
from server.app import create_app
from server.worker import Worker


def check_cli(folder):
    exe = Path(sysconfig.get_path("scripts")) / ("afix.exe" if os.name == "nt" else "afix")

    def run(*args):
        result = subprocess.run([exe, *args], cwd=folder, encoding="utf-8", capture_output=True, timeout=60)
        assert result.returncode == 0, result.stderr
        return result.stdout

    assert run("--version").strip() == f"afix {openaudiofix.__version__}"
    src, preset, out = folder / "原音 1.wav", folder / "訪談.json", folder / "交付.wav"
    rate = 16000
    t = np.arange(rate * 6) / rate
    signal = .808 * np.sin(2*np.pi*60*t) + .148 * np.sin(2*np.pi*120*t - np.pi/2)
    sf.write(src, signal, rate, subtype="PCM_24")
    original = src.read_bytes()
    scan = json.loads(run("scan", src, "--json"))
    assert scan["hum"]["detected"] and scan["speech"]["summary"]["deferred"]
    preset.write_text(json.dumps({"name": "訪談", "modules": ["hum"], "params": {"hum": {"strength": 100}}}),
                      encoding="utf-8")
    log = run("repair", src, "--preset", preset, "-o", out)
    assert "diff, -" in log and "byte-exact" not in log
    fixed, sr = sf.read(out)
    assert sr == rate and fixed.shape == signal.shape and np.isfinite(fixed).all()
    assert np.std(fixed[sr:-sr]) < .05 * np.std(signal[sr:-sr])
    assert src.read_bytes() == original and sf.info(out).subtype == "PCM_24"
    assert sf.info(folder / "交付_diff.wav").frames == len(signal)
    assert "hum" in (folder / "交付_fixes.csv").read_text("utf-8")


def check_server(folder, sock):
    host, port = sock.getsockname()
    os.environ["AFIX_PORT"] = str(port)
    app = create_app(folder)
    worker = Worker(folder, "cpu", "wheel", poll=0)
    srv = uvicorn.Server(uvicorn.Config(app, log_level="error", access_log=False))
    thread = threading.Thread(target=srv.run, kwargs={"sockets": [sock]}, daemon=True)

    def request(path, method="GET", raw=False):
        req = Request(f"http://{host}:{port}{path}", data=b"{}" if method == "POST" else None,
                      headers={"Content-Type": "application/json"}, method=method)
        with urlopen(req, timeout=60) as response:
            body = response.read()
        return body if raw or not body else json.loads(body)

    thread.start()
    try:
        expiry = time.monotonic() + 30
        while thread.is_alive() and not srv.started and time.monotonic() < expiry:
            time.sleep(.05)
        assert srv.started and b"<html" in request("/", raw=True)
        assert request("/api/health")["ok"]
        path = "/api/projects/" + request("/api/examples/glitch", "POST")["id"]
        for _ in range(10):
            if not worker.run_once():
                break
        project = request(path)
        assert project["state"] == "done" and project["result"]["counts"]["glitch"] > 0
        # Concurrent browser views can request the same cold cache entry.
        def view(width):
            return request(f"{path}/spectrogram?src=s0&t0=0&t1=10&w={width}&h=160", raw=True)

        with ThreadPoolExecutor(max_workers=6) as pool:
            for width in (318, 858, 1024):
                pictures = list(pool.map(view, [width] * 12))
                image = pictures[0]
                assert image.startswith(b"\x89PNG\r\n\x1a\n") and image[-8:-4] == b"IEND"
                assert int.from_bytes(image[16:20], "big") == width
                assert int.from_bytes(image[20:24], "big") == 160
                assert all(other == image for other in pictures)
        assert not list(folder.rglob("spec_*.tmp"))
        download = request(path + "/export", "POST")
        with zipfile.ZipFile(io.BytesIO(request(download["zip_url"], raw=True))) as archive:
            assert archive.testzip() is None
            wav = next(f for f in archive.namelist() if f.endswith("_afix.wav"))
            info = sf.info(io.BytesIO(archive.read(wav)))
            assert (info.frames, info.samplerate, info.channels) == (480000, 48000, 2)
        request(path, "DELETE")
    finally:
        srv.should_exit = True
        thread.join(timeout=20)
        assert not thread.is_alive()
        # In this test the API and worker run in our own process. Release the
        # connections held by the main thread before deleting the test database.
        worker.conn.close()
        app.state.db().close()
        app.state.gpu.conn.close()


def main():
    package = distribution("openaudiofix")
    assert package.version == openaudiofix.__version__
    for module in (server, openaudiofix):
        expected = package.locate_file(module.__name__ + "/__init__.py")
        assert Path(module.__file__).samefile(expected), "Run against the wheel, without an editable checkout."
    assert package.locate_file("openaudiofix/gpu-requirements.txt").is_file()
    assert {"hum", "mouth", "sibilance", "plosive"} <= {m.id for m in modules.all_modules()}
    web = Path(__file__).resolve().parents[1] / "web" / "dist"
    assert (web / "index.html").is_file(), "Run npm --prefix web run build first."
    with tempfile.TemporaryDirectory(prefix="afix-wheel-") as root, socket.socket() as sock:
        folder = Path(root)
        os.environ.update(PYTHONPATH="", PYTHONUTF8="1", AFIX_WEB_DIST=str(web), AFIX_DEFAULT_EXPORT="",
                          AFIX_CONFIG_DIR=str(folder / "config"), AFIX_MODELS=str(folder / "models"),
                          AFIX_GPU_INSTALL="0")
        sock.bind(("127.0.0.1", 0))
        check_cli(folder)
        check_server(folder / "data", sock)
    print(f"Installed OpenAudioFix {package.version}: CLI, preset, API, CPU queue, 36 concurrent spectrogram requests and ZIP passed.")


if __name__ == "__main__":
    main()
