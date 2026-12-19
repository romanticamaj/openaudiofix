"""Exercise a real database through the five successive source trees.

    python -m tests.check_upgrade path/to/020 path/to/021 path/to/030 path/to/040 [path/to/050]

Pass trusted source checkouts including tests. Uses the current Python environment.
Each stage gets a fresh process with shared temporary project data, never a user store.
"""
import hashlib
import io
import json
import os
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

VERSIONS = ("0.2.0", "0.2.1", "0.3.0", "0.4.0", "0.5.0")


def exercise(stage):
    import numpy as np
    import soundfile as sf
    from fastapi.testclient import TestClient
    import openaudiofix
    from openaudiofix import __version__
    from server import app as server_app
    from server.app import create_app
    from server.worker import Worker
    from tests.regression.public_cases import write_case
    from tests.server.test_api import BASE, drain, upload

    assert __version__ == VERSIONS[stage], (__version__, VERSIONS[stage])
    for imported in (openaudiofix, server_app):
        assert Path(imported.__file__).resolve().parents[1] == Path.cwd().resolve(), imported.__file__
    root = Path(os.environ["AFIX_DATA"])
    manifest = root.parent / "history.json"

    def ok(response):
        assert response.status_code == 200, (response.status_code, response.content[:512])
        return response.json()

    with TestClient(create_app(root), base_url=BASE) as c:
        c.worker = Worker(root, "cpu", "upgrade", poll=0)
        if stage == 0:
            source = write_case("glitch", root.parent / "訪談.wav")
            x, sr = sf.read(source)
            mic = root.parent / "second.wav"
            sf.write(mic, np.pad(x[:-4800, 0] * .25, (4800, 0)), sr, subtype="PCM_24")
            ids = [ok(upload(c, file))["id"] for file in (source, mic)]
            drain(c)
            group = ok(c.post("/api/groups", json={"name": "專訪", "projects": ids}))
            state = {"ids": ids, "url": "/api/groups/" + group["id"]}
            ok(c.post(state["url"] + "/run", json={"modules": ["glitch"]}))
            drain(c)
        else:
            state = json.loads(manifest.read_text(encoding="utf-8"))

        url = state["url"]
        first = "/api/projects/" + state["ids"][0]
        data = ok(c.get(url))
        assert data["name"] == "專訪" and all(p["state"] == "done" for p in data["tracks"])
        assert [p["id"] for p in data["tracks"]] == state["ids"]
        assert c.get(first + "/files/preview/s0.webm").content[:4] == bytes.fromhex("1a45dfa3")
        if stage == 1:
            ok(c.post(first + "/clean"))
        if stage >= 2:
            rows = ok(c.get(first + "/fixes"))["fixes"]
            assert rows and all(r["editable"] for r in rows)
            if stage == 2:
                ok(c.patch(first + "/review", json={"key": rows[0]["key"], "action": "flag",
                                                   "rev": data["tracks"][0]["result"]["rev"]}))
                ok(c.post(first + "/run", json={"modules": ["glitch"]}))
                drain(c)
                version = ok(c.get(first))
                assert version["versions"][0]["id"] == "base"
                assert c.get(first + "/versions/base/download.wav").content[:4] == b"RIFF"
                ok(c.post(first + "/versions/base/restore", json={"run_id": version["run_id"]}))
            assert ok(c.get(first + "/fixes"))["fixes"][0]["mark"] == "flag"
        if stage >= 3:
            assert data["kind"] == "multitrack"
            if stage == 3:
                ok(c.post("/api/presets", json={"name": "訪談", "modules": ["glitch"]}))
                trial = ok(c.post(first + "/trial", json={"start": .2, "end": .8, "modules": ["glitch"]}))
                drain(c)
                state["trial"] = trial["id"]
            assert ok(c.get("/api/presets"))["presets"][0]["name"] == "訪談"
            assert ok(c.get(first + "/trial/" + state["trial"]))["state"] == "done"
        if stage == 4:
            analysis = ok(c.post(url + "/sync"))
            assert abs(analysis["tracks"][1]["offset_s"] + .1) < .001, analysis
            controls = [{"id": m["id"], "offset_s": m["offset_s"]} for m in analysis["tracks"]]
            ok(c.post(url + "/mix", json={"source": "processed", "tracks": controls}))
            drain(c)
            rendered = ok(c.get(url + "/mix"))["render"]
            assert rendered["state"] == "done" and not rendered["stale"]
            assert len(ok(c.get("/api/projects"))["projects"]) == 2

        exports = ok(c.post(url + "/export", json={}))
        with zipfile.ZipFile(io.BytesIO(c.get(exports["zip_url"]).content)) as z:
            hashes = sorted(hashlib.sha256(z.read(f)).hexdigest() for f in z.namelist() if f.endswith(".wav"))
        assert len(hashes) == 2 and len(set(hashes)) == 2
        assert state.setdefault("hashes", hashes) == hashes, hashes
        manifest.write_text(json.dumps(state), encoding="utf-8")
        print(__version__, *hashes, flush=True)


def main():
    paths = list(map(Path, sys.argv[1:]))
    if len(paths) == 4:
        paths.append(Path(__file__).resolve().parents[1])
    if len(paths) != len(VERSIONS) or not all((p / "server" / "app.py").is_file() for p in paths):
        raise SystemExit(__doc__)
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, AFIX_DATA=str(Path(tmp) / "data"), AFIX_CONFIG_DIR=str(Path(tmp) / "config"),
                   AFIX_MODELS=str(Path(tmp) / "models"), AFIX_DEFAULT_EXPORT="", PYTHONUTF8="1")
        for index, path in enumerate(paths):
            subprocess.run([sys.executable, "-c", "import runpy, sys; runpy.run_path(sys.argv[1])['exercise'](int(sys.argv[2]))",
                            str(Path(__file__).resolve()), str(index)], env=env, cwd=path.resolve(), check=True)


if __name__ == "__main__":
    main()
