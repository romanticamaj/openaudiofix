#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

#include "Studio.h"
#include "VoiceProcessor.h"

namespace afix {

namespace id
{
inline constexpr auto mains = "mains";
inline constexpr auto harmonics = "harmonics";
inline constexpr auto hum = "humAmount";
inline constexpr auto plosive = "plosive";
inline constexpr auto sibilance = "sibilance";
inline constexpr auto mix = "mix";
inline constexpr auto difference = "difference";
inline constexpr auto bypass = "bypass";
// Full repair. These choose what the offline chain does, so hosts cannot automate them.
inline constexpr auto full = "full";
inline constexpr auto capture = "capture";
inline constexpr auto progress = "progress";
inline constexpr auto status = "status";
inline constexpr auto fullDeclip = "fullDeclip";
inline constexpr auto fullGlitch = "fullGlitch";
inline constexpr auto fullHum = "fullHum";
inline constexpr auto fullHarmonics = "fullHarmonics";
inline constexpr auto fullHumAmount = "fullHumAmount";
inline constexpr auto fullMouth = "fullMouth";
inline constexpr auto fullPlosive = "fullPlosive";
inline constexpr auto fullSibilance = "fullSibilance";
inline constexpr auto fullSpeech = "fullSpeech";
inline constexpr auto fullPadBefore = "fullPadBefore";
inline constexpr auto fullPadAfter = "fullPadAfter";
inline constexpr auto fullMinGap = "fullMinGap";
inline constexpr auto fullDenoise = "fullDenoise";
}

class VoicePlugin final : public juce::AudioProcessor, private juce::Timer
{
public:
    VoicePlugin();
    ~VoicePlugin() override;

    const juce::String getName() const override { return "OpenAudioFix Voice"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // A 1.3 Hz notch needs about four seconds to decay below -120 dBFS
    // after an abrupt cut. This maximum tail does not add playback latency.
    double getTailLengthSeconds() const override { return 4.0; }

    void prepareToPlay(double, int) override;
    void releaseResources() override { reset(); }
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    juce::AudioProcessorParameter* getBypassParameter() const override;
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;

    VoiceSettings settings() const noexcept;
    void applySettings(const VoiceSettings&);  // Message thread only
    VoiceMeters readMeters() noexcept;
    int sampleRateHz() const noexcept { return rate.load(std::memory_order_relaxed); }
    bool usesChinese() const noexcept { return chinese.load(); }
    void setChinese(bool);

    // Comparison changes are editor actions. Only the active values go to the audio thread.
    bool usingB() const;
    void selectB(bool);
    void copyToOther();

    // Full repair. Message thread only.
    bool fullMode() const noexcept;
    core::ChainSettings fullSettings() const noexcept;
    void applyFullSettings(const core::ChainSettings&);
    Studio::Status studioStatus() const { return studio.status(); }
    bool repairOutdated() const;   // the controls changed after the last repair
    void repairAgain();
    void clearStudio();
    // Background repair needs a model file that is installed separately.
    bool denoiseReady() const;
    ModelStore::Status modelStatus() const { return models->status(); }
    void downloadModel() { models->download(); }
    void cancelModelDownload() { models->cancel(); }

    juce::AudioProcessorValueTreeState parameters;

private:
    // Cache all APVTS pointers once. Never look up strings or touch the tree in processBlock.
    struct Values
    {
        std::atomic<float> *mains, *harmonics, *hum, *plosive, *sibilance, *mix, *difference, *bypass;
        std::atomic<float> *full, *capture, *fullDeclip, *fullGlitch, *fullHum, *fullHarmonics, *fullHumAmount,
                           *fullMouth, *fullPlosive, *fullSibilance, *fullSpeech, *fullPadBefore,
                           *fullPadAfter, *fullMinGap, *fullDenoise;
    };
    const Values values;
    std::atomic<float> peakIn { 0 }, peakOut { 0 }, reduction { 0 };
    std::atomic<int> rate { 0 };
    std::atomic<bool> chinese { false };
    struct Comparison
    {
        VoiceSettings other;
        bool editingB = false;
    };
    mutable juce::CriticalSection comparisonLock;
    Comparison comparison;
    VoiceProcessor dsp;
    Studio studio;
    bool captureRequested = false;       // message thread
    core::ChainSettings repairedWith;    // message thread
    const std::string libraryPath;
    mutable juce::SharedResourcePointer<ModelStore> models;

    void timerCallback() override;

    void process(juce::AudioBuffer<float>&, bool);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicePlugin)
};

} // namespace afix
