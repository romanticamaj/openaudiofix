"""0.3.0 review decisions, immutable results and recovery through the public API."""
import io
import json
import sqlite3

import numpy as np
import pytest
import soundfile as sf
from fastapi.testclient import TestClient

from openaudiofix import modules
from openaudiofix.modules.base import Fix, RepairModule, RepairResult, ScanResult
from server import db
from server.app import create_app
from server.storage import Storage
from tests.server.test_api import BASE, client, drain, upload  # noqa: F401
from tests.server.test_groups import make_group


class Local(RepairModule):
    id = "local"
    default_order = 12

    def scan(self, audio, sr):
        return ScanResult(self.id, True, 2)

    def repair(self, audio, sr, params, progress):
        y = audio.copy()
        y[3:11, 0] += 0.2
        y[100:140] *= 0.5
        return RepairResult(y, [Fix(3, 11, 0, "bump"), Fix(100, 140, -1, "dip")])


class Next(Local):
    id = "following"
    default_order = 22

    def repair(self, audio, sr, params, progress):
        y = audio.copy()
        y[14, 0] = y[4, 0]
        return RepairResult(y, [Fix(14, 15, 0, "copy")])


@pytest.fixture
def edited(client, tmp_path):
    for mod in [Local(), Next()]:
        modules.register(mod)
    try:
        src = tmp_path / "review.wav"
        sf.write(src, np.random.default_rng(31).normal(0, 0.07, (12000, 2)), 24000, subtype="PCM_24")
        pid = upload(client, src).json()["id"]
        drain(client)
        url = "/api/projects/" + pid
        assert client.post(url + "/run", json={"modules": ["following", "local"]}).status_code == 200
        drain(client)
        p = client.get(url).json()
        assert p["state"] == "done", p["error"]
        yield url, p, sf.read(src)[0]
    finally:
        for key in ("local", "following"):
            modules.unregister(key)


def floating(c, url):
    ex = c.post(url + "/export", json={"float": True}).json()
    files = {f["kind"]: c.get(f["url"]).content for f in ex["files"]}
    return sf.read(io.BytesIO(files["repaired"]))[0], files


def test_review_preserves_exact_channel_rebuilds_later_steps_and_matches_deliverables(client, edited, tmp_path):
    url, p, x = edited
    rows = client.get(url + "/fixes").json()["fixes"]
    assert rows[0]["energy"] == pytest.approx(8 * 0.2 ** 2)
    req = {"rev": p["result"]["rev"], "key": rows[0]["key"]}
    patch = lambda **kw: client.patch(url + "/review", json=dict(req, **kw))
    assert patch(action="keep", key="anything").status_code == 400
    assert patch(action="bad").status_code == 400
    for action in ("listened", "flag", "clear", "flag"):
        assert patch(action=action).status_code == 200
        first = client.get(url + "/fixes").json()["fixes"][0]
        assert first.get("mark") == (None if action == "clear" else action)
    assert patch(action="keep").json()["state"] == "processing"
    assert patch(action="keep").status_code == 409
    drain(client)
    assert patch(action="apply").status_code == 409
    new = client.get(url).json()
    assert new["state"] == "done" and new["result"]["counts"] == {"local": 1, "following": 1}
    assert new["versions"][0]["id"] == "base"
    expected = x.copy()
    expected[100:140] *= 0.5
    expected[14, 0] = x[4, 0]
    with TestClient(create_app(tmp_path), base_url=BASE) as c:
        first = c.get(url + "/fixes").json()["fixes"][0]
        assert first["kept"] and first["mark"] == "flag"
        assert c.post(url + "/clean").status_code == 200
        y, files = floating(c, url)
        np.testing.assert_array_equal(y, expected.astype("float32"))
        assert b"bump" not in files["csv"] and b"dip" in files["csv"]
        assert json.loads(files["report"])["kept"] == [req["key"]]
        assert c.get(url + "/peaks?src=final&t0=0&t1=0.01").status_code == 200
        assert c.get(url + "/files/preview/s1.webm").status_code == 200
        assert c.get(url + "/files/runs/" + new["run_id"] + "/report.json").status_code == 404
    assert patch(action="apply", rev=new["result"]["rev"]).status_code == 200
    drain(client)
    assert len(client.get(url).json()["versions"]) == 2
    y, _ = floating(client, url)
    assert y[4, 0] == y[14, 0] == np.float32(x[4, 0] + 0.2)


def test_archives_survive_disk_rejection_cancellation_failure_restart_and_restore(client, edited, tmp_path, monkeypatch):
    url, p, x = edited
    archived = url + "/versions/base"
    first, _ = floating(client, url)
    with monkeypatch.context() as m:
        m.setattr(Storage, "free_bytes", lambda _: 0)
        assert client.post(url + "/run", json={"modules": ["local"]}).status_code == 507
        assert client.get(url).json()["result"] == p["result"]
    for cancel in (True, False):
        running = client.post(url + "/run", json={"modules": ["local"]}).json()
        assert running["versions"][0]["modules"] == ["local", "following"]
        assert client.get(archived + "/preview", headers={"range": "bytes=0-9"}).status_code == 206
        assert client.post(archived + "/restore", json={"run_id": running["run_id"]}).status_code == 409
        if cancel:
            client.post(url + "/cancel")
        else:
            with monkeypatch.context() as m:
                m.setattr(Local, "repair", lambda *args: 1 / 0)
                drain(client)
        with TestClient(create_app(tmp_path), base_url=BASE) as c:
            assert c.get(url).json()["state"] == ("cancelled" if cancel else "failed")
            assert c.get(archived + "/download.wav").status_code == 200
            assert c.post(archived + "/restore", json={"run_id": "wrong"}).status_code == 409
            restored = c.post(archived + "/restore", json={"run_id": running["run_id"]}).json()
            assert restored["state"] == "done" and not restored["versions"]
            assert restored["result"]["rev"] > p["result"]["rev"]
            assert restored["jobs"][-1]["state"] == "done"
            np.testing.assert_array_equal(floating(c, url)[0], first)
    assert client.post(url + "/run", json={"modules": ["local"]}).status_code == 200
    drain(client)
    assert client.delete(archived).status_code == 200
    assert client.get(archived + "/preview").status_code == 404
    assert client.get(url + "/files/preview/s0.webm").status_code == 200
    assert (tmp_path / "projects" / p["id"] / "source.npy").exists()
    assert client.delete(url).status_code == 200
    assert not client.worker.conn.execute("SELECT * FROM versions").fetchall()


def test_group_keeps_old_audio_on_each_member_after_one_fails(client, tmp_path, monkeypatch):
    gid = make_group(client, tmp_path, [("a.wav", .5, "PCM_24"), ("b.wav", .4, "PCM_24")])
    g = "/api/groups/" + gid
    for _ in range(2):
        assert client.post(g + "/run", json={"modules": ["glitch"]}).status_code == 200
        if _:
            assert client.worker.run_once()
            with monkeypatch.context() as m:
                m.setattr(modules.get("glitch"), "repair", lambda *a, **kw: 1 / 0)
                assert client.worker.run_once()
        drain(client)
    tracks = client.get(g).json()["tracks"]
    assert {t["state"] for t in tracks} == {"done", "failed"}
    assert client.post(g + "/export", json={}).status_code == 409
    for tr in tracks:
        prefix = "/api/projects/" + tr["id"] + "/versions/base"
        assert client.get(prefix + "/download.wav").status_code == 200
        if tr["state"] == "failed":
            assert client.post(prefix + "/restore", json={"run_id": tr["run_id"]}).status_code == 200
    ex = client.post(g + "/export", json={}).json()
    assert client.get(ex["zip_url"]).status_code == 200


def test_open_existing_database_preserves_rows(tmp_path):
    path = tmp_path / "old.db"
    with sqlite3.connect(path) as conn:
        conn.execute("CREATE TABLE projects (id TEXT PRIMARY KEY, name TEXT)")
        conn.execute("INSERT INTO projects VALUES ('legacy','episode')")
    conn = db.connect(path)
    p = db.get_project(conn, "legacy")
    assert p["name"] == "episode" and p["run_id"] is None and p["review"] is None
    conn.close()


def test_batch_review_applies_several_decisions_in_one_run_or_none(client, edited):
    url, p, x = edited
    rows = client.get(url + "/fixes").json()["fixes"]
    keys = {r["kind"]: r["key"] for r in rows}
    rev = p["result"]["rev"]
    send = lambda changes, rev=rev: client.patch(url + "/review/batch", json={"rev": rev, "changes": changes})
    keep = lambda *kinds: [{"key": keys[k], "action": "keep"} for k in kinds]
    for bad in ([], keep("bump") * 2, keep("bump") + [{"key": "missing", "action": "keep"}],
                [{"key": keys["bump"], "action": "apply"}], [{"key": keys["bump"], "action": "flag"}]):
        assert send(bad).status_code == 400, bad
    assert send(keep("bump"), rev=rev + 1).status_code == 409
    # A rejected batch changes nothing, even when its first entries were valid.
    same = client.get(url).json()
    assert same["state"] == "done" and same["result"]["rev"] == rev and not same.get("versions")
    assert not any(r.get("kept") for r in client.get(url + "/fixes").json()["fixes"])
    queued = send(keep("bump", "dip"))
    assert queued.status_code == 200 and queued.json()["state"] == "processing"
    assert send(keep("copy")).status_code == 409
    drain(client)
    new = client.get(url).json()
    assert new["state"] == "done" and new["result"]["counts"] == {"local": 0, "following": 1}
    assert [v["id"] for v in new["versions"]] == ["base"]
    expected = x.copy()
    expected[14, 0] = x[4, 0]
    y, files = floating(client, url)
    np.testing.assert_array_equal(y, expected.astype("float32"))
    assert sorted(json.loads(files["report"])["kept"]) == sorted([keys["bump"], keys["dip"]])
    # One batch may undo one decision and add another. A single-row mark is left as it was.
    assert client.patch(url + "/review", json={"rev": new["result"]["rev"], "key": keys["dip"],
                                              "action": "flag"}).status_code == 200
    mixed = [{"key": keys["dip"], "action": "apply"}, {"key": keys["copy"], "action": "keep"}]
    assert send(mixed, rev=new["result"]["rev"]).status_code == 200
    drain(client)
    final = client.get(url).json()
    assert final["state"] == "done" and len(final["versions"]) == 2
    state = {r["kind"]: (bool(r.get("kept")), r.get("mark")) for r in client.get(url + "/fixes").json()["fixes"]}
    assert state == {"bump": (True, None), "dip": (False, "flag"), "copy": (True, None)}
    expected = x.copy()
    expected[100:140] *= 0.5
    np.testing.assert_array_equal(floating(client, url)[0], expected.astype("float32"))


def test_failed_batch_review_keeps_the_previous_version_restorable(client, edited, monkeypatch):
    url, p, x = edited
    before, _ = floating(client, url)
    rows = client.get(url + "/fixes").json()["fixes"]

    def broken(self, audio, sr, params, progress):
        raise RuntimeError("no space left for this stage")

    monkeypatch.setattr(Next, "repair", broken)
    changes = [{"key": r["key"], "action": "keep"} for r in rows if r["module"] == "local"]
    assert client.patch(url + "/review/batch", json={"rev": p["result"]["rev"], "changes": changes}).status_code == 200
    drain(client)
    failed = client.get(url).json()
    assert failed["state"] == "failed" and [v["id"] for v in failed["versions"]] == ["base"]
    restored = client.post(url + "/versions/base/restore", json={"run_id": failed["run_id"]})
    assert restored.status_code == 200 and restored.json()["state"] == "done"
    # The earlier audio and decisions are back, so the same pending choices can be sent again.
    assert not any(r.get("kept") for r in client.get(url + "/fixes").json()["fixes"])
    np.testing.assert_array_equal(floating(client, url)[0], before)
    monkeypatch.undo()
    again = client.patch(url + "/review/batch", json={"rev": restored.json()["result"]["rev"], "changes": changes})
    assert again.status_code == 200


def test_lossless_clips_share_one_gain_and_the_difference_adds_up(client, edited):
    url, p, x = edited

    def clip(src, t0=.004, t1=.006, ok=200):
        r = client.get(url + "/clip.wav", params={"src": src, "t0": t0, "t1": t1})
        assert r.status_code == ok, r.text[:200]
        if ok != 200:
            return None
        audio, rate = sf.read(io.BytesIO(r.content), always_2d=True, dtype="float32")
        info = json.loads(r.headers["X-Clip-Info"])
        assert sf.info(io.BytesIO(r.content)).subtype == "FLOAT" and "no-store" in r.headers["cache-control"]
        assert rate == info["sr"] == 24000 and len(audio) == info["frames"]
        assert info["gain_db"] == p["result"]["preview_gain_db"]
        return audio, info

    whole, _ = floating(client, url)
    gain = np.float32(10 ** (p["result"]["preview_gain_db"] / 20))
    original, info = clip("original")
    final, _ = clip("final")
    removed, _ = clip("d_chain")
    a, b = info["start"], info["start"] + info["frames"]
    assert (a, b) == (96, 144) and 100 in range(a, b)
    np.testing.assert_array_equal(original, (x[a:b] * gain).astype("float32"))
    np.testing.assert_array_equal(final, whole[a:b] * gain)
    # Original minus result, at the gain of the two it is compared with.
    np.testing.assert_allclose(removed, original - final, atol=1e-7)
    assert np.max(abs(removed)) > .01
    middle, _ = clip("s0")
    step, _ = clip("d1")
    np.testing.assert_allclose(step, middle - final, atol=1e-7)
    assert clip("original", -5, 0.001)[1]["start"] == 0
    assert len(clip("final", 0, 30)[0]) == len(x)
    for src, t0, t1, status in (("final", 0, 30.5, 400), ("final", "nan", 1, 400), ("s9", 0, 1, 404), ("../x", 0, 1, 404)):
        clip(src, t0, t1, ok=status)
    # Cleaning removes the intermediate step. Original, result and their difference remain available.
    assert client.post(url + "/clean").status_code == 200
    clip("s0", ok=404)
    np.testing.assert_array_equal(clip("d_chain")[0], removed)
