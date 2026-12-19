"""Band-limited de-essing. Keep the voiced part and part of the frication."""
import numpy as np

from .voice import BandRepair, filtered


class SibilanceModule(BandRepair):
    id = "sibilance"
    name = "module.sibilance"
    default_order = 40
    min_blocks, max_blocks = 8, 75
    max_cut = .72

    def band(self, x, sr):
        if sr < 12000:
            return None
        return filtered(x, sr, [4100, min(.475 * sr, 11500)], "bandpass")

    def candidates(self, power, rest):
        return (power > .001**2) & (power > .80 * rest)

    def accept(self, x, band, a, b, power, sr):
        # A pitched whistle or a high musical note has its energy in a
        # handful of bins. Do not treat those as noisy frication.
        spectrum = np.abs(np.fft.rfft(band[a:b] * np.hanning(b-a)))**2
        return np.max(spectrum) < .16 * np.sum(spectrum)
