"""Low-frequency microphone wind bursts near speech."""
import numpy as np

from .voice import BandRepair, filtered


class PlosiveModule(BandRepair):
    id = "plosive"
    name = "module.plosive"
    default_order = 26
    min_blocks, max_blocks = 6, 55
    max_cut = .86

    def band(self, x, sr):
        return filtered(x, sr, 112, "lowpass")

    def candidates(self, power, rest):
        return (power > .002**2) & (power > 1.4 * rest)

    def accept(self, x, band, a, b, power, sr):
        # A single leading bass attack followed by a decaying sinusoid
        # is more likely to be a kick drum. A blast rises from the vowel.
        peak = int(np.argmax(power))
        if peak < 2 or peak >= len(power)-1:
            return False
        first = np.mean(power[:2])
        last = np.mean(power[-2:])
        return first < .65 * power[peak] and last < .72 * power[peak]
