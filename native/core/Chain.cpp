// Port of openaudiofix/chain.py: modules run in their fixed order.

#include "Core.h"

namespace afix::core {

std::vector<Stage> runChain(const Audio& source, int sr, const ChainSettings& settings, const Progress& progress) {
    struct Step {
        const char* id;
        bool enabled;
        std::function<Result(const Audio&, const Progress&)> run;
    };
    // default_order in the Python modules: declip 10, glitch 20, hum 23, mouth 25, plosive 26, sibilance 40.
    const Step steps[] = {
        {"declip", settings.declip, [&](const Audio& a, const Progress& p) { return repairDeclip(a, sr, p); }},
        {"glitch", settings.glitch, [&](const Audio& a, const Progress& p) { return repairGlitch(a, sr, source, p); }},
        {"hum", settings.hum, [&](const Audio& a, const Progress& p) { return repairHum(a, sr, settings.humParams, p); }},
        {"mouth", settings.mouth, [&](const Audio& a, const Progress& p) { return repairMouth(a, sr, settings.mouthStrength, p); }},
        {"plosive", settings.plosive, [&](const Audio& a, const Progress& p) { return repairPlosive(a, sr, settings.plosiveStrength, p); }},
        {"sibilance", settings.sibilance, [&](const Audio& a, const Progress& p) { return repairSibilance(a, sr, settings.sibilanceStrength, p); }},
    };
    int total = 0;
    for (const auto& step : steps)
        total += step.enabled;
    std::vector<Stage> stages;
    int index = 0;
    for (const auto& step : steps) {
        if (!step.enabled)
            continue;
        const Audio& input = stages.empty() ? source : stages.back().result.audio;
        const Progress inner = [&](double fraction) {
            return !progress || progress((index + fraction) / total);
        };
        stages.push_back(Stage{step.id, step.run(input, inner)});
        ++index;
    }
    report(progress, 1.0);
    return stages;
}

} // namespace afix::core
