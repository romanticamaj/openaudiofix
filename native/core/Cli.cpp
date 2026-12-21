// afix_core: run the native repair chain on raw audio. The parity gate drives this tool.
//
//   afix_core --sr 48000 --channels 2 --in in.f64 --out out.f64 --fixes fixes.json
//             --module hum:frequency=50,harmonics=4,strength=85 --module plosive:strength=55
//
// Audio is interleaved little-endian float64 with no header, so no decoder can change a sample.

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "Core.h"

using namespace afix::core;

namespace {

[[noreturn]] void fail(const std::string& message) {
    std::cerr << "afix_core: " << message << "\n";
    std::exit(2);
}

std::map<std::string, std::string> options(const std::string& text) {
    std::map<std::string, std::string> out;
    std::stringstream stream(text);
    std::string item;
    while (std::getline(stream, item, ',')) {
        const auto at = item.find('=');
        if (at == std::string::npos)
            fail("expected key=value in " + text);
        out[item.substr(0, at)] = item.substr(at + 1);
    }
    return out;
}

int number(const std::map<std::string, std::string>& values, const char* key, int fallback) {
    const auto it = values.find(key);
    return it == values.end() ? fallback : std::atoi(it->second.c_str());
}

} // namespace

int main(int argc, char** argv) {
    std::string in, out, fixes;
    int sr = 0, channels = 0;
    ChainSettings settings;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        if (i + 1 >= argc)
            fail("missing value for " + flag);
        const std::string value = argv[++i];
        if (flag == "--in") in = value;
        else if (flag == "--out") out = value;
        else if (flag == "--fixes") fixes = value;
        else if (flag == "--sr") sr = std::atoi(value.c_str());
        else if (flag == "--channels") channels = std::atoi(value.c_str());
        else if (flag == "--module") {
            const auto at = value.find(':');
            const std::string id = value.substr(0, at);
            const auto given = options(at == std::string::npos ? "" : value.substr(at + 1));
            if (id == "declip") settings.declip = true;
            else if (id == "glitch") settings.glitch = true;
            else if (id == "hum") {
                settings.hum = true;
                if (given.count("frequency")) settings.humParams.frequency = given.at("frequency");
                settings.humParams.harmonics = number(given, "harmonics", settings.humParams.harmonics);
                settings.humParams.strength = number(given, "strength", settings.humParams.strength);
            } else if (id == "mouth") {
                settings.mouth = true;
                settings.mouthStrength = number(given, "strength", settings.mouthStrength);
            } else if (id == "plosive") {
                settings.plosive = true;
                settings.plosiveStrength = number(given, "strength", settings.plosiveStrength);
            } else if (id == "sibilance") {
                settings.sibilance = true;
                settings.sibilanceStrength = number(given, "strength", settings.sibilanceStrength);
            } else fail("unknown module " + id);
        } else fail("unknown option " + flag);
    }
    if (in.empty() || out.empty() || sr <= 0 || channels <= 0)
        fail("--in, --out, --sr and --channels are required");

    std::ifstream file(in, std::ios::binary | std::ios::ate);
    if (!file)
        fail("cannot read " + in);
    const auto bytes = static_cast<std::size_t>(file.tellg());
    const std::size_t frames = bytes / sizeof(double) / static_cast<std::size_t>(channels);
    Vec raw(frames * static_cast<std::size_t>(channels));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size() * sizeof(double)));
    Audio audio(static_cast<std::size_t>(channels), Vec(frames));
    for (std::size_t i = 0; i < frames; ++i)
        for (std::size_t c = 0; c < audio.size(); ++c)
            audio[c][i] = raw[i * audio.size() + c];

    std::vector<Stage> stages;
    try {
        stages = runChain(audio, sr, settings);
    } catch (const std::exception& e) {
        fail(e.what());
    }
    const Audio& final = stages.empty() ? audio : stages.back().result.audio;
    for (std::size_t i = 0; i < frames; ++i)
        for (std::size_t c = 0; c < audio.size(); ++c)
            raw[i * audio.size() + c] = final[c][i];
    std::ofstream written(out, std::ios::binary);
    written.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size() * sizeof(double)));
    if (!written)
        fail("cannot write " + out);

    if (!fixes.empty()) {
        std::ofstream list(fixes);
        list << "[";
        bool first = true;
        for (const auto& stage : stages)
            for (const auto& fix : stage.result.fixes) {
                list << (first ? "\n" : ",\n") << " {\"module\": \"" << stage.module << "\", \"start\": " << fix.start
                     << ", \"end\": " << fix.end << ", \"channel\": " << fix.channel << ", \"kind\": \"" << fix.kind
                     << "\"}";
                first = false;
            }
        list << "\n]\n";
    }
    return 0;
}
