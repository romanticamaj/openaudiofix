"""Gate: how the plug-in finds, downloads and checks the model of background repair.

The plug-in looks in three places: the file AFIX_VOICE_MODEL names, the user's data folder, and the folder
an installer fills for every user of the computer. Its own download goes to the user's folder, and nothing
is installed or loaded unless it is the published model, byte for byte. These tests drive the plug-in's
code through afix_editor_snapshot against a web server on this computer, so they need no internet.

Most of them use small stand-in files. The ones that install a model need the published file:

    AFIX_DENOISE_MODEL    mossformer2_se_48k.onnx, created by native/tools/export_denoise_model.py
    AFIX_REQUIRE_DENOISE  1 turns a missing or different model from a skip into a failure

    python -m pytest tests/parity/test_plugin_model.py -q
"""
import hashlib
import http.server
import os
import shutil
import subprocess
import threading
import time
import zipfile
from pathlib import Path

import numpy as np
import pytest

from tests.parity import corpus
from tests.parity.test_plugin_parity import REPO, STEP, plugin_host, through_plugin

pytestmark = pytest.mark.native

NAME = "mossformer2_se_48k.onnx"
ARCHIVE = "OpenAudioFix-Voice-background-repair-model.zip"
BYTES = 228458574
HASH = "9687034cef336f12192a65e4ac8e37ac8820e2f683728e7107326a9680c7b080"


def tool():
    exe = "afix_editor_snapshot.exe" if os.name == "nt" else "afix_editor_snapshot"
    tests = REPO / "build" / "native" / "native" / "tests"
    built = [p for p in (tests / exe, tests / "Release" / exe) if p.is_file()]
    found = os.environ.get("AFIX_NATIVE_PRESET_TOOL") or (built[0] if built else None)
    if found and os.path.isfile(found):
        return str(found)
    message = "the plug-in is not built (cmake --preset native && cmake --build --preset native)"
    if os.environ.get("AFIX_REQUIRE_NATIVE") == "1":
        pytest.fail(message)
    pytest.skip(message)


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


@pytest.fixture(scope="session")
def published():
    """The published model. An export that differs from it must not pass for it."""
    given = os.environ.get("AFIX_DENOISE_MODEL", "")
    required = os.environ.get("AFIX_REQUIRE_DENOISE") == "1"
    if not given or not os.path.isfile(given):
        message = "AFIX_DENOISE_MODEL does not name the model"
    elif os.path.getsize(given) != BYTES or digest(given) != HASH:
        message = f"{given} is not the published model (SHA-256 {HASH})"
    else:
        return Path(given)
    pytest.fail(message) if required else pytest.skip(message)


@pytest.fixture(scope="session")
def published_archive(published, tmp_path_factory):
    path = tmp_path_factory.mktemp("archive") / ARCHIVE
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as z:
        z.write(published, NAME)
        z.writestr("MOSSFORMER2-LICENSE.txt", "licence text\n")
    return path


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def do_GET(self):
        served = self.server.served.get(self.path.lstrip("/"))
        if served is None:
            self.send_error(404)
            return
        source, mode = served
        size = os.path.getsize(source)
        self.send_response(200)
        self.send_header("Content-Type", "application/zip")
        self.send_header("Content-Length", str(size))
        self.end_headers()
        sent = 0
        try:
            with open(source, "rb") as f:
                while True:
                    block = f.read(4096 if mode == "slow" else 1 << 20)
                    if not block or (mode == "cut" and sent >= size // 2):
                        break
                    self.wfile.write(block)
                    self.wfile.flush()
                    sent += len(block)
                    if mode == "slow":
                        time.sleep(0.02)
        except OSError:
            pass  # the plug-in cancelled

    def log_message(self, *args):
        pass


@pytest.fixture
def web():
    """Serves files under a name: web(name, path, mode) returns the address."""
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.served = {}
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def serve(name, path=None, mode="whole"):
        if path is not None:
            server.served[name] = (str(path), mode)
        return f"http://127.0.0.1:{server.server_address[1]}/{name}"

    yield serve
    server.shutdown()
    server.server_close()


def place(source, folder):
    """Puts the model into a folder without copying 228 MB when the file system allows a link."""
    folder.mkdir(parents=True, exist_ok=True)
    try:
        os.link(source, folder / NAME)
    except OSError:
        shutil.copyfile(source, folder / NAME)


def environment(tmp_path, **more):
    env = {k: v for k, v in os.environ.items() if k not in ("AFIX_VOICE_MODEL", "AFIX_VOICE_SHARED", "AFIX_VOICE_MODEL_URL")}
    env.update(AFIX_VOICE_DATA=str(tmp_path / "takes"), AFIX_VOICE_SHARED=str(tmp_path / "shared"), **more)
    return env


def model(tmp_path, *command, **more):
    done = subprocess.run([tool(), "--model", *command], capture_output=True, text=True, timeout=900,
                          env=environment(tmp_path, **more))
    assert done.returncode == 0, done.stdout + done.stderr
    line = done.stdout.strip().splitlines()[-1]
    head, _, file = line.partition(" file=")
    fields = dict(item.split("=", 1) for item in head.split(" ") if "=" in item)
    fields["file"] = Path(file)
    fields["line"] = line
    return fields


def leftovers(tmp_path):
    folder = tmp_path / "models"
    return sorted(p.name for p in folder.iterdir()) if folder.is_dir() else []


def stand_in(tmp_path, entries):
    path = tmp_path / "stand-in.zip"
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for name, data in entries.items():
            z.writestr(name, data)
    return path


# ---------------------------------------------------------------------------------------------
# Finding the model
# ---------------------------------------------------------------------------------------------

def test_without_a_model_the_user_folder_is_where_it_belongs(tmp_path):
    found = model(tmp_path, "status")
    assert found["state"] == "missing" and found["failure"] == "none"
    assert found["file"] == tmp_path / "models" / NAME


def test_a_file_of_another_size_is_damaged(tmp_path):
    (tmp_path / "models").mkdir()
    (tmp_path / "models" / NAME).write_bytes(b"cut short" * 100)
    assert model(tmp_path, "status")["state"] == "damaged"


def test_a_named_file_is_used_as_it_is(tmp_path):
    own = tmp_path / "own export.onnx"
    own.write_bytes(b"a developer's own export")
    found = model(tmp_path, "status", AFIX_VOICE_MODEL=str(own))
    assert found["state"] == "ready" and found["file"] == own
    assert model(tmp_path, "status", AFIX_VOICE_MODEL=str(tmp_path / "absent.onnx"))["state"] == "missing"


def test_the_shared_folder_serves_every_user(tmp_path, published):
    place(published, tmp_path / "shared")
    found = model(tmp_path, "status")
    assert found["state"] == "ready" and found["file"] == tmp_path / "shared" / NAME
    place(published, tmp_path / "models")
    assert model(tmp_path, "status")["file"] == tmp_path / "models" / NAME


def test_an_altered_model_is_refused(tmp_path, published):
    """Right name and size, one byte different: never loaded, and the shared copy is used instead."""
    (tmp_path / "models").mkdir()
    altered = tmp_path / "models" / NAME
    shutil.copyfile(published, altered)
    with open(altered, "r+b") as f:
        f.seek(BYTES // 2)
        byte = f.read(1)
        f.seek(BYTES // 2)
        f.write(bytes([byte[0] ^ 1]))
    assert model(tmp_path, "status")["state"] == "damaged"

    host, bundle = plugin_host()
    audio, sr = corpus.demo()
    audio[:sr].astype("<f8").tofile(tmp_path / "in.f64")
    done = subprocess.run([host, bundle, "--repair", "--sr", str(sr), "--channels", "1", "--in", str(tmp_path / "in.f64"),
                           "--out", str(tmp_path / "out.f32"), "--set", "Full background repair=1"],
                          capture_output=True, text=True, env=environment(tmp_path))
    assert done.returncode != 0 and "Repair failed" in done.stdout + done.stderr, done.stdout + done.stderr

    place(published, tmp_path / "shared")
    found = model(tmp_path, "status")
    assert found["state"] == "ready" and found["file"] == tmp_path / "shared" / NAME


# ---------------------------------------------------------------------------------------------
# Downloading it
# ---------------------------------------------------------------------------------------------

@pytest.mark.parametrize("entries", [
    {NAME: b"not the network" * 1000},
    {"README.txt": b"no model in here"},
], ids=["another-model", "no-model"])
def test_an_archive_without_the_published_model_installs_nothing(tmp_path, web, entries):
    address = web(ARCHIVE, stand_in(tmp_path, entries))
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL=address)
    assert done["state"] == "missing" and done["failure"] == "damaged", done["line"]
    assert leftovers(tmp_path) == []


def test_something_that_is_no_archive_installs_nothing(tmp_path, web):
    page = tmp_path / "page.html"
    page.write_bytes(b"<html>Sign in to continue</html>" * 50)
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL=web(ARCHIVE, page))
    assert done["state"] == "missing" and done["failure"] == "damaged", done["line"]
    assert leftovers(tmp_path) == []


def test_a_missing_archive_is_a_network_failure(tmp_path, web):
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL=web("absent.zip"))
    assert done["state"] == "missing" and done["failure"] == "network", done["line"]
    assert leftovers(tmp_path) == []


def test_an_unreachable_server_is_a_network_failure(tmp_path):
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL="http://127.0.0.1:9/" + ARCHIVE)
    assert done["state"] == "missing" and done["failure"] == "network", done["line"]


def test_a_transfer_that_breaks_off_installs_nothing(tmp_path, web):
    archive = stand_in(tmp_path, {NAME: os.urandom(600000)})
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL=web(ARCHIVE, archive, "cut"))
    assert done["state"] == "missing" and done["failure"] in ("network", "damaged"), done["line"]
    assert leftovers(tmp_path) == []


def test_a_cancelled_download_leaves_nothing_behind(tmp_path, web):
    archive = stand_in(tmp_path, {NAME: os.urandom(600000)})
    done = model(tmp_path, "download", "--cancel", AFIX_VOICE_MODEL_URL=web(ARCHIVE, archive, "slow"))
    assert done["state"] == "missing" and done["failure"] == "none", done["line"]
    assert 0 < float(done["progress"]) < 0.9
    assert leftovers(tmp_path) == []


def test_a_failed_download_keeps_the_button(tmp_path, web):
    (tmp_path / "models").mkdir()
    (tmp_path / "models" / NAME).write_bytes(b"cut short")
    done = model(tmp_path, "editor", AFIX_VOICE_MODEL_URL=web("absent.zip"))
    assert done["state"] == "damaged" and done["failure"] == "network" and done["button"] == "shown", done["line"]
    assert 'label="Download again"' in done["line"]


def test_the_download_installs_the_published_model(tmp_path, web, published, published_archive, record_property,
                                                   monkeypatch):
    """Download, then a repair with nothing but the downloaded file: the plug-in must match the core."""
    done = model(tmp_path, "download", AFIX_VOICE_MODEL_URL=web(ARCHIVE, published_archive))
    assert done["state"] == "ready" and done["failure"] == "none", done["line"]
    assert done["file"] == tmp_path / "models" / NAME and float(done["progress"]) > 0.9
    assert digest(done["file"]) == HASH
    assert leftovers(tmp_path) == ["MOSSFORMER2-LICENSE.txt", NAME]

    corpus.core_tool()
    monkeypatch.delenv("AFIX_VOICE_MODEL", raising=False)
    monkeypatch.setenv("AFIX_VOICE_SHARED", str(tmp_path / "shared"))
    audio, sr = corpus.demo()
    audio = np.ascontiguousarray(audio[:2 * sr], dtype=np.float32).astype(np.float64)
    expected, _ = corpus.native(audio, sr, ["denoise"], {}, tmp_path, ["--denoise-model", str(published)])
    actual = through_plugin(audio, sr, ["denoise"], {}, tmp_path).astype(np.float64)
    assert not np.array_equal(actual, audio), "the plug-in played the capture back unrepaired"
    error = float(np.max(np.abs(actual - expected.astype(np.float32).astype(np.float64))))
    record_property("max_abs_error", error)
    assert error <= STEP * max(1.0, float(np.max(np.abs(expected)))), f"max abs error {error:.3e}"


def test_the_button_downloads_and_then_goes_away(tmp_path, web, published_archive):
    done = model(tmp_path, "editor", AFIX_VOICE_MODEL_URL=web(ARCHIVE, published_archive))
    assert done["state"] == "ready" and done["failure"] == "none", done["line"]
    assert done["button"] == "hidden" and done["cancel"] == "seen", done["line"]
