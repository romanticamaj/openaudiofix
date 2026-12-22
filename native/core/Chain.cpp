// Port of openaudiofix/chain.py: modules run in their fixed order.

#include <cmath>

#include "Core.h"

namespace afix::core {

ChainResult runChain(const Audio& source, int sr, const ChainSettings& settings, const Progress& progress) {
    struct Step {
        const char* id;
        bool enabled;
        std::function<Result(const Audio&, const Progress&)> run;
    };
    // Hosts can deliver NaN or infinity. No module defines a result for them, so refuse them here.
    for (const auto& channel : source)
        for (double v : channel)
            if (!std::isfinite(v))
                throw std::invalid_argument("the audio contains a sample that is not a finite number");
    ChainResult out;
    // default_order in the Python modules: declip 10, glitch 20, hum 23, mouth 25, plosive 26, denoise 30,
    // sibilance 40, speech 90.
    const Step steps[] = {
        {"declip", settings.declip, [&](const Audio& a, const Progress& p) { return repairDeclip(a, sr, p); }},
        {"glitch", settings.glitch, [&](const Audio& a, const Progress& p) { return repairGlitch(a, sr, source, p); }},
        {"hum", settings.hum, [&](const Audio& a, const Progress& p) { return repairHum(a, sr, settings.humParams, p); }},
        {"mouth", settings.mouth, [&](const Audio& a, const Progress& p) { return repairMouth(a, sr, settings.mouthStrength, p); }},
        {"plosive", settings.plosive, [&](const Audio& a, const Progress& p) { return repairPlosive(a, sr, settings.plosiveStrength, p); }},
        {"denoise", settings.denoise, [&](const Audio& a, const Progress& p) { return repairDenoise(a, sr, settings.denoiseRuntime, p); }},
        {"sibilance", settings.sibilance, [&](const Audio& a, const Progress& p) { return repairSibilance(a, sr, settings.sibilanceStrength, p); }},
        {"speech", settings.speech, [&](const Audio& a, const Progress& p) { return repairSpeech(a, sr, settings.speechParams, out.speech, p); }},
    };
    int total = 0;
    for (const auto& step : steps)
        total += step.enabled;
    bool first = true;
    int index = 0;
    for (const auto& step : steps) {
        if (!step.enabled)
            continue;
        const Progress inner = [&](double fraction) { return !progress || progress((index + fraction) / total); };
        Result result = step.run(first ? source : out.audio, inner);
        out.audio = std::move(result.audio);
        out.stages.push_back(StageFixes{step.id, std::move(result.fixes)});
        first = false;
        ++index;
    }
    if (first)
        out.audio = source;
    report(progress, 1.0);
    return out;
}

} // namespace afix::core
