# How OpenAudioFix works

**Declip, Glitch, mouth click, plosive and sibilance repairs are local.** Each reports the samples and channels changed. Hum filtering can affect a whole channel. Background repair processes the full signal. Speech processing silences intervals with fades.

## The chain

Modules run in a fixed order. Each one reports what it changed, and you can listen to the result of every step.

```mermaid
flowchart LR
  A[Your file] --> B[Declip] --> C[Glitch repair] --> H[Mains hum]
  H --> I[Mouth clicks] --> J[Plosives] --> D[Background repair]
  D --> K[Sibilance] --> E[Keep speech only] --> F[Export]
```

Intermediate results stay in 64-bit float with no gain change. Gain is applied once, at export.

Declip runs before glitch repair for a measured reason. Glitch repair can overshoot full scale when it reconnects a
waveform across a flattened peak, and the overshoot hides that peak from declip. Dropout seams are still detected on
the untouched source, so running declip first costs no detections.

## Glitch repair

**The damage.** When an audio interface misses its deadline, a buffer of samples is lost and the two sides of the
gap are joined directly. You hear a tick or a tiny skip. These seams tend to land on multiples of the interface's
buffer size, which helps tell them apart from real transients.

**The repair.** Filling the gap with interpolated audio is not enough on voiced speech, because the waveform on each
side of the seam is out of phase by the lost time. OpenAudioFix applies a short, phase-aligned micro-warp around the
seam so the periods line up again. Where that does not apply, it falls back to autoregressive interpolation.

Samples outside each repair stay bit-identical to the input.

## Declip

**The damage.** Too much input gain flattens peaks at full scale.

**The repair.** Two methods run on each clipped region, and their results are averaged on the clipped samples:

- A **frame-joint constrained autoregressive solve**, which tends to rebuild peaks slightly low.
- **A-SPADE** (Kitić, Bertin and Gribonval, 2015), a sparsity-based method that tends to overshoot.

Their errors point in opposite directions, so the average beats either one. On clean speech clipped on purpose, in
signal-to-distortion ratio over the clipped samples (dB, higher is better, 11 to 12 cases per column):

| Method | 0.5% clipped | 2% | 6% | 12% |
|---|---:|---:|---:|---:|
| Frame-joint AR | 31.6 | 22.8 | 17.8 | 14.7 |
| A-SPADE | 36.5 | 23.3 | 17.6 | 16.4 |
| **Average (used here)** | 33.5 | **23.5** | **20.0** | **17.1** |

We also looked at learned declippers. At the time of that survey they ran at lower sample rates, changed samples that
were not clipped, or had no public code, so none could keep the rule above.

Rebuilt peaks are often above 0 dBFS. That is correct: they were above it before the clipping. Export offers a
32-bit float file that keeps them as they are, or a file at the original bit depth lowered just enough to fit.

## Optional voice repairs

- **Mains hum.** Analyze short, spaced windows for a 50 or 60 Hz fundamental and stable harmonics. Automatic detection needs at least 1.5 seconds and an overtone. It rejects strong sidebands and changing envelopes. Given enough windows, check whether the overtone phase tracks the fundamental to distinguish a masked harmonic from independently sustained notes. Manual 50/60 Hz can pick a single line. A narrow forward/backward notch at each detected frequency operates on that channel, with the strength control blending the filtered signal into the input. Shorter than 1.5 seconds is insufficient. Sustained low instruments can resemble hum.
- **Mouth clicks.** Compare local curvature against both neighboring windows. Reject sustained attacks and use a short slope-matched interpolation for isolated clicks.
- **Plosives.** Within speech, look for low-frequency bursts with a rising and falling envelope. Attenuate the low band with tapered edges.
- **Sibilance.** Test the high-frequency band for sustained broadband energy. A detected patch retains part of the frication even at maximum strength. Processing requires at least 12 kHz.

These four modules require explicit selection. The last three use 12-second analysis blocks with overlapping context, one decision per event and independent channels. A scan offers examples on the source. Repairs analyze the actual input to each stage so earlier processing may change the suggestions. A per-edit keep decision copies the stage input and recomputes later steps. Whole-channel filtering is controlled by the module settings.

## Background repair

Removes noise and room sound with [MossFormer2](https://github.com/modelscope/ClearerVoice-Studio) on an NVIDIA GPU.
This is the one module that changes every sample, so it is optional and off by default.

## Keep speech only

Removes what is not talking from a podcast track and gives you both halves:

1. A level gate finds each sound, measured after a 100 Hz high-pass so that hum barely counts.
2. Each sound is classified. It is speech if [Silero VAD](https://github.com/snakers4/silero-vad) hears speech in it,
   or if it is voiced (character voices, laughs, singing).
3. Knocks, clicks, short noises and long stretches the model never hears, such as music, are removed.

`_speech.wav` and `_removed.wav` have complementary fades, so the two played together reconstruct the input to that step, within quantization and export gain.
The input to that step survives intermediate cleanup. A gain-adjusted difference preview is for listening only.

## Microphones and mixing

**Check sync** works on the original recordings. Band-limited excerpts on an 8 kHz grid are matched by normalized waveform correlation within ±30 seconds plus allowed clock drift. A competing peak can invalidate a match. A consistent set of offsets estimates linear drift using correlation-weighted least squares. The display reports correlation and matching points. Several seconds of distinct shared sound help. A single isolated clap supplies only the offset. No match leaves manual controls intact.

The time of a track sample on the first microphone's clock is `offset_s + local_time_s * (1 + drift_ppm / 1000000)`. Positive drift stretches a recording. Manual controls allow ±300 seconds and ±2000 ppm. The stereo timeline covers the earliest offset or zero through the last track end. Silence pads missing parts. A windowed-sinc interpolator accounts for fractional delay and sample rate. Mono feeds both channels and stereo keeps left and right. Inputs with more channels are folded down for the mix. Use the original per-track exports to keep discrete channels.

**Bleed reduction** compares the weaker track against the strongest microphone in 50 ms windows. To qualify, a copy needs less than half the reference RMS and at least 0.86 normalized correlation within 8 ms. A short transition tapers attenuation. The control starts at zero and stops at 18 dB. Review overlapping speech, music, laughter and room echoes. Spill reduction cannot separate all simultaneous voices.

Audition and full export use the same alignment, window boundaries and gain controls. The sample peak of each output determines whether to reduce gain to −1 dBFS. A louder event outside the preview can lower the full mix. The 48 kHz PCM24 stereo WAV is accompanied by separate float stems after alignment, polarity and bleed reduction, before gain, solo or mute. The manifest records source versions, timing, controls and gain. The latest and preceding successful render are retained until replaced or deleted. Removing a member discards mixes containing its audio.

## Exporting without touching the rest

For format-code 1 PCM WAV input (16, 24 and 32-bit) with no gain change, byte patching writes only the repaired samples into a copy of
your file. Every other byte, including metadata chunks, is unchanged.

## How this is tested

- **Bit-exact checks** on samples outside repairs.
- **Regression references** on synthetic damage, in `tests/regression/`.
- **A real browser** plays real audio in `web/e2e/`.
- **Every bug** gets a test and a line in [tests/REGRESSIONS.md](../tests/REGRESSIONS.md).
