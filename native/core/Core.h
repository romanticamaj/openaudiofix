#pragma once

// Offline repair engine shared by the plug-in's Full repair mode and the parity gate.
// It is a port of the Python modules in openaudiofix/modules. Python stays the reference:
// tests/parity compares every module here against it on the same audio.

#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Numeric.h"

namespace afix::core {

// One Vec per channel, all the same length. Samples are not gain-adjusted.
using Audio = std::vector<Vec>;

// Half-open sample range a module changed. channel -1 means every channel.
struct Fix {
    long long start = 0, end = 0;
    int channel = -1;
    std::string kind;
};

struct Result {
    Audio audio;
    std::vector<Fix> fixes;
};

// Called with a fraction from 0 to 1. Return false to stop: the module then throws Cancelled.
using Progress = std::function<bool(double)>;
struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("cancelled") {}
};
void report(const Progress& progress, double fraction);

struct HumParams {
    std::string frequency = "auto"; // "auto", "50" or "60"
    int harmonics = 5;              // 1 to 8, includes the fundamental
    int strength = 85;              // 0 to 100
};

// The "keep speech only" module (id speech). Margins and the shortest removed pause are in milliseconds.
struct SpeechParams {
    std::string sensitivity = "mid"; // "low", "mid" or "high"
    int padBeforeMs = 50;            // 0 to 1000, kept before each speech island
    int padAfterMs = 100;            // 0 to 1000, kept after each speech island
    int minGapMs = 300;              // 0 to 2000, pauses shorter than this are kept
};

// One island of sound the speech module's level gate found.
struct SpeechIsland {
    double start = 0, end = 0; // seconds
    std::string kind;          // speech, voiced, thud, click, noise, music or short
};

// What the speech module decided: TrackAnalysis of the Python module, plus a label for every fix.
struct SpeechAnalysis {
    double floorDb = -110;          // noise floor, dBFS
    double speechFloorDb = 0;       // 5th percentile of the level where the detector hears speech
    bool hasSpeechFloor = false;    // false when the detector hears no speech at all
    double openDb = 0, closeDb = 0; // gate thresholds over the floor, after calibration
    bool calibrated = false;        // the gate was lowered because the speech is quiet
    std::vector<SpeechIsland> islands;
    std::vector<std::pair<double, double>> spans; // seconds kept
    std::vector<std::string> labels;              // per fix: the main class of what was removed, or "removed"
};

// What the Background repair module (id denoise) needs at run time. Its network, MossFormer2_SE_48K, is not
// compiled in: ONNX Runtime 1.20 or newer runs it on the CPU from a model file that
// native/tools/export_denoise_model.py creates. The library is loaded from `library` when a repair starts,
// never from the system's search path. Paths are UTF-8.
// The reference draws new dither noise on every run. Here the noise comes from numpy.random.default_rng(seed),
// so a repair can be repeated exactly. `threads` is how many threads the network may use; 0 means half the
// logical cores, one at least.
struct DenoiseRuntime {
    std::string library;   // absolute path of the ONNX Runtime shared library
    std::string model;     // absolute path of mossformer2_se_48k.onnx
    // When set, the network is read from these bytes and `model` only names it in messages. A caller that
    // has checked a file's hash passes the bytes it checked, so the file cannot be swapped before loading.
    std::shared_ptr<const std::vector<unsigned char>> modelData;
    double dither = 1.0;   // Kaldi dither of the reference; 0 turns it off
    std::uint64_t seed = 0;
    int threads = 0;
    double chunkSeconds = 0.0; // for tests: the part length in seconds; 0 means the reference's 300 s
};

// Python's round(): halves go to the even neighbour.
long long pyround(double value);

// Each function mirrors RepairModule.repair for the module of the same id.
Result repairDeclip(const Audio& audio, int sr, const Progress& progress = {});
// `source` is the chain input before declip. Seams are detected there, the repair runs on `audio`.
Result repairGlitch(const Audio& audio, int sr, const Audio& source, const Progress& progress = {});
Result repairHum(const Audio& audio, int sr, const HumParams& params, const Progress& progress = {});
Result repairMouth(const Audio& audio, int sr, int strength = 65, const Progress& progress = {});
Result repairPlosive(const Audio& audio, int sr, int strength = 65, const Progress& progress = {});
Result repairSibilance(const Audio& audio, int sr, int strength = 65, const Progress& progress = {});
// Fades everything that is not speech to silence. Every fix has channel -1 and kind "removed".
Result repairSpeech(const Audio& audio, int sr, const SpeechParams& params, const Progress& progress = {});
Result repairSpeech(const Audio& audio, int sr, const SpeechParams& params, SpeechAnalysis& analysis,
                    const Progress& progress = {});

// Background repair: the whole recording through the speech-enhancement network, in parts of 300 s with a
// crossfade between them. One fix covers everything. Throws std::runtime_error when ONNX Runtime or the model
// cannot be loaded.
Result repairDenoise(const Audio& audio, int sr, const DenoiseRuntime& runtime, const Progress& progress = {});

// Hum lines the detector finds per channel, as HumModule.scan reports them.
std::vector<Vec> detectHum(const Audio& audio, int sr, const std::string& frequency, int harmonics);

// A chain in the fixed module order of the offline app.
struct ChainSettings {
    bool declip = false, glitch = false, hum = false, mouth = false, plosive = false, sibilance = false;
    bool speech = false;
    bool denoise = false;
    DenoiseRuntime denoiseRuntime;
    HumParams humParams;
    int mouthStrength = 65, plosiveStrength = 65, sibilanceStrength = 65;
    SpeechParams speechParams;
};

// The fixes of one module, in the order the modules ran.
struct StageFixes {
    std::string module;
    std::vector<Fix> fixes;
};

struct ChainResult {
    Audio audio; // output of the last enabled module, or the source when none is enabled
    std::vector<StageFixes> stages;
    SpeechAnalysis speech; // filled when the speech module ran
};

// Runs the enabled modules. Each one receives the previous module's audio. Only the
// current audio is kept, so a long recording needs three copies at most.
ChainResult runChain(const Audio& source, int sr, const ChainSettings& settings, const Progress& progress = {});

} // namespace afix::core
