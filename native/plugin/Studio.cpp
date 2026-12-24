#include "Studio.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace afix {
namespace {

constexpr int ringFrames = 1 << 18;   // 5.4 s at 48 kHz between two worker visits
constexpr int joinGap = 256;          // changed samples closer than this share a region
constexpr float staleLimit = 1.0e-6f; // the live input must match the capture this closely
constexpr char magic[] = "AFIXTAKE";
constexpr int fileVersion = 2;
const char* const moduleIds[Studio::moduleCount] { "declip", "glitch", "hum", "mouth", "plosive", "denoise",
                                                    "sibilance", "speech" };

struct Transport
{
    bool playing = false, known = false;
    juce::int64 position = 0;
};

Transport transportOf(juce::AudioPlayHead* head) noexcept
{
    Transport t;
    if (head == nullptr)
        return t;
    if (const auto info = head->getPosition())
    {
        t.playing = info->getIsPlaying();
        if (const auto samples = info->getTimeInSamples())
        {
            t.known = true;
            t.position = *samples;
        }
    }
    return t;
}

} // namespace

Studio::Studio(std::function<void()> onChange)
    : juce::Thread("OpenAudioFix repair"), changed(std::move(onChange)), fifo(ringFrames)
{
    // Allocated once, so arming never resizes memory the audio thread may still be writing.
    for (auto& channel : ring)
        channel.assign(static_cast<size_t>(ringFrames), 0.0f);
    startThread();
}

Studio::~Studio()
{
    cancel.store(true);
    signalThreadShouldExit();
    notify();
    stopThread(10000);
    discard(takeId());
}

void Studio::discard(const juce::String& id)
{
    if (id.isNotEmpty() && !referenced.load())
        folder().getChildFile(id + ".afixtake").deleteFile();
}

juce::String Studio::takeIdForSession()
{
    const auto id = takeId();
    if (id.isNotEmpty())
        referenced.store(true);
    return id;
}

juce::File Studio::folder()
{
    // Tests point this at a scratch folder.
    const auto given = juce::SystemStats::getEnvironmentVariable("AFIX_VOICE_DATA", {});
    if (given.isNotEmpty())
        return juce::File(given);
    auto data = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
   #if JUCE_MAC
    data = data.getChildFile("Application Support"); // JUCE returns ~/Library here
   #endif
    return data.getChildFile("OpenAudioFix").getChildFile("Voice").getChildFile("takes");
}

juce::File Studio::runtimeLibrary()
{
   #if JUCE_WINDOWS
    const char* name = "onnxruntime.dll";
   #elif JUCE_MAC
    const char* name = "libonnxruntime.dylib";
   #else
    const char* name = "libonnxruntime.so";
   #endif
    // In a host this is the plug-in's own binary, not the host's.
    const auto binary = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const auto beside = binary.getSiblingFile(name);
    const auto bundled = binary.getParentDirectory().getSiblingFile("Frameworks").getChildFile(name);
    return !beside.existsAsFile() && bundled.existsAsFile() ? bundled : beside;
}

void Studio::prepare(double sampleRate)
{
    rate.store(sampleRate);
}

// ---------------------------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------------------------

void Studio::capture(const juce::AudioBuffer<float>& buffer, int channels, juce::AudioPlayHead* head,
                     bool realtime) noexcept
{
    const int current = phase.load(std::memory_order_acquire);
    if (current != armed && current != capturing)
        return;
    const auto transport = transportOf(head);
    const int count = buffer.getNumSamples();
    if (current == armed)
    {
        if (!transport.playing)
            return;
        if (!transport.known)
        {
            timelineMissing.store(true);
            phase.store(finishing, std::memory_order_release);
            return;
        }
        captureChannels = channels;
        captureStart.store(transport.position);
        expected = transport.position;
        phase.store(capturing, std::memory_order_release);
    }
    // A stop, a loop or a jump ends the pass. The capture has to be one continuous range.
    if (!transport.playing || !transport.known || transport.position != expected || channels != captureChannels)
    {
        int now = capturing;
        phase.compare_exchange_strong(now, finishing);
        return;
    }
    // An offline bounce can outrun the worker. It may wait, a live callback may not.
    for (int waited = 0; fifo.getFreeSpace() < count && !realtime && waited < 2000; ++waited)
        juce::Thread::sleep(1);
    if (fifo.getFreeSpace() < count)
    {
        overflowed.store(true);
        int now = capturing;
        phase.compare_exchange_strong(now, finishing);
        return;
    }
    const auto scope = fifo.write(count);
    for (int c = 0; c < channels; ++c)
    {
        const float* in = buffer.getReadPointer(c);
        std::copy(in, in + scope.blockSize1, ring[c].begin() + scope.startIndex1);
        std::copy(in + scope.blockSize1, in + scope.blockSize1 + scope.blockSize2, ring[c].begin() + scope.startIndex2);
    }
    expected += count;
}

void Studio::render(juce::AudioBuffer<float>& buffer, int channels, juce::AudioPlayHead* head, float mix,
                    bool difference) noexcept
{
    const int count = buffer.getNumSamples();
    const auto silenceIfDifference = [&]
    {
        if (difference)
            for (int c = 0; c < channels; ++c)
                buffer.clear(c, 0, count);
    };
    const auto transport = transportOf(head);
    const juce::SpinLock::ScopedTryLockType lock(takeLock);
    if (!lock.isLocked() || take == nullptr || !transport.playing || !transport.known)
        return silenceIfDifference();
    const Take& t = *take;
    const bool fits = t.channels == channels && t.sampleRate == juce::roundToInt(rate.load(std::memory_order_relaxed));
    mismatch.store(!fits, std::memory_order_relaxed);
    if (!fits)
        return silenceIfDifference();

    const juce::int64 from = transport.position, to = from + count;
    // Each new pass over the song judges afresh whether the track still matches the capture.
    if (from != renderedTo)
        stale.store(false, std::memory_order_relaxed);
    renderedTo = to;
    auto region = std::upper_bound(t.regions.begin(), t.regions.end(), from,
        [](juce::int64 at, const Region& r) { return at < r.start + r.length; });
    // Outside a repaired range the output is the input, so the difference is silence.
    juce::int64 done = from;
    bool differs = false;
    for (; region != t.regions.end() && region->start < to; ++region)
    {
        const juce::int64 a = std::max(region->start, from), b = std::min(region->start + region->length, to);
        for (int c = 0; c < channels; ++c)
        {
            float* out = buffer.getWritePointer(c);
            if (difference)
                std::fill(out + (done - from), out + (a - from), 0.0f);
            const float* original = region->original.empty() ? nullptr
                : region->original.data() + static_cast<size_t>(c) * static_cast<size_t>(region->length);
            const float* repaired = region->repaired.data() + static_cast<size_t>(c) * static_cast<size_t>(region->length);
            for (juce::int64 i = a; i < b; ++i)
            {
                const auto at = static_cast<size_t>(i - region->start);
                const float dry = out[i - from];
                if (!region->original.empty())
                    differs |= std::abs(dry - original[at]) > staleLimit;
                // At full mix the stored sample is used as is, so the result equals the offline repair.
                const float wet = mix >= 1.0f ? repaired[at] : dry + mix * (repaired[at] - dry);
                out[i - from] = difference ? dry - wet : wet;
            }
        }
        done = b;
    }
    if (difference)
        for (int c = 0; c < channels; ++c)
            std::fill(buffer.getWritePointer(c) + (done - from), buffer.getWritePointer(c) + count, 0.0f);
    if (differs)
        stale.store(true, std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------------------------
// Message thread
// ---------------------------------------------------------------------------------------------

void Studio::arm(const core::ChainSettings& chain)
{
    if (phase.load() != idle)
        return;
    cancel.store(true);
    ++generation;
    {
        const juce::ScopedLock lock(job);
        settings = chain;
        for (auto& channel : recorded)
            channel.clear();
        fifo.reset();
        recordedFrames.store(0);
        overflowed.store(false);
        timelineMissing.store(false);
        problem.store(static_cast<int>(Problem::none));
        progress.store(0);
        phase.store(armed, std::memory_order_release);
    }
    notify();
}

void Studio::finish()
{
    int now = armed;
    if (phase.compare_exchange_strong(now, idle))
        return;
    now = capturing;
    if (phase.compare_exchange_strong(now, finishing))
        notify();
}

void Studio::repair(const core::ChainSettings& chain)
{
    {
        const juce::ScopedLock lock(job);
        if (recorded[0].empty())
            return;
        settings = chain;
    }
    cancel.store(true);
    ++generation;
    stage.store(static_cast<int>(State::repairing));
    progress.store(0);
    repairRequested.store(true);
    notify();
}

void Studio::clear()
{
    cancel.store(true);
    ++generation;
    juce::String old;
    {
        const juce::ScopedLock lock(job);
        phase.store(idle);
        for (auto& channel : recorded)
            std::vector<float>().swap(channel);
        recordedFrames.store(0);
        pendingId.clear();
    }
    {
        const juce::SpinLock::ScopedLockType lock(takeLock);
        if (take != nullptr)
            old = take->id;
    }
    publish(nullptr);
    discard(old);
    referenced.store(false);
    stage.store(static_cast<int>(State::empty));
    problem.store(static_cast<int>(Problem::none));
    progress.store(0);
}

Studio::Status Studio::status() const
{
    Status s;
    const int now = phase.load();
    s.state = now == armed ? State::armed
            : now == capturing || now == finishing ? State::capturing
            : static_cast<State>(stage.load());
    s.problem = static_cast<Problem>(problem.load());
    s.progress = progress.load();
    s.stale = stale.load();
    s.mismatch = mismatch.load();
    const auto frames = recordedFrames.load();
    s.hasCapture = frames > 0 && now == idle;
    std::shared_ptr<const Take> current;
    {
        const juce::SpinLock::ScopedLockType lock(takeLock);
        current = take;
    }
    if (current != nullptr && s.state == State::ready)
    {
        s.sampleRate = current->sampleRate;
        s.seconds = static_cast<double>(current->length) / current->sampleRate;
        s.startSeconds = static_cast<double>(current->start) / current->sampleRate;
        s.fixes = current->fixes;
    }
    else if (const double r = rate.load(); r > 0)
    {
        s.sampleRate = juce::roundToInt(r);
        s.seconds = static_cast<double>(frames) / r;
    }
    return s;
}

juce::String Studio::takeId() const
{
    const juce::SpinLock::ScopedLockType lock(takeLock);
    return take != nullptr ? take->id : juce::String();
}

void Studio::restore(const juce::String& given)
{
    // The id becomes a file name. Anything that is not the name of a take is treated as no take.
    const auto id = given.length() <= 64 && given.containsOnly("0123456789abcdefABCDEF-") ? given : juce::String();
    if (id == takeId())
        return;
    cancel.store(true);
    ++generation;
    {
        const juce::ScopedLock lock(job);
        pendingId = id;
    }
    if (id.isEmpty())
    {
        publish(nullptr);
        stage.store(static_cast<int>(State::empty));
        return;
    }
    loadRequested.store(true);
    notify();
}

// ---------------------------------------------------------------------------------------------
// Worker thread
// ---------------------------------------------------------------------------------------------

void Studio::publish(std::shared_ptr<const Take> next)
{
    {
        const juce::SpinLock::ScopedLockType lock(takeLock);
        take.swap(next);
    }
    stale.store(false);
    mismatch.store(false);
    // `next` now owns the previous take. It is released here, off the audio thread.
}

void Studio::drain()
{
    const juce::ScopedLock lock(job);
    const int now = phase.load();
    if (now != capturing && now != finishing)
        return;
    const int ready = fifo.getNumReady();
    if (ready <= 0)
        return;
    const auto scope = fifo.read(ready);
    const int channels = captureChannels;
    for (int c = 0; c < channels; ++c)
    {
        recorded[c].insert(recorded[c].end(), ring[c].begin() + scope.startIndex1,
                           ring[c].begin() + scope.startIndex1 + scope.blockSize1);
        recorded[c].insert(recorded[c].end(), ring[c].begin() + scope.startIndex2,
                           ring[c].begin() + scope.startIndex2 + scope.blockSize2);
    }
    const auto frames = static_cast<juce::int64>(recorded[0].size());
    recordedFrames.store(frames);
    if (frames * channels > maxSamples)
    {
        problem.store(static_cast<int>(Problem::tooLong));
        int now = capturing;
        phase.compare_exchange_strong(now, finishing);
    }
}

void Studio::captureDone()
{
    const double r = rate.load();
    juce::int64 frames = 0;
    {
        const juce::ScopedLock lock(job);
        recordedRate = juce::roundToInt(r);
        recordedChannels = captureChannels;
        recordedStart = captureStart.load();
        frames = static_cast<juce::int64>(recorded[0].size());
    }
    const auto fail = [this](Problem p)
    {
        problem.store(static_cast<int>(p));
        stage.store(static_cast<int>(State::failed));
        changed();
    };
    if (timelineMissing.load())
        return fail(Problem::noTimeline);
    if (overflowed.load())
        return fail(Problem::overflow);
    if (r <= 0 || static_cast<double>(frames) < 0.25 * r)
        return fail(Problem::tooShort);
    stage.store(static_cast<int>(State::repairing));
    progress.store(0);
    repairRequested.store(true);
    changed();
}

void Studio::runRepair()
{
    core::Audio audio;
    core::ChainSettings chain;
    int sr = 0;
    juce::int64 start = 0;
    const auto mine = generation.load();
    {
        const juce::ScopedLock lock(job);
        if (recorded[0].empty())
            return;
        for (int c = 0; c < recordedChannels; ++c)
            audio.emplace_back(recorded[c].begin(), recorded[c].end());
        chain = settings;
        sr = recordedRate;
        start = recordedStart;
    }
    cancel.store(false);
    if (generation.load() != mine)
        return;
    stage.store(static_cast<int>(State::repairing));
    changed();

    // Only the published model is loaded: a file that was cut short or altered is refused here, and the
    // network gets the very bytes that were checked.
    const juce::File model(juce::String(chain.denoiseRuntime.model));
    const bool present = model.existsAsFile() && juce::File(juce::String(chain.denoiseRuntime.library)).existsAsFile();
    bool named = false;
    if (chain.denoise && present)
        chain.denoiseRuntime.modelData = models->load(model, named);
    if (chain.denoise && !(present && (named || chain.denoiseRuntime.modelData)))
    {
        problem.store(static_cast<int>(present ? Problem::modelDamaged : Problem::model));
        stage.store(static_cast<int>(State::failed));
        changed();
        return;
    }
    core::ChainResult result;
    try
    {
        result = core::runChain(audio, sr, chain, [&](double fraction)
        {
            progress.store(static_cast<float>(fraction));
            return !cancel.load() && !threadShouldExit() && generation.load() == mine;
        });
    }
    catch (const core::Cancelled&)
    {
        return;
    }
    catch (const std::exception&)
    {
        problem.store(static_cast<int>(Problem::engine));
        stage.store(static_cast<int>(State::failed));
        changed();
        return;
    }

    auto next = std::make_shared<Take>();
    next->id = juce::Uuid().toString();
    next->start = start;
    next->length = static_cast<juce::int64>(audio.front().size());
    next->sampleRate = sr;
    next->channels = static_cast<int>(audio.size());
    for (const auto& s : result.stages)
        for (int m = 0; m < moduleCount; ++m)
            if (s.module == moduleIds[m])
                next->fixes[static_cast<size_t>(m)] = static_cast<int>(s.fixes.size());

    // Keep only what changed. The host works in single precision, so compare after rounding.
    const auto frames = static_cast<size_t>(next->length);
    const auto differs = [&](size_t i)
    {
        for (size_t c = 0; c < audio.size(); ++c)
            if (static_cast<float>(result.audio[c][i]) != static_cast<float>(audio[c][i]))
                return true;
        return false;
    };
    for (size_t i = 0; i < frames;)
    {
        if (!differs(i))
        {
            ++i;
            continue;
        }
        size_t end = i + 1, last = i;
        for (; end < frames && end - last <= static_cast<size_t>(joinGap); ++end)
            if (differs(end))
                last = end;
        Region region;
        region.start = start + static_cast<juce::int64>(i);
        region.length = static_cast<int>(last + 1 - i);
        region.original.reserve(audio.size() * static_cast<size_t>(region.length));
        region.repaired.reserve(audio.size() * static_cast<size_t>(region.length));
        for (size_t c = 0; c < audio.size(); ++c)
            for (size_t k = i; k <= last; ++k)
            {
                region.original.push_back(static_cast<float>(audio[c][k]));
                region.repaired.push_back(static_cast<float>(result.audio[c][k]));
            }
        next->regions.push_back(std::move(region));
        i = last + 1;
    }

    if (generation.load() != mine)
        return;
    const auto file = folder().getChildFile(next->id + ".afixtake");
    const bool stored = write(*next, file);
    juce::String previous = takeId();
    publish(next);
    discard(previous);
    referenced.store(false);
    progress.store(1.0f);
    // A capture cut at the length limit is still repaired. Keep telling the user it was cut.
    if (!stored)
        problem.store(static_cast<int>(Problem::storage));
    else if (problem.load() != static_cast<int>(Problem::tooLong))
        problem.store(static_cast<int>(Problem::none));
    stage.store(static_cast<int>(State::ready));
    changed();
}

void Studio::load()
{
    juce::String id;
    {
        const juce::ScopedLock lock(job);
        id = pendingId;
    }
    if (id.isEmpty())
        return;
    const auto mine = generation.load();
    auto loaded = read(folder().getChildFile(id + ".afixtake"));
    if (generation.load() != mine)
        return;
    if (loaded == nullptr)
    {
        publish(nullptr);
        problem.store(static_cast<int>(Problem::missingTake));
        stage.store(static_cast<int>(State::failed));
    }
    else
    {
        loaded->id = id;
        const auto previous = takeId();
        publish(loaded);
        if (previous != id)
            discard(previous);
        referenced.store(true);
        problem.store(static_cast<int>(Problem::none));
        progress.store(1.0f);
        stage.store(static_cast<int>(State::ready));
    }
    changed();
}

void Studio::run()
{
    while (!threadShouldExit())
    {
        drain();
        if (phase.load() == finishing)
        {
            drain();
            phase.store(idle);
            captureDone();
        }
        if (loadRequested.exchange(false))
            load();
        if (repairRequested.exchange(false))
            runRepair();
        wait(phase.load() == capturing ? 4 : 50);
    }
}

// ---------------------------------------------------------------------------------------------
// Take files
// ---------------------------------------------------------------------------------------------

bool Studio::write(const Take& t, const juce::File& file)
{
    if (!file.getParentDirectory().createDirectory())
        return false;
    juce::TemporaryFile temporary(file);
    {
        juce::FileOutputStream out(temporary.getFile());
        if (!out.openedOk())
            return false;
        out.write(magic, 8);
        out.writeInt(fileVersion);
        out.writeInt64(t.start);
        out.writeInt64(t.length);
        out.writeInt(t.sampleRate);
        out.writeInt(t.channels);
        // Counts go by module name, so a later version may add or reorder modules.
        out.writeInt(moduleCount);
        for (int m = 0; m < moduleCount; ++m)
        {
            out.writeString(moduleIds[m]);
            out.writeInt(t.fixes[static_cast<size_t>(m)]);
        }
        out.writeInt(static_cast<int>(t.regions.size()));
        for (const auto& r : t.regions)
        {
            out.writeInt64(r.start);
            out.writeInt(r.length);
            out.write(r.repaired.data(), r.repaired.size() * sizeof(float));
        }
        out.flush();
        if (out.getStatus().failed())
            return false;
    }
    return temporary.overwriteTargetFileWithTemporary();
}

std::shared_ptr<Studio::Take> Studio::read(const juce::File& file)
{
    juce::FileInputStream in(file);
    char header[8] {};
    if (!in.openedOk() || in.read(header, 8) != 8 || !std::equal(header, header + 8, magic)
        || in.readInt() != fileVersion)
        return nullptr;
    auto t = std::make_shared<Take>();
    t->start = in.readInt64();
    t->length = in.readInt64();
    t->sampleRate = in.readInt();
    t->channels = in.readInt();
    const int modules = in.readInt();
    if (modules < 0 || modules > 64)
        return nullptr;
    for (int i = 0; i < modules; ++i)
    {
        const auto name = in.readString();
        const int fixes = in.readInt();
        for (int m = 0; m < moduleCount; ++m)
            if (name == moduleIds[m])
                t->fixes[static_cast<size_t>(m)] = juce::jmax(0, fixes);
    }
    // A take in which no repair changed a sample has no ranges and ends right after their count.
    if (in.getNumBytesRemaining() < 4)
        return nullptr;
    const int count = in.readInt();
    // Every number below comes from a file: nothing may overflow or point outside the take.
    constexpr juce::int64 farthest = std::numeric_limits<juce::int64>::max() / 4;
    if (t->length <= 0 || t->length > farthest || t->start < -farthest || t->start > farthest || t->sampleRate <= 0
        || t->channels < 1 || t->channels > 2 || count < 0)
        return nullptr;
    juce::int64 previousEnd = t->start;
    for (int i = 0; i < count; ++i)
    {
        Region r;
        r.start = in.readInt64();
        r.length = in.readInt();
        // Ranges must be ordered and inside the take, or playback could read past a buffer.
        if (r.length <= 0 || r.length > (1 << 28) || r.start < previousEnd || r.start > t->start + t->length - r.length)
            return nullptr;
        const auto samples = static_cast<size_t>(r.length) * static_cast<size_t>(t->channels);
        const auto bytes = static_cast<int>(samples * sizeof(float));
        if (static_cast<juce::int64>(samples) * static_cast<juce::int64>(sizeof(float)) > in.getNumBytesRemaining())
            return nullptr;
        r.repaired.resize(samples);
        if (in.read(r.repaired.data(), bytes) != bytes)
            return nullptr;
        previousEnd = r.start + r.length;
        t->regions.push_back(std::move(r));
    }
    return t;
}

} // namespace afix
