"""Common microphone timeline, real queue, playback and separate exports."""
import io
import json
import zipfile

import numpy as np
import pytest
import soundfile as sf
from fastapi.testclient import TestClient

from server.app import create_app
from server.storage import Storage
from tests.server.test_api import BASE, client, drain, upload  # noqa: F401
from tests.test_sync import recording, sample


def group(client, tmp_path, kind="multitrack"):
    a = recording(16000, 3)
    b = sample(a, 16000, 48000, -.12, 0) * .20
    ids = []
    for values, rate, name in [(a, 16000, "host.wav"), (b, 48000, "guest.wav")]:
        sf.write(tmp_path / name, values, rate, subtype="PCM_24")
        ids.append(upload(client, tmp_path / name).json()["id"])
    drain(client)
    g = client.post("/api/groups", json={"projects": ids, "name": "對談", "kind": kind}).json()
    config = {"source": "original", "tracks": [{"id": ids[0]}, {"id": ids[1], "offset_s": -.12, "bleed_db": 12}]}
    return "/api/groups/" + g["id"], ids, config


def test_sync_mix_preview_and_mixdown_restart_roundtrip(client, tmp_path):
    url, ids, config = group(client, tmp_path)
    analysis = client.post(url + "/sync")
    assert analysis.status_code == 200, analysis.text
    a, b = analysis.json()["tracks"]
    assert a["id"] == ids[0] and a["status"] == "reference"
    assert b["id"] == ids[1] and b["status"] == "matched" and b["offset_s"] == pytest.approx(-.12, abs=.00012)
    assert client.put(url + "/mix/settings", json=config).status_code == 200
    preview = client.post(url + "/mix/preview", json=dict(config, start_s=.25, duration_s=1.5))
    assert preview.status_code == 200, preview.text[:200]
    meta = json.loads(preview.headers["X-Mix-Info"])
    assert meta["origin_s"] == -.12 and meta["frames"] == 72000
    assert meta["leak_seconds"][1] > 1.3
    heard, rate = sf.read(io.BytesIO(preview.content), always_2d=True)
    assert rate == 48000 and heard.shape == (72000, 2)
    r = client.post(url + "/mix", json=config)
    assert r.status_code == 200, r.text
    task = r.json()["id"]
    assert client.get("/api/projects/" + task).status_code == 404
    assert client.post(url + "/mix", json=config).status_code == 409
    drain(client)
    with TestClient(create_app(tmp_path), base_url=BASE) as c:
        data = c.get(url + "/mix").json()
        assert data["analysis"] == analysis.json()
        assert data["settings"]["tracks"][1]["offset_s"] == -.12
        job = data["render"]
        assert job["state"] == "done", job
        assert job["id"] == task and not job["stale"]
        index = c.get("/api/projects").json()
        assert len(index["projects"]) == 2
        assert index["groups"][0]["mix_bytes"] == Storage(tmp_path).size(task) > 0
        assert all(p["state"] == "ready" for p in c.get(url).json()["tracks"])
        links = {f["name"]: f["url"] for f in job["files"]}
        assert "mix.wav" in links and "mix.zip" in links and "manifest.json" in links
        assert c.get(links["mix.wav"], headers={"Range": "bytes=0-9"}).status_code == 206
        zipdata = c.get(links["mix.zip"])
        assert zipdata.status_code == 200
        with zipfile.ZipFile(io.BytesIO(zipdata.content)) as z:
            assert set(z.namelist()) == set(links) - {"mix.zip"}
            manifest = json.loads(z.read("manifest.json"))
            assert manifest["source"] == "original" and manifest["origin_s"] == -.12
            assert manifest["frames"] == 149760 and manifest["rate"] == 48000
            assert manifest["tracks"][1]["leak_seconds"] > 2.6 and manifest["tracks"][1]["bleed_db"] == 12
            mixed, sr = sf.read(io.BytesIO(z.read("mix.wav")), always_2d=True)
            assert mixed.shape == (manifest["frames"], 2) and sr == rate
            np.testing.assert_array_equal(heard, mixed[12000:84000])
            paths = [t["file"] for t in manifest["tracks"]]
            assert len(set(paths)) == 2
            for path in paths:
                info = sf.info(io.BytesIO(z.read(path)))
                assert info.frames == len(mixed) and info.subtype == "FLOAT"
                assert c.get(links[path]).content == z.read(path)
        assert c.get(url + "/mix/" + task + "/files/not_an_export.wav").status_code == 404
        assert c.delete(url).status_code == 200
        assert c.get(links["mix.wav"]).status_code == 404
    assert not Storage(tmp_path).pdir(task).exists()


def test_mix_rejects_batches_invalid_controls_disk_and_cross_group_requests(client, tmp_path, monkeypatch):
    batch, _, bad = group(client, tmp_path, kind="batch")
    for suffix in ("/sync", "/mix/preview", "/mix"):
        assert client.post(batch+suffix, json=bad).status_code == 409
    url, ids, config = group(client, tmp_path)
    assert client.post(url + "/mix", json=dict(config, source="processed")).status_code == 409
    for value in ({"offset_s": 12345}, {"drift_ppm": 2001}, {"gain_db": 25}, {"bleed_db": 50},
                  {"id": ids[0]}, {"id": bad["tracks"][1]["id"]}, {"extra": True}):
        altered = dict(config, tracks=[config["tracks"][0], dict(config["tracks"][1], **value)])
        assert client.post(url + "/mix", json=altered).status_code in (400, 409, 422)
    for changed in ({"start_s": -1}, {"start_s": 4}, {"start_s": 1e308}, {"duration_s": 30.1}, {"duration_s": 0}):
        assert client.post(url + "/mix/preview", json=dict(config, **changed)).status_code in (400, 422)
    muted = dict(config, tracks=[dict(t, mute=True) for t in config["tracks"]])
    assert client.post(url + "/mix", json=muted).status_code == 400
    assert client.get(url + "/mix").json()["render"] is None
    with monkeypatch.context() as m:
        m.setattr(Storage, "free_bytes", lambda self: 1)
        assert client.post(url + "/mix", json=config).json()["code"] == "disk_full"
    r = client.post(url + "/mix", json=config).json()
    assert client.post(url + "/mix/" + r["id"] + "/cancel").json()["state"] == "cancelled"
    drain(client)
    assert client.get(url + "/mix").json()["render"]["state"] == "cancelled"
    task = client.post(url + "/mix", json=config).json()["id"]
    drain(client)
    assert client.get(url + "/mix").json()["render"]["state"] == "done"
    other, _, _ = group(client, tmp_path)
    assert client.get(other + "/mix/" + task + "/files/mix.wav").status_code == 404
    assert client.delete(other + "/mix/" + task).status_code == 404
    assert client.delete(url + "/mix/" + task).status_code == 200
    assert client.get(url + "/mix").json()["render"] is None
    assert len(client.get(url).json()["tracks"]) == 2


def test_processed_mix_overload_and_stale_version_guard(client, tmp_path):
    url, ids, config = group(client, tmp_path)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    config["source"] = "processed"
    config["tracks"][0]["gain_db"] = 12
    job = client.post(url + "/mix", json=config).json()
    drain(client)
    r = client.get(url + "/mix").json()["render"]
    assert r["state"] == "done", r
    assert r["gain_db"] < 0
    file = url + "/mix/" + job["id"] + "/files/mix.wav"
    samples, _ = sf.read(io.BytesIO(client.get(file).content))
    assert np.max(abs(samples)) == pytest.approx(10**(-1/20), abs=1e-6)
    assert client.post("/api/projects/" + ids[1] + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    assert client.get(file).status_code == 409
    assert client.get(url + "/mix").json()["render"]["stale"]
    project = "/api/projects/" + ids[1]
    current = client.get(project).json()
    restore = client.post(project + "/versions/base/restore", json={"run_id": current["run_id"]})
    assert restore.status_code == 200
    # The review token changes, but the restored input to the mixer is byte-identical.
    assert not client.get(url + "/mix").json()["render"]["stale"]
    np.testing.assert_array_equal(sf.read(io.BytesIO(client.get(file).content))[0], samples)
    assert client.post(url + "/export", json={}).status_code == 200
    assert client.delete("/api/projects/" + ids[1]).status_code == 200
    assert not Storage(tmp_path).pdir(job["id"]).exists()


def test_mixer_cancel_during_render_preserves_success_and_does_not_publish_partial_audio(client, tmp_path, monkeypatch):
    from openaudiofix.mix import Timeline
    url, ids, config = group(client, tmp_path)
    first = client.post(url + "/mix", json=config).json()["id"]
    drain(client)
    saved = url + "/mix/" + first + "/files/mix.wav"
    wav = client.get(saved).content
    assert wav[:4] == b"RIFF"
    new = client.post(url + "/mix", json=config).json()["id"]
    blocks = Timeline.blocks

    def cancel_after_one(self, *args, **kw):
        for i, block in enumerate(blocks(self, *args, **kw)):
            if i == 1:
                assert client.post(url + "/mix/" + new + "/cancel").status_code == 200
            yield block

    monkeypatch.setattr(Timeline, "blocks", cancel_after_one)
    drain(client)
    data = client.get(url + "/mix").json()
    assert data["render"]["state"] == "cancelled"
    assert data["previous"]["id"] == first
    assert client.get(url + "/mix/" + new + "/files/mix.wav").status_code == 404
    assert client.get(saved).content == wav
    assert not list(Storage(tmp_path).pdir(new).rglob("*.wav"))


def test_queued_processed_mix_rejects_swapped_input_and_new_member_resets_analyses(client, tmp_path):
    url, ids, config = group(client, tmp_path)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    assert client.post(url + "/sync").status_code == 200
    config["source"] = "processed"
    assert client.post(url + "/mix", json=config).status_code == 200
    assert client.post("/api/projects/" + ids[0] + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    failed = client.get(url + "/mix").json()["render"]
    assert failed["state"] == "failed" and failed["error"]["code"] == "mix_stale"
    with open(tmp_path / "guest.wav", "rb") as f:
        added = client.post("/api/projects", files={"file": ("third.wav", f)}, data={"group": url.split("/")[-1]})
        assert added.status_code == 200
    drain(client)
    data = client.get(url + "/mix").json()
    assert data["settings"] is None and data["analysis"] is None and data["render"]["stale"]
    assert client.post(url + "/mix", json=config).status_code == 409


def test_waveforms_show_true_input_peaks_even_with_opposite_stereo_phase(client, tmp_path):
    url, ids, _ = group(client, tmp_path)
    assert client.get(url + "/mix/waveforms?source=processed").status_code == 409
    item = np.zeros((16000, 2))
    item[4000] = [.875, -.875]
    path = tmp_path / "stereo.wav"
    sf.write(path, item, 16000, subtype="PCM_24")
    with path.open("rb") as f:
        added = client.post("/api/projects", files={"file": ("stereo.wav", f)}, data={"group": url.split("/")[-1]})
    drain(client)
    waves = client.get(url + "/mix/waveforms?source=original").json()["tracks"]
    assert [w["id"] for w in waves] == [*ids, added.json()["id"]]
    peaks = waves[2]["peaks"]
    assert 300 < len(peaks) <= 1024
    assert peaks[len(peaks)//4] == .875 and sum(peaks) == .875
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    result = client.get(url + "/mix/waveforms?source=processed")
    assert result.status_code == 200, (result.text, [(p["state"], p.get("error")) for p in client.get(url).json()["tracks"]])
    assert len(result.json()["tracks"]) == 3
    batch, _, _ = group(client, tmp_path, kind="batch")
    assert client.get(batch + "/mix/waveforms").status_code == 409


def test_mix_cancel_after_last_progress_does_not_leave_hidden_exports(client, tmp_path, monkeypatch):
    from server import mixing
    url, _, config = group(client, tmp_path)
    mid = client.post(url + "/mix", json=config).json()["id"]
    render = mixing.render

    def just_before_commit(*args, **kw):
        result = render(*args, **kw)
        assert client.post(url + "/mix/" + mid + "/cancel").status_code == 200
        return result

    monkeypatch.setattr(mixing, "render", just_before_commit)
    drain(client)
    assert client.get(url + "/mix").json()["render"]["state"] == "cancelled"
    assert not list(Storage(tmp_path).pdir(mid).rglob("*.wav"))
    assert not list(Storage(tmp_path).pdir(mid).rglob("*.zip"))


def test_rejected_mix_requests_do_not_lock_sources_on_windows(client, tmp_path, monkeypatch):
    import gc
    import weakref
    url, ids, config = group(client, tmp_path)
    refs = []
    load = Storage.load

    def tracked(path):
        value = load(path)
        refs.append(weakref.ref(value))
        return value

    monkeypatch.setattr(Storage, "load", staticmethod(tracked))
    monkeypatch.setattr(Storage, "free_bytes", lambda self: 1)
    was_enabled = gc.isenabled()
    gc.disable()
    try:
        assert client.post(url + "/mix/preview", json=dict(config, start_s=999)).status_code == 400
        assert client.post(url + "/mix", json=config).json()["code"] == "disk_full"
        assert client.delete(url).status_code == 200
        assert not any(ref() is not None for ref in refs)
        assert all(not Storage(tmp_path).pdir(pid).exists() for pid in ids)
    finally:
        if was_enabled:
            gc.enable()
