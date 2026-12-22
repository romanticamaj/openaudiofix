// afix_core: run the native repair chain on raw audio. The parity gate drives this tool.
//
//   afix_core --sr 48000 --channels 2 --in in.f64 --out out.f64 --fixes fixes.json
//             --module hum:frequency=50,harmonics=4,strength=85 --module plosive:strength=55
//             --module speech:sensitivity=mid,pad_before_ms=50,pad_after_ms=100,min_gap_ms=300
//
// Audio is interleaved little-endian float64 with no header, so no decoder can change a sample.
//
// The denoise module runs a network through ONNX Runtime:
//
//   --denoise-runtime PATH      the ONNX Runtime library; default: the copy beside this program
//   --denoise-model PATH        mossformer2_se_48k.onnx; default: the environment variable AFIX_DENOISE_MODEL
//   --denoise-dither X          dither of the network input, 0 turns it off (default 1)
//   --denoise-seed N            seed of the dither noise (default 0)
//   --denoise-threads N         threads for the network, 0 for half the cores (default 0)
//   --denoise-chunk SECONDS     for tests: part length instead of 300 s
//
//   --speech-notes notes.json   what the speech module decided: floor, gate, islands and a label per fix
//   --vad probs.f32             run no module: write the speech detector's probability (little-endian
//                               float32) for every 512-sample frame of a 16 kHz mono input

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "Core.h"
#include "Speech.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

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

// Folder of this program with a trailing separator, or "" when the system does not tell.
std::string programFolder() {
    std::string path;
#ifdef _WIN32
    std::wstring wide(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, wide.data(), static_cast<DWORD>(wide.size()));
    if (size > 0 && size < wide.size()) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(size), nullptr, 0, nullptr, nullptr);
        path.resize(static_cast<std::size_t>(std::max(bytes, 0)));
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(size), path.data(), bytes, nullptr, nullptr);
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    path.resize(size);
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        path.clear();
    path.resize(std::strlen(path.c_str())); // drop the terminator the system counted
#else
    path.resize(4096);
    const auto size = readlink("/proc/self/exe", path.data(), path.size());
    path.resize(size > 0 ? static_cast<std::size_t>(size) : 0);
#endif
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

// Name the build gives the ONNX Runtime library it copies beside this program.
const char* runtimeName() {
#ifdef _WIN32
    return "onnxruntime.dll";
#elif defined(__APPLE__)
    return "libonnxruntime.dylib";
#else
    return "libonnxruntime.so";
#endif
}

} // namespace

int main(int argc, char** argv) {
    std::string in, out, fixes, notes, vad;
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
        else if (flag == "--speech-notes") notes = value;
        else if (flag == "--vad") vad = value;
        else if (flag == "--denoise-runtime") settings.denoiseRuntime.library = value;
        else if (flag == "--denoise-model") settings.denoiseRuntime.model = value;
        else if (flag == "--denoise-dither") settings.denoiseRuntime.dither = std::atof(value.c_str());
        else if (flag == "--denoise-seed") settings.denoiseRuntime.seed = std::strtoull(value.c_str(), nullptr, 10);
        else if (flag == "--denoise-threads") settings.denoiseRuntime.threads = std::atoi(value.c_str());
        else if (flag == "--denoise-chunk") settings.denoiseRuntime.chunkSeconds = std::atof(value.c_str());
        else if (flag == "--sr") sr = std::atoi(value.c_str());
        else if (flag == "--channels") channels = std::atoi(value.c_str());
        else if (flag == "--module") {
            const auto at = value.find(':');
            const std::string id = value.substr(0, at);
            const auto given = options(at == std::string::npos ? "" : value.substr(at + 1));
            if (id == "declip") settings.declip = true;
            else if (id == "glitch") settings.glitch = true;
            else if (id == "denoise") settings.denoise = true;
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
            } else if (id == "speech") {
                settings.speech = true;
                if (given.count("sensitivity")) settings.speechParams.sensitivity = given.at("sensitivity");
                settings.speechParams.padBeforeMs = number(given, "pad_before_ms", settings.speechParams.padBeforeMs);
                settings.speechParams.padAfterMs = number(given, "pad_after_ms", settings.speechParams.padAfterMs);
                settings.speechParams.minGapMs = number(given, "min_gap_ms", settings.speechParams.minGapMs);
            } else fail("unknown module " + id);
        } else fail("unknown option " + flag);
    }
    if (in.empty() || (out.empty() && vad.empty()) || sr <= 0 || channels <= 0)
        fail("--in, --out, --sr and --channels are required");
    if (!vad.empty() && (sr != 16000 || channels != 1))
        fail("--vad needs a 16 kHz mono input");
    if (settings.denoise) {
        if (settings.denoiseRuntime.library.empty())
            settings.denoiseRuntime.library = programFolder() + runtimeName();
        const char* model = std::getenv("AFIX_DENOISE_MODEL");
        if (settings.denoiseRuntime.model.empty() && model != nullptr)
            settings.denoiseRuntime.model = model;
        if (settings.denoiseRuntime.model.empty())
            fail("the denoise module needs its model: --denoise-model PATH or the environment variable AFIX_DENOISE_MODEL");
    }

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

    if (!vad.empty()) {
        std::vector<float> probabilities, x16(frames);
        for (std::size_t i = 0; i < frames; ++i)
            x16[i] = static_cast<float>(audio[0][i]);
        try {
            probabilities = sileroProbabilities(x16);
        } catch (const std::exception& e) {
            fail(e.what());
        }
        std::ofstream written(vad, std::ios::binary);
        written.write(reinterpret_cast<const char*>(probabilities.data()),
                      static_cast<std::streamsize>(probabilities.size() * sizeof(float)));
        if (!written)
            fail("cannot write " + vad);
        return 0;
    }

    ChainResult done;
    try {
        done = runChain(audio, sr, settings);
    } catch (const std::exception& e) {
        fail(e.what());
    }
    const Audio& final = done.audio;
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
        for (const auto& stage : done.stages)
            for (const auto& fix : stage.fixes) {
                list << (first ? "\n" : ",\n") << " {\"module\": \"" << stage.module << "\", \"start\": " << fix.start
                     << ", \"end\": " << fix.end << ", \"channel\": " << fix.channel << ", \"kind\": \"" << fix.kind
                     << "\"}";
                first = false;
            }
        list << "\n]\n";
    }

    if (!notes.empty()) {
        const SpeechAnalysis& speech = done.speech;
        std::ofstream doc(notes);
        doc << std::setprecision(17) << "{\"floor_db\": " << speech.floorDb << ", \"speech_floor_db\": ";
        if (speech.hasSpeechFloor)
            doc << speech.speechFloorDb;
        else
            doc << "null";
        doc << ", \"open_db\": " << speech.openDb << ", \"close_db\": " << speech.closeDb << ", \"calibrated\": "
            << (speech.calibrated ? "true" : "false") << ",\n \"islands\": [";
        for (std::size_t i = 0; i < speech.islands.size(); ++i)
            doc << (i ? ", " : "") << "[" << speech.islands[i].start << ", " << speech.islands[i].end << ", \""
                << speech.islands[i].kind << "\"]";
        doc << "],\n \"spans\": [";
        for (std::size_t i = 0; i < speech.spans.size(); ++i)
            doc << (i ? ", " : "") << "[" << speech.spans[i].first << ", " << speech.spans[i].second << "]";
        doc << "],\n \"labels\": [";
        for (std::size_t i = 0; i < speech.labels.size(); ++i)
            doc << (i ? ", " : "") << "\"" << speech.labels[i] << "\"";
        doc << "]}\n";
    }
    return 0;
}
