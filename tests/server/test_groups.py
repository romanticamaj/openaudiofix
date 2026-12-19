"""Multitrack projects (OAF-7): a group of ordinary projects that run and export together."""
import io
import zipfile

import numpy as np
import pytest
import soundfile as sf
from fastapi.testclient import TestClient

from openaudiofix import modules, synth
from server import db, locations
from server.app import create_app
from server.worker import Worker
from tests import fakes

BASE = "http://127.0.0.1:8765"


@pytest.fixture
def client(tmp_path):
    app = create_app(tmp_path)
    with TestClient(app, base_url=BASE) as c:
        c.worker = Worker(tmp_path, "cpu", "w-grp", poll=0)
        yield c


def drain(c):
    for _ in range(60):
        if not c.worker.run_once():
            return


def wav(tmp_path, name, peak, seconds=0.5, seed=1, subtype="PCM_24"):
    p = tmp_path / "in" / name
    p.parent.mkdir(exist_ok=True)
    x = synth.speech_like(seconds=seconds, seed=seed)
    sf.write(p, x * (peak / np.abs(x).max()), 48000, subtype=subtype)
    return p


def up(c, path, name=None, **data):
    with open(path, "rb") as f:
        return c.post("/api/projects", files={"file": (name or path.name, f, "application/octet-stream")}, data=data)


def make_group(c, tmp_path, specs, name="Ep 12"):
    """specs: [(file name, peak, subtype)] -> group id; every track scanned."""
    gid = None
    for i, (fname, peak, subtype) in enumerate(specs):
        p = wav(tmp_path, f"{i}_{fname}", peak, seed=i + 1, subtype=subtype)
        r = up(c, p, fname, **({"group_name": name} if gid is None else {"group": gid}))
        assert r.status_code == 200, r.text
        gid = gid or r.json()["group_id"]
    drain(c)
    return gid


def test_uploads_build_a_group_in_track_order(client, tmp_path):
    gid = make_group(client, tmp_path, [("host.wav", 0.5, "PCM_24"), ("guest.wav", 0.5, "PCM_24"),
                                        ("cohost.wav", 0.5, "PCM_24")])
    g = client.get(f"/api/groups/{gid}").json()
    assert g["name"] == "Ep 12"
    assert [t["name"] for t in g["tracks"]] == ["host.wav", "guest.wav", "cohost.wav"]
    assert [t["track"] for t in g["tracks"]] == [0, 1, 2]
    assert all(t["state"] == "ready" and t["samples"] == 24000 for t in g["tracks"])
    assert g["checks"] == {"length_spread_s": 0.0, "sample_rates": [48000]}
    listing = client.get("/api/projects").json()
    assert [x["id"] for x in listing["groups"]] == [gid]
    assert {p["group_id"] for p in listing["projects"]} == {gid}
    assert client.patch(f"/api/groups/{gid}", json={"name": "  Ep 12 final "}).json()["name"] == "Ep 12 final"
    assert client.patch(f"/api/groups/{gid}", json={"name": " "}).status_code == 422


def test_length_spread_uses_decoded_samples(client, tmp_path):
    gid = None
    for i, secs in enumerate((0.5, 0.75)):
        p = wav(tmp_path, f"t{i}.wav", 0.5, seconds=secs)
        r = up(client, p, **({"group_name": "g"} if gid is None else {"group": gid})).json()
        gid = gid or r["group_id"]
    drain(client)
    assert client.get(f"/api/groups/{gid}").json()["checks"]["length_spread_s"] == 0.25


def test_group_export_of_10_and_12_second_mics_preserves_each_sample_clock(client, tmp_path):
    gid = None
    specs = [(10, 48000), (12, 44100)]
    for sec, sr in specs:
        path = tmp_path / f"mic-{sec}.wav"
        t = np.arange(sec * sr) / sr
        sf.write(path, .4 * np.sin(2 * np.pi * 312 * t), sr, subtype="PCM_24")
        response = up(client, path, **({"group": gid} if gid else {"group_name": "Two clocks"}))
        gid = response.json()["group_id"]
    drain(client)
    url = f"/api/groups/{gid}"
    checks = client.get(url).json()["checks"]
    assert checks["length_spread_s"] == 2 and set(checks["sample_rates"]) == {44100, 48000}
    assert client.post(url + "/run", json={"modules": ["glitch"]}).is_success
    drain(client)
    export = client.post(url + "/export", json={}).json()
    assert len(export["tracks"]) == len(specs)
    for tr, (sec, sr) in zip(export["tracks"], specs):
        audio = client.get(tr["files"][0]["url"])
        meta = sf.info(io.BytesIO(audio.content))
        assert (meta.frames, meta.samplerate, meta.subtype) == (sec * sr, sr, "PCM_24")


def test_upload_into_a_missing_group_keeps_nothing(client, tmp_path):
    p = wav(tmp_path, "a.wav", 0.5)
    r = up(client, p, group="0123456789ab")
    assert r.status_code == 404 and r.json()["code"] == "group_not_found"
    assert up(client, p, group="../etc").status_code == 404
    assert up(client, p, group="0123456789ab", group_name="x").status_code == 422
    assert list((tmp_path / "projects").iterdir()) == [] and list((tmp_path / "tmp").iterdir()) == []


def test_group_deleted_during_upload_is_checked_in_the_write_transaction(client, tmp_path, monkeypatch):
    gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24")])
    import server.app as appmod
    real = appmod.aio.probe

    def probe_then_delete(path):  # the group goes away after the early check, before the insert
        out = real(path)
        client.app.state.db().execute("DELETE FROM groups WHERE id=?", (gid,))
        return out

    monkeypatch.setattr(appmod.aio, "probe", probe_then_delete)
    r = up(client, wav(tmp_path, "b.wav", 0.5), group=gid)
    assert r.status_code == 404
    assert len(list((tmp_path / "projects").iterdir())) == 1  # only the first track's folder


def test_group_run_is_all_or_nothing(client, tmp_path):
    gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24")])
    a = client.get(f"/api/groups/{gid}").json()["tracks"][0]["id"]
    client.post(f"/api/projects/{a}/run", json={"modules": ["glitch"]})
    drain(client)
    up(client, wav(tmp_path, "b.wav", 0.5), group=gid)  # still scanning
    r = client.post(f"/api/groups/{gid}/run", json={"modules": ["glitch"]})
    assert r.status_code == 409 and "Track 2 (b.wav)" in r.json()["message"]
    # track 1 kept its finished results
    assert client.get(f"/api/projects/{a}").json()["state"] == "done"
    assert client.post(f"/api/projects/{a}/export", json={"float": False}).status_code == 200
    drain(client)
    r = client.post(f"/api/groups/{gid}/run", json={"modules": ["glitch"]}).json()
    assert [t["state"] for t in r["tracks"]] == ["processing", "processing"]
    drain(client)
    assert all(t["state"] == "done" for t in client.get(f"/api/groups/{gid}").json()["tracks"])


def test_group_run_checks_the_disk_for_all_tracks_together(client, tmp_path, monkeypatch):
    gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24"), ("b.wav", 0.5, "PCM_24")])
    import server.app as appmod
    need = appmod.estimate_bytes(0.5, 48000, 1, 1)
    st = client.app.state.storage
    monkeypatch.setattr(type(st), "free_bytes", lambda self: int(need * 1.5))  # one track fits, two do not
    monkeypatch.setattr(type(st), "size", lambda self, pid: 0)
    r = client.post(f"/api/groups/{gid}/run", json={"modules": ["glitch"]})
    assert r.status_code == 507
    assert {t["state"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]} == {"ready"}


def test_export_gives_each_track_its_own_level_and_keeps_lengths(client, tmp_path):
    """User's choice (2026-11-28): each track is exported as it would be on its own; no shared gain."""
    gid = make_group(client, tmp_path, [("hot.wav", 0.5, "PCM_24"), ("quiet.wav", 0.25, "PCM_24")])
    pids = [t["id"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]]
    client.post(f"/api/groups/{gid}/run", json={"modules": ["glitch"]})
    drain(client)
    ex = client.post(f"/api/groups/{gid}/export", json={}).json()
    assert "gain_db" not in ex
    assert [len(t["files"]) for t in ex["tracks"]] == [1, 1]  # repaired WAVs only by default
    for t, pid, src in zip(ex["tracks"], pids, ("0_hot.wav", "1_quiet.wav")):
        alone = client.post(f"/api/projects/{pid}/export", json={}).json()
        assert t["gain_db"] == alone["gain_db"] == 0.0  # same as exporting the track by itself
        y, _ = sf.read(io.BytesIO(client.get(t["files"][0]["url"]).content))
        x, _ = sf.read(tmp_path / "in" / src)
        assert len(y) == len(x)
        assert np.abs(y).max() == pytest.approx(np.abs(x).max(), rel=1e-3)  # its own level, untouched
    full = client.post(f"/api/groups/{gid}/export", json={"extras": True}).json()
    assert {f["kind"] for f in full["tracks"][0]["files"]} >= {"repaired", "csv", "report"}


def test_a_track_over_full_scale_is_lowered_alone(client, tmp_path):
    gid = make_group(client, tmp_path, [("hot.wav", 1.5, "FLOAT"), ("quiet.wav", 0.5, "PCM_24")])
    client.post(f"/api/groups/{gid}/run", json={"modules": ["declip"]})
    drain(client)
    ex = client.post(f"/api/groups/{gid}/export", json={}).json()
    hot, quiet = ex["tracks"]
    assert hot["gain_db"] < 0 and quiet["gain_db"] == 0.0
    fl = client.post(f"/api/groups/{gid}/export", json={"float": True}).json()
    assert fl["tracks"][0]["files"][0]["name"] == "hot_afix_float.wav"


def test_same_names_get_track_numbers_and_files_go_to_a_group_folder(client, tmp_path):
    out = tmp_path / "exports"
    out.mkdir()
    locations.write_settings(client.app.state.storage.root, export_dir=str(out))
    gid = make_group(client, tmp_path, [("mic.wav", 0.5, "PCM_24"), ("MIC.wav", 0.5, "PCM_24")], name="Ep: 12")
    client.post(f"/api/groups/{gid}/run", json={"modules": ["glitch"]})
    drain(client)
    ex = client.post(f"/api/groups/{gid}/export", json={}).json()
    names = [t["files"][0]["name"] for t in ex["tracks"]]
    assert names == ["mic_t1_afix.wav", "MIC_t2_afix.wav"]
    assert ex["target"] == str(out / "Ep_ 12") and sorted(p.name for p in (out / "Ep_ 12").iterdir()) == sorted(names)
    z = zipfile.ZipFile(io.BytesIO(client.get(ex["zip_url"]).content))
    assert sorted(z.namelist()) == sorted(names)
    other = up(client, wav(tmp_path, "x.wav", 0.5)).json()["id"]
    assert client.get(f"/api/groups/{gid}/exports.zip", params={"f": f"{other}/x"}).status_code == 404


def test_export_waits_for_every_track(client, tmp_path):
    gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24"), ("b.wav", 0.5, "PCM_24")])
    r = client.post(f"/api/groups/{gid}/export", json={})
    assert r.status_code == 409 and "Track 1" in r.json()["message"]


def test_group_cancel_and_retry(client, tmp_path, monkeypatch):
    monkeypatch.setenv("AFIX_EXTRA_MODULES", "tests.fakes:FlakyModule")
    client.worker = Worker(tmp_path, "cpu", "w-grp", poll=0)
    try:
        gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24"), ("b.wav", 0.5, "PCM_24")])
        assert client.post(f"/api/groups/{gid}/retry").status_code == 409
        client.post(f"/api/groups/{gid}/run", json={"modules": ["flaky"]})
        assert {t["state"] for t in client.post(f"/api/groups/{gid}/cancel").json()["tracks"]} == {"cancelled"}
        client.post(f"/api/groups/{gid}/run", json={"modules": ["flaky"]})
        drain(client)
        assert {t["state"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]} == {"failed"}
        fakes.FlakyModule.fail = False
        assert {t["state"] for t in client.post(f"/api/groups/{gid}/retry").json()["tracks"]} == {"processing"}
        drain(client)
        assert {t["state"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]} == {"done"}
    finally:
        modules.unregister("flaky")
        fakes.FlakyModule.fail, fakes.FlakyModule.runs = True, 0


def test_deleting(client, tmp_path):
    gid = make_group(client, tmp_path, [("a.wav", 0.5, "PCM_24"), ("b.wav", 0.5, "PCM_24")])
    ids = [t["id"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]]
    client.delete(f"/api/projects/{ids[0]}")
    assert [t["id"] for t in client.get(f"/api/groups/{gid}").json()["tracks"]] == ids[1:]
    client.delete(f"/api/projects/{ids[1]}")  # the last track takes the group with it
    assert client.get(f"/api/groups/{gid}").status_code == 404
    gid = make_group(client, tmp_path, [("c.wav", 0.5, "PCM_24"), ("d.wav", 0.5, "PCM_24")])
    assert client.delete(f"/api/groups/{gid}").json() == {"ok": True}
    assert client.get("/api/projects").json()["projects"] == []
    assert list((tmp_path / "projects").iterdir()) == []


def test_old_stores_get_the_new_columns(tmp_path):
    import sqlite3
    path = tmp_path / "old.db"
    c = sqlite3.connect(path)
    c.execute("CREATE TABLE projects (id TEXT PRIMARY KEY, name TEXT NOT NULL, created REAL NOT NULL, "
              "state TEXT NOT NULL)")
    c.execute("INSERT INTO projects VALUES ('0123456789ab', 'old', 1.0, 'done')")
    c.commit()
    c.close()
    conn = db.connect(path)
    p = db.get_project(conn, "0123456789ab")
    assert p["group_id"] is None and p["track"] is None and p["samples"] is None
    assert db.list_groups(conn) == []


def test_new_uploads_are_put_together_in_the_order_given(client, tmp_path):
    """OAF-9: the New project page uploads plain projects, then makes them one multitrack project."""
    ids = [up(client, wav(tmp_path, n, 0.5, seed=i + 1)).json()["id"] for i, n in enumerate(("a.wav", "b.wav", "c.wav"))]
    order = [ids[2], ids[0], ids[1]]
    r = client.post("/api/groups", json={"name": " Ep 3 ", "projects": order})  # some may still be scanning
    assert r.status_code == 200, r.text
    g = r.json()
    assert g["name"] == "Ep 3"
    assert [t["id"] for t in g["tracks"]] == order and [t["track"] for t in g["tracks"]] == [0, 1, 2]
    drain(client)
    assert all(t["state"] == "ready" for t in client.get(f"/api/groups/{g['id']}").json()["tracks"])
    # the group page can still add a track after them
    t = up(client, wav(tmp_path, "d.wav", 0.5, seed=9), group=g["id"]).json()
    assert t["track"] == 3


def test_putting_together_refuses_bad_input_and_changes_nothing(client, tmp_path):
    a, b, c = (up(client, wav(tmp_path, n, 0.5, seed=i + 1)).json()["id"] for i, n in enumerate(("a.wav", "b.wav", "c.wav")))
    drain(client)
    post = lambda **j: client.post("/api/groups", json={"name": "g", **j})
    assert post(projects=[a]).status_code == 422
    assert post(projects=[a, a]).status_code == 422
    assert client.post("/api/groups", json={"name": " ", "projects": [a, b]}).status_code == 422
    assert client.post("/api/groups", json={"name": "x" * 201, "projects": [a, b]}).status_code == 422
    r = post(projects=[a, "0123456789ab"])
    assert r.status_code == 404 and r.json()["code"] == "project_not_found"
    # a project that was already run keeps its own life: grouping it would make the group page lie
    assert client.post(f"/api/projects/{c}/run", json={"modules": ["glitch"]}).status_code == 200
    r = post(projects=[a, c])
    assert r.status_code == 409 and r.json()["code"] == "invalid_state"
    assert post(projects=[a, b]).status_code == 200
    r = post(projects=[a, c])  # a is in a group now
    assert r.status_code == 409
    assert client.get(f"/api/projects/{c}").json()["group_id"] is None
    assert len(client.get("/api/projects").json()["groups"]) == 1
