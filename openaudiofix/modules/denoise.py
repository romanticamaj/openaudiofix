"""Background repair: MossFormer2_SE_48K speech enhancement (ClearVoice), GPU only."""
import os
import sys
import tempfile

import numpy as np

from ..algorithms.align import align_to, resample
from ..errors import GpuOutOfMemory, ModuleUnavailable
from .base import Fix, RepairModule, RepairResult, ScanResult, channels_of
from ..paths import default_models_dir

MODEL = "MossFormer2_SE_48K"
MODEL_SR = 48000
OOM_RETRIES = 2
# The model input is written as 32-bit integer PCM, kept just under full scale: ClearVoice reads it with pydub,
# which reads integer PCM WAV itself (the wave module) but hands FLOAT WAV to an ffmpeg subprocess, and that
# ffmpeg pipe hung for good inside the GPU worker on a 63-minute file (2026-11-28).
INPUT_PEAK = 0.98
# Long files run in parts (OAF-11): a 63-minute track ran out of memory in one pass. Each part is CHUNK_S seconds
# (less when free memory is short), with MARGIN_S of context on each side that the model sees and we drop, and a
# FADE_S crossfade between parts. MossFormer2 itself never sees more than a 4 s window, so parts change nothing
# the model can hear. Running out of memory halves the part size (down to MIN_CHUNK_S) instead of failing.
CHUNK_S = 300.0
MIN_CHUNK_S = 15.0
MARGIN_S = 2.0
FADE_S = 0.25
BYTES_PER_AUDIO_S = 48000 * 4 * 40  # rough peak use of ClearVoice + our copies per second of a part (~7.7 MB)
SILENT_PEAK = 2.0 ** -15  # quieter parts skip the model (ClearVoice misreads near-silent 32-bit files as 16-bit)


def available_memory():
    """Free RAM in bytes, or None when it can't be read (psutil missing)."""
    try:
        import psutil
        return int(psutil.virtual_memory().available)
    except Exception:
        return None


def chunk_seconds(avail=None):
    """Part length for the memory there is: CHUNK_S at most, MIN_CHUNK_S at least."""
    if avail is None:
        return CHUNK_S
    return float(min(CHUNK_S, max(MIN_CHUNK_S, avail * 0.5 / BYTES_PER_AUDIO_S)))


def write_model_input(path, x):
    """Write `x` for the model as 32-bit PCM; returns the gain applied (divide the output by it)."""
    import soundfile as sf
    x = np.asarray(x, dtype=np.float64)
    peak = float(np.max(np.abs(x))) if x.size else 0.0
    gain = INPUT_PEAK / peak if peak > INPUT_PEAK else 1.0
    sf.write(path, x * gain, MODEL_SR, subtype="PCM_32")
    return gain


def noise_floor_dbfs(audio, sr, frame_s=0.05):
    mono = np.asarray(audio, dtype=np.float64).mean(axis=1)
    n = max(1, int(sr * frame_s))
    k = len(mono) // n
    if k == 0:
        return -120.0
    rms = np.sqrt(np.mean(mono[: k * n].reshape(k, n) ** 2, axis=1))
    return float(20 * np.log10(np.percentile(rms, 10) + 1e-12))


def _is_oom(e):
    # CUDA: "CUDA out of memory"; torch on the CPU: "DefaultCPUAllocator: not enough memory"
    s = str(e).lower()
    return "out of memory" in s or "not enough memory" in s


def _empty_cuda_cache():
    try:
        import torch
        torch.cuda.empty_cache()
    except Exception:
        pass


class MossFormerBackend:
    """The real backend. torch/ClearVoice are imported lazily so the core package never depends on them."""

    def __init__(self):
        try:
            from clearvoice import ClearVoice
        except Exception as e:
            raise ModuleUnavailable("Background repair needs the GPU module.",
                                    hint="Install it from the Modules panel.") from e
        md = os.environ.get("MODEL_DIR") or os.environ.get("AFIX_MODELS") or str(default_models_dir())
        self.work = os.path.join(md, "clearvoice")
        os.makedirs(self.work, exist_ok=True)
        cwd = os.getcwd()
        os.chdir(self.work)  # ClearVoice downloads checkpoints/ into the working directory
        try:
            self.cv = ClearVoice(task="speech_enhancement", model_names=[MODEL])
        finally:
            os.chdir(cwd)
        self.args = self.cv.models[0].args
        self.default_window = float(self.args.decode_window)

    def __call__(self, x48, decode_window=None):
        self.args.decode_window = float(decode_window or self.default_window)
        cwd = os.getcwd()
        os.chdir(self.work)
        try:
            with tempfile.TemporaryDirectory() as td:
                p = os.path.join(td, "in.wav")
                gain = write_model_input(p, x48)
                y = self.cv(input_path=p, online_write=False)
        finally:
            os.chdir(cwd)
        return np.asarray(y, dtype=np.float64).reshape(-1)[: len(x48)] / gain


class DenoiseModule(RepairModule):
    id = "denoise"
    name = "module.denoise"
    device = "gpu"
    default_order = 30
    whole_file = True
    backend_factory = MossFormerBackend
    _backend = None

    def backend(self):
        if self._backend is None:
            self._backend = self.backend_factory()
        return self._backend

    def scan(self, audio, sr):
        floor = noise_floor_dbfs(audio, sr)
        return ScanResult(self.id, floor > -60.0, 0, {"noise_floor_dbfs": round(floor, 1)})

    def _enhance(self, backend, xin):
        """Run the backend; on GPU OOM halve the decode window and retry (at most OOM_RETRIES times)."""
        window = None
        for attempt in range(OOM_RETRIES + 1):
            try:
                return backend(xin, window), window
            except Exception as e:
                if not _is_oom(e):
                    raise
                if attempt == OOM_RETRIES:
                    raise GpuOutOfMemory("The GPU ran out of memory.",
                                         hint="Close other programs that use the GPU, then re-run the GPU self-test.") from e
                window = (window or backend.default_window) / 2
                _empty_cuda_cache()

    def _part(self, backend, seg, sr, gain):
        """One part through the model at 48 kHz and back; same length as `seg`. Near-silent parts pass through
        (ran=False). Returns (y, ran, decode_window)."""
        if not seg.size or float(np.max(np.abs(seg))) * gain < SILENT_PEAK:
            return seg.astype(np.float64), False, None
        x48 = resample((seg * gain).astype(np.float32), sr, MODEL_SR)
        y, window = self._enhance(backend, x48)
        y = resample(np.asarray(y, dtype=np.float32), MODEL_SR, sr)
        y = np.asarray(y, dtype=np.float64)[: len(seg)]
        if len(y) < len(seg):
            y = np.r_[y, np.zeros(len(seg) - len(y))]
        return y / gain, True, window

    def repair(self, audio, sr, params, progress):
        backend = self.backend()
        a = np.asarray(audio, dtype=np.float64)
        if a.ndim == 1:
            a = a[:, None]
        n, nch = a.shape
        chunk_s = chunk_seconds(available_memory())
        margin, fade = int(MARGIN_S * sr), int(FADE_S * sr)
        out = np.empty((n, nch))
        lags, window, parts = [], None, 0
        done_total, total = 0, n * nch
        for ci in range(nch):
            x = a[:, ci]
            peak = float(np.max(np.abs(x))) if n else 0.0
            gain = INPUT_PEAK / peak if peak > INPUT_PEAK else 1.0  # once per channel: the model hears levels
            lag = 0
            locked = False
            prev_tail = None  # the previous part's output just past its end, for the crossfade
            pos = 0
            while pos < n:
                size = int(chunk_s * sr)
                end = min(n, pos + size)
                lo, hi = max(0, pos - margin), min(n, end + margin)
                try:
                    y, ran, w = self._part(backend, x[lo:hi], sr, gain)
                except Exception as e:
                    if not (isinstance(e, (MemoryError, GpuOutOfMemory)) or _is_oom(e)):
                        raise
                    if chunk_s / 2 < MIN_CHUNK_S:
                        raise GpuOutOfMemory(
                            "Background repair ran out of memory even in short parts.",
                            hint="Close other programs (or other GPU work), then try again.") from e
                    chunk_s /= 2
                    _empty_cuda_cache()
                    continue
                window = w if w is not None else window
                if not locked and ran:
                    lag = _excerpt_lag(x[lo:hi], y, sr)
                    locked = lag != 0
                if lag:
                    y = np.r_[y[lag:], np.zeros(lag)] if lag > 0 else np.r_[np.zeros(-lag), y[:lag]]
                core = y[pos - lo: pos - lo + (end - pos)]
                if prev_tail is not None:
                    k = min(fade, len(prev_tail), len(core))
                    ramp = (np.arange(k) + 0.5) / k  # equal-gain: both sides are the same signal, correlated
                    core = core.copy()
                    core[:k] = prev_tail[:k] * (1 - ramp) + core[:k] * ramp
                out[pos:end, ci] = core
                prev_tail = y[end - lo: end - lo + fade]
                parts += 1
                done_total += end - pos
                pos = end
                progress(pct=round(done_total / total * 100, 1),
                         message=f"channel {ci + 1}/{nch}, part {parts}" if nch > 1 else f"part {parts}")
            lags.append(int(lag))
        progress(pct=100.0, message="done")
        res = out if np.asarray(audio).ndim == 2 else out[:, 0]
        notes = dict(noise_floor_before=round(noise_floor_dbfs(a, sr), 1),
                     noise_floor_after=round(noise_floor_dbfs(out, sr), 1), lag=lags, decode_window=window,
                     part_s=round(chunk_s, 1), parts=parts)
        return RepairResult(res, [Fix(0, n, -1, "denoise")], notes)


def _excerpt_lag(ref, y, sr, seconds=10.0):
    """The model's fixed delay, from the loudest `seconds` of this part only (a whole-file FFT needed >10 GB)."""
    n = min(len(ref), len(y))
    w = int(seconds * sr)
    if n <= w:
        s = 0
    else:
        hop = max(1, sr // 10)
        frames = n // hop
        e = (np.asarray(ref[: frames * hop], dtype=np.float64) ** 2).reshape(frames, hop).sum(axis=1)
        k = max(1, w // hop)
        c = np.r_[0.0, np.cumsum(e)]
        sums = c[k:] - c[:-k]  # energy of every k-frame window
        s = min(int(np.argmax(sums)) * hop, n - w)
    _, lag = align_to(ref[s: s + w].astype(np.float32), y[s: s + w].astype(np.float32))
    return int(lag)


if __name__ == "__main__":
    if "--download" in sys.argv:
        MossFormerBackend()
        print("MossFormer2 weights ready")
