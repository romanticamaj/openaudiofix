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

struct Timeline final : juce::AudioPlayHead
{
    juce::int64 position = 0;
    bool playing = false;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setTimeInSamples(position);
        info.setIsPlaying(playing);
        return info;
    }
};

// No dispatch loop runs here, so deliver the processor's and the editor's timers by hand.
template <typename Ready>
bool settle(Ready ready, int tries = 600)
{
    for (int i = 0; i < tries; ++i)
    {
        juce::Timer::callPendingTimersSynchronously();
        if (ready())
            return true;
        juce::Thread::sleep(10);
    }
    return false;
}

// A voice-like signal with mains hum, as the track would deliver it at the transport position.
void feed(afix::VoicePlugin& voice, Timeline& head, bool playing, int blocks, float gain = 1.0f)
{
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(2, 256);
    head.playing = playing;
    for (int i = 0; i < blocks; ++i)
    {
        for (int n = 0; n < block.getNumSamples(); ++n)
        {
            const double t = tau * static_cast<double>(head.position + n) / 48000.0;
            const auto sample = gain * static_cast<float>(0.3 * std::sin(60 * t) + 0.2 * std::sin(443 * t));
            block.setSample(0, n, playing ? sample : 0.0f);
            block.setSample(1, n, playing ? sample * 0.75f : 0.0f);
        }
        voice.processBlock(block, midi);
        if (playing)
            head.position += block.getNumSamples();
    }
}

// Plays the start of the captured part again, as it was or at another level.
void replay(afix::VoicePlugin& voice, float gain)
{
    Timeline head;
    head.position = 48000 * 12;
    voice.setPlayHead(&head);
    feed(voice, head, true, 40, gain);
    voice.setPlayHead(nullptr);
}

// One capture pass, starting twelve seconds into the song.
void captureTake(afix::VoicePlugin& voice, double seconds)
{
    using State = afix::Studio::State;
    Timeline head;
    head.position = 48000 * 12;
    voice.setPlayHead(&head);
    const auto run = [&](bool playing, int blocks) { feed(voice, head, playing, blocks); };
    automate(voice, "Capture", 1.0f);
    require(settle([&] { return voice.studioStatus().state == State::armed; }), "Capture did not arm");
    run(true, static_cast<int>(seconds * 48000 / 256));
    require(settle([&] { return voice.studioStatus().state == State::capturing && voice.studioStatus().seconds > seconds - 0.1; }),
            "Capture did not record");
    run(false, 1);
    automate(voice, "Capture", 0.0f);
    require(settle([&] { return voice.studioStatus().state == State::ready || voice.studioStatus().state == State::failed; }, 3000)
            && voice.studioStatus().state == State::ready, "Repair did not finish");
    head.position = 48000 * 12;
    run(true, 40);
    voice.setPlayHead(nullptr);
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

    // Full repair: mode switch, module controls, capture, repair again and clear.
    using State = afix::Studio::State;
    button("Bypass").setToggleState(false, juce::sendNotificationSync);
    button("Difference").setToggleState(false, juce::sendNotificationSync);
    // The editor was reopened above: look the slider up again.
    lookup<juce::Slider>(*editor, "Mix")->setValue(1.0, juce::sendNotificationSync);
    require(!button("Capture").isVisible() && button("A").isEnabled(), "Full controls visible in live mode");
    press("Full");
    require(voice.fullMode() && button("Capture").isVisible() && !button("Plosives Light").isVisible()
            && !button("A").isEnabled(), "Mode switch");
    press("Capture");
    require(voice.studioStatus().state == State::empty, "Capture armed without a repair");
    auto* declip = lookup<juce::TextButton>(*editor, "Full Declip");
    auto* strength = lookup<juce::Slider>(*editor, "Full sibilance");
    auto* fullOrder = lookup<juce::ComboBox>(*editor, "Full harmonics");
    auto* fullHum = lookup<juce::Slider>(*editor, "Full hum reduction");
    require(declip && strength && fullOrder && fullHum && !fullOrder->isEnabled() && !fullHum->isEnabled(),
            "Full repair controls");
    declip->setToggleState(true, juce::sendNotificationSync);
    strength->setValue(.45, juce::sendNotificationSync);
    lookup<juce::TextButton>(*editor, "Full hum 60 Hz")->onClick();
    fullOrder->setSelectedId(6, juce::sendNotificationSync);
    fullHum->setValue(.9, juce::sendNotificationSync);
    auto chain = voice.fullSettings();
    require(chain.declip && !chain.glitch && chain.hum && chain.humParams.frequency == "60" && chain.humParams.harmonics == 6
            && chain.humParams.strength == 90 && chain.sibilance && chain.sibilanceStrength == 45 && !chain.mouth,
            "Full repair settings");
    lookup<juce::TextButton>(*editor, "Full hum Auto")->onClick();
    require(voice.fullSettings().humParams.frequency == "auto" && fullOrder->isEnabled(), "Automatic mains frequency");
    // Background repair without its model: the control works, capturing explains what is missing.
    auto* background = lookup<juce::TextButton>(*editor, "Full Background repair");
    require(background && !voice.denoiseReady() && button("Model folder").isVisible()
            && button("Download model").isVisible() && button("Download model").getButtonText() == "Download model",
            "Background repair without a model");
    background->setToggleState(true, juce::sendNotificationSync);
    require(voice.fullSettings().denoise, "Background repair setting");
    press("Capture");
    require(voice.studioStatus().state == State::empty, "Capture must not start without the model");
    background->setToggleState(false, juce::sendNotificationSync);
    auto* tail = lookup<juce::Slider>(*editor, "Full speech tail");
    require(tail && !tail->isEnabled() && !voice.fullSettings().speech, "Speech margins without keep speech only");
    lookup<juce::TextButton>(*editor, "Full speech High")->onClick();
    tail->setValue(240, juce::sendNotificationSync);
    chain = voice.fullSettings();
    require(tail->isEnabled() && chain.speech && chain.speechParams.sensitivity == "high" && chain.speechParams.padAfterMs == 240
            && chain.speechParams.padBeforeMs == 50 && chain.speechParams.minGapMs == 300, "Keep speech only settings");
    // The test signal is a tone, which keep speech only would silence.
    lookup<juce::TextButton>(*editor, "Full speech Off")->onClick();
    lookup<juce::TextButton>(*editor, "Full hum 60 Hz")->onClick();
    captureTake(voice, 2.0);
    require(waitFor([&] { return button("Repair again").isEnabled() && button("Clear").isEnabled(); }), "Take controls");
    const auto first = voice.studioStatus();
    require(first.fixes[2] == 2 && !voice.repairOutdated() && std::abs(first.startSeconds - 12.0) < 1.0e-9
            && std::abs(first.seconds - 2.0) < 0.01,
            "Take summary: hum fixes " + std::to_string(first.fixes[2]) + ", outdated " + std::to_string(voice.repairOutdated())
                + ", start " + std::to_string(first.startSeconds) + ", length " + std::to_string(first.seconds));
    require(!first.stale && !first.mismatch, "A track that still matches was reported as changed");
    replay(voice, 0.5f);
    require(voice.studioStatus().stale, "A changed track must be noticed");
    replay(voice, 1.0f);
    require(!voice.studioStatus().stale, "The warning must clear once the track matches again");
    lookup<juce::TextButton>(*editor, "Full hum Off")->onClick();
    require(voice.repairOutdated(), "A settings change must mark the take as outdated");
    press("Repair again");
    require(settle([&] { return voice.studioStatus().state == State::ready && voice.studioStatus().fixes[2] == 0; }, 3000)
            && !voice.repairOutdated(), "Repair again");
    press("Clear");
    require(voice.studioStatus().state == State::empty && waitFor([&] { return !button("Clear").isEnabled(); }), "Clear");
    press("Live");
    require(!voice.fullMode() && button("Plosives Light").isVisible() && button("A").isEnabled(), "Return to live mode");
    editor.reset();
    voice.releaseResources();
    std::cout << "PASS editor controls, attachments, monitoring, A/B, language, low-rate guard and full repair\n";
    return 0;
}

// Reports where the plug-in finds the model of background repair, and drives its download.
//   --model status              one line: state, failure, file
//   --model download [--cancel] download through the processor, cancelling once data arrives
//   --model editor              press Download model in the editor and wait for the end
int modelCommand(const juce::StringArray& args)
{
    using Store = afix::ModelStore;
    require(args.size() >= 2, "Usage: afix_editor_snapshot --model status|download|editor [--cancel]");
    afix::VoicePlugin voice;
    const auto report = [&](const juce::String& extra = {})
    {
        const char* states[] { "missing", "damaged", "ready", "downloading" };
        const char* failures[] { "none", "network", "damaged", "storage" };
        const auto now = voice.modelStatus();
        std::cout << "state=" << states[static_cast<int>(now.state)] << " failure=" << failures[static_cast<int>(now.failure)]
                  << extra << " file=" << now.file.getFullPathName() << std::endl;
        return 0;
    };
    const auto settled = [&]
    {
        // A file of the right size counts as ready until its hash has been checked.
        juce::SharedResourcePointer<Store> store;
        const auto now = voice.modelStatus();
        if (now.state == Store::State::ready)
            store->verified(now.file);
        return voice.modelStatus();
    };
    if (args[1] == "status")
    {
        if (settled().state == Store::State::ready)
            settled(); // the first file was refused and the next one took its place
        return report();
    }
    if (args[1] == "download")
    {
        settled();
        voice.downloadModel();
        float top = 0;
        bool cancelled = false;
        for (int i = 0; i < 90000 && voice.modelStatus().state == Store::State::downloading; ++i)
        {
            top = std::max(top, voice.modelStatus().progress);
            if (args.contains("--cancel") && top > 0 && !cancelled)
            {
                voice.cancelModelDownload();
                cancelled = true;
            }
            juce::Thread::sleep(10);
        }
        require(voice.modelStatus().state != Store::State::downloading, "The download did not end");
        settled();
        return report(juce::String(" progress=") + juce::String(top, 3));
    }
    require(args[1] == "editor", "Unknown model command");
    settled();
    voice.setRateAndBufferSizeDetails(48000, 256);
    voice.prepareToPlay(48000, 256);
    auto editor = openEditor(voice);
    const auto find = [&](const char* title)
    {
        auto* control = lookup<juce::TextButton>(*editor, title);
        require(control != nullptr, std::string("Missing button ") + title);
        return control;
    };
    find("Full")->onClick();
    juce::Timer::callPendingTimersSynchronously();
    auto* get = find("Download model");
    require(get->isVisible() && find("Model folder")->isVisible(), "The download button is hidden without a model");
    get->onClick();
    bool sawCancel = false;
    for (int i = 0; i < 90000; ++i)
    {
        juce::Timer::callPendingTimersSynchronously();
        if (voice.modelStatus().state != Store::State::downloading)
            break;
        sawCancel = sawCancel || (get->getButtonText().startsWith("Cancel") && !find("Model folder")->isVisible());
        juce::Thread::sleep(10);
    }
    for (int i = 0; i < 20; ++i)
    {
        juce::Timer::callPendingTimersSynchronously();
        juce::Thread::sleep(10);
    }
    require(voice.modelStatus().state != Store::State::downloading, "The download did not end");
    return report(juce::String(" button=") + (get->isVisible() ? "shown" : "hidden") + " label=\""
                  + get->getButtonText() + "\" cancel=" + (sawCancel ? "seen" : "unseen"));
}

int run(const juce::StringArray& argv)
{
    if (argv.size() == 1 && argv[0] == "--controls")
        return exerciseControls();
    if (!argv.isEmpty() && argv[0] == "--model")
        return modelCommand(argv);
    if (!argv.isEmpty() && argv[0] == "--preset-tests")
        return runPresetTests(argv);

    auto args = argv;
    const bool active = args.contains("--active");
    const bool chinese = args.contains("--zh-TW");
    const bool full = args.contains("--full");
    args.removeString("--full");
    args.removeString("--active");
    args.removeString("--zh-TW");
    require((args.size() == 2 || args.size() == 4) && args[0] == "--screenshot",
            "Usage: afix_editor_snapshot --screenshot FILE.png [width height] [--active] [--full] [--zh-TW]"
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

    if (full)
    {
        afix::core::ChainSettings chain;
        chain.declip = chain.glitch = chain.hum = chain.mouth = chain.plosive = chain.sibilance = true;
        chain.humParams.frequency = "60";
        chain.plosiveStrength = 55;
        chain.sibilanceStrength = 45;
        voice->applyFullSettings(chain);
        automate(*voice, "Full repair", 1.0f);
        if (active)
            captureTake(*voice, 4.0);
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
    if (active && !full)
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

    if (active && full)
    {
        // Let the editor's timer pick up the levels of the take's playback.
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

void prepare(Processor& plugin, int rate, int channels, int largestBlock = 1024)
{
    plugin.releaseResources();
    Processor::BusesLayout layout;
    const auto speakers = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.inputBuses.add(speakers);
    layout.outputBuses.add(speakers);
    require(plugin.setBusesLayout(layout), "Could not set " + std::to_string(channels) + " channel layout");
    plugin.prepareToPlay(rate, largestBlock);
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

// ---------------------------------------------------------------------------------------------
// Full repair through the built VST3: capture one pass, repair, play the take back.
// ---------------------------------------------------------------------------------------------

struct Transport final : juce::AudioPlayHead
{
    juce::int64 position = 0;
    bool playing = false;

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setTimeInSamples(position);
        info.setTimeInSeconds(0.0);
        info.setIsPlaying(playing);
        return info;
    }
};

using Channels = std::vector<std::vector<float>>;
enum Status { statusEmpty, statusWaiting, statusCapturing, statusRepairing, statusReady, statusFailed };

int statusOf(Processor& plugin)
{
    return juce::roundToInt(parameter(plugin, "Repair status").getValue() * 5.0f);
}

// The plug-in reports progress from its own message-thread timer.
void waitForStatus(Processor& plugin, int wanted, double seconds, const char* what, bool failed = true)
{
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (statusOf(plugin) != wanted)
    {
        // An earlier failure stays on display until the next capture arms.
        require(!failed || wanted == statusFailed || statusOf(plugin) != statusFailed,
                std::string("Repair failed while waiting for ") + what);
        require(juce::Time::getMillisecondCounterHiRes() < deadline, std::string("Timed out waiting for ") + what);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(15);
    }
}

// Plays [from, to) of `source` with the transport at `timeline + from` and returns the output.
Channels play(Processor& plugin, Transport& head, const Channels& source, juce::int64 timeline,
              size_t from, size_t to, int blockSize, bool realtime = false)
{
    constexpr std::array varied { 1, 31, 128, 17, 257, 512, 64, 1024 };
    const int channels = static_cast<int>(source.size());
    Channels out(source.size());
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(channels, 1024);
    size_t index = 0;
    const double rate = plugin.getSampleRate();
    const auto began = juce::Time::getMillisecondCounterHiRes();
    for (size_t pos = from; pos < to;)
    {
        const int wanted = blockSize > 0 ? blockSize : varied[index++ % varied.size()];
        const int length = static_cast<int>(std::min<size_t>(to - pos, static_cast<size_t>(wanted)));
        block.setSize(channels, length, false, false, true);
        for (int c = 0; c < channels; ++c)
            std::copy_n(source[static_cast<size_t>(c)].begin() + static_cast<std::ptrdiff_t>(pos), length, block.getWritePointer(c));
        head.position = timeline + static_cast<juce::int64>(pos);
        head.playing = true;
        plugin.processBlock(block, midi);
        for (int c = 0; c < channels; ++c)
            out[static_cast<size_t>(c)].insert(out[static_cast<size_t>(c)].end(), block.getReadPointer(c), block.getReadPointer(c) + length);
        pos += static_cast<size_t>(length);
        // A live host delivers audio no faster than it plays.
        while (realtime && juce::Time::getMillisecondCounterHiRes() - began < 1000.0 * static_cast<double>(pos - from) / rate)
            juce::Thread::sleep(1);
    }
    return out;
}

void stopTransport(Processor& plugin, Transport& head)
{
    head.playing = false;
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> block(plugin.getTotalNumInputChannels(), 64);
    block.clear();
    plugin.processBlock(block, midi);
}

void captureAndRepair(Processor& plugin, Transport& head, const Channels& source, juce::int64 timeline,
                      int blockSize, bool realtime, double timeout)
{
    automate(plugin, "Capture", 1.0f);
    stopTransport(plugin, head);
    waitForStatus(plugin, statusWaiting, 10, "the capture to arm", false);
    const auto passed = play(plugin, head, source, timeline, 0, source[0].size(), blockSize, realtime);
    require(passed == source, "Capturing changed the audio");
    stopTransport(plugin, head);
    automate(plugin, "Capture", 0.0f);
    stopTransport(plugin, head);
    waitForStatus(plugin, statusReady, timeout, "the repair");
}

// A host never sends more samples than the block size it announced.
void setup(Processor& plugin, Transport& head, int rate, int channels, bool realtime, int largestBlock = 1024)
{
    plugin.setNonRealtime(!realtime);
    prepare(plugin, rate, channels, std::max(1024, largestBlock));
    plugin.setPlayHead(&head);
}

// afix_host_smoke <bundle> --repair --sr N --channels C --in in.f64 --out out.f32
//                 [--set "Parameter name=normalised value"]... [--block N] [--timeline N]
//                 [--reload] [--realtime] [--timeout seconds]
int repairFile(juce::VST3PluginFormat& format, const juce::PluginDescription& type, const juce::StringArray& args)
{
    const auto value = [&](const char* key, const char* fallback = nullptr)
    {
        const int at = args.indexOf(key);
        if (at >= 0 && at + 1 < args.size())
            return args[at + 1];
        require(fallback != nullptr, std::string("Missing ") + key);
        return juce::String(fallback);
    };
    const int rate = value("--sr").getIntValue(), channels = value("--channels").getIntValue();
    const int blockSize = value("--block", "0").getIntValue();
    const auto timeline = value("--timeline", "0").getLargeIntValue();
    const bool realtime = args.contains("--realtime"), reload = args.contains("--reload");
    require(rate > 0 && (channels == 1 || channels == 2) && blockSize >= 0 && blockSize <= 8192, "Invalid audio options");

    juce::MemoryBlock raw;
    const auto input = juce::File::getCurrentWorkingDirectory().getChildFile(value("--in"));
    require(input.loadFileAsData(raw) && raw.getSize() % (sizeof(double) * static_cast<size_t>(channels)) == 0
            && raw.getSize() > 0, "Cannot read interleaved float64 input");
    const auto frames = raw.getSize() / (sizeof(double) * static_cast<size_t>(channels));
    const auto* samples = static_cast<const double*>(raw.getData());
    Channels source(static_cast<size_t>(channels), std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i)
        for (size_t c = 0; c < source.size(); ++c)
            source[c][i] = static_cast<float>(samples[i * source.size() + c]);

    const auto create = [&]
    {
        juce::String error;
        auto instance = format.createInstanceFromDescription(type, rate, 1024, error);
        require(instance != nullptr, "Cannot instantiate VST3: " + error.toStdString());
        return instance;
    };
    auto plugin = create();
    Transport head;
    setup(*plugin, head, rate, channels, realtime, blockSize);
    automate(*plugin, "Full repair", 1.0f);
    for (int i = 0; i < args.size() - 1; ++i)
        if (args[i] == "--set")
        {
            const auto name = args[i + 1].upToLastOccurrenceOf("=", false, false);
            automate(*plugin, name.toRawUTF8(), args[i + 1].fromLastOccurrenceOf("=", false, false).getFloatValue());
        }
    stopTransport(*plugin, head);
    captureAndRepair(*plugin, head, source, timeline, blockSize, realtime, value("--timeout", "1800").getDoubleValue());

    std::unique_ptr<juce::AudioPluginInstance> reopened;
    Processor* player = plugin.get();
    if (reload)
    {
        // What a DAW does when a project is closed and opened again.
        juce::MemoryBlock session;
        plugin->getStateInformation(session);
        plugin->releaseResources();
        plugin.reset();
        reopened = create();
        setup(*reopened, head, rate, channels, realtime, blockSize);
        reopened->setStateInformation(session.getData(), static_cast<int>(session.getSize()));
        stopTransport(*reopened, head);
        waitForStatus(*reopened, statusReady, 60, "the saved take");
        player = reopened.get();
    }
    const auto out = play(*player, head, source, timeline, 0, frames, blockSize);
    stopTransport(*player, head);
    std::vector<float> interleaved(frames * source.size());
    for (size_t i = 0; i < frames; ++i)
        for (size_t c = 0; c < source.size(); ++c)
            interleaved[i * source.size() + c] = out[c][i];
    require(juce::File::getCurrentWorkingDirectory().getChildFile(value("--out"))
                .replaceWithData(interleaved.data(), interleaved.size() * sizeof(float)), "Cannot write output");
    player->releaseResources();
    std::cout << "Repaired " << frames << " frames\n";
    return 0;
}

// The behaviour around a take that the parity gate does not cover: position, mix,
// difference, bypass, live mode, a failed capture and a second capture.
void checkFullRepair(Processor& plugin)
{
    constexpr int rate = 48000;
    const size_t frames = rate * 3;
    constexpr juce::int64 timeline = 3 * 48000 + 17;
    Channels source(2, std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i)
    {
        const double t = static_cast<double>(i) / rate;
        const double hum = 0.2 * std::sin(tau * 60 * t) + 0.08 * std::sin(tau * 120 * t) + 0.05 * std::sin(tau * 180 * t);
        const double voice = 0.2 * std::sin(tau * 997 * t) * (0.5 + 0.5 * std::sin(tau * 3 * t));
        source[0][i] = static_cast<float>(hum + voice);
        source[1][i] = static_cast<float>(0.8 * hum + 0.7 * voice);
    }
    Transport head;
    setup(plugin, head, rate, 2, false);
    for (const auto* name : { "Full repair", "Capture", "Repair progress" })
        require(std::abs(parameter(plugin, name).getValue()) < 1.0e-6f, std::string("Unexpected default for ") + name);
    require(parameter(plugin, "Capture").isAutomatable() && !parameter(plugin, "Full mains hum").isAutomatable(),
            "Wrong automation flags for full repair");
    // Earlier checks leave their own monitoring settings behind.
    for (size_t i = 0; i < names.size(); ++i)
        automate(plugin, names[i], defaults[i]);
    automate(plugin, "Full repair", 1.0f);
    stopTransport(plugin, head);
    require(play(plugin, head, source, timeline, 0, 4096, 0) == Channels { { source[0].begin(), source[0].begin() + 4096 },
                                                                         { source[1].begin(), source[1].begin() + 4096 } },
            "Full repair without a take must pass audio through");
    stopTransport(plugin, head);

    // A capture shorter than a quarter of a second fails and leaves the audio alone.
    automate(plugin, "Full mains hum", 1.0f); // 60 Hz
    automate(plugin, "Capture", 1.0f);
    stopTransport(plugin, head);
    waitForStatus(plugin, statusWaiting, 10, "the capture to arm", false);
    play(plugin, head, source, timeline, 0, 2000, 0);
    stopTransport(plugin, head);
    waitForStatus(plugin, statusFailed, 10, "a short capture to fail");
    for (int i = 0; i < 200 && parameter(plugin, "Capture").getValue() >= 0.5f; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil(15);
    require(parameter(plugin, "Capture").getValue() < 0.5f, "A stopped capture must release its switch");

    captureAndRepair(plugin, head, source, timeline, 0, false, 120);
    require(std::abs(parameter(plugin, "Repair progress").getValue() - 1.0f) < 1.0e-6f, "Progress should read complete");
    const auto wet = play(plugin, head, source, timeline, 0, frames, 0);
    stopTransport(plugin, head);
    const auto power = [](const std::vector<float>& x, size_t from, size_t to)
    {
        double sum = 0;
        for (size_t i = from; i < to; ++i)
            sum += static_cast<double>(x[i]) * x[i];
        return sum;
    };
    const auto tone = [&](const std::vector<float>& x, double hz)
    {
        double re = 0, im = 0;
        for (size_t i = rate / 2; i < frames - rate / 2; ++i)
        {
            re += x[i] * std::cos(tau * hz * static_cast<double>(i) / rate);
            im += x[i] * std::sin(tau * hz * static_cast<double>(i) / rate);
        }
        return std::sqrt(re * re + im * im);
    };
    require(20.0 * std::log10(tone(wet[0], 60) / tone(source[0], 60)) < -12.0, "The take did not reduce 60 Hz hum");
    require(std::abs(20.0 * std::log10(tone(wet[0], 997) / tone(source[0], 997))) < 0.5, "The take changed a 997 Hz tone");

    // Any block size and any start position give the same samples.
    const size_t middle = frames / 3 + 11;
    const auto part = play(plugin, head, source, timeline, middle, frames, 480);
    stopTransport(plugin, head);
    for (size_t c = 0; c < 2; ++c)
        require(std::equal(part[c].begin(), part[c].end(), wet[c].begin() + static_cast<std::ptrdiff_t>(middle)),
                "Playback depends on the block size or start position");
    // Away from the captured range the track is untouched.
    const auto elsewhere = play(plugin, head, source, timeline + static_cast<juce::int64>(frames) + 5000, 0, 8192, 0);
    stopTransport(plugin, head);
    require(std::equal(elsewhere[0].begin(), elsewhere[0].end(), source[0].begin()), "Audio outside the take changed");

    automate(plugin, "Difference", 1.0f);
    stopTransport(plugin, head);
    const auto difference = play(plugin, head, source, timeline, 0, frames, 0);
    stopTransport(plugin, head);
    for (size_t i = 0; i < frames; i += 7)
        require(std::abs(difference[1][i] - (source[1][i] - wet[1][i])) < 1.0e-6f, "Difference is not input minus take");
    automate(plugin, "Bypass", 1.0f);
    stopTransport(plugin, head);
    require(play(plugin, head, source, timeline, 0, frames, 0) == source, "Bypass did not return the input");
    stopTransport(plugin, head);
    automate(plugin, "Bypass", 0.0f);
    automate(plugin, "Difference", 0.0f);
    automate(plugin, "Mix", 0.5f);
    stopTransport(plugin, head);
    const auto half = play(plugin, head, source, timeline, 0, frames, 0);
    stopTransport(plugin, head);
    for (size_t i = 0; i < frames; i += 7)
        require(std::abs(half[0][i] - 0.5f * (source[0][i] + wet[0][i])) < 1.0e-6f, "Half mix is not the midpoint");
    automate(plugin, "Mix", 1.0f);

    // Live mode ignores the take, and returning to full repair finds it again.
    automate(plugin, "Full repair", 0.0f);
    stopTransport(plugin, head);
    require(play(plugin, head, source, timeline, 0, frames, 0) == source, "Live mode at its defaults must be dry");
    stopTransport(plugin, head);
    automate(plugin, "Full repair", 1.0f);
    stopTransport(plugin, head);
    require(play(plugin, head, source, timeline, 0, frames, 0) == wet, "The take was lost by a mode change");
    stopTransport(plugin, head);
    require(power(wet[0], 0, frames) < power(source[0], 0, frames), "The take should carry less energy than the hum");
    automate(plugin, "Full mains hum", 0.0f);
    automate(plugin, "Full repair", 0.0f);
    stopTransport(plugin, head);
    plugin.setPlayHead(nullptr);
    plugin.setNonRealtime(false);
    std::cout << "PASS full repair capture, take playback, position, mix, difference, bypass and mode changes\n";
}

int run(const juce::StringArray& args)
{
    require(args.size() == 1 || (args.size() > 1 && args[1] == "--repair"),
            "Usage: afix_host_smoke <bundle.vst3> [--repair --sr N --channels C --in in.f64 --out out.f32 ...]");
    const auto bundle = juce::File::getCurrentWorkingDirectory().getChildFile(args[0]);
    require(bundle.exists() && bundle.hasFileExtension("vst3"), "Expected the built VST3 bundle");
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> types;
    format.findAllTypesForFile(types, bundle.getFullPathName());
    require(types.size() == 1 && types[0]->name == "OpenAudioFix Voice" && !types[0]->isInstrument,
            "Expected a single OpenAudioFix Voice effect");
    std::cout << "Opening " << bundle.getFullPathName() << '\n';
    if (args.size() > 1)
        return repairFile(format, *types[0], args);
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
    checkFullRepair(*first);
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
    // A crash in CI should say where it happened.
    juce::SystemStats::setApplicationCrashHandler([](void*)
    {
        std::cerr << "CRASH\n" << juce::SystemStats::getStackBacktrace() << std::endl;
        std::_Exit(3);
    });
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
