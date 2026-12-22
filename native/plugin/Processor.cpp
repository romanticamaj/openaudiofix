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

    // Version 2 parameters. Capture can be automated so a host can drive a pass. The repair
    // choices cannot: changing them mid-song would not change what was already repaired.
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::full, 2 }, "Full repair", false));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::capture, 2 }, "Capture", false));
    layout.add(std::make_unique<AudioParameterFloat>(ParameterID { id::progress, 2 }, "Repair progress",
        NormalisableRange<float> { 0.0f, 1.0f }, 0.0f, AudioParameterFloatAttributes().withAutomatable(false)));
    // Read-only for hosts and tests. The order follows Studio::State.
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { id::status, 2 }, "Repair status",
        StringArray { "Empty", "Waiting for playback", "Capturing", "Repairing", "Ready", "Failed" }, 0,
        AudioParameterChoiceAttributes().withAutomatable(false)));
    const auto fixed = AudioParameterBoolAttributes().withAutomatable(false);
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::fullDeclip, 2 }, "Full declip", false, fixed));
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::fullGlitch, 2 }, "Full glitch repair", false, fixed));
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { id::fullHum, 2 }, "Full mains hum",
        StringArray { "Off", "Auto", "50 Hz", "60 Hz" }, 0, AudioParameterChoiceAttributes().withAutomatable(false)));
    layout.add(std::make_unique<HarmonicsParameter>(ParameterID { id::fullHarmonics, 2 }, "Full harmonics", 1, 8, 5,
        AudioParameterIntAttributes().withAutomatable(false)));
    const auto amount = [&layout](const char* key, const char* title, float initial)
    {
        const auto attributes = AudioParameterFloatAttributes().withAutomatable(false)
            .withStringFromValueFunction([](float v, int) { return String(roundToInt(v * 100)) + "%"; })
            .withValueFromStringFunction([](const String& text) { return text.getFloatValue() / 100.0f; });
        layout.add(std::make_unique<AudioParameterFloat>(ParameterID { key, 2 }, title,
            NormalisableRange<float> { 0.0f, 1.0f, 0.01f }, initial, attributes));
    };
    amount(id::fullHumAmount, "Full hum reduction", 0.85f);
    amount(id::fullMouth, "Full mouth clicks", 0.0f);
    amount(id::fullPlosive, "Full plosives", 0.0f);
    amount(id::fullSibilance, "Full sibilance", 0.0f);
    layout.add(std::make_unique<AudioParameterChoice>(ParameterID { id::fullSpeech, 2 }, "Full keep speech only",
        StringArray { "Off", "Low", "Mid", "High" }, 0, AudioParameterChoiceAttributes().withAutomatable(false)));
    const auto time = [&layout](const char* key, const char* title, int longest, int initial)
    {
        layout.add(std::make_unique<AudioParameterInt>(ParameterID { key, 2 }, title, 0, longest, initial,
            AudioParameterIntAttributes().withAutomatable(false).withLabel("ms")));
    };
    time(id::fullPadBefore, "Full speech lead-in", 1000, 50);
    time(id::fullPadAfter, "Full speech tail", 1000, 100);
    time(id::fullMinGap, "Full shortest pause removed", 2000, 300);
    layout.add(std::make_unique<AudioParameterBool>(ParameterID { id::fullDenoise, 2 }, "Full background repair", false, fixed));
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
               parameters.getRawParameterValue(id::difference), parameters.getRawParameterValue(id::bypass),
               parameters.getRawParameterValue(id::full), parameters.getRawParameterValue(id::capture),
               parameters.getRawParameterValue(id::fullDeclip), parameters.getRawParameterValue(id::fullGlitch),
               parameters.getRawParameterValue(id::fullHum), parameters.getRawParameterValue(id::fullHarmonics),
               parameters.getRawParameterValue(id::fullHumAmount), parameters.getRawParameterValue(id::fullMouth),
               parameters.getRawParameterValue(id::fullPlosive), parameters.getRawParameterValue(id::fullSibilance),
               parameters.getRawParameterValue(id::fullSpeech), parameters.getRawParameterValue(id::fullPadBefore),
               parameters.getRawParameterValue(id::fullPadAfter), parameters.getRawParameterValue(id::fullMinGap),
               parameters.getRawParameterValue(id::fullDenoise) },
      studio([] {}),
      libraryPath(Studio::runtimeLibrary().getFullPathName().toStdString()),
      modelPath(Studio::modelFile().getFullPathName().toStdString())
{
    repairedWith = fullSettings();
    startTimerHz(15);
}

VoicePlugin::~VoicePlugin()
{
    stopTimer();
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
    studio.prepare(sampleRate);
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
    auto* head = getPlayHead();
    studio.capture(buffer, channels, head, !isNonRealtime());
    if (read(values.full) >= 0.5f)
    {
        const auto peak = [&] { return buffer.getMagnitude(0, buffer.getNumSamples()); };
        publish(peakIn, peak());
        if (!s.bypass)
            studio.render(buffer, channels, head, s.mix, s.difference);
        publish(peakOut, peak());
        return;
    }
    const auto levels = dsp.process(buffer.getArrayOfWritePointers(), channels, buffer.getNumSamples(), s);
    publish(peakIn, levels.inputPeak);
    publish(peakOut, levels.outputPeak);
    publish(reduction, levels.reductionDb);
}

bool VoicePlugin::fullMode() const noexcept
{
    return read(values.full) >= 0.5f;
}

core::ChainSettings VoicePlugin::fullSettings() const noexcept
{
    const auto percent = [](const std::atomic<float>* v) { return juce::roundToInt(read(v) * 100.0f); };
    core::ChainSettings c;
    c.declip = read(values.fullDeclip) >= 0.5f;
    c.glitch = read(values.fullGlitch) >= 0.5f;
    const int hum = juce::roundToInt(read(values.fullHum));
    c.hum = hum > 0;
    c.humParams.frequency = hum == 2 ? "50" : hum == 3 ? "60" : "auto";
    c.humParams.harmonics = juce::roundToInt(read(values.fullHarmonics));
    c.humParams.strength = percent(values.fullHumAmount);
    c.mouthStrength = percent(values.fullMouth);
    c.plosiveStrength = percent(values.fullPlosive);
    c.sibilanceStrength = percent(values.fullSibilance);
    c.mouth = c.mouthStrength > 0;
    c.plosive = c.plosiveStrength > 0;
    c.sibilance = c.sibilanceStrength > 0;
    c.denoise = read(values.fullDenoise) >= 0.5f;
    c.denoiseRuntime.library = libraryPath;
    c.denoiseRuntime.model = modelPath;
    const int speech = juce::roundToInt(read(values.fullSpeech));
    c.speech = speech > 0;
    c.speechParams.sensitivity = speech == 1 ? "low" : speech == 3 ? "high" : "mid";
    c.speechParams.padBeforeMs = juce::roundToInt(read(values.fullPadBefore));
    c.speechParams.padAfterMs = juce::roundToInt(read(values.fullPadAfter));
    c.speechParams.minGapMs = juce::roundToInt(read(values.fullMinGap));
    return c;
}

namespace {
bool same(const core::ChainSettings& a, const core::ChainSettings& b)
{
    return a.declip == b.declip && a.glitch == b.glitch && a.hum == b.hum && a.mouth == b.mouth
        && a.plosive == b.plosive && a.sibilance == b.sibilance && a.speech == b.speech && a.denoise == b.denoise
        && (!a.speech || (a.speechParams.sensitivity == b.speechParams.sensitivity
                          && a.speechParams.padBeforeMs == b.speechParams.padBeforeMs
                          && a.speechParams.padAfterMs == b.speechParams.padAfterMs
                          && a.speechParams.minGapMs == b.speechParams.minGapMs))
        && (!a.hum || (a.humParams.frequency == b.humParams.frequency && a.humParams.harmonics == b.humParams.harmonics
                       && a.humParams.strength == b.humParams.strength))
        && (!a.mouth || a.mouthStrength == b.mouthStrength) && (!a.plosive || a.plosiveStrength == b.plosiveStrength)
        && (!a.sibilance || a.sibilanceStrength == b.sibilanceStrength);
}
}

void VoicePlugin::applyFullSettings(const core::ChainSettings& c)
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
    change(id::fullDeclip, c.declip ? 1.0f : 0.0f);
    change(id::fullGlitch, c.glitch ? 1.0f : 0.0f);
    change(id::fullHum, !c.hum ? 0.0f : c.humParams.frequency == "50" ? 2.0f : c.humParams.frequency == "60" ? 3.0f : 1.0f);
    if (c.hum)
    {
        change(id::fullHarmonics, static_cast<float>(c.humParams.harmonics));
        change(id::fullHumAmount, c.humParams.strength * 0.01f);
    }
    change(id::fullMouth, c.mouth ? c.mouthStrength * 0.01f : 0.0f);
    change(id::fullPlosive, c.plosive ? c.plosiveStrength * 0.01f : 0.0f);
    change(id::fullSibilance, c.sibilance ? c.sibilanceStrength * 0.01f : 0.0f);
    change(id::fullDenoise, c.denoise ? 1.0f : 0.0f);
    change(id::fullSpeech, !c.speech ? 0.0f : c.speechParams.sensitivity == "low" ? 1.0f
                           : c.speechParams.sensitivity == "high" ? 3.0f : 2.0f);
    if (c.speech)
    {
        change(id::fullPadBefore, static_cast<float>(c.speechParams.padBeforeMs));
        change(id::fullPadAfter, static_cast<float>(c.speechParams.padAfterMs));
        change(id::fullMinGap, static_cast<float>(c.speechParams.minGapMs));
    }
}

bool VoicePlugin::denoiseReady() const
{
    return juce::File(juce::String(modelPath)).existsAsFile() && juce::File(juce::String(libraryPath)).existsAsFile();
}

bool VoicePlugin::repairOutdated() const
{
    return !same(repairedWith, fullSettings());
}

void VoicePlugin::repairAgain()
{
    repairedWith = fullSettings();
    studio.repair(repairedWith);
}

void VoicePlugin::clearStudio()
{
    studio.clear();
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void VoicePlugin::timerCallback()
{
    // The capture switch is a parameter so a host can drive a pass. Arming allocates, so the
    // edge is handled here and never on the audio thread.
    auto* switchParameter = parameters.getParameter(id::capture);
    const bool wanted = read(values.capture) >= 0.5f;
    if (wanted && !captureRequested)
    {
        repairedWith = fullSettings();
        studio.arm(repairedWith);
        captureRequested = true;
    }
    else if (!wanted && captureRequested)
    {
        studio.finish();
        captureRequested = false;
    }
    const auto status = studio.status();
    if (captureRequested && status.state != Studio::State::armed && status.state != Studio::State::capturing)
    {
        // The transport stopped or the pass could not continue. Release the switch.
        captureRequested = false;
        switchParameter->setValueNotifyingHost(0.0f);
    }
    const float shown = status.state == Studio::State::ready ? 1.0f
                      : status.state == Studio::State::repairing ? juce::jmin(0.99f, status.progress) : 0.0f;
    auto* state = parameters.getParameter(id::status);
    const float stateValue = state->convertTo0to1(static_cast<float>(status.state));
    if (std::abs(state->getValue() - stateValue) > 1.0e-4f)
        state->setValueNotifyingHost(stateValue);
    auto* meter = parameters.getParameter(id::progress);
    if (std::abs(meter->getValue() - shown) > 0.004f || (shown == 1.0f) != (meter->getValue() == 1.0f))
    {
        meter->setValueNotifyingHost(shown);
        if (shown == 1.0f || shown == 0.0f)
            updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
    }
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
    juce::ValueTree repaired("Studio");
    repaired.setProperty("take", studio.takeIdForSession(), nullptr);
    tree.appendChild(repaired, nullptr);
    // A session never reopens mid-capture, and progress is derived from the take.
    for (const char* key : { id::capture, id::progress, id::status })
        if (auto child = tree.getChildWithProperty("id", key); child.isValid())
            child.setProperty("value", 0.0f, nullptr);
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
    juce::String takeId;
    if (auto repaired = tree.getChildWithName("Studio"); repaired.isValid())
    {
        takeId = repaired["take"].toString();
        // The id names a file. Accept nothing but the characters of a UUID.
        if (takeId.length() > 64 || !takeId.containsOnly("0123456789abcdefABCDEF-"))
            return;
        tree.removeChild(repaired, nullptr);
    }
    // Sessions saved by 0.1.0 hold the first eight parameters. Later ones are optional and
    // take their defaults, but every value that is present must be valid.
    for (const char* key : {id::mains, id::harmonics, id::hum, id::plosive, id::sibilance,
                            id::mix, id::difference, id::bypass})
        if (!tree.getChildWithProperty("id", key).hasType("PARAM"))
            return;
    juce::StringArray seen;
    for (const auto& child : tree)
    {
        const auto key = child["id"].toString();
        const auto* parameter = parameters.getParameter(key);
        if (!child.hasType("PARAM") || parameter == nullptr || seen.contains(key))
            return;
        seen.add(key);
        std::istringstream number(child["value"].toString().toStdString());
        number.imbue(std::locale::classic());
        double value = 0.0;
        const auto& range = parameter->getNormalisableRange();
        if (!(number >> std::noskipws >> value) || !number.eof() || !std::isfinite(value)
            || value < range.start || value > range.end
            || (parameter->isDiscrete() && value != std::round(value)))
            return;
    }
    for (auto* base : getParameters())
        if (auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(base); parameter != nullptr
            && !seen.contains(parameter->getParameterID()))
        {
            juce::ValueTree child("PARAM");
            child.setProperty("id", parameter->getParameterID(), nullptr);
            child.setProperty("value", parameter->convertFrom0to1(parameter->getDefaultValue()), nullptr);
            tree.appendChild(child, nullptr);
        }
    for (const char* key : { id::capture, id::progress, id::status })
        if (auto child = tree.getChildWithProperty("id", key); child.isValid())
            child.setProperty("value", 0.0f, nullptr);
    parameters.replaceState(tree);
    chinese.store(language == "1");
    {
        const juce::ScopedLock lock(comparisonLock);
        comparison = restored;
    }
    repairedWith = fullSettings();
    studio.restore(takeId);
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
