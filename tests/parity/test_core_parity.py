"""Gate: the C++ repair core must give the same result as the Python engine.

Same fixes, and every sample within the module's tolerance. Run it after any change to
openaudiofix/modules, openaudiofix/algorithms or native/core.

    cmake --preset dsp && cmake --build --preset dsp
    python -m pytest tests/parity -q                      # public audio
    AFIX_PRIVATE_AUDIO=<folder> python -m pytest tests/parity -m private -q
"""
import json
import os

import numpy as np
import pytest

from tests.conftest import REPO
from tests.parity import corpus

VOICE = ("hum", "mouth", "plosive", "sibilance")
# Modules the gate covers. AFIX_PARITY_MODULES narrows or widens it while a port is in progress.
PORTED = tuple(os.environ.get("AFIX_PARITY_MODULES", ",".join(("glitch",) + VOICE)).split(","))
PRESETS = sorted((REPO / "native" / "presets").glob("*.json"))


def chains():
    """Module lists and settings every recording is run through."""
    for mid in PORTED:
        yield mid, [mid], {}
        if mid in VOICE:
            yield mid + "-full", [mid], {mid: {"strength": 100}}
    if "hum" in PORTED:
        yield "hum-50", ["hum"], {"hum": {"frequency": "50", "harmonics": 4}}
        yield "hum-60", ["hum"], {"hum": {"frequency": "60", "harmonics": 8, "strength": 100}}
    for path in PRESETS:
        doc = json.loads(path.read_text(encoding="utf-8"))
        if set(doc["modules"]) <= set(PORTED):
            yield "preset-" + path.stem, doc["modules"], doc["params"]
    if len(PORTED) > 1:
        yield "all", list(PORTED), {}


CHAINS = list(chains())


def compare(audio, sr, modules, params, tmp_path, record_property):
    expected, fixes = corpus.reference(audio, sr, modules, params)
    actual, native_fixes = corpus.native(audio, sr, modules, params, tmp_path)
    assert actual.shape == expected.shape
    assert native_fixes == fixes
    error = float(np.max(np.abs(actual - expected))) if expected.size else 0.
    record_property("max_abs_error", error)
    record_property("fixes", len(fixes))
    assert error <= max(corpus.TOLERANCE[m] for m in modules), f"max abs error {error:.3e}"
    # Samples the reference left alone must be bit-identical in the port too.
    untouched = expected == audio
    assert np.array_equal(actual[untouched], audio[untouched])


@pytest.mark.native
@pytest.mark.parametrize("case", sorted(corpus.PUBLIC))
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_public_audio(case, chain, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = corpus.PUBLIC[case]()
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property)


@pytest.mark.native
@pytest.mark.private
@pytest.mark.parametrize("path", corpus.private_files(), ids=[p.stem for p in corpus.private_files()])
@pytest.mark.parametrize("chain", CHAINS, ids=[c[0] for c in CHAINS])
def test_private_recordings(path, chain, tmp_path, record_property):
    corpus.core_tool()
    audio, sr = corpus.private(path)
    compare(audio, sr, chain[1], chain[2], tmp_path, record_property)
