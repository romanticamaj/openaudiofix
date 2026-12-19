import json

import pytest
import soundfile as sf

from openaudiofix import cli, synth


def _clipped(tmp_path, name="in.wav"):
    p = tmp_path / name
    sf.write(p, synth.inject_clipping(synth.speech_like(seconds=2.0, seed=1), 8.0), 48000, subtype="PCM_24")
    return p


@pytest.mark.slow
def test_repair_writes_three_outputs_next_to_input(tmp_path, capsys):
    p = _clipped(tmp_path, "訪談 第1集.wav")
    assert cli.main(["repair", str(p), "-m", "declip", "-q"]) == 0
    for suffix in ("_afix.wav", "_afix_diff.wav", "_afix_fixes.csv"):
        assert (tmp_path / f"訪談 第1集{suffix}").exists()
    rows = (tmp_path / "訪談 第1集_afix_fixes.csv").read_text(encoding="utf-8").splitlines()
    assert rows[0].startswith("module,kind,channel") and len(rows) > 2


def test_scan_json(tmp_path, capsys):
    p = _clipped(tmp_path)
    assert cli.main(["scan", str(p), "--json"]) == 0
    out = json.loads(capsys.readouterr().out)
    assert out["declip"]["detected"] is True and "glitch" in out


@pytest.mark.slow
def test_float_export_and_refuses_to_overwrite_input(tmp_path):
    p = _clipped(tmp_path)
    assert cli.main(["repair", str(p), "-m", "declip", "--float", "--no-diff", "-q", "-o", str(tmp_path / "f.wav")]) == 0
    assert sf.info(tmp_path / "f.wav").subtype == "FLOAT" and not (tmp_path / "f_diff.wav").exists()
    assert cli.main(["repair", str(p), "-o", str(p), "-q"]) == 2


def test_errors_map_to_exit_codes(tmp_path):
    bad = tmp_path / "bad.wav"
    bad.write_bytes(b"x" * 1000)
    assert cli.main(["repair", str(bad), "-q"]) == 3
    p = _clipped(tmp_path)
    assert cli.main(["repair", str(p), "-m", "nope", "-q"]) == 2


def test_glitch_only_repair_exports_at_zero_db(tmp_path, capsys):
    pos = synth.dropout_positions(48000, 3.0, 6)
    x = synth.inject_dropouts(synth.speech_like(seconds=3.1, seed=5), pos, 64)[: 3 * 48000]
    p = tmp_path / "g.wav"
    sf.write(p, x, 48000, subtype="PCM_24")
    assert cli.main(["repair", str(p), "-m", "glitch", "--no-diff"]) == 0
    out = capsys.readouterr().out
    assert "gain +0.00 dB" in out and "byte-exact" in out
    assert (tmp_path / "g_afix.wav").exists()


def test_usage_errors_exit_2(tmp_path):
    assert cli.main([]) == 2
    assert cli.main(["scan"]) == 2


def test_denoise_chain_with_overshoot_reduces_gain_instead_of_clipping(tmp_path, monkeypatch, capsys):
    import numpy as np
    from openaudiofix import modules
    from tests.fakes import LoudDenoiseBackend
    m = modules.get("denoise")
    monkeypatch.setattr(m, "backend_factory", LoudDenoiseBackend)
    monkeypatch.setattr(m, "_backend", None)
    x = synth.speech_like(seconds=1.0, seed=4)
    x = x * (0.8 / np.abs(x).max())  # the fake backend doubles it: peak 1.6
    p = tmp_path / "n.wav"
    sf.write(p, x, 48000, subtype="PCM_24")
    assert cli.main(["repair", str(p), "-m", "glitch,denoise", "--no-diff"]) == 0
    assert "lowered by" in capsys.readouterr().out
    y, _ = sf.read(tmp_path / "n_afix.wav")
    assert np.abs(y).max() < 1.0
    assert np.sum(np.abs(y) > 0.999) <= 2  # only the peak reaches full scale; clipping would pin hundreds
    assert np.corrcoef(y, x[:, 0])[0, 1] > 0.99


def test_refuses_when_any_output_is_the_input(tmp_path):
    p = _clipped(tmp_path, "take_diff.wav")
    before = p.read_bytes()
    # the diff path (take_diff.wav) would be the input
    assert cli.main(["repair", str(p), "-o", str(tmp_path / "take.wav"), "-q", "-m", "glitch"]) == 2
    assert p.read_bytes() == before and not (tmp_path / "take.wav").exists()
    q = tmp_path / "t_fixes.csv"
    _clipped(tmp_path, "t.wav").rename(q)
    before = q.read_bytes()
    # the CSV path (t_fixes.csv) would be the input
    assert cli.main(["repair", str(q), "-o", str(tmp_path / "t.wav"), "-q", "-m", "glitch"]) == 2
    assert q.read_bytes() == before and not (tmp_path / "t.wav").exists()


def test_scan_reports_unavailable_checks_and_noise_floor_without_calling_them_clean(tmp_path, capsys):
    import numpy as np
    path = tmp_path / "short.wav"
    sf.write(path, np.zeros(8000), 8000, subtype="PCM_16")
    assert cli.main(["scan", str(path)]) == 0
    rows = {line.split()[0]: line for line in capsys.readouterr().out.splitlines()}
    assert "during repair" in rows["speech"]
    assert "1.5 s" in rows["hum"] and "12000 Hz" in rows["sibilance"]
    assert "dBFS" in rows["denoise"]
    assert "clean" in rows["glitch"]
    assert cli.main(["scan", str(path), "--json"]) == 0
    doc = json.loads(capsys.readouterr().out)
    assert doc["speech"]["summary"]["deferred"] is True
    assert doc["sibilance"]["summary"]["min_rate_hz"] == 12000
    assert doc["hum"]["summary"]["min_duration_s"] == 1.5
    assert not doc["hum"]["detected"] and doc["hum"]["count"] == 0


def test_hum_has_one_diff_gain_sign_and_no_promise_outside_whole_track(tmp_path, capsys):
    import numpy as np
    sr = 16000
    t = np.arange(sr * 6) / sr
    signal = .808 * np.sin(2*np.pi*60*t) + .148 * np.sin(2*np.pi*120*t - np.pi/2)
    path = tmp_path / "強嗡聲.wav"
    sf.write(path, signal, sr, subtype="PCM_24")
    preset = tmp_path / "preset.json"
    preset.write_text(json.dumps({"name": "Interview", "modules": ["hum"], "params": {"hum": {"strength": 100}}}))
    assert cli.main(["repair", str(path), "--preset", str(preset)]) == 0
    out = capsys.readouterr().out
    assert "+-" not in out and "diff, -" in out
    assert "byte-exact" not in out and "full" in out
    assert sf.info(tmp_path / "強嗡聲_afix_diff.wav").frames == len(signal)


def test_cli_refuses_an_output_hard_linked_to_the_input(tmp_path):
    path = _clipped(tmp_path)
    alias = tmp_path / "output.wav"
    alias.hardlink_to(path)
    before = path.read_bytes()
    assert cli.main(["repair", str(path), "-o", str(alias), "-m", "glitch", "-q"]) == 2
    assert path.read_bytes() == before and not (tmp_path / "output_fixes.csv").exists()


def test_preset_is_also_protected_from_output_aliases(tmp_path):
    recording = _clipped(tmp_path)
    preset = tmp_path / "take_fixes.csv"  # valid JSON, regardless of file extension
    raw = json.dumps({"name": "Glitch only", "modules": ["glitch"]})
    preset.write_text(raw, encoding="utf-8")
    out = tmp_path / "take.wav"
    assert cli.main(["repair", str(recording), "--preset", str(preset), "-o", str(out), "-q"]) == 2
    assert not out.exists() and preset.read_text(encoding="utf-8") == raw
