"""Publication copies: level meters, independent gain and video remux round trips."""
import io
import json
import subprocess

import numpy as np
import pytest
import soundfile as sf

from server.storage import Storage
from tests.server.test_api import client, drain, upload  # noqa: F401


def ffmpeg(*args):
    return subprocess.run(["ffmpeg", "-v", "error", "-nostdin", "-y", *map(str, args)],
                          capture_output=True, check=True).stdout


def done(client, path, stream=None):
    pid = upload(client, path).json()["id"]
    url = "/api/projects/" + pid
    if stream is not None:
        assert client.post(url + "/stream", json={"index": stream}).status_code == 200
    drain(client)
    assert client.post(url + "/run", json={"modules": ["glitch"]}).status_code == 200
    drain(client)
    assert client.get(url).json()["state"] == "done"
    return url, pid


@pytest.mark.parametrize("sr", [44100, 48000, 96000])
def test_loudness_reference_and_levelled_copy_do_not_modify_the_master(client, tmp_path, sr):
    path = tmp_path / "tone.wav"
    x = .1 * np.sin(2 * np.pi * 1000 * np.arange(2 * sr) / sr)
    sf.write(path, x, sr, subtype="PCM_24")
    url, pid = done(client, path)
    master = Storage(tmp_path).stage_path(pid, 0, "glitch")
    before = master.read_bytes()
    response = client.get(url + "/loudness")
    assert response.status_code == 200
    for key in ("original", "processed"):
        v = response.json()[key]
        assert v["lufs"] == pytest.approx(-23.0, abs=.14)
        assert v["peak_dbfs"] == pytest.approx(-20, abs=.04)
        assert v["true_peak_dbtp"] == pytest.approx(-20, abs=.15)
        assert v["silent_ratio"] == 0
    out = client.post(url + "/level", json={"target": -16, "ceiling": -1}).json()
    assert not out["limited"] and out["measurement"]["lufs"] == pytest.approx(-16, abs=.13)
    raw = client.get(out["url"]).content
    y, rate = sf.read(io.BytesIO(raw))
    assert rate == sr and len(y) == len(x) and sf.info(io.BytesIO(raw)).subtype == "PCM_24"
    assert np.max(np.abs(y)) == pytest.approx(.1 * 10**(out["gain_db"]/20), abs=2e-5)
    assert master.read_bytes() == before
    assert client.post(url + "/level", json={"target": 0}).status_code == 400
    assert client.post(url + "/level", json={"target": -16, "ceiling": 1}).status_code == 400
    assert client.post(url + "/video").status_code == 422


def test_silence_short_clip_true_peak_and_limiting(tmp_path):
    from server.delivery import level, measure
    from server.errors import ApiError
    sr = 48000
    silence = np.zeros((sr, 2))
    stats = measure(silence, sr)
    assert stats["silent_ratio"] == 1 and stats["lufs"] is None and stats["peak_dbfs"] is None
    with pytest.raises(ApiError):
        level(silence, sr, tmp_path / "silent.wav", -14, -1)
    clip = np.full((10, 1), 0.2)
    assert measure(clip, sr)["lufs"] is None
    # Peaks between samples at 1/4 of the sample rate.
    wave = .8 * np.sin(np.pi / 2 * np.arange(sr) + np.pi / 4)
    stats = measure(wave[:, None], sr)
    assert stats["true_peak_dbtp"] - stats["peak_dbfs"] > 1
    x = np.vstack((silence, np.repeat((.01 * wave)[:, None], 2, axis=1)))
    x[sr+4000, 0] = .99
    assert measure(x, sr)["silent_ratio"] == pytest.approx(.5)
    result = level(x, sr, tmp_path / "limited.wav", -14, -1)
    assert result["limited"] and result["measurement"]["true_peak_dbtp"] <= -1
    assert np.max(np.abs(sf.read(tmp_path / "limited.wav")[0])) < 1


def movie(tmp_path, ext):
    subs = tmp_path / "text.srt"
    subs.write_text("1\n00:00:00,100 --> 00:00:01,500\nSample\n", encoding="utf8")
    base = tmp_path / ("unrotated." + ext)
    dst = tmp_path / ("episode." + ext)
    ffmpeg("-f", "lavfi", "-i", "testsrc2=s=160x120:r=25:d=2", "-f", "lavfi", "-i",
           "sine=frequency=440:sample_rate=48000:duration=2", "-itsoffset", "0.25",
           "-f", "lavfi", "-i", "sine=frequency=880:sample_rate=48000:duration=1.5",
           "-i", subs, "-map", "0:v", "-map", "1:a", "-map", "2:a", "-map", "3:s",
           "-c:v", "mpeg4", "-c:a", "aac", "-c:s", "mov_text", "-metadata", "title=Test 07",
           "-metadata:s:a:0", "language=eng", "-metadata:s:a:1", "language=fra",
           "-disposition:a:0", "0", "-disposition:a:1", "default", base)
    try:
        ffmpeg("-display_rotation:v:0", "90", "-i", base, "-map", "0", "-c", "copy", dst)
    except subprocess.CalledProcessError:  # ffmpeg 5
        ffmpeg("-i", base, "-map", "0", "-c", "copy", "-metadata:s:v:0", "rotate=90", dst)
    assert probe(dst)["streams"][0]["side_data_list"][0]["rotation"] == 90
    return dst


def probe(path):
    return json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-print_format", "json",
                                                "-show_format", "-show_streams", str(path)]))


def stream_hash(path, stream):
    return ffmpeg("-i", path, "-map", "0:" + stream, "-c", "copy", "-f", "hash", "-")


@pytest.mark.parametrize("ext", ["mp4", "mov"])
def test_replace_selected_audio_preserves_packets_timestamps_languages_and_rotation(client, tmp_path, ext):
    src = movie(tmp_path, ext)
    before = probe(src)
    url, pid = done(client, src, 1)
    # Verify that stream 1 actually contains the new samples, not merely another encoding of the old ones.
    st = Storage(tmp_path)
    stage = st.stage_path(pid, 0, "glitch")
    shape = st.load(stage).shape
    np.save(stage, np.zeros(shape))
    out = client.post(url + "/video")
    assert out.status_code == 200, out.text
    dst = tmp_path / ("out." + ext)
    dst.write_bytes(client.get(out.json()["url"]).content)
    after = probe(dst)
    assert after["format"]["tags"]["title"] == "Test 07"
    assert [s["codec_type"] for s in after["streams"]] == ["video", "audio", "audio", "subtitle"]
    for a, b in zip(before["streams"], after["streams"]):
        assert a["codec_name"] == b["codec_name"]
        assert a["disposition"]["default"] == b["disposition"]["default"]
        assert a["tags"].get("language") == b["tags"].get("language")
        assert abs(float(a["start_time"]) - float(b["start_time"])) <= .024
        assert abs(float(a["duration"]) - float(b["duration"])) <= .03
    assert after["streams"][0]["side_data_list"][0]["rotation"] == before["streams"][0]["side_data_list"][0]["rotation"]
    for stream in ("v:0", "a:0", "s:0"):
        assert stream_hash(src, stream) == stream_hash(dst, stream)
    decoded = np.frombuffer(ffmpeg("-i", dst, "-map", "0:a:1", "-f", "f32le", "-"), dtype="<f4")
    assert len(decoded) > 48000 and not decoded.any()
    assert stream_hash(src, "a:1") != stream_hash(dst, "a:1")
