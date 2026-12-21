#pragma once

// Offline repair engine shared by the plug-in's Full repair mode and the parity gate.
// It is a port of the Python modules in openaudiofix/modules. Python stays the reference:
// tests/parity compares every module here against it on the same audio.

#include <functional>
#include <stdexcept>
#include <string>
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

// Hum lines the detector finds per channel, as HumModule.scan reports them.
std::vector<Vec> detectHum(const Audio& audio, int sr, const std::string& frequency, int harmonics);

// A chain in the fixed module order of the offline app.
struct ChainSettings {
    bool declip = false, glitch = false, hum = false, mouth = false, plosive = false, sibilance = false;
    HumParams humParams;
    int mouthStrength = 65, plosiveStrength = 65, sibilanceStrength = 65;
};

// The fixes of one module, in the order the modules ran.
struct StageFixes {
    std::string module;
    std::vector<Fix> fixes;
};

struct ChainResult {
    Audio audio; // output of the last enabled module, or the source when none is enabled
    std::vector<StageFixes> stages;
};

// Runs the enabled modules. Each one receives the previous module's audio. Only the
// current audio is kept, so a long recording needs three copies at most.
ChainResult runChain(const Audio& source, int sr, const ChainSettings& settings, const Progress& progress = {});

} // namespace afix::core
