"""A real stereo project across scan, trial, repair, version review, cleanup, presets and CLI."""
import io
import json

import numpy as np
import soundfile as sf

from openaudiofix import cli
from server.storage import Storage
from tests.server.test_api import client, drain, upload  # noqa: F401
from tests.test_voice_repairs import scene


def test_voice_presets_match_cli_and_per_channel_review_survives_cleanup(client, tmp_path):
    sr = 48000
    modules = ["hum", "mouth", "plosive", "sibilance"]
    samples = np.concatenate([scene(sr, event)[0] for event in modules[1:]])
    t = np.arange(len(samples)) / sr
    samples[:, 1] += .03*np.sin(2*np.pi*60*t) + .012*np.sin(2*np.pi*120*t)
    path = tmp_path / "訪談.wav"
    sf.write(path, samples, sr, subtype="PCM_24")
    x, _ = sf.read(path)
    pid = upload(client, path).json()["id"]
    drain(client)
    url = "/api/projects/" + pid
    p = client.get(url).json()
    assert all(p["scan"][mid]["detected"] for mid in modules)
    body = {"modules": modules[::-1], "params": {"hum": {"strength": 81}, "plosive": {"strength": 70}}}
    preset = client.post("/api/presets", json=dict(body, name="訪談")).json()
    doc = client.get("/api/presets/" + preset["id"] + "/file")
    cfg = tmp_path / "voice.json"
    cfg.write_bytes(doc.content)
    output = tmp_path / "將匯出.wav"
    assert cli.main(["repair", str(path), "--preset", str(cfg), "-o", str(output), "-q"]) == 0
    y, rate = sf.read(output)
    assert rate == sr and y.shape == x.shape
    assert np.max(abs(y[:, 1]-x[:, 1])) > .01
    assert not np.array_equal(y[:, 0], x[:, 0])
    trial = client.post(url + "/trial", json=dict(body, start=.55, end=.85)).json()
    drain(client)
    assert client.get(url + "/trial/" + trial["id"]).json()["state"] == "done"
    assert client.get(url).json()["state"] == "ready"
    assert client.post(url + "/run", json=body).json()["modules"] == modules
    drain(client)
    result = client.get(url).json()
    assert result["state"] == "done", result.get("error")
    assert not result["result"]["byte_exact_possible"]
    fs = Storage(tmp_path).for_project(result)
    before = fs.load(fs.stage_path(pid, 0, "hum"))
    before_click = before[:, 0].copy()
    del before

    def exports():
        data = client.post(url + "/export", json={"float": False}).json()
        assert data["byte_exact"] is False
        return {file["kind"]: client.get(file["url"]).content for file in data["files"]}

    first = exports()
    np.testing.assert_array_equal(sf.read(io.BytesIO(first["repaired"]))[0], y)
    rows = client.get(url + "/fixes").json()["fixes"]
    hum = next(r for r in rows if r["module"] == "hum")
    assert hum["channel"] == 1 and not hum["editable"]
    rev = result["result"]["rev"]
    assert client.patch(url + "/review", json=dict(key=hum["key"], rev=rev, action="keep")).status_code == 400
    mouth = next(r for r in rows if r["module"] == "mouth")
    assert mouth["editable"] and mouth["channel"] == 0 and mouth["energy"] > 0
    assert client.patch(url + "/review", json=dict(key=mouth["key"], rev=rev, action="keep")).status_code == 200
    drain(client)
    current = client.get(url).json()
    assert current["state"] == "done" and current["versions"][0]["id"] == "base"
    assert client.post(url + "/clean").status_code == 200
    final = exports()
    a, b = mouth["start"], mouth["end"]
    submitted, _ = sf.read(io.BytesIO(final["repaired"]))
    np.testing.assert_array_equal(submitted[a:b, 0], before_click[a:b])
    np.testing.assert_array_equal(submitted[a:b, 0], x[a:b, 0])
    np.testing.assert_array_equal(submitted[:, 1], y[:, 1])
    np.testing.assert_array_equal(submitted[sr:, 0], y[sr:, 0])
    assert not np.array_equal(submitted[a:b, 0], y[a:b, 0])
    assert json.loads(final["report"])["kept"] == [mouth["key"]]
    assert b"mouth," in first["csv"] and b"mouth," not in final["csv"]
    assert all(mid.encode() + b"," in final["csv"] for mid in ("hum", "plosive", "sibilance"))
