"""Optional native GPU validation. Run in an isolated GPU environment from the repository root.

    python -m tests.check_gpu

Uses only docs/demo/before.mp3, the installed GPU packages, model cache and a temporary output.
"""
import json
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf

from openaudiofix import gpu, io, modules
from server.gpu_selftest import evaluate_output, run


def main():
    if not gpu.packages_present():
        raise RuntimeError("Missing pinned packages. Run afix gpu install in the test environment first.")
    result = run()
    if not result["ok"]:
        raise RuntimeError(result["error"])
    recording = Path(__file__).resolve().parents[1] / "docs" / "demo" / "before.mp3"
    src = io.decode(recording)
    events = []
    stage = modules.get("denoise").repair(src.audio, src.sr, {}, lambda **event: events.append(event))
    assert events and stage.audio.shape == src.audio.shape
    assert np.isfinite(stage.audio).all() and not np.array_equal(stage.audio, src.audio)
    with tempfile.TemporaryDirectory() as td:
        out = Path(td) / "denoised.wav"
        info = io.export(stage.audio, src.sr, out, src)
        y, sr = sf.read(out, always_2d=True)
        assert sr == src.sr and y.shape == src.audio.shape
        for channel in range(y.shape[1]):
            problems = evaluate_output(src.audio[:, channel], y[:, channel])
            assert not problems, problems
    print(json.dumps(dict(result, versions=gpu.installed_versions(), sample_rate=sr,
                          frames=len(y), channels=y.shape[1], export=info)))


if __name__ == "__main__":
    main()
