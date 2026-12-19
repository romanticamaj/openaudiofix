"""Very short, isolated impulses in a voice recording."""
import numpy as np

from .voice import LocalVoiceRepair, regions, rms


class MouthModule(LocalVoiceRepair):
    id = "mouth"
    name = "module.mouth"
    default_order = 25

    def events(self, x, sr):
        # A click usually has two abrupt slope changes close together.
        # Compare curvature with both neighbours. Sustained noise, vowel
        # harmonics and percussion decay tails should not be interpolated.
        d = np.abs(np.diff(x, n=2, prepend=x[0], append=x[-1]))
        outer, inner = round(.014 * sr), round(.003 * sr)
        step = round(.002 * sr)
        n = len(d) // step
        p = np.r_[0., np.cumsum(d*d)]
        start = np.arange(n)*step
        a, b = np.maximum(0, start-outer), np.maximum(0, start-inner)
        c, e = np.minimum(len(x), start+step+inner), np.minimum(len(x), start+step+outer)
        floor = np.maximum((p[b]-p[a])/np.maximum(1,b-a), (p[e]-p[c])/np.maximum(1,e-c))
        threshold = np.maximum(.012, 10*np.sqrt(floor))
        peaks = d[:n*step].reshape(-1, step) > threshold[:, None]
        for a, b in regions(peaks.ravel(), inner):
            if a < outer or b > len(x)-outer or b-a > round(.0025*sr):
                continue
            if np.max(d[a:b]) < max(.025, 12*rms(d[a-outer:a-inner]), 12*rms(d[b+inner:b+outer])):
                continue
            # A sharp drum or an initial consonant usually leaves an audible tail.
            if max(rms(x[b+inner:b+outer]), rms(x[a-outer:a-inner])) > max(.008, np.max(abs(x[a:b])) * .72):
                continue
            if rms(x[b+inner:b+outer]) > 2.2*max(.002, rms(x[a-outer:a-inner])):
                continue
            a = max(2, a - round(.00004*sr))
            b = min(len(x)-2, b + round(.00018*sr))
            # Cubic Hermite interpolation. Bound the slopes by surrounding
            # signal level so an impulse cannot introduce a new overshoot.
            left, right = x[a-1], x[b]
            width = b-a+1
            limit = 2*max(.001, np.max(abs(x[a-inner:a])), np.max(abs(x[b:b+inner])))
            slopes = np.clip(width*np.array([left-x[a-2], x[b+1]-right]), -limit, limit)
            t = np.arange(1, width) / width
            u = 1 - t
            y = (1+2*t)*u*u*left + (1+2*u)*t*t*right + t*u*(u*slopes[0]-t*slopes[1])
            yield a, b, y
