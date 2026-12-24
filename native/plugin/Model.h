#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <map>
#include <memory>
#include <vector>

namespace afix {

// Where the network of background repair lives, and how it gets there. The file is too large to
// ship inside the plug-in, so it is installed once per user or once per computer:
//
//   1. the file AFIX_VOICE_MODEL names, used as it is (for developers and tests)
//   2. <user data>/OpenAudioFix/Voice/models   the plug-in's own download goes here
//   3. <shared data>/OpenAudioFix/Voice/models an installer puts it here for every user
//
// A file in 2 or 3 is used only when it is the published model: the right size, and the SHA-256
// the plug-in was built with. One store serves every instance in a host through
// juce::SharedResourcePointer.
class ModelStore final : private juce::Thread
{
public:
    enum class State { missing, damaged, ready, downloading };
    enum class Failure { none, network, damaged, storage };

    struct Status
    {
        State state = State::missing;
        Failure failure = Failure::none; // how the last download ended
        float progress = 0;              // of a running download
        juce::File file;                 // the model in use, or where a download will put it
        bool named = false;              // AFIX_VOICE_MODEL decides, so there is nothing to download
    };

    static constexpr juce::int64 modelBytes = 228458574;
    static const char* const modelHash;    // SHA-256, lower-case hex
    static const char* const modelName;    // mossformer2_se_48k.onnx
    static const char* const archiveName;  // the release asset that holds it

    ModelStore();
    ~ModelStore() override;

    // Any thread. Looks at the disk at most once a second.
    Status status();
    // Message thread. `download` does nothing while one is running, a model is ready or a file is named.
    void download();
    void cancel();
    // Whether a file is the published model. It hashes a file it has not seen before, which takes
    // about a second, and remembers the answer by size and time. This is for showing a state: a
    // repair must use `load`.
    bool verified(const juce::File&);
    // What a repair loads. The file is read into memory, those bytes are hashed, and the same bytes
    // go to the network, so swapping the file after the check changes nothing. Null when the file
    // is not the published model. `named` is set when AFIX_VOICE_MODEL names the file: such a
    // file is the user's own, is not checked and is opened by its path.
    using Bytes = std::shared_ptr<const std::vector<unsigned char>>;
    Bytes load(const juce::File&, bool& named);

    static juce::File userFolder();
    static juce::File sharedFolder();
    static juce::String downloadAddress();

private:
    enum class Verdict { unknown, good, bad };
    struct Seen
    {
        juce::int64 size = 0, time = 0;
        Verdict verdict = Verdict::unknown;
    };

    void run() override;
    void scan();
    Verdict verdictOf(const juce::File&);
    void remember(const juce::File&, Verdict);
    Failure fetch();
    void finish(Failure);

    juce::CriticalSection lock;
    Status current;                       // under lock
    std::map<juce::String, Seen> seen;    // under lock
    juce::Array<juce::File> unchecked;    // under lock: right size, not hashed yet
    juce::uint32 scannedAt = 0;           // under lock
    bool scanned = false;                 // under lock
    std::unique_ptr<juce::WebInputStream> connection; // under lock
    std::atomic<bool> wanted { false }, cancelled { false };
    std::atomic<float> fetched { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModelStore)
};

} // namespace afix
