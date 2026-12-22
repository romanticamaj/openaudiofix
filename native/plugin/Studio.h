#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include "Core.h"

namespace afix {

// Full repair. The offline modules need the whole recording, so the plug-in captures one
// pass of the track, runs the repair core on it in the background and then plays the
// repaired samples at the same timeline position. Samples the repair left alone pass
// through from the live input unchanged.
class Studio final : private juce::Thread
{
public:
    enum class State { empty, armed, capturing, repairing, ready, failed };
    enum class Problem { none, tooShort, tooLong, overflow, noTimeline, engine, missingTake, storage, model };
    // Order of the fix counts: declip, glitch, hum, mouth, plosive, denoise, sibilance, speech.
    static constexpr int moduleCount = 8;
    // 30 minutes of mono or 15 minutes of stereo at 48 kHz. The chain holds three
    // double-precision copies while it runs.
    static constexpr juce::int64 maxSamples = 48000LL * 60 * 30;

    struct Status
    {
        State state = State::empty;
        Problem problem = Problem::none;
        float progress = 0;
        double seconds = 0;      // captured or repaired length
        double startSeconds = 0; // timeline position of the first captured sample
        int sampleRate = 0;
        std::array<int, moduleCount> fixes {};
        bool stale = false;      // the live input differs from what was captured
        bool mismatch = false;   // sample rate or channel count changed since the capture
        bool hasCapture = false; // the capture is in memory, so new settings can be applied
    };

    // `changed` runs on the worker thread. Use it to wake the message thread.
    explicit Studio(std::function<void()> changed);
    ~Studio() override;

    void prepare(double sampleRate);

    // Audio thread. `capture` taps the unprocessed input. `render` replaces repaired ranges.
    void capture(const juce::AudioBuffer<float>&, int channels, juce::AudioPlayHead*, bool realtime) noexcept;
    void render(juce::AudioBuffer<float>&, int channels, juce::AudioPlayHead*, float mix, bool difference) noexcept;

    // Message thread.
    void arm(const core::ChainSettings&);    // start capturing when the transport next plays
    void finish();                           // stop capturing and repair what was recorded
    void repair(const core::ChainSettings&); // run the chain again on the capture in memory
    void clear();                            // drop the capture and the repaired audio
    Status status() const;

    // Session state: the repaired ranges live in a file named by this id. A take that a
    // session has asked for is never deleted, because a saved project may still name it.
    juce::String takeIdForSession();
    juce::String takeId() const;
    void restore(const juce::String& id);
    static juce::File folder();
    // The network of background repair. It is too large to ship inside the plug-in.
    static juce::File modelFile();
    // The ONNX Runtime library that ships inside the plug-in.
    static juce::File runtimeLibrary();

private:
    struct Region
    {
        juce::int64 start = 0;
        int length = 0;
        // Channel c occupies [c * length, (c + 1) * length). `original` is kept only for the
        // capture in memory, to notice when the track no longer matches it.
        std::vector<float> original, repaired;
    };

    struct Take
    {
        juce::String id;
        juce::int64 start = 0, length = 0;
        int sampleRate = 0, channels = 0;
        std::array<int, moduleCount> fixes {};
        std::vector<Region> regions; // sorted, never overlapping
    };

    enum Phase { idle, armed, capturing, finishing };

    void run() override;
    void drain();
    void captureDone();
    void runRepair();
    void load();
    void publish(std::shared_ptr<const Take>);
    static bool write(const Take&, const juce::File&);
    static std::shared_ptr<Take> read(const juce::File&);

    const std::function<void()> changed;

    // Audio thread to worker.
    juce::AbstractFifo fifo;
    std::vector<float> ring[2];
    std::atomic<int> phase { idle };
    std::atomic<juce::int64> captureStart { 0 };
    std::atomic<bool> overflowed { false }, timelineMissing { false };
    juce::int64 expected = 0;    // audio thread only
    juce::int64 renderedTo = -1; // audio thread only: where the last rendered block ended
    int captureChannels = 0;  // written while armed, before the worker reads it

    // Worker and message thread, under `job`.
    juce::CriticalSection job;
    std::vector<float> recorded[2];
    int recordedRate = 0, recordedChannels = 0;
    juce::int64 recordedStart = 0;
    core::ChainSettings settings;
    juce::String pendingId;

    std::atomic<double> rate { 0 };
    std::atomic<juce::uint32> generation { 0 };
    std::atomic<bool> cancel { false }, repairRequested { false }, loadRequested { false };
    std::atomic<int> stage { static_cast<int>(State::empty) }, problem { static_cast<int>(Problem::none) };
    std::atomic<float> progress { 0 };
    std::atomic<juce::int64> recordedFrames { 0 };
    std::atomic<bool> stale { false }, mismatch { false }, referenced { false };
    void discard(const juce::String& id);

    // The audio thread only tries this lock. A swap can cost one block of dry audio.
    mutable juce::SpinLock takeLock;
    std::shared_ptr<const Take> take;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Studio)
};

} // namespace afix
