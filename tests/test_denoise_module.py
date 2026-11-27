import numpy as np
import pytest

from openaudiofix import chain, modules, synth
from openaudiofix.errors import GpuOutOfMemory, ModuleUnavailable
from openaudiofix.modules import denoise as DN


class FakeBackend:
    default_window = 4.0

    def __init__(self, fail_times=0, delay=7):
        self.fail_times, self.delay, self.windows = fail_times, delay, []

    def __call__(self, x48, decode_window=None):
        self.windows.append(decode_window)
        if self.fail_times:
            self.fail_times -= 1
            raise RuntimeError("CUDA out of memory. Tried to allocate 2.00 GiB")
        y = 0.5 * np.asarray(x48, dtype=np.float64)
        return np.r_[np.zeros(self.delay), y[: len(y) - self.delay]]


@pytest.fixture
def mod(monkeypatch):
    m = modules.get("denoise")
    fake = FakeBackend()
    monkeypatch.setattr(m, "backend_factory", lambda: fake)
    monkeypatch.setattr(m, "_backend", None)
    # part sizes must not depend on the free memory of the machine running the tests (CI macOS has less)
    monkeypatch.setattr(DN, "available_memory", lambda: None)
    return m, fake


def test_denoise_keeps_shape_and_compensates_latency(mod):
    m, fake = mod
    x = synth.speech_like(sr=44100, seconds=2.0, channels=2)
    res = m.repair(x, 44100, {}, lambda **k: None)
    assert res.audio.shape == x.shape and res.fixes == [DN.Fix(0, len(x), -1, "denoise")]
    assert np.corrcoef(res.audio[:, 0], x[:, 0])[0, 1] > 0.99


def test_denoise_halves_window_on_oom_then_succeeds(mod):
    m, fake = mod
    fake.fail_times = 2
    m.repair(synth.speech_like(seconds=1.0), 48000, {}, lambda **k: None)
    assert fake.windows == [None, 2.0, 1.0]


def test_denoise_gives_up_only_when_even_short_parts_run_out(mod):
    """OAF-11: after the window halvings, smaller parts are tried before giving up."""
    m, fake = mod
    fake.fail_times = 3  # the window halvings fail; a smaller part then succeeds
    res = m.repair(synth.speech_like(seconds=1.0), 48000, {}, lambda **k: None)
    assert res.notes["part_s"] == DN.CHUNK_S / 2
    fake.fail_times = 10_000
    with pytest.raises(GpuOutOfMemory, match="even in short parts"):
        m.repair(synth.speech_like(seconds=1.0), 48000, {}, lambda **k: None)


def test_denoise_scan_reports_noise_floor_on_cpu():
    x = synth.speech_like(seconds=2.0)
    x = x + 10 ** (-40 / 20) * np.random.default_rng(0).standard_normal(x.shape)
    r = modules.get("denoise").scan(x, 48000)
    assert r.detected and -45 < r.summary["noise_floor_dbfs"] < -35


def test_real_backend_unavailable_without_clearvoice():
    try:
        import clearvoice  # noqa: F401
        pytest.skip("clearvoice is installed here")
    except ImportError:
        pass
    with pytest.raises(ModuleUnavailable):
        DN.MossFormerBackend()


def test_chain_glitch_declip_denoise_skips_verify_unchanged(mod):
    """Spec 5.3 / ruling P12: a whole-file module in the chain disables verify_unchanged."""
    m, fake = mod
    sr, seconds, gap = 48000, 1.0, 64
    pos = synth.dropout_positions(sr, seconds, 2)
    x = synth.speech_like(sr=sr, seconds=seconds + 2 * gap / sr + 0.01, seed=7, channels=2)
    x = synth.inject_clipping(synth.inject_dropouts(x, pos, gap)[: int(seconds * sr)], 6.0)
    seen = []
    stages = chain.run_chain(x, sr, ["denoise", "declip", "glitch"],
                             progress=lambda **kw: seen.append(kw["module"]))
    assert [s.module for s in stages] == ["declip", "glitch", "denoise"]
    assert list(dict.fromkeys(seen)) == ["declip", "glitch", "denoise"]
    for s in stages:
        assert s.audio.shape == x.shape
    assert fake.windows == [None, None]  # one call per channel, no OOM back-off
    # denoise rewrote the whole file, which verify_unchanged would have rejected as an integrity failure
    assert not np.array_equal(stages[1].audio, stages[2].audio)
    assert stages[2].fixes == [DN.Fix(0, len(x), -1, "denoise")]
    with pytest.raises(chain.IntegrityError):
        chain.verify_unchanged(x, stages[-1].audio, [f for _, f in chain.all_fixes(stages[:2])])


def test_model_input_is_read_without_ffmpeg_and_keeps_its_level(tmp_path, monkeypatch):
    """Regression (2026-11-28): FLOAT WAV made pydub (inside ClearVoice) pipe through ffmpeg, which hung in the
    GPU worker. 32-bit PCM is read by pydub itself; a peak over full scale is lowered and the gain reported."""
    import subprocess
    pydub = pytest.importorskip("pydub")
    from openaudiofix.modules.denoise import INPUT_PEAK, write_model_input

    def no_subprocess(*a, **k):
        raise AssertionError("pydub started a subprocess (ffmpeg)")

    monkeypatch.setattr(subprocess, "Popen", no_subprocess)
    rng = np.random.default_rng(3)
    for peak in (0.5, 1.7):
        x = rng.standard_normal(48000)
        x = peak * x / np.abs(x).max()
        p = tmp_path / f"in_{peak}.wav"
        gain = write_model_input(str(p), x)
        a = pydub.AudioSegment.from_file(str(p))
        y = np.array(a.get_array_of_samples(), dtype=np.float64) / 2 ** 31
        assert gain == (1.0 if peak <= INPUT_PEAK else pytest.approx(INPUT_PEAK / peak))
        assert np.max(np.abs(y / gain - x)) < 1e-8



class SoftClipBackend(FakeBackend):
    """Nonlinear, fixed delay, and it remembers the part lengths it was given."""

    def __init__(self, delay=7):
        super().__init__(delay=delay)
        self.lengths = []

    def __call__(self, x48, decode_window=None):
        self.lengths.append(len(x48))
        y = np.tanh(3 * np.asarray(x48, dtype=np.float64)) / 3
        return np.r_[np.zeros(self.delay), y[: len(y) - self.delay]]


@pytest.fixture
def small_parts(monkeypatch):
    """Parts of 2 s with 0.5 s margins, so a 9 s file runs in five parts."""
    monkeypatch.setattr(DN, "CHUNK_S", 2.0)
    monkeypatch.setattr(DN, "MIN_CHUNK_S", 0.5)
    monkeypatch.setattr(DN, "MARGIN_S", 0.5)
    monkeypatch.setattr(DN, "FADE_S", 0.05)
    monkeypatch.setattr(DN, "available_memory", lambda: None)


def _run(m, x, sr=48000):
    seen = []
    res = m.repair(x, sr, {}, lambda **k: seen.append(k))
    return res, seen


def test_parts_give_the_same_result_as_one_pass_for_a_linear_model(mod, small_parts, monkeypatch):
    m, fake = mod
    x = synth.speech_like(seconds=9.0, channels=2)
    res, seen = _run(m, x)
    monkeypatch.setattr(DN, "CHUNK_S", 100.0)
    whole, _ = _run(m, x)
    assert res.notes["parts"] == 10 and whole.notes["parts"] == 2  # 5 per channel vs 1 per channel
    assert res.notes["lag"] == [7, 7]
    assert np.max(np.abs(res.audio - whole.audio)) < 1e-9
    pcts = [k["pct"] for k in seen if "pct" in k]
    assert pcts == sorted(pcts) and pcts[-1] == 100.0 and len(pcts) == 11  # every part reports
    assert any("part 3" in (k.get("message") or "") for k in seen)


def test_parts_of_a_nonlinear_model_join_without_seams(monkeypatch, small_parts):
    m = modules.get("denoise")
    fake = SoftClipBackend()
    monkeypatch.setattr(m, "backend_factory", lambda: fake)
    monkeypatch.setattr(m, "_backend", None)
    x = synth.speech_like(seconds=9.0)
    res, _ = _run(m, x)
    assert max(fake.lengths) <= int(3.0 * 48000)  # never more than a part plus its margins
    monkeypatch.setattr(DN, "CHUNK_S", 100.0)
    whole, _ = _run(m, x)
    assert np.max(np.abs(res.audio - whole.audio)) < 1e-6  # a model that only looks locally joins seamlessly


def test_part_size_follows_free_memory():
    assert DN.chunk_seconds(None) == DN.CHUNK_S
    assert DN.chunk_seconds(64 * 2**30) == DN.CHUNK_S
    assert DN.chunk_seconds(1 * 2**30) == pytest.approx(2**30 * 0.5 / DN.BYTES_PER_AUDIO_S)
    assert DN.chunk_seconds(10 * 2**20) == DN.MIN_CHUNK_S


def test_running_out_of_ram_halves_the_part_and_carries_on(mod, small_parts):
    m, fake = mod
    calls = {"n": 0}
    real = fake.__class__.__call__

    def flaky(self, x48, decode_window=None):
        calls["n"] += 1
        if calls["n"] == 2:
            raise MemoryError()
        if calls["n"] == 4:
            raise RuntimeError("DefaultCPUAllocator: not enough memory: you tried to allocate 123 bytes")
        return real(self, x48, decode_window)

    fake.__class__ = type("Flaky", (FakeBackend,), {"__call__": flaky})
    res, _ = _run(m, synth.speech_like(seconds=9.0))
    # MemoryError halves the part (2 -> 1); torch's CPU-allocator error is first met by the window halving
    assert res.notes["part_s"] == 1.0 and calls["n"] > 4
    assert res.audio.shape[0] == 9 * 48000


def test_near_silent_parts_skip_the_model(mod, small_parts):
    """ClearVoice reads a 32-bit file whose peak is under -96 dBFS as 16-bit (65536 times too loud)."""
    m, fake = mod
    x = synth.speech_like(seconds=6.0)
    x[: 3 * 48000] *= 1e-6
    res, _ = _run(m, x)
    assert np.max(np.abs(res.audio[: 2 * 48000])) < 1e-5
