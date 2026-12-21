"""Mix meters, levelled copies and the smaller mix-only export. Ordinary exports stay byte-identical."""
import io
import json
import zipfile

import numpy as np
import pytest
import soundfile as sf

from server import mixing
from server.storage import Storage
from tests.server.test_api import client, drain, upload  # noqa: F401
from tests.server.test_mixing import group


def rendered(client, url, config, **extra):
    r = client.post(url + "/mix", json=dict(config, **extra))
    assert r.status_code == 200, r.text
    drain(client)
    job = client.get(url + "/mix").json()["render"]
    assert job["state"] == "done" and job["id"] == r.json()["id"], job
    return job, {f["name"]: f["url"] for f in job["files"]}


def stress(client, tmp_path):
    """Two identical tones at a quarter of the rate. Their peaks fall between the samples."""
    sr = 48000
    t = np.arange(4 * sr)
    x = .75 * np.sin(np.pi / 2 * t + np.pi / 4)
    fade = np.minimum(1, np.minimum(t, t[::-1]) / (.025 * sr))
    ids = []
    for name in ("a.wav", "b.wav"):
        sf.write(tmp_path / name, x * fade, sr, subtype="PCM_24")
        ids.append(upload(client, tmp_path / name).json()["id"])
    drain(client)
    g = client.post("/api/groups", json={"projects": ids, "name": "peaks", "kind": "multitrack"}).json()
    return "/api/groups/" + g["id"], {"source": "original", "tracks": [{"id": i} for i in ids]}


def test_mix_meters_and_levelled_copy_leave_every_export_unchanged(client, tmp_path):
    url, _, config = group(client, tmp_path)
    job, links = rendered(client, url, config)
    assert job["stems"] and job["copies"] == []
    meter = job["loudness"]
    assert meter["lufs"] < -9 and meter["peak_dbfs"] == pytest.approx(20 * np.log10(job["peak"]), abs=.01)
    assert meter["true_peak_dbtp"] >= meter["peak_dbfs"] - .2
    before = {name: client.get(link).content for name, link in links.items()}
    base = url + "/mix/" + job["id"]
    # A mix exported before this reading existed is metered on request, with the same result.
    (Storage(tmp_path).pdir(job["id"]) / "cache" / "loudness.json").unlink()
    assert client.get(url + "/mix").json()["render"]["loudness"] is None
    assert client.get(base + "/loudness").json() == meter
    assert client.get(url + "/mix").json()["render"]["loudness"] == meter
    for body in ({"target": 0}, {"target": -16, "ceiling": 1}):
        assert client.post(base + "/level", json=body).status_code == 400
    copy = client.post(base + "/level", json={"target": -20, "ceiling": -1})
    assert copy.status_code == 200, copy.text
    copy = copy.json()
    assert copy["name"] == "mix_-20LUFS_-1dBTP.wav" and not copy["limited"] and copy["limited_by"] is None
    assert copy["measurement"]["lufs"] == pytest.approx(-20, abs=.15)
    raw = client.get(copy["url"])
    assert raw.status_code == 200 and sf.info(io.BytesIO(raw.content)).subtype == "PCM_24"
    y, rate = sf.read(io.BytesIO(raw.content), always_2d=True)
    x, _ = sf.read(io.BytesIO(before["mix.wav"]), always_2d=True)
    assert rate == 48000 and y.shape == x.shape
    np.testing.assert_allclose(y, x * 10 ** (copy["gain_db"] / 20), atol=2 ** -22)
    assert {name: client.get(link).content for name, link in links.items()} == before
    with zipfile.ZipFile(io.BytesIO(before["mix.zip"])) as z:
        assert copy["name"] not in z.namelist()
        assert "loudness" not in json.loads(z.read("manifest.json"))
    # Asking for more loudness than the ceiling allows keeps the ceiling and says what stopped it.
    loud = client.post(base + "/level", json={"target": -9, "ceiling": -1}).json()
    stopped = "true_peak" if meter["true_peak_dbtp"] >= meter["peak_dbfs"] else "sample_peak"
    assert loud["limited"] and loud["limited_by"] == stopped
    assert loud["measurement"]["lufs"] < -9.5 and loud["measurement"]["true_peak_dbtp"] <= -1
    assert {name: client.get(link).content for name, link in links.items()} == before
    listed = client.get(url + "/mix").json()["render"]["copies"]
    assert listed == [copy, loud]
    assert client.get(base + "/files/mix_-1LUFS_-1dBTP.wav").status_code == 404
    other, _, _ = group(client, tmp_path)
    assert client.get(other + "/mix/" + job["id"] + "/loudness").status_code == 404
    assert client.post(other + "/mix/" + job["id"] + "/level", json={}).status_code == 404


def test_true_peak_above_the_sample_peak_is_reported_and_the_copy_names_its_limit(client, tmp_path):
    url, config = stress(client, tmp_path)
    job, links = rendered(client, url, config)
    meter = job["loudness"]
    # The mix honours its -1 dBFS sample ceiling and still reconstructs above full scale.
    assert meter["peak_dbfs"] == pytest.approx(-1, abs=.01)
    assert meter["true_peak_dbtp"] > 1.5
    base = url + "/mix/" + job["id"]
    # This tone is far louder than any target, so the copy is turned down and nothing limits it.
    copy = client.post(base + "/level", json={"target": -9, "ceiling": -1}).json()
    assert not copy["limited"] and copy["measurement"]["lufs"] == pytest.approx(-9, abs=.15)
    assert copy["measurement"]["true_peak_dbtp"] <= -1
    y, _ = sf.read(io.BytesIO(client.get(copy["url"]).content))
    x, _ = sf.read(io.BytesIO(client.get(links["mix.wav"]).content))
    assert np.max(abs(y)) < np.max(abs(x))


def test_silent_mix_is_metered_but_cannot_be_levelled(client, tmp_path):
    ids = []
    for name in ("a.wav", "b.wav"):
        sf.write(tmp_path / name, np.zeros(24000), 48000, subtype="PCM_24")
        ids.append(upload(client, tmp_path / name).json()["id"])
    drain(client)
    g = client.post("/api/groups", json={"projects": ids, "name": "quiet", "kind": "multitrack"}).json()
    url = "/api/groups/" + g["id"]
    job, _ = rendered(client, url, {"source": "original", "tracks": [{"id": i} for i in ids]})
    assert job["loudness"]["lufs"] is None and job["loudness"]["true_peak_dbtp"] is None
    r = client.post(url + "/mix/" + job["id"] + "/level", json={})
    assert r.status_code == 422 and r.json()["code"] == "no_loudness"


def test_mix_only_export_matches_the_full_mix_and_needs_less_space(client, tmp_path, monkeypatch):
    url, _, config = group(client, tmp_path)
    estimate = client.post(url + "/mix/estimate", json=config)
    assert estimate.status_code == 200, estimate.text
    size = estimate.json()
    n = size["frames"]
    assert n == 149760 and size["duration_s"] == n / 48000 and size["free_bytes"] > 0
    assert size["full"] == {"need_bytes": 64 * n + 1024**2, "download_bytes": 22 * n}
    assert size["mix_only"] == {"need_bytes": 22 * n + 1024**2, "download_bytes": 6 * n}
    job, links = rendered(client, url, config)
    full = client.get(links["mix.wav"]).content
    assert len(client.get(links["mix.zip"]).content) == pytest.approx(size["full"]["download_bytes"], rel=.02)
    # Enough room for the mix alone, too little for the stems and their ZIP.
    with monkeypatch.context() as m:
        m.setattr(Storage, "free_bytes", lambda self: size["mix_only"]["need_bytes"])
        assert client.post(url + "/mix", json=config).json()["code"] == "disk_full"
        r = client.post(url + "/mix", json=dict(config, stems=False))
        assert r.status_code == 200, r.text
    drain(client)
    data = client.get(url + "/mix").json()
    small = data["render"]
    assert small["state"] == "done" and not small["stems"] and data["previous"]["id"] == job["id"]
    assert [f["name"] for f in small["files"]] == ["mix.wav", "manifest.json"]
    files = {f["name"]: client.get(f["url"]).content for f in small["files"]}
    assert files["mix.wav"] == full and len(full) == pytest.approx(size["mix_only"]["download_bytes"], abs=200)
    manifest = json.loads(files["manifest.json"])
    assert manifest["stem_type"] is None and [t["file"] for t in manifest["tracks"]] == [None, None]
    folder = Storage(tmp_path).pdir(small["id"])
    assert sorted(p.name for p in (folder / "exports").iterdir()) == ["manifest.json", "mix.wav"]
    assert not (folder / "cache" / "mix.wav").exists()
    assert small["loudness"] == data["previous"]["loudness"]
    assert client.get(url + "/mix/" + small["id"] + "/files/mix.zip").status_code == 404
    assert client.post(url + "/mix/estimate", json=dict(config, stems=False)).status_code == 400
    batch, _, bad = group(client, tmp_path, kind="batch")
    assert client.post(batch + "/mix/estimate", json=bad).status_code == 409


def test_mix_only_processed_export_still_hands_over_repair_markers(client, tmp_path):
    url, _, config = group(client, tmp_path)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    config["source"] = "processed"
    job, _ = rendered(client, url, config, stems=False)
    marks = job["markers"]
    whole, _ = rendered(client, url, config)
    assert marks["count"] == whole["markers"]["count"]
    if marks["count"]:
        rows = client.get(whole["markers"]["url"]).content.decode("utf-8-sig").splitlines()
        assert len(rows) == marks["count"] + 1


def test_space_formula_covers_what_a_render_really_writes(client, tmp_path, monkeypatch):
    url, _, config = group(client, tmp_path)
    seen = {}
    zipped = mixing._zip

    def watch(paths, target, progress):
        zipped(paths, target, progress)
        root = target.parent.parent
        seen["bytes"] = sum(f.stat().st_size for f in root.rglob("*") if f.is_file())

    monkeypatch.setattr(mixing, "_zip", watch)
    job, _ = rendered(client, url, config)
    assert 0 < seen["bytes"] <= mixing.need_bytes(2, job["frames"])
