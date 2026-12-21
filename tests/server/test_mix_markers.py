"""DAW markers must match the exact mix that was downloaded, including pre-fader stems."""
import csv
import io
import json
import zipfile

import numpy as np
import pytest
import soundfile as sf

from openaudiofix import modules
from openaudiofix.modules.base import Fix, RepairModule, RepairResult, ScanResult
from server import mix_markers
from server.storage import Storage
from tests.server.test_api import client, drain, upload  # noqa: F401
from tests.server.test_mixing import group


class Tick(RepairModule):
    id = "tick"

    def scan(self, audio, sr):
        return ScanResult(self.id, True, 2)

    def repair(self, audio, sr, params, progress):
        x = audio.copy()
        x[sr, 0] = .8
        x[-1] = .1
        return RepairResult(x, [Fix(sr, sr+1, 0, "hit"), Fix(len(x)-1, len(x), -1, "tail")])


@pytest.fixture
def session(client, tmp_path):
    modules.register(Tick())
    try:
        ids = []
        for name, rate in [("host.wav", 44100), ("guest.wav", 96000)]:
            sf.write(tmp_path / name, np.zeros(rate*2), rate, subtype="PCM_24")
            ids.append(upload(client, tmp_path / name).json()["id"])
        drain(client)
        gid = client.post("/api/groups", json={"projects": ids, "name": "Studio"}).json()["id"]
        url = "/api/groups/" + gid
        assert client.post(url + "/run", json={"modules": ["tick"]}).status_code == 200
        drain(client)
        yield url, ids, {"source": "processed", "tracks": [
            {"id": ids[0], "offset_s": -.1286, "drift_ppm": 136.75, "mute": True},
            {"id": ids[1], "offset_s": .12, "drift_ppm": -117.666}]}
    finally:
        modules.unregister("tick")


def rows(response):
    assert response.status_code == 200, response.text[:200]
    assert response.headers["content-type"].startswith("text/csv")
    assert "attachment" in response.headers["content-disposition"]
    assert "no-store" in response.headers["cache-control"]
    return list(csv.DictReader(io.StringIO(response.content.decode("utf-8-sig"))))


def test_markers_use_the_rendered_clock_live_marks_and_frozen_controls(client, session, tmp_path):
    url, ids, config = session
    host = "/api/projects/" + ids[0]
    name = '=1+1, "主持人"'
    assert client.patch(host, json={"name": name}).status_code == 200
    task = client.post(url + "/mix", json=config).json()["id"]
    link = f"{url}/mix/{task}/markers.csv"
    assert client.get(link).status_code == 404
    drain(client)
    job = client.get(url + "/mix").json()["render"]
    assert job["markers"] == {"count": 4, "url": link}
    files = {f["name"]: f["url"] for f in job["files"]}
    archive = client.get(files["mix.zip"]).content
    with zipfile.ZipFile(io.BytesIO(archive)) as z:
        assert set(z.namelist()) == set(files) - {"mix.zip"}
    first = rows(client.get(link))
    assert [r["stem"] for r in first] == ["mic-01.wav", "mic-02.wav"] * 2
    assert first[0]["track_name"] == "'" + name
    assert first[0]["source_channel"] == "1" and first[3]["source_channel"] == "all"
    assert [r["in_mix"] for r in first[:2]] == ["no", "yes"]
    assert int(first[-1]["mix_end_frame"]) == job["frames"]
    for row in first:
        start, end = int(row["mix_start_frame"]), int(row["mix_end_frame"])
        assert 0 <= start < end <= job["frames"]
        assert round(float(row["start_s"])*48000) == start
        assert round(float(row["end_s"])*48000) == end
        assert row["decision"] == "applied" and row["review"] == "unmarked"
        assert row["mix_id"] == task and row["mix_rate_hz"] == "48000"
    for marker, sr in zip(first[:2], [44100, 96000]):
        audio, rate = sf.read(io.BytesIO(client.get(files[marker["stem"]]).content))
        assert rate == 48000 and int(marker["source_start_sample"]) == sr
        assert int(marker["mix_start_frame"]) == np.argmax(abs(audio[:, 0]))
    config["tracks"][0]["offset_s"] = 20
    assert client.put(url + "/mix/settings", json=config).status_code == 200
    assert client.patch(host, json={"name": "Renamed"}).status_code == 200
    assert client.post(host + "/clean").status_code == 200
    assert rows(client.get(link)) == first
    key = client.get(host + "/fixes").json()["fixes"][0]["key"]
    rev = client.get(host).json()["result"]["rev"]
    assert client.patch(host + "/review", json={"key": key, "rev": rev, "action": "flag"}).status_code == 200
    assert rows(client.get(link))[0] == dict(first[0], review="flag")
    assert client.get(files["mix.zip"]).content == archive
    assert not (Storage(tmp_path).pdir(task) / "exports" / "markers.csv").exists()


def test_markers_guard_version_ownership_kept_edits_and_deletion(client, session, tmp_path):
    url, ids, config = session
    host = "/api/projects/" + ids[0]
    mid = client.post(url + "/mix", json=config).json()["id"]
    drain(client)
    link = f"{url}/mix/{mid}/markers.csv"
    original = rows(client.get(link))
    other, _, _ = group(client, tmp_path)
    assert client.get(f"{other}/mix/{mid}/markers.csv").status_code == 404
    key = client.get(host + "/fixes").json()["fixes"][0]["key"]
    rev = client.get(host).json()["result"]["rev"]
    for action in ("listened", "keep"):
        assert client.patch(host + "/review", json={"key": key, "rev": rev, "action": action}).status_code == 200
    assert client.get(link).status_code == 409
    drain(client)
    assert client.get(link).json()["code"] == "mix_stale"
    assert not client.get(url + "/mix").json()["render"].get("markers")
    new = client.post(url + "/mix", json=config).json()["id"]
    drain(client)
    new_link = f"{url}/mix/{new}/markers.csv"
    updated = rows(client.get(new_link))
    assert len(updated) == 4 and updated[0]["decision"] == "kept" and updated[0]["review"] == "listened"
    restore = client.post(host + "/versions/base/restore", json={"run_id": client.get(host).json()["run_id"]})
    assert restore.status_code == 200
    assert client.get(new_link).status_code == 409
    assert rows(client.get(link))[0] == dict(original[0], review="listened")
    assert client.delete(url + "/mix/" + mid).status_code == 200
    assert client.get(link).status_code == 404


def test_no_fake_marker_for_unprocessed_or_clean_audio(client, tmp_path):
    url, ids, cfg = group(client, tmp_path)
    mid = client.post(url + "/mix", json=cfg).json()["id"]
    drain(client)
    assert not client.get(url + "/mix").json()["render"].get("markers")
    assert client.get(f"{url}/mix/{mid}/markers.csv").status_code == 404
    assert client.post(url + "/run", json={"modules": ["declip"]}).status_code == 200
    drain(client)
    mid = client.post(url + "/mix", json=dict(cfg, source="processed")).json()["id"]
    drain(client)
    assert client.get(url + "/mix").json()["render"]["markers"] == {"count": 0, "url": None}
    assert client.get(f"{url}/mix/{mid}/markers.csv").status_code == 204


def test_reject_missing_or_mismatched_metadata(client, session, tmp_path, monkeypatch):
    url, ids, config = session
    mid = client.post(url + "/mix", json=config).json()["id"]
    drain(client)
    link = f"{url}/mix/{mid}/markers.csv"
    with monkeypatch.context() as patch:
        patch.setattr(mix_markers.review, "rows", lambda *args: [])
        assert client.get(link).json()["code"] == "integrity_failed"
    path = Storage(tmp_path).safe_file(mid, "exports/manifest.json")
    original = path.read_text(encoding="utf-8")
    for patch in ({"offset_s": .1}, {"name": []}, {"file": "mic-02.wav"}, {"id": "other"}):
        data = json.loads(original)
        data["tracks"][0].update(patch)
        path.write_text(json.dumps(data), encoding="utf-8")
        assert client.get(link).status_code == 409
    for corrupt in ("{", "[]", "null", "{}"):
        path.write_text(corrupt, encoding="utf-8")
        response = client.get(link)
        assert response.status_code == 409 and response.json()["code"] == "integrity_failed"
    path.unlink()
    assert client.get(link).status_code == 404


def test_spreadsheet_prefixes_and_line_breaks_in_marker_text():
    for name in ("=1+1", "\t  +1", "\r-2", "\ufeff@sum", "\n＝3", "\x00＠x"):
        cleaned = mix_markers._text(name)
        assert cleaned.startswith("'") and cleaned.isprintable()
    assert mix_markers._text("主持, 來賓") == "主持, 來賓"


def test_marker_mapping_keeps_a_short_interval_at_end_and_limits_long_take_roundoff():
    sr, duration = 96000, 7200
    track = dict(samples=sr * duration, sr=sr)
    control = dict(offset_s=-.1286, drift_ppm=136.75)
    origin = -6173 / 48000
    result = dict(frames=345647261, rate=48000, origin_s=origin)
    first, last = mix_markers._interval(dict(start=sr*duration - 1, end=sr*duration), track, control, result)
    assert last == result["frames"] and first == last - 1
    for second in (0, duration // 2, duration - 1):
        start = second * sr
        a, b = mix_markers._interval(dict(start=start, end=start + 1), track, control, result)
        expected = 48000 * (second * 1.00013675 - .1286) + 6173
        assert abs(a - expected) <= .5 and b == a + 1
