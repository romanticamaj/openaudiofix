// MossFormer2_SE_48K through ONNX Runtime. The library is not linked: it is opened by its absolute path when
// the first repair needs it and is used through its C API only, so nothing depends on it at load time and
// a copy of onnxruntime that the system or the host ships is never picked up by accident.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "DenoiseDetail.h"

#ifdef AFIX_HAVE_ONNXRUNTIME

#include <onnxruntime_c_api.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace afix::core::denoise {

namespace {

using EntryPoint = const OrtApiBase*(ORT_API_CALL*)(void);

bool absolutePath(const std::string& path) {
#ifdef _WIN32
    const auto slash = [](char c) { return c == '\\' || c == '/'; };
    if (path.size() >= 3 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':' && slash(path[2]))
        return true;
    return path.size() >= 3 && slash(path[0]) && slash(path[1]);
#else
    return !path.empty() && path[0] == '/';
#endif
}

#ifdef _WIN32
// Paths are UTF-8. A path that is not valid UTF-8 is read in the active code page, which is what a
// command line gives a program that does not ask for wide arguments.
std::wstring widen(const std::string& text) {
    for (const UINT page : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)}) {
        const DWORD flags = page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        const int size = MultiByteToWideChar(page, flags, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (size <= 0)
            continue;
        std::wstring wide(static_cast<std::size_t>(size), L'\0');
        MultiByteToWideChar(page, flags, text.data(), static_cast<int>(text.size()), wide.data(), size);
        return wide;
    }
    return std::wstring();
}
#endif

// The API of the library at `path`. Each library is opened once and stays open: ONNX Runtime keeps threads
// and global state, and unloading it under them is not safe.
const OrtApi* library(const std::string& path) {
    static std::mutex guard;
    static std::map<std::string, const OrtApi*> opened;
    const std::lock_guard<std::mutex> lock(guard);
    const auto known = opened.find(path);
    if (known != opened.end())
        return known->second;
    if (path.empty())
        throw std::runtime_error("ONNX Runtime: no library path was given");
    if (!absolutePath(path))
        throw std::runtime_error("ONNX Runtime: the library path must be absolute: " + path);
    EntryPoint entry = nullptr;
#ifdef _WIN32
    const std::wstring wide = widen(path);
    // An absolute path with this flag makes Windows look for the library's own dependencies beside it,
    // and never swaps in the onnxruntime.dll of System32.
    const HMODULE handle = wide.empty() ? nullptr : LoadLibraryExW(wide.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (handle == nullptr)
        throw std::runtime_error("ONNX Runtime could not be loaded from " + path + " (Windows error " +
                                 std::to_string(GetLastError()) + ")");
    entry = reinterpret_cast<EntryPoint>(reinterpret_cast<void*>(GetProcAddress(handle, "OrtGetApiBase")));
#else
    void* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        const char* reason = dlerror();
        throw std::runtime_error("ONNX Runtime could not be loaded from " + path + ": " +
                                 (reason != nullptr ? reason : "unknown error"));
    }
    entry = reinterpret_cast<EntryPoint>(dlsym(handle, "OrtGetApiBase"));
#endif
    if (entry == nullptr)
        throw std::runtime_error("ONNX Runtime: " + path + " is not an ONNX Runtime library (no OrtGetApiBase)");
    const OrtApiBase* base = entry();
    const OrtApi* api = base != nullptr ? base->GetApi(ORT_API_VERSION) : nullptr;
    if (api == nullptr) {
        const char* version = base != nullptr ? base->GetVersionString() : nullptr;
        throw std::runtime_error("ONNX Runtime at " + path + " is version " + (version != nullptr ? version : "?") +
                                 ", which is too old: API version " + std::to_string(ORT_API_VERSION) +
                                 " (1." + std::to_string(ORT_API_VERSION) + ") is needed");
    }
    opened[path] = api;
    return api;
}

bool readable(const std::string& path) {
#ifdef _WIN32
    const std::wstring wide = widen(path);
    const DWORD attributes = wide.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(wide.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    return static_cast<bool>(std::ifstream(path, std::ios::binary));
#endif
}

bool memoryMessage(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text.find("alloc") != std::string::npos || text.find("out of memory") != std::string::npos ||
           text.find("not enough memory") != std::string::npos;
}

} // namespace

struct Network::State {
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtSessionOptions* options = nullptr;
    OrtSession* session = nullptr;
    OrtMemoryInfo* memory = nullptr;
    std::string inputName, outputName, modelPath;
    std::shared_ptr<const std::vector<unsigned char>> modelData; // kept for as long as the session lives

    ~State() {
        if (api == nullptr)
            return;
        if (memory != nullptr) api->ReleaseMemoryInfo(memory);
        if (session != nullptr) api->ReleaseSession(session);
        if (options != nullptr) api->ReleaseSessionOptions(options);
        if (env != nullptr) api->ReleaseEnv(env);
    }

    // Takes the status ONNX Runtime returned and turns a failure into an exception that starts with `what`.
    void check(OrtStatus* status, const std::string& what, bool running = false) const {
        if (status == nullptr)
            return;
        const std::string message = api->GetErrorMessage(status);
        api->ReleaseStatus(status);
        if (running && memoryMessage(message))
            throw OutOfMemory(what + ": " + message);
        throw std::runtime_error(what + ": " + message);
    }

    // Element type and dimensions of input or output 0. A dimension the model leaves open is -1.
    std::vector<std::int64_t> shape(bool input, ONNXTensorElementDataType& type) const {
        OrtTypeInfo* info = nullptr;
        check(input ? api->SessionGetInputTypeInfo(session, 0, &info) : api->SessionGetOutputTypeInfo(session, 0, &info),
              "ONNX Runtime could not describe the denoise model");
        std::vector<std::int64_t> dims;
        type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        const OrtTensorTypeAndShapeInfo* tensor = nullptr;
        OrtStatus* status = api->CastTypeInfoToTensorInfo(info, &tensor);
        if (status == nullptr && tensor != nullptr) {
            std::size_t count = 0;
            status = api->GetTensorElementType(tensor, &type);
            if (status == nullptr)
                status = api->GetDimensionsCount(tensor, &count);
            dims.resize(count);
            if (status == nullptr && count > 0)
                status = api->GetDimensions(tensor, dims.data(), count);
        }
        api->ReleaseTypeInfo(info);
        check(status, "ONNX Runtime could not describe the denoise model");
        return dims;
    }

    std::string name(bool input) const {
        OrtAllocator* allocator = nullptr;
        check(api->GetAllocatorWithDefaultOptions(&allocator), "ONNX Runtime has no default allocator");
        char* text = nullptr;
        check(input ? api->SessionGetInputName(session, 0, allocator, &text)
                    : api->SessionGetOutputName(session, 0, allocator, &text),
              "ONNX Runtime could not describe the denoise model");
        const std::string out = text != nullptr ? text : "";
        if (text != nullptr)
            check(api->AllocatorFree(allocator, text), "ONNX Runtime could not free a name");
        return out;
    }
};

Network::Network(const DenoiseRuntime& runtime) : state(std::make_unique<State>()) {
    State& s = *state;
    if (runtime.model.empty())
        throw std::runtime_error("no denoise model was given: the path of mossformer2_se_48k.onnx is needed");
    if (!runtime.modelData && !readable(runtime.model))
        throw std::runtime_error("the denoise model file cannot be read: " + runtime.model);
    s.modelPath = runtime.model;
    s.modelData = runtime.modelData;
    s.api = library(runtime.library);
    const OrtApi* api = s.api;
    s.check(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "openaudiofix", &s.env), "ONNX Runtime could not start");
    s.check(api->CreateSessionOptions(&s.options), "ONNX Runtime could not start");
    const unsigned cores = std::thread::hardware_concurrency();
    const int threads = runtime.threads > 0 ? runtime.threads : std::max(1, static_cast<int>(cores / 2));
    s.check(api->SetIntraOpNumThreads(s.options, threads), "ONNX Runtime refused the thread count");
    s.check(api->SetInterOpNumThreads(s.options, 1), "ONNX Runtime refused the thread count");
    s.check(api->SetSessionGraphOptimizationLevel(s.options, ORT_ENABLE_ALL), "ONNX Runtime refused its options");
    // No execution provider is added, so the session runs on the CPU provider.
    const std::string failed = "ONNX Runtime could not load the denoise model " + runtime.model;
    if (runtime.modelData)
        s.check(api->CreateSessionFromArray(s.env, runtime.modelData->data(), runtime.modelData->size(), s.options,
                                            &s.session), failed);
    else {
#ifdef _WIN32
    const std::wstring wide = widen(runtime.model);
    s.check(api->CreateSession(s.env, wide.c_str(), s.options, &s.session), failed);
#else
    s.check(api->CreateSession(s.env, runtime.model.c_str(), s.options, &s.session), failed);
#endif
    }

    const std::string wrong = "the denoise model " + runtime.model + " is not mossformer2_se_48k.onnx: ";
    std::size_t inputs = 0, outputs = 0;
    s.check(api->SessionGetInputCount(s.session, &inputs), "ONNX Runtime could not describe the denoise model");
    s.check(api->SessionGetOutputCount(s.session, &outputs), "ONNX Runtime could not describe the denoise model");
    if (inputs != 1 || outputs < 1)
        throw std::runtime_error(wrong + "it has " + std::to_string(inputs) + " inputs and " +
                                 std::to_string(outputs) + " outputs, expected one input and one output");
    auto text = [](const std::vector<std::int64_t>& dims) {
        std::string out = "[";
        for (std::size_t i = 0; i < dims.size(); ++i)
            out += (i ? ", " : "") + std::to_string(dims[i]);
        return out + "]";
    };
    ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    const auto in = s.shape(true, type);
    // [1, frames, 180] float32, the number of frames left open.
    if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || in.size() != 3 || (in[0] != 1 && in[0] != -1) || in[1] != -1 ||
        in[2] != static_cast<std::int64_t>(featureWidth))
        throw std::runtime_error(wrong + "its input has the shape " + text(in) + ", expected float32 [1, frames, " +
                                 std::to_string(featureWidth) + "]");
    const auto out = s.shape(false, type);
    // [1, frames, 961] float32. Exporters do not always record the output's dimensions, so open ones pass
    // here and every run checks the shape it gets.
    const std::int64_t expected[3] = {1, -1, static_cast<std::int64_t>(maskBins)};
    bool fits = type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT && out.size() == 3;
    for (std::size_t i = 0; fits && i < 3; ++i)
        fits = out[i] == -1 || (i != 1 && out[i] == expected[i]);
    if (!fits)
        throw std::runtime_error(wrong + "its output has the shape " + text(out) + ", expected float32 [1, frames, " +
                                 std::to_string(maskBins) + "]");
    s.inputName = s.name(true);
    s.outputName = s.name(false);
    s.check(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &s.memory), "ONNX Runtime could not start");
}

Network::~Network() = default;

std::vector<float> Network::run(const std::vector<float>& input) {
    const State& s = *state;
    const OrtApi* api = s.api;
    const std::size_t frames = input.size() / featureWidth;
    const std::int64_t shape[3] = {1, static_cast<std::int64_t>(frames), static_cast<std::int64_t>(featureWidth)};
    OrtValue* in = nullptr;
    OrtValue* out = nullptr;
    // ONNX Runtime reads the buffer and does not write to it. The value does not own it.
    s.check(api->CreateTensorWithDataAsOrtValue(s.memory, const_cast<float*>(input.data()), input.size() * sizeof(float),
                                                shape, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in),
            "ONNX Runtime could not take the denoise model's input", true);
    struct Release {
        const OrtApi* api;
        OrtValue*& value;
        ~Release() {
            if (value != nullptr)
                api->ReleaseValue(value);
        }
    } releaseIn{api, in}, releaseOut{api, out};
    const char* inputNames[] = {s.inputName.c_str()};
    const char* outputNames[] = {s.outputName.c_str()};
    const OrtValue* inputs[] = {in};
    s.check(api->Run(s.session, nullptr, inputNames, inputs, 1, outputNames, 1, &out),
            "ONNX Runtime failed while running the denoise model", true);

    OrtTensorTypeAndShapeInfo* info = nullptr;
    s.check(api->GetTensorTypeAndShape(out, &info), "ONNX Runtime could not describe the denoise model's output");
    std::size_t count = 0, elements = 0;
    ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
    OrtStatus* status = api->GetDimensionsCount(info, &count);
    if (status == nullptr)
        status = api->GetTensorShapeElementCount(info, &elements);
    if (status == nullptr)
        status = api->GetTensorElementType(info, &type);
    api->ReleaseTensorTypeAndShapeInfo(info);
    s.check(status, "ONNX Runtime could not describe the denoise model's output");
    if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || count != 3 || elements != frames * maskBins)
        throw std::runtime_error("the denoise model " + s.modelPath + " is not mossformer2_se_48k.onnx: it returned " +
                                 std::to_string(elements) + " values for " + std::to_string(frames) + " frames, expected " +
                                 std::to_string(maskBins) + " per frame");
    float* data = nullptr;
    s.check(api->GetTensorMutableData(out, reinterpret_cast<void**>(&data)),
            "ONNX Runtime could not hand over the denoise model's output");
    return std::vector<float>(data, data + elements);
}

} // namespace afix::core::denoise

#else // no ONNX Runtime package exists for this platform

namespace afix::core::denoise {

struct Network::State {};

Network::Network(const DenoiseRuntime&) {
    throw std::runtime_error("ONNX Runtime is not available in this build, so the denoise model cannot run");
}

Network::~Network() = default;

std::vector<float> Network::run(const std::vector<float>&) { return {}; }

} // namespace afix::core::denoise

#endif
