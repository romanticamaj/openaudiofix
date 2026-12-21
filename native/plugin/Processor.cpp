#include "Processor.h"
#include "Editor.h"

#include <cmath>
#include <locale>
#include <sstream>

namespace afix {
namespace {
using namespace juce;
using APVTS = AudioProcessorValueTreeState;

constexpr auto stateName = "OpenAudioFixVoice";
constexpr int stateVersion = 1;
static_assert(std::atomic<float>::is_always_lock_free, "The audio thread requires lock-free floats.");

// Expose eight discrete automation steps to VST3 hosts as well as the UI.
struct HarmonicsParameter final : public AudioParameterInt
{
    using AudioParameterInt::AudioParameterInt;
    bool isDiscrete() const override { return true; }
};

APVTS::ParameterLayout makeLayout()
{
    APVTS::ParameterLayout layout;

    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { id::mains, 1 }, "Mains",
                                                      StringArray { "Off", "50 Hz", "60 Hz" }, 0));
    layout.add(std::make_unique<HarmonicsParameter>(ParameterID { id::harmonics, 1 }, "Harmonics", 1, 8, 4));
    const auto percent = [&layout](const char* key, const char* title, float initial)
    {
        const auto attributes = AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return String(roundToInt(v * 100)) + "%"; })
            .withValueFromStringFunction([](const String& text) { return text.getFloatValue() / 100.0f; });

        layout.add(std::make_unique<AudioParameterFloat>(ParameterID { key, 1 }, title,
            NormalisableRange<float> { 0.0f, 1.0f, 0.01f }, initial, attributes));
    };
    percent(id::hum, "Hum reduction", 1.0f);
    percent(id::plosive, "Plosives", 0.0f);
    percent(id::sibilance, "Sibilance", 0.0f);
    percent(id::mix, "Mix", 1.0f);
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::difference, 1 }, "Difference", false));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::bypass, 1 }, "Bypass", false));
    return layout;
}

// The audio thread is the only publisher. The editor consumes peaks with exchange().
void publish(std::atomic<float>& dest, float value) noexcept
{
    if (value > dest.load(std::memory_order_relaxed))
        dest.store(value, std::memory_order_relaxed);
}

float read(const std::atomic<float>* value) noexcept
{
    return value->load(std::memory_order_relaxed);
}
}

VoicePlugin::VoicePlugin()
    : AudioProcessor(BusesProperties()
        .withInput("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, stateName, makeLayout()),
      values { parameters.getRawParameterValue(id::mains), parameters.getRawParameterValue(id::harmonics),
               parameters.getRawParameterValue(id::hum), parameters.getRawParameterValue(id::plosive),
               parameters.getRawParameterValue(id::sibilance), parameters.getRawParameterValue(id::mix),
               parameters.getRawParameterValue(id::difference), parameters.getRawParameterValue(id::bypass) }
{
}

bool VoicePlugin::isBusesLayoutSupported(const BusesLayout& busesLayout) const
{
    const auto& input = busesLayout.getMainInputChannelSet();
    return input == busesLayout.getMainOutputChannelSet()
        && (input == juce::AudioChannelSet::mono() || input == juce::AudioChannelSet::stereo());
}

void VoicePlugin::prepareToPlay(double sampleRate, int)
{
    setLatencySamples(0);
    rate.store(juce::roundToInt(sampleRate), std::memory_order_relaxed);
    dsp.prepare(sampleRate);
    reset();
}

void VoicePlugin::reset()
{
    dsp.reset();
    readMeters();
}

juce::AudioProcessorParameter* VoicePlugin::getBypassParameter() const
{
    return parameters.getParameter(id::bypass);
}

VoiceSettings VoicePlugin::settings() const noexcept
{
    const auto hz = read(values.mains);
    return { hz >= 1.5f ? 60 : hz >= 0.5f ? 50 : 0,
             juce::roundToInt(read(values.harmonics)),
             read(values.hum), read(values.plosive), read(values.sibilance), read(values.mix),
             read(values.difference) >= 0.5f, read(values.bypass) >= 0.5f };
}

void VoicePlugin::applySettings(const VoiceSettings& s)
{
    const auto change = [this](const char* key, float value)
    {
        auto* p = parameters.getParameter(key);
        const auto normalised = p->convertTo0to1(value);
        if (std::abs(p->getValue() - normalised) < 1.0e-6f)
            return;
        p->beginChangeGesture();
        p->setValueNotifyingHost(normalised);
        p->endChangeGesture();
    };

    change(id::mains, s.humHz == 50 ? 1.0f : s.humHz == 60 ? 2.0f : 0.0f);
    change(id::harmonics, static_cast<float>(s.harmonics));
    change(id::hum, s.humAmount);
    change(id::plosive, s.plosive);
    change(id::sibilance, s.sibilance);
    change(id::mix, s.mix);
    change(id::difference, s.difference ? 1.0f : 0.0f);
    change(id::bypass, s.bypass ? 1.0f : 0.0f);
}

void VoicePlugin::process(juce::AudioBuffer<float>& buffer, bool forceBypass)
{
    juce::ScopedNoDenormals noDenormals;
    const auto channels = juce::jmin(getTotalNumInputChannels(), buffer.getNumChannels(), 2);
    for (int ch = channels; ch < buffer.getNumChannels(); ++ch)
        buffer.clear(ch, 0, buffer.getNumSamples());

    if (channels == 0 || buffer.getNumSamples() == 0)
        return;

    auto s = settings();
    s.bypass |= forceBypass;
    const auto levels = dsp.process(buffer.getArrayOfWritePointers(), channels, buffer.getNumSamples(), s);
    publish(peakIn, levels.inputPeak);
    publish(peakOut, levels.outputPeak);
    publish(reduction, levels.reductionDb);
}

void VoicePlugin::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    process(buffer, false);
}

void VoicePlugin::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    process(buffer, true);
}

VoiceMeters VoicePlugin::readMeters() noexcept
{
    return { peakIn.exchange(0, std::memory_order_relaxed), peakOut.exchange(0, std::memory_order_relaxed),
             reduction.exchange(0, std::memory_order_relaxed) };
}

void VoicePlugin::setChinese(bool enabled)
{
    if (chinese.exchange(enabled) != enabled)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

bool VoicePlugin::usingB() const
{
    const juce::ScopedLock lock(comparisonLock);
    return comparison.editingB;
}

void VoicePlugin::copyToOther()
{
    {
        const juce::ScopedLock lock(comparisonLock);
        comparison.other = settings();
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void VoicePlugin::selectB(bool enabled)
{
    VoiceSettings target;
    {
        const juce::ScopedLock lock(comparisonLock);
        if (enabled == comparison.editingB)
            return;

        target = comparison.other;
        comparison.other = settings();
        comparison.editingB = enabled;
        target.bypass = comparison.other.bypass;
        target.difference = comparison.other.difference;
    }
    applySettings(target);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void VoicePlugin::getStateInformation(juce::MemoryBlock& output)
{
    auto tree = parameters.copyState();
    tree.setProperty("schema", stateVersion, nullptr);
    tree.setProperty("chinese", usesChinese(), nullptr);
    Comparison snapshot;
    {
        const juce::ScopedLock lock(comparisonLock);
        snapshot = comparison;
    }
    juce::ValueTree backup("Comparison");
    const auto& other = snapshot.other;
    backup.setProperty("editingB", snapshot.editingB, nullptr);
    backup.setProperty(id::mains, other.humHz, nullptr);
    backup.setProperty(id::harmonics, other.harmonics, nullptr);
    const auto percentage = [](float v) { return juce::roundToInt(v * 100); };
    backup.setProperty(id::hum, percentage(other.humAmount), nullptr);
    backup.setProperty(id::plosive, percentage(other.plosive), nullptr);
    backup.setProperty(id::sibilance, percentage(other.sibilance), nullptr);
    backup.setProperty(id::mix, percentage(other.mix), nullptr);
    tree.appendChild(backup, nullptr);
    if (const auto xml = tree.createXml())
        copyXmlToBinary(*xml, output);
}

void VoicePlugin::setStateInformation(const void* data, int size)
{
    if (data == nullptr || size <= 0 || size > 65536)
        return;
    const auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(stateName) || xml->getStringAttribute("schema") != juce::String(stateVersion))
        return;
    const auto language = xml->getStringAttribute("chinese", "0");
    if (language != "0" && language != "1")
        return;

    // Reject missing, duplicate, invalid or out-of-range values before modifying any live parameter.
    auto tree = juce::ValueTree::fromXml(*xml);
    Comparison restored;
    // Older single-setting sessions open on A with a fresh B.
    if (auto backup = tree.getChildWithName("Comparison"); backup.isValid())
    {
        const auto number = [&](const char* key, int max)
        {
            const auto text = backup[key].toString();
            const auto v = text.getIntValue();
            return v >= 0 && v <= max && juce::String(v) == text ? v : -1;
        };
        const int active = number("editingB", 1);
        const int hz = number(id::mains, 60), order = number(id::harmonics, 8);
        const int hum = number(id::hum, 100), plosive = number(id::plosive, 100);
        const int sibilance = number(id::sibilance, 100), mix = number(id::mix, 100);
        if (active < 0 || (hz != 0 && hz != 50 && hz != 60) || order < 1
            || hum < 0 || plosive < 0 || sibilance < 0 || mix < 0)
            return;
        restored.editingB = active != 0;
        restored.other = { hz, order, hum * 0.01f, plosive * 0.01f, sibilance * 0.01f, mix * 0.01f };
        tree.removeChild(backup, nullptr);
    }
    if (tree.getNumChildren() != getParameters().size())
        return;
    for (const char* key : {id::mains, id::harmonics, id::hum, id::plosive, id::sibilance,
                            id::mix, id::difference, id::bypass})
    {
        const auto child = tree.getChildWithProperty("id", key);
        if (!child.hasType("PARAM"))
            return;
        std::istringstream number(child["value"].toString().toStdString());
        number.imbue(std::locale::classic());
        double value = 0.0;
        const auto* parameter = parameters.getParameter(key);
        const auto& range = parameter->getNormalisableRange();
        if (!(number >> std::noskipws >> value) || !number.eof() || !std::isfinite(value)
            || value < range.start || value > range.end
            || (parameter->isDiscrete() && value != std::round(value)))
            return;
    }
    parameters.replaceState(tree);
    chinese.store(language == "1");
    const juce::ScopedLock lock(comparisonLock);
    comparison = restored;
}

juce::AudioProcessorEditor* VoicePlugin::createEditor()
{
    return makeVoiceEditor(*this);
}

} // namespace afix

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new afix::VoicePlugin;
}
