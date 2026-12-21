// The host build loads the VST3 bundle dynamically. The snapshot build uses
// the shared processor because a VST3 host editor is only a native-view proxy.
#include <juce_audio_processors/juce_audio_processors.h>

#if defined(AFIX_EDITOR_SNAPSHOT)
#include "../plugin/Processor.h"
int runPresetTests(const juce::StringArray&);
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
using Processor = juce::AudioProcessor;
using Parameter = juce::AudioProcessorParameter;
constexpr double tau = juce::MathConstants<double>::twoPi;

void require(bool ok, const std::string& reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

Parameter& parameter(Processor& plugin, const char* name)
{
    for (auto* p : plugin.getParameters())
        if (p->getName(128) == name)
            return *p;
    throw std::runtime_error(std::string("Missing parameter: ") + name);
}

void automate(Processor& plugin, const char* name, float value)
{
    auto& p = parameter(plugin, name);
    p.beginChangeGesture();
    p.setValueNotifyingHost(value);
    p.endChangeGesture();
}

struct CloseEditor
{
    void operator()(juce::AudioProcessorEditor* editor) const
    {
        editor->processor.editorBeingDeleted(editor);
        delete editor;
    }
};

using Editor = std::unique_ptr<juce::AudioProcessorEditor, CloseEditor>;

Editor openEditor(Processor& plugin)
{
    require(plugin.hasEditor(), "No editor");
    Editor editor(plugin.createEditorAndMakeActive());
    require(editor && plugin.getActiveEditor() == editor.get(), "Failed to create editor");
    require(editor->getWidth() > 100 && editor->getHeight() > 100, "Invalid editor size");
    return editor;
}

#if defined(AFIX_EDITOR_SNAPSHOT)

template <typename T>
T* lookup(juce::Component& root, const juce::String& title)
{
    for (auto* child : root.getChildren())
    {
        if (auto* control = dynamic_cast<T*>(child))
        {
            if (control->getTitle() == title)
                return control;
            if (auto* button = dynamic_cast<juce::TextButton*>(child))
                if (button->getButtonText() == title)
                    return control;
        }
        if (auto* nested = lookup<T>(*child, title))
            return nested;
    }
    return nullptr;
}

// Trigger JUCE control callbacks and attachments directly, without a visible DAW window.
int exerciseControls()
{
    afix::VoicePlugin voice;
    voice.setRateAndBufferSizeDetails(48000, 256);
    voice.prepareToPlay(48000, 256);
    auto editor = openEditor(voice);
    const auto waitFor = [](auto ready)
    {
        // No platform dispatch loop here. A recreated editor can miss the first timer tick.
        for (int i = 0; i < 100; ++i)
        {
            juce::Timer::callPendingTimersSynchronously();
            if (ready())
                return true;
            juce::Thread::sleep(10);
        }
        return false;
    };
    const auto button = [&](const char* title) -> juce::TextButton&
    {
        auto* control = lookup<juce::TextButton>(*editor, juce::String::fromUTF8(title));
        require(control != nullptr, std::string("Missing button ") + title);
        return *control;
    };
    const auto press = [&](const char* title)
    {
        auto& b = button(title);
        require(b.isEnabled() && b.isVisible() && b.onClick, std::string("Inactive button ") + title);
        b.onClick();
    };
    auto* order = lookup<juce::ComboBox>(*editor, "Harmonics");
    auto* hum = lookup<juce::Slider>(*editor, "Hum reduction");
    auto* mix = lookup<juce::Slider>(*editor, "Mix");
    require(order && hum && mix && !order->isEnabled() && !hum->isEnabled(), "Inactive mains controls");
    press("60 Hz");
    require(order->isEnabled() && hum->isEnabled() && voice.settings().humHz == 60, "Mains selector");
    order->setSelectedId(7, juce::sendNotificationSync);
    hum->setValue(.84, juce::sendNotificationSync);
    mix->setValue(.63, juce::sendNotificationSync);
    press("Plosives Light");
    press("Sibilance Strong");
    auto s = voice.settings();
    require(s.harmonics == 7 && std::abs(s.humAmount - .84f) < .001f && std::abs(s.mix - .63f) < .001f
            && std::abs(s.plosive - .35f) < .001f && std::abs(s.sibilance - .70f) < .001f,
            "Dial, harmonic count, mix or quick settings failed");
    press(u8"A → B");
    press("B");
    press("50 Hz");
    require(voice.usingB() && voice.settings().humHz == 50, "Editing B");
    press("A");
    require(!voice.usingB() && voice.settings().humHz == 60, "Return to A");
    button("Difference").setToggleState(true, juce::sendNotificationSync);
    button("Bypass").setToggleState(true, juce::sendNotificationSync);
    require(voice.settings().difference && voice.settings().bypass
            && waitFor([&] { return !button("Difference").isEnabled(); }),
            "Bypass must take priority");
    button("Bypass").setToggleState(false, juce::sendNotificationSync);
    require(waitFor([&] { return button("Difference").isEnabled(); }) && voice.settings().difference,
            "Resume difference monitoring");
    press(u8"繁中");
    require(voice.usesChinese() && button(u8"旁路").isVisible(), "Traditional Chinese UI");
    editor.reset();
    editor = openEditor(voice);
    require(button(u8"差異音").getToggleState(), "Reopened editor lost monitoring state");
    press("EN");
    voice.releaseResources();
    voice.setRateAndBufferSizeDetails(8000, 256);
    voice.prepareToPlay(8000, 256);
    require(voice.sampleRateHz() == 8000, "Processor sample rate did not change");
    require(waitFor([&] { return !button("Sibilance Strong").isEnabled(); }),
            "Sibilance remained available at 8 kHz");
    require(button("Plosives Light").isEnabled(), "Lost plosive controls at 8 kHz");
    voice.releaseResources();
    voice.setRateAndBufferSizeDetails(48000, 256);
    voice.prepareToPlay(48000, 256);
    require(waitFor([&] { return button("Sibilance Strong").isEnabled(); }),
            "Sibilance did not resume at 48 kHz");
    editor.reset();
    voice.releaseResources();
    std::cout << "PASS editor controls, attachments, monitoring, A/B, language and low-rate guard\n";
    return 0;
}

int run(const juce::StringArray& argv)
{
    if (argv.size() == 1 && argv[0] == "--controls")
        return exerciseControls();
    if (!argv.isEmpty() && argv[0] == "--preset-tests")
        return runPresetTests(argv);

    auto args = argv;
    const bool active = args.contains("--active");
    const bool chinese = args.contains("--zh-TW");
    args.removeString("--active");
    args.removeString("--zh-TW");
    require((args.size() == 2 || args.size() == 4) && args[0] == "--screenshot",
            "Usage: afix_editor_snapshot --screenshot FILE.png [width height] [--active] [--zh-TW]"
            " | --preset-tests [--exchange] | --controls");
    const auto output = juce::File::getCurrentWorkingDirectory().getChildFile(args[1]);
    require(output.hasFileExtension("png"), "Expected a PNG output path");

    std::unique_ptr<Processor> processor(createPluginFilter());
    auto* voice = dynamic_cast<afix::VoicePlugin*>(processor.get());
    require(voice != nullptr, "Wrong processor from plug-in factory");
    voice->setChinese(chinese);
    voice->setRateAndBufferSizeDetails(48000, 256);
    voice->prepareToPlay(48000, 256);
    if (active)
    {
        automate(*voice, "Mains", 1.0f);
        automate(*voice, "Hum reduction", 0.85f);
        automate(*voice, "Plosives", 0.55f);
        automate(*voice, "Sibilance", 0.45f);
    }

    auto editor = openEditor(*voice);
    if (args.size() == 4)
    {
        const int w = args[2].getIntValue(), h = args[3].getIntValue();
        require(w > 0 && h > 0 && w <= 4096 && h <= 4096, "Invalid snapshot size");
        editor->setSize(w, h);
        require(editor->getWidth() == w && editor->getHeight() == h, "Editor ignored requested size");
    }

    // Exercise actual signal monitoring without opening an audio device or a window.
    if (active)
    {
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> block(2, 256);
        for (int i = 0; i < 200; ++i)
        {
            for (int n = 0; n < block.getNumSamples(); ++n)
            {
                const double t = tau * (256 * i + n) / 48000.0;
                const auto sample = static_cast<float>(0.3 * std::sin(60 * t) + 0.2 * std::sin(443 * t));
                block.setSample(0, n, sample);
                block.setSample(1, n, sample * 0.75f);
            }
            voice->processBlock(block, midi);
        }
        // Without a native window there is no dispatch loop. Let the editor's
        // 30 Hz timer become due, then deliver the captured peaks on this thread.
        juce::Timer::callPendingTimersSynchronously();
        juce::Thread::sleep(40);
        juce::Timer::callPendingTimersSynchronously();
    }

    const auto image = editor->createComponentSnapshot(editor->getLocalBounds());
    require(image.isValid(), "Invalid editor bitmap");
    bool painted = false;
    for (int y = 0; y < image.getHeight() && !painted; y += 8)
        for (int x = 0; x < image.getWidth(); x += 8)
            if (image.getPixelAt(x, y) != image.getPixelAt(0, 0))
            {
                painted = true;
                break;
            }
    require(painted, "Editor produced a flat colour");
    juce::MemoryOutputStream png;
    require(juce::PNGImageFormat().writeImageToStream(image, png)
            && output.replaceWithData(png.getData(), png.getDataSize()), "Failed to save PNG");
    std::cout << "Rendered " << image.getWidth() << 'x' << image.getHeight()
              << " to " << output.getFullPathName() << '\n';
    editor.reset();
    voice->releaseResources();
    return 0;
}

#else

// Host parameters use normalised values. Harmonics 1..8 maps 4 to 3/7.
constexpr std::array names { "Mains", "Harmonics", "Hum reduction", "Plosives",
                             "Sibilance", "Mix", "Difference", "Bypass" };
using Values = std::array<float, names.size()>;
constexpr Values defaults { 0, 3.0f / 7, 1, 0, 0, 1, 0, 0 };

void checkControls(Processor& plugin, const Values& expected)
{
    for (size_t i = 0; i < names.size(); ++i)
    {
        auto& p = parameter(plugin, names[i]);
        require(std::abs(p.getDefaultValue() - defaults[i]) < 1.0e-5f,
                std::string("Wrong default for ") + names[i]);
        const auto value = p.getValue();
        require(std::abs(value - expected[i]) < 1.0e-4f,
                std::string("Wrong value for ") + names[i] + ": " + std::to_string(value)
                    + " expected " + std::to_string(expected[i]));
    }
}

void prepare(Processor& plugin, int rate, int channels)
{
    plugin.releaseResources();
    Processor::BusesLayout layout;
    const auto speakers = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.inputBuses.add(speakers);
    layout.outputBuses.add(speakers);
    require(plugin.setBusesLayout(layout), "Could not set " + std::to_string(channels) + " channel layout");
    plugin.prepareToPlay(rate, 1024);
    require(plugin.getTotalNumInputChannels() == channels && plugin.getTotalNumOutputChannels() == channels,
            "Unexpected channel count");
    require(plugin.getLatencySamples() == 0, "Expected zero additional latency");
}

void processSilence(Processor& plugin)
{
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(plugin.getTotalNumInputChannels(), 127);
    block.clear();
    plugin.processBlock(block, midi); // Flush queued VST3 automation into the processor.
}

void checkSessions(Processor& source, Processor& other)
{
    prepare(source, 48000, 2);
    prepare(other, 48000, 2);
    checkControls(source, defaults);
    checkControls(other, defaults);
    auto& mains = parameter(source, "Mains");
    require(mains.getNumSteps() == 3 && mains.getText(0, 16) == "Off"
            && mains.getText(0.5f, 16) == "50 Hz" && mains.getText(1, 16) == "60 Hz",
            "Mains choices do not match the published automation mapping");
    require(parameter(source, "Harmonics").getNumSteps() == 8, "Wrong harmonic range");
    require(source.getBypassParameter() == &parameter(source, "Bypass"), "Missing host bypass");
    for (const auto* name : names)
        require(parameter(source, name).isAutomatable(), std::string("Cannot automate ") + name);

    for (const auto& state : { Values{}, Values{ 1, 1, 1, 1, 1, 1, 1, 1 },
                              Values{ 0.5f, 3.0f / 7, 0.8f, 0.6f, 0.4f, 0.25f, 1, 0 } })
    {
        for (size_t i = 0; i < names.size(); ++i)
            automate(source, names[i], state[i]);
        processSilence(source);
        checkControls(source, state);
        checkControls(other, defaults);
        juce::MemoryBlock data;
        source.getStateInformation(data);
        require(!data.isEmpty(), "Empty VST3 session state");
        for (size_t i = 0; i < names.size(); ++i)
            automate(source, names[i], defaults[i]);
        processSilence(source);
        other.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
        processSilence(other);
        checkControls(other, state);
        checkControls(source, defaults);
        for (size_t i = 0; i < names.size(); ++i)
            automate(other, names[i], defaults[i]);
        processSilence(other);
    }

    for (int i = 0; i < 2; ++i)
    {
        auto editor = openEditor(source);
        editor.reset();
        require(source.getActiveEditor() == nullptr, "Editor did not close");
    }
    std::cout << "PASS parameters, two instances, min/max/custom session recall and editor reopen\n";
}

// Render a phase-stable sine with distinct channels, then retain a short
// interleaved interval for comparisons after parameter ramps have settled.
struct Measurement
{
    std::vector<float> dry, out;

    double changeDb() const
    {
        auto power = [](const auto& samples)
        {
            double result = 0;
            for (double x : samples)
                result += x * x;
            return result;
        };
        return 10.0 * std::log10(std::max(1.0e-20, power(out)) / power(dry));
    }
};

Measurement render(Processor& plugin, int rate, int channels, int hz, int warmup,
                   bool expectDry = false)
{
    constexpr std::array sizes { 1, 31, 128, 17, 257, 512, 64, 1024 };
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(channels, 1024);
    Measurement result;
    const int end = warmup + rate / 10;
    block.setSize(channels, 0, false, false, true);
    plugin.processBlock(block, midi);
    size_t index = 0;
    for (int pos = 0; pos < end;)
    {
        const int length = std::min(end - pos, sizes[index++ % sizes.size()]);
        block.setSize(channels, length, false, false, true);
        for (int i = 0; i < length; ++i)
        {
            const auto phase = tau * hz * (pos + i) / rate;
            block.setSample(0, i, static_cast<float>(0.35 * std::sin(phase)));
            if (channels == 2)
                block.setSample(1, i, static_cast<float>(0.15 * std::cos(phase)));
        }
        const juce::AudioBuffer<float> input(block);
        plugin.processBlock(block, midi);
        for (int i = 0; i < length; ++i)
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto x = input.getSample(ch, i), y = block.getSample(ch, i);
                if (!std::isfinite(y))
                    throw std::runtime_error("Non-finite VST3 output");
                if (expectDry && std::abs(x - y) > 1.0e-6f)
                    throw std::runtime_error("VST3 modified the dry signal");
                if (pos + i >= warmup)
                {
                    result.dry.push_back(x);
                    result.out.push_back(y);
                }
            }
        pos += length;
    }
    return result;
}

// A host may stop rendering as soon as the advertised tail ends. Stop the
// sustained mains tone abruptly and measure the actual output after that time.
void checkTail(Processor& plugin, int rate, int channels)
{
    const auto seconds = plugin.getTailLengthSeconds();
    require(seconds > 0 && seconds <= 6.0, "Expected a finite, bounded filter tail");
    const auto stop = static_cast<int>(std::ceil(seconds * rate));
    juce::AudioBuffer<float> block(channels, 257);
    juce::MidiBuffer midi;
    float first = 0, residual = 0;
    for (int pos = 0; pos < stop + rate / 10; pos += block.getNumSamples())
    {
        block.clear();
        plugin.processBlock(block, midi);
        for (int i = 0; i < block.getNumSamples(); ++i)
            for (int ch = 0; ch < channels; ++ch)
            {
                const auto level = std::abs(block.getSample(ch, i));
                require(std::isfinite(level), "Non-finite VST3 tail");
                if (pos + i < rate / 10)
                    first = std::max(first, level);
                if (pos + i >= stop)
                    residual = std::max(residual, level);
            }
    }
    std::cout << "Advertised tail " << seconds << " s, residual peak " << residual << '\n';
    require(first > 0.05f && residual <= 1.0e-6f, "Filter tail exceeds -120 dBFS at the reported end");
}

void checkAudio(Processor& plugin, Processor& other)
{
    for (int rate : { 44100, 48000, 96000 })
        for (int channels : { 1, 2 })
        {
            prepare(plugin, rate, channels);
            automate(plugin, "Mains", 0);
            render(plugin, rate, channels, 997, 0, true);
            for (int hz : { 50, 60 })
            {
                automate(plugin, "Mains", hz == 50 ? 0.5f : 1.0f);
                const auto db = render(plugin, rate, channels, hz, 4 * rate).changeDb();
                std::cout << rate << " Hz, " << channels << " ch, " << hz << " Hz: " << db << " dB\n";
                require(db <= -18.0, "Too little attenuation of mains hum");
                checkTail(plugin, rate, channels);
            }
            const auto passband = render(plugin, rate, channels, 997, rate).changeDb();
            require(std::abs(passband) < 0.5, "Mains filter also attenuated a 997 Hz control tone");
            automate(plugin, "Mains", 0);
            processSilence(plugin);
        }

    constexpr int rate = 48000;
    prepare(plugin, rate, 2);
    prepare(other, rate, 2);
    automate(plugin, "Mains", 0.5f);
    const auto wet = render(plugin, rate, 2, 50, 4 * rate);
    render(other, rate, 2, 50, 0, true); // No leakage between simultaneous instances.

    // Check the processor behind the edit controller receives the recalled state,
    // even when the DAW sends no automation after opening a project.
    juce::MemoryBlock session;
    plugin.getStateInformation(session);
    other.setStateInformation(session.getData(), static_cast<int>(session.getSize()));
    require(render(other, rate, 2, 50, 4 * rate).changeDb() <= -18.0, "Recalled state did not affect audio");

    automate(plugin, "Mix", 0.25f);
    const auto blend = render(plugin, rate, 2, 50, rate / 2);
    automate(plugin, "Difference", 1);
    const auto diff = render(plugin, rate, 2, 50, rate / 2);
    for (size_t i = 0; i < wet.out.size(); ++i)
    {
        const auto expected = 0.75f * wet.dry[i] + 0.25f * wet.out[i];
        if (std::abs(blend.out[i] - expected) > 1.0e-4f)
            throw std::runtime_error("25% wet mix mismatch");
        if (std::abs(blend.out[i] + diff.out[i] - wet.dry[i]) > 1.0e-4f)
            throw std::runtime_error("Mix plus difference did not recover the input");
    }

    automate(plugin, "Bypass", 1);
    const auto bypassed = render(plugin, rate, 2, 50, rate / 2);
    require(bypassed.out == bypassed.dry, "Bypass did not override difference monitoring");
    automate(plugin, "Bypass", 0);
    automate(plugin, "Difference", 0);
    automate(plugin, "Mix", 0);
    const auto dryMix = render(plugin, rate, 2, 50, rate / 2);
    require(dryMix.out == dryMix.dry, "Zero mix was not dry");
    std::cout << "PASS default dry, variable blocks, tone selectivity, blend, difference, bypass\n";
}

int run(const juce::StringArray& args)
{
    require(args.size() == 1, "Usage: afix_host_smoke <bundle.vst3>");
    const auto bundle = juce::File::getCurrentWorkingDirectory().getChildFile(args[0]);
    require(bundle.exists() && bundle.hasFileExtension("vst3"), "Expected the built VST3 bundle");
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile(types, bundle.getFullPathName());
    require(types.size() == 1 && types[0]->name == "OpenAudioFix Voice" && !types[0]->isInstrument,
            "Expected a single OpenAudioFix Voice effect");
    std::cout << "Opening " << bundle.getFullPathName() << '\n';
    const auto create = [&]
    {
        juce::String error;
        auto instance = format.createInstanceFromDescription(*types[0], 48000, 1024, error);
        require(instance != nullptr, "Cannot instantiate VST3: " + error.toStdString());
        return instance;
    };
    auto first = create();
    auto second = create();
    prepare(*first, 48000, 2);
    render(*first, 48000, 2, 997, 0, true); // Untouched factory defaults, before any automation.
    checkSessions(*first, *second);
    checkAudio(*first, *second);
    first->releaseResources();
    second->releaseResources();
    return 0;
}

#endif
} // namespace

#if JUCE_WINDOWS
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    try
    {
        juce::ScopedJuceInitialiser_GUI initialise;
        // JUCE's ordinary char* constructor assumes ASCII. Preserve paths
        // supplied by the OS even in a non-English checkout or package folder.
       #if JUCE_WINDOWS
        const juce::StringArray arguments(argv + 1, argc - 1);
       #else
        juce::StringArray arguments;
        for (int i = 1; i < argc; ++i)
            arguments.add(juce::String::fromUTF8(argv[i]));
       #endif
        return run(arguments);
    }
    catch (const std::exception& e)
    {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
