#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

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
}

class VoicePlugin final : public juce::AudioProcessor
{
public:
    VoicePlugin();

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

    juce::AudioProcessorValueTreeState parameters;

private:
    // Cache all APVTS pointers once. Never look up strings or touch the tree in processBlock.
    struct Values
    {
        std::atomic<float> *mains, *harmonics, *hum, *plosive, *sibilance, *mix, *difference, *bypass;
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

    void process(juce::AudioBuffer<float>&, bool);
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicePlugin)
};

} // namespace afix
