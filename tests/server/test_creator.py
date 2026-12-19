"""Creator workflow regressions, using temporary data and actual WAV decoding/encoding."""
import io
import json
import zipfile

import numpy as np
import pytest
import soundfile as sf
from fastapi.testclient import TestClient

from openaudiofix import cli, modules
from server.app import create_app
from server.storage import Storage
from tests.server.test_api import BASE, client, drain, upload  # noqa: F401
from tests.test_speech_module import fake_vad  # noqa: F401


def audio(tmp_path, hz=48000, seconds=1.0, name="voice.wav"):
    path = tmp_path / name
    x = 0.12 * np.sin(2 * np.pi * 1000 * np.arange(round(hz * seconds)) / hz)
    sf.write(path, x, hz, subtype="PCM_24")
    return path


def test_named_preset_restart_json_cli_and_validation(client, tmp_path, monkeypatch):
    monkeypatch.setenv("AFIX_MODELS", str(tmp_path / "empty"))
    doc = {"name": " 訪談 A ", "modules": ["speech", "glitch"], "params": {"speech": {"min_gap_ms": 500}}}
    result = client.post("/api/presets", json=doc)
    assert result.status_code == 200, result.text
    p = result.json()
    assert p["name"] == "訪談 A" and p["schema_version"] == 1
    assert p["modules"] == ["glitch", "speech"]
    assert p["params"]["speech"]["min_gap_ms"] == 500 and "sensitivity" in p["params"]["speech"]
    assert "silero" in p["missing"]
    assert client.post("/api/presets", json=dict(doc, name="訪談 a")).status_code == 409
    for changes in (dict(modules=["bogus"]), dict(name=" "), dict(modules=[]), dict(schema_version=99),
                    dict(params={"speech": {"min_gap_ms": 5000}}), dict(params={"speech": {"min_gap_ms": True}}),
                    dict(params={"denoise": {}}), dict(params={"speech": {"unknown": 1}})):
        assert client.post("/api/presets", json=dict(doc, **changes)).status_code in (400, 422)
    with TestClient(create_app(tmp_path), base_url=BASE) as c:
        assert c.get("/api/presets").json()["presets"][0]["id"] == p["id"]
        assert c.delete("/api/presets/" + p["id"]).status_code == 200
        assert not c.get("/api/presets").json()["presets"]
    payload = client.post("/api/presets", json={"name": "quick", "modules": ["glitch"]}).json()
    cfg = tmp_path / "fix.json"
    cfg.write_bytes(client.get("/api/presets/" + payload["id"] + "/file").content)
    media = audio(tmp_path)
    out = tmp_path / "repair.wav"
    assert cli.main(["repair", str(media), "--preset", str(cfg), "-o", str(out)]) == 0
    np.testing.assert_array_equal(sf.read(out)[0], sf.read(media)[0])
    cfg.write_text('{"schema_version":1,"modules":["missing"]}', encoding="utf-8")
    assert cli.main(["repair", str(media), "--preset", str(cfg)]) != 0
    assert not (tmp_path / "voice_afix.wav").exists()


def make_batch(client, tmp_path):
    ids = [upload(client, audio(tmp_path, sr, length, f"take{i}.wav"), "same.wav").json()["id"]
           for i, (sr, length) in enumerate([(44100, 0.5), (48000, 1.1)])]
    drain(client)
    url = "/api/groups"
    assert client.post(url, json={"name": "x", "projects": ids, "kind": "typo"}).status_code == 400
    g = client.post(url, json={"name": "episodes", "projects": ids, "kind": "batch"}).json()
    assert g["kind"] == "batch"
    return url + "/" + g["id"], ids


def test_batch_runs_independently_partial_zip_retry_only_failed_and_report(client, tmp_path, monkeypatch):
    url, ids = make_batch(client, tmp_path)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    assert client.worker.run_once()
    with monkeypatch.context() as m:
        m.setattr(modules.get("glitch"), "repair", lambda *a, **kw: 1 / 0)
        assert client.worker.run_once()
    drain(client)
    members = client.get(url).json()["tracks"]
    assert [p["state"] for p in members] == ["done", "failed"]
    rev = members[0]["result"]["rev"]
    report = client.get(url + "/summary.json").json()
    assert [f["state"] for f in report["files"]] == ["done", "failed"]
    assert report["files"][1]["error"] and "detail" not in report["files"][1]
    ex = client.post(url + "/export", json={}).json()
    assert len(ex["tracks"]) == 1 and ex["skipped"] == [ids[1]]
    with zipfile.ZipFile(io.BytesIO(client.get(ex["zip_url"]).content)) as z:
        assert len(z.namelist()) == 2
        assert json.loads(z.read("batch-summary.json"))["files"][1]["state"] == "failed"
    assert client.post(url + "/retry").status_code == 200
    drain(client)
    tracks = client.get(url).json()["tracks"]
    assert tracks[0]["result"]["rev"] == rev
    assert [p["state"] for p in tracks] == ["done", "done"]
    ex = client.post(url + "/export", json={}).json()
    files = [t["files"][0] for t in ex["tracks"]]
    assert len({f["name"] for f in files}) == 2
    info = [sf.info(io.BytesIO(client.get(f["url"]).content)) for f in files]
    assert [(i.samplerate, i.frames) for i in info] == [(44100, 22050), (48000, 52800)]
    outsider = upload(client, audio(tmp_path)).json()["id"]
    assert client.get(url + "/exports.zip", params={"f": f"{outsider}/{files[0]['name']}"}).status_code == 404


def test_batch_pending_only_ignores_previous_results(client, tmp_path):
    url, ids = make_batch(client, tmp_path)
    assert client.post("/api/projects/" + ids[0] + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    original = client.get(url).json()["tracks"][0]["result"]
    data = {"modules": ["glitch"], "pending_only": True}
    assert client.post(url + "/run", json=data).status_code == 200
    drain(client)
    assert client.get(url).json()["tracks"][0]["result"] == original
    assert client.post(url + "/run", json=data).status_code == 409


def test_trial_uses_full_source_decisions_context_and_isolated_playback(client, tmp_path, monkeypatch):
    from openaudiofix.algorithms import declick_detect as detector, declip
    source = audio(tmp_path, 16000, 12)
    pid = upload(client, source).json()["id"]
    drain(client)
    url = "/api/projects/" + pid
    calls = []
    detect = detector.detect_seams
    threshold = declip.estimate_threshold
    def spy(chs, sr):
        calls.append(("glitch", len(chs[0])))
        return detect(chs, sr)
    def measure(x, *a, **kw):
        calls.append(("declip", len(x)))
        return threshold(x, *a, **kw)
    monkeypatch.setattr(detector, "detect_seams", spy)
    monkeypatch.setattr(declip, "estimate_threshold", measure)
    body = {"start": 5.25, "end": 6.25, "modules": ["glitch", "declip"]}
    trial = client.post(url + "/trial", json=body)
    assert trial.status_code == 200, trial.text
    item = trial.json()
    assert item["state"] == "processing" and item["context_frames"] == 7 * 16000
    assert client.post(url + "/trial", json=body).status_code == 409
    drain(client)
    assert sorted(calls) == [("declip", 12 * 16000), ("glitch", 12 * 16000)]
    preview = url + "/trial/" + item["id"]
    r = client.get(preview).json()
    assert r["state"] == "done" and r["samples"] == 16000 and r["start"] == 5.25
    assert r["modules"] == ["declip", "glitch"]
    assert client.get(preview + "/original").status_code == client.get(preview + "/final").status_code == 200
    assert client.get(preview + "/stages").status_code == 404
    assert client.get("/api/projects/" + item["id"]).status_code == 404
    assert client.get(url).json()["state"] == "ready"
    assert len(client.get("/api/projects").json()["projects"]) == 1
    for start, end in ((-1, 2), (12, 13), (1, 1), (2, 1), (0, 12.9), (0, 32)):
        assert client.post(url + "/trial", json=dict(body, start=start, end=end)).status_code == 400
    for start, end in ((0, 0.1), (11.9, 12)):
        r = client.post(url + "/trial", json=dict(body, start=start, end=end)).json()
        drain(client)
        assert client.get(url + "/trial/" + r["id"]).json()["state"] == "done"
    assert len(calls) == 2  # no second whole-file analysis
    assert client.get(preview).status_code == 404
    assert client.delete(url).status_code == 200
    assert not list((tmp_path / "projects").iterdir())


def test_trial_cancel_and_boundary_do_not_change_completed_run(client, tmp_path):
    pid = upload(client, audio(tmp_path, seconds=0.16)).json()["id"]
    url = "/api/projects/" + pid
    drain(client)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    result = client.get(url).json()["result"]
    body = {"modules": ["glitch"], "start": 0, "end": 0.16}
    trial = client.post(url + "/trial", json=body).json()
    path = url + "/trial/" + trial["id"]
    assert client.post(path + "/cancel").json()["state"] == "cancelled"
    assert client.get(path + "/original").status_code == 404
    again = client.post(url + "/trial", json=body).json()
    drain(client)
    assert client.get(url + "/trial/" + again["id"]).json()["state"] == "done"
    assert client.get(url).json()["result"] == result
    assert client.get(url).json()["versions"] == []


def test_project_list_accounts_for_trial_storage_once(client, tmp_path):
    pid = upload(client, audio(tmp_path)).json()["id"]
    drain(client)
    url = "/api/projects/" + pid
    trial = client.post(url + "/trial", json={"modules": ["glitch"], "start": 0.1, "end": 0.9}).json()
    drain(client)
    st = Storage(tmp_path)
    size = st.size(pid) + st.size(trial["id"])
    assert client.get(url).json()["size_bytes"] == size
    listing = client.get("/api/projects").json()
    assert len(listing["projects"]) == 1
    assert listing["projects"][0]["size_bytes"] == size
    assert listing["total_bytes"] >= size


def test_trial_preserves_source_noise_floor_and_actual_dropout_positions(client, tmp_path, monkeypatch, fake_vad):
    from openaudiofix import speech as sp
    from tests.regression.public_cases import write_case
    from tests.test_speech_module import _talk, SR
    st = Storage(tmp_path)
    for module in ("glitch", "speech"):
        src = tmp_path / (module + ".wav")
        if module == "glitch":
            write_case(module, src)
        else:
            sf.write(src, _talk(), SR, subtype="PCM_24")
        pid = upload(client, src).json()["id"]
        drain(client)
        url = "/api/projects/" + pid
        calls = []
        with monkeypatch.context() as m:
            detect = sp.detect
            def observe(tracks, *args, **kwargs):
                calls.append(kwargs.get("floor_db"))
                return detect(tracks, *args, **kwargs)
            m.setattr(sp, "detect", observe)
            trial = client.post(url + "/trial", json={"modules": [module], "start": 4.125, "end": 7.125}).json()
            drain(client)
        info = client.get(url + "/trial/" + trial["id"]).json()
        assert info["state"] == "done", info
        source = st.load(st.source_path(pid))
        if module == "speech":
            assert calls == [sp.noise_floor(sp.frame_level(sp.mono(source), SR))]
        out = st.load(st.stage_path(trial["id"], 0, module))
        preview = out[3 * SR:6 * SR]
        assert client.post(url + "/run", json={"modules": [module]}).status_code == 200
        drain(client)
        complete = st.load(st.stage_path(pid, 0, module))
        start = round(4.125 * SR)
        sel = slice(start, start + len(preview))
        assert not np.array_equal(preview, source[sel])
        if module == "speech":
            assert not np.any(preview[:SR])
            np.testing.assert_array_equal(preview[-SR//2:], complete[sel][-SR//2:])
        else:
            # Edge context can affect the reconstruction. All major defects from the
            # middle of the full take must be repaired within the preview too.
            changes = np.abs(complete[sel] - source[sel]).max(axis=1) > 1e-4
            assert changes.sum() > 50
            assert np.mean(np.any(preview[changes] != source[sel][changes], axis=1)) > .95


def test_trial_cannot_queue_a_missing_gpu(client, tmp_path):
    pid = upload(client, audio(tmp_path)).json()["id"]
    drain(client)
    url = "/api/projects/" + pid
    r = client.post(url + "/trial", json={"modules": ["denoise"], "start": .1, "end": .9})
    assert r.status_code == 409 and r.json()["code"] == "module_not_installed"
    assert "trial_preview" not in client.get(url).json()


def test_invalid_or_busy_trial_releases_parent_before_windows_delete(client, tmp_path, monkeypatch):
    """A rejected request can retain its traceback until cyclic GC. It must not pin the source."""
    import gc
    import weakref

    source = audio(tmp_path, 16000, .75)
    pid = upload(client, source).json()["id"]
    drain(client)
    url = "/api/projects/" + pid
    body = dict(start=0, end=.5, modules=["glitch"])
    parent = Storage(tmp_path).source_path(pid)
    opened = []
    load = Storage.load

    def track(path):
        value = load(path)
        if path == parent:
            opened.append(weakref.ref(value))
        return value

    monkeypatch.setattr(Storage, "load", staticmethod(track))
    was_enabled = gc.isenabled()
    gc.disable()
    try:
        assert client.post(url + "/trial", json=body).status_code == 200
        assert opened
        assert client.post(url + "/trial", json=body).status_code == 409
        assert client.post(url + "/trial", json=dict(body, end=1)).status_code == 400
        assert client.delete(url).status_code == 200
        assert not any(ref() is not None for ref in opened)
        assert not parent.exists()
    finally:
        if was_enabled:
            gc.enable()
