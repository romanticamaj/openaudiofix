"""The empty-state example must use a normal queue, require no upload or GPU and be disposable."""
import io
import zipfile

import numpy as np
import soundfile as sf
from fastapi.testclient import TestClient

from openaudiofix import synth
from server.app import create_app
from server.storage import Storage
from tests.regression.public_cases import CASES
from tests.server.test_api import BASE, client, drain  # noqa: F401


def test_example_contains_known_positions_uses_a_real_repair_and_can_be_removed(client, tmp_path):
    response = client.post("/api/examples/glitch")
    assert response.status_code == 200, response.text
    p = response.json()
    assert p["state"] == "scanning" and p["example"]["gap"] == 64
    assert p["example"]["positions"] == synth.dropout_positions(48000, 10, 32)
    st = Storage(tmp_path)
    expected, rate = CASES["glitch"]["build"]()
    actual, sr = sf.read(st.pdir(p["id"]) / p["original_file"])
    assert sr == rate and actual.shape == (480000, 2)
    np.testing.assert_array_equal(actual, expected)
    drain(client)
    url = "/api/projects/" + p["id"]
    done = client.get(url).json()
    assert done["state"] == "done", done.get("error")
    assert done["modules"] == ["glitch"] and done["result"]["counts"]["glitch"] > 0
    assert all(job["device"] == "cpu" for job in done["jobs"])
    assert not list(st.pdir(p["id"]).rglob("*_afix*.wav"))
    with TestClient(create_app(tmp_path), base_url=BASE) as reopened:
        assert reopened.get(url).json()["example"] == p["example"]
        assert reopened.get(url + "/files/preview/s0.webm").status_code == 200
        exports = reopened.post(url + "/export", json={}).json()
        with zipfile.ZipFile(io.BytesIO(reopened.get(exports["zip_url"]).content)) as zip_data:
            assert any(n.endswith("_afix.wav") for n in zip_data.namelist())
        assert reopened.delete(url).status_code == 200
        assert not reopened.get("/api/projects").json()["projects"]
        assert not st.pdir(p["id"]).exists()


def test_sample_disk_preflight_and_cancellation(client, tmp_path, monkeypatch):
    with monkeypatch.context() as m:
        m.setattr(Storage, "free_bytes", lambda self: 1)
        assert client.post("/api/examples/glitch").json()["code"] == "disk_full"
    assert not any((tmp_path / "projects").iterdir())
    p = client.post("/api/examples/glitch").json()
    url = "/api/projects/" + p["id"]
    assert client.post(url + "/cancel").status_code == 200
    drain(client)
    assert client.get(url).json()["state"] == "cancelled"
    assert client.delete(url).status_code == 200
