// Shared presets carry portable repair settings. Session state carries every
// plug-in parameter and the editor language, including monitoring.
#include "../plugin/Preset.h"
#include "../plugin/Processor.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
using afix::VoicePlugin;
using afix::VoiceSettings;
using afix::preset::Error;
using afix::preset::decode;
using afix::preset::encode;
using juce::String;

constexpr VoiceSettings studio { 60, 8, 0.81f, 0.62f, 0.47f, 0.27f, true, true };
constexpr VoiceSettings alternate { 50, 1, 0.0f, 1.0f, 0.01f, 0.0f, false, false };

void check(bool ok, const std::string& reason)
{
    if (!ok)
        throw std::runtime_error(reason);
}

void expectSettings(const VoiceSettings& actual, const VoiceSettings& wanted, const std::string& context)
{
    const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-5f; };
    check(actual.humHz == wanted.humHz && actual.harmonics == wanted.harmonics
          && near(actual.humAmount, wanted.humAmount) && near(actual.plosive, wanted.plosive)
          && near(actual.sibilance, wanted.sibilance) && near(actual.mix, wanted.mix)
          && actual.difference == wanted.difference && actual.bypass == wanted.bypass,
          context + " changed or lost parameters");
}

String studioJson()
{
    String json;
    check(encode(studio, String::fromUTF8("  錄音室人聲  "), json) == Error::none, "Studio export failed");
    return json;
}

void checkPresets()
{
    const auto json = studioJson();
    const auto root = juce::JSON::fromString(json);
    check(root.isObject() && static_cast<int>(root["schema_version"]) == 1
          && root["name"].toString() == String::fromUTF8("錄音室人聲")
          && root.getDynamicObject()->getProperties().size() == 4, "Wrong v1 export fields");
    VoiceSettings actual = alternate;
    check(decode(json, actual) == Error::none, "Native JSON round trip failed");
    expectSettings(actual, { 60, 8, 0.81f, 0.62f, 0.47f }, "Portable preset");

    const auto readPreset = [&](const char* input, VoiceSettings expected)
    {
        actual = studio;
        check(decode(input, actual) == Error::none, std::string("Failed import: ") + input);
        expectSettings(actual, expected, input);
    };
    readPreset(R"({"name":"voice","modules":["plosive","sibilance"]})",
           { 0, 4, 1.0f, 0.65f, 0.65f });
    readPreset(R"({"name":"m","modules":["hum"],"params":{"hum":{"frequency":"50"}}})",
           { 50, 5, 0.85f });
    readPreset(R"({"name":"p","modules":["plosive"],"params":{"plosive":{"strength":0}}})", {});
    readPreset(R"({"name":"s","modules":["sibilance"],"params":{"sibilance":{"strength":100}}})",
           { 0, 4, 1.0f, 0.0f, 1.0f });

    const auto reject = [&](const String& bad, Error expected = Error::invalid)
    {
        actual = studio;
        const auto label = (bad.length() > 125 ? bad.substring(0, 60) + " ... " + bad.getLastCharacters(60) : bad)
                               .replaceCharacters("\r\n", "  ").toStdString();
        check(decode(bad, actual) == expected, "Wrong result for malformed preset: " + label);
        expectSettings(actual, studio, "Rejected preset: " + label);
    };
    reject("{");
    reject("[]");
    reject(R"({"name":"","modules":["hum"]})");
    reject(R"({"name":"  ","modules":["plosive"]})");
    reject(R"({"name":"line\nbreak","modules":["plosive"]})");
    reject(String(R"({"name":")") + String::repeatedString("a", 101) + R"(","modules":["plosive"]})");
    reject(R"({"schema_version":2,"name":"x","modules":["plosive"]})");
    reject(R"({"schema_version":true,"name":"x","modules":["plosive"]})");
    reject(R"({"name":"x","modules":[]})");
    reject(R"({"name":"x","modules":["plosive","plosive"]})");
    reject(R"({"name":"x","modules":["sibilance","speech"]})", Error::unsupportedModule);
    reject(R"({"name":"x","modules":["unknown"]})", Error::unsupportedModule);
    reject(R"({"name":"x","modules":["hum"]})", Error::autoFrequency);
    reject(R"({"name":"x","modules":["hum"],"params":{"hum":{"frequency":"auto"}}})", Error::autoFrequency);
    reject(R"({"name":"x","modules":["hum"],"params":{"hum":{"frequency":50}}})");
    reject(R"({"name":"x","modules":["hum"],"params":{"hum":{"frequency":"55"}}})");
    reject(R"({"name":"x","modules":["hum"],"params":{"hum":{"frequency":"60","harmonics":0}}})");
    reject(R"({"name":"x","modules":["hum"],"params":{"hum":{"frequency":"60","harmonics":9}}})");
    reject(R"({"name":"x","modules":["plosive"],"params":{"sibilance":{}}})");
    reject(R"({"name":"x","modules":["plosive"],"params":{"plosive":{"extra":1}}})");
    for (const char* strength : { "-1", "101", "false", "42.5", "\"65\"", "null" })
        reject(String(R"({"name":"x","modules":["plosive"],"params":{"plosive":{"strength":)") + strength + "}}}");
    reject(json + String::repeatedString(" ", 65536));
    reject(json + "garbage");
    // Native import is called from a DAW. Bound recursive JSON parsing even for unknown metadata.
    reject(String(R"({"name":"x","modules":["sibilance"],"extra":)") + String::repeatedString("[", 26)
           + "0" + String::repeatedString("]", 26) + "}");
    readPreset(R"({"name":"A \"{test}\" [mix]","modules":["plosive"]})", { 0, 4, 1, .65f });

    juce::MemoryBlock bytes;
    using afix::preset::decodeBytes;
    actual = alternate;
    check(decodeBytes(bytes, actual) == Error::invalid, "Empty file");
    bytes.append("\xef\xbb\xbf", 3);
    bytes.append(json.toRawUTF8(), json.getNumBytesAsUTF8());
    check(decodeBytes(bytes, actual) == Error::none, "UTF-8 BOM import");
    expectSettings(actual, { 60, 8, .81f, .62f, .47f }, "UTF-8 file");
    actual = alternate;
    bytes.append("\0extra", 6);
    check(decodeBytes(bytes, actual) == Error::invalid, "NUL truncated the preset");
    expectSettings(actual, alternate, "Embedded NUL");
    juce::MemoryBlock badEncoding { "\xc0\xff", 2 };
    check(decodeBytes(badEncoding, actual) == Error::invalid, "Invalid UTF-8 accepted");
    expectSettings(actual, alternate, "Invalid encoding");

    const auto rejectExport = [](const VoiceSettings& settings, const String& name, Error expected)
    {
        String output = "original";
        check(encode(settings, name, output) == expected && output == "original",
              "Invalid export accepted or destination changed: " + name.toStdString());
    };
    rejectExport({}, "dry", Error::noRepair);
    rejectExport(studio, "   ", Error::invalid);
    rejectExport(studio, String::repeatedString("a", 101), Error::invalid);
    auto bad = studio;
    bad.humHz = 55;
    rejectExport(bad, "55 Hz", Error::invalid);
    bad = studio;
    bad.harmonics = 9;
    rejectExport(bad, "9 harmonics", Error::invalid);
    for (auto field : { &VoiceSettings::humAmount, &VoiceSettings::plosive,
                        &VoiceSettings::sibilance, &VoiceSettings::mix })
        for (float value : { -0.01f, 1.01f, std::numeric_limits<float>::infinity(),
                             std::numeric_limits<float>::quiet_NaN() })
        {
            bad = studio;
            bad.*field = value;
            rejectExport(bad, "invalid level", Error::invalid);
        }
}

void checkState()
{
    VoicePlugin source, destination;
    check(source.getParameters().size() == 25, "Expected eight live and seventeen full repair parameters");
    juce::MemoryBlock saved;
    const auto restore = [&](const juce::MemoryBlock& data)
    {
        destination.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
    };
    for (auto settings : { alternate, VoiceSettings{}, studio })
    {
        const bool chinese = settings.humHz != 0;
        source.applySettings(settings);
        source.setChinese(chinese);
        source.getStateInformation(saved);
        check(saved.getSize() > 0, "Empty session");
        destination.applySettings(chinese ? VoiceSettings{} : studio);
        destination.setChinese(!chinese);
        restore(saved);
        expectSettings(destination.settings(), settings, "Restored session");
        check(destination.usesChinese() == chinese, "Session lost editor language");
    }

    // Mutate a different, valid session so any partial update is observable.
    destination.applySettings(alternate);
    destination.setChinese(false);
    const auto intact = [&](const std::string& label)
    {
        expectSettings(destination.settings(), alternate, label);
        check(!destination.usesChinese(), label + " changed editor language");
    };
    destination.setStateInformation(nullptr, 0);
    intact("Empty state");
    destination.setStateInformation("corrupt!", 8);
    intact("Random bytes");
    destination.setStateInformation(saved.getData(), static_cast<int>(saved.getSize() / 2));
    intact("Truncated state");
    auto oversized = saved;
    oversized.setSize(65537, true);
    restore(oversized);
    intact("Oversized state");

    const auto original = juce::AudioProcessor::getXmlFromBinary(saved.getData(), static_cast<int>(saved.getSize()));
    check(original != nullptr, "Invalid session XML");
    const auto mutate = [&](auto edit)
    {
        juce::XmlElement xml(*original);
        edit(xml);
        juce::MemoryBlock data;
        juce::AudioProcessor::copyXmlToBinary(xml, data);
        restore(data);
    };
    const auto parameter = [](juce::XmlElement& xml, const char* id)
    {
        auto* node = xml.getChildByAttribute("id", id);
        check(node != nullptr, std::string("Missing expected session field: ") + id);
        return node;
    };
    mutate([](auto& xml) { xml.setTagName("OtherPlugin"); });
    intact("Wrong state type");
    mutate([&](auto& xml) { xml.removeChildElement(parameter(xml, "mix"), true); });
    intact("Missing parameter");
    mutate([&](auto& xml) { parameter(xml, "mix")->setAttribute("id", "plosive"); });
    intact("Duplicate parameter");
    for (const char* schema : { "2", "1junk" })
    {
        mutate([&](auto& xml) { xml.setAttribute("schema", schema); });
        intact(std::string("Invalid schema ") + schema);
    }
    mutate([](auto& xml) { xml.setAttribute("chinese", "2"); });
    intact("Invalid language");
    const auto reject = [&](const char* id, const char* value)
    {
        mutate([&](auto& xml) { parameter(xml, id)->setAttribute("value", value); });
        intact(std::string("Invalid ") + id + " = " + value);
    };
    for (const char* value : { "", "not-a-number", "NaN", "-0.01", "1.01", "0.5junk" })
        reject("mix", value);
    reject("mains", "1.5");
    reject("harmonics", "2.5");
    reject("difference", "0.5");
    reject("bypass", "0.5");

    // Full repair settings travel with the session. A capture switch never does.
    afix::core::ChainSettings chain;
    chain.declip = chain.hum = chain.mouth = chain.sibilance = true;
    chain.humParams.frequency = "60";
    chain.humParams.harmonics = 7;
    chain.humParams.strength = 40;
    chain.mouthStrength = 33;
    chain.sibilanceStrength = 100;
    source.applyFullSettings(chain);
    source.parameters.getParameter("full")->setValueNotifyingHost(1.0f);
    source.parameters.getParameter("capture")->setValueNotifyingHost(1.0f);
    source.getStateInformation(saved);
    restore(saved);
    const auto got = destination.fullSettings();
    check(destination.fullMode() && got.declip && !got.glitch && got.hum && got.mouth && !got.plosive && got.sibilance
              && got.humParams.frequency == "60" && got.humParams.harmonics == 7 && got.humParams.strength == 40
              && got.mouthStrength == 33 && got.sibilanceStrength == 100,
          "Session lost full repair settings");
    check(destination.parameters.getParameter("capture")->getValue() == 0.0f, "Session reopened mid-capture");
    source.parameters.getParameter("capture")->setValueNotifyingHost(0.0f);
    source.applyFullSettings({});
    source.parameters.getParameter("full")->setValueNotifyingHost(0.0f);

    // A 0.1.0 session holds only the eight live parameters.
    destination.applySettings(alternate);
    mutate([&](auto& xml)
    {
        for (const char* id : { "full", "capture", "progress", "status", "fullDeclip", "fullGlitch", "fullHum",
                                "fullHarmonics", "fullHumAmount", "fullMouth", "fullPlosive", "fullSibilance", "fullSpeech",
                                "fullPadBefore", "fullPadAfter", "fullMinGap", "fullDenoise" })
            xml.removeChildElement(parameter(xml, id), true);
        xml.removeChildElement(xml.getChildByName("Studio"), true);
    });
    expectSettings(destination.settings(), studio, "0.1.0 session");
    check(!destination.fullMode() && !destination.fullSettings().declip, "0.1.0 session should open in live mode");

    destination.applySettings(alternate);
    destination.setChinese(false);
    reject("fullHum", "4");
    reject("fullMouth", "1.5");
    reject("fullDeclip", "0.5");
    mutate([](auto& xml) { xml.getChildByName("Studio")->setAttribute("take", "..\\..\\evil"); });
    intact("Take id with path characters");
    mutate([](auto& xml) { xml.createNewChildElement("PARAM")->setAttribute("id", "unknown"); });
    intact("Unknown parameter");

    // Legacy v1 projects predate localisation.
    destination.setChinese(true);
    mutate([](auto& xml) { xml.removeAttribute("chinese"); });
    expectSettings(destination.settings(), studio, "Legacy session");
    check(!destination.usesChinese(), "Legacy session should default to English");
}

// Full mode exchanges whole chains with the offline app.
void checkChains()
{
    using afix::core::ChainSettings;
    ChainSettings chain;
    chain.declip = chain.glitch = chain.hum = chain.mouth = chain.denoise = chain.speech = true;
    chain.humParams = { "auto", 3, 70 };
    chain.mouthStrength = 40;
    chain.speechParams = { "high", 20, 250, 1500 };
    String json;
    check(afix::preset::encodeChain(chain, "Everything", json) == Error::none, "Chain export");
    ChainSettings back;
    check(afix::preset::decodeChain(json, back) == Error::none, "Chain import");
    check(json.indexOf("\"mouth\"") > 0 && json.indexOf("\"mouth\"") < json.indexOf("\"denoise\"")
          && json.indexOf("\"denoise\"") < json.indexOf("\"speech\""), "Chain export keeps the app's module order");
    check(back.declip && back.glitch && back.hum && back.mouth && !back.plosive && !back.sibilance && back.speech && back.denoise
          && back.humParams.frequency == "auto" && back.humParams.harmonics == 3 && back.humParams.strength == 70
          && back.mouthStrength == 40 && back.speechParams.sensitivity == "high" && back.speechParams.padBeforeMs == 20
          && back.speechParams.padAfterMs == 250 && back.speechParams.minGapMs == 1500, "Chain round trip");
    check(afix::preset::decodeChain(String(R"({"name":"x","modules":["speech"]})"), back) == Error::none
          && back.speech && back.speechParams.sensitivity == "mid" && back.speechParams.padBeforeMs == 50
          && back.speechParams.padAfterMs == 100 && back.speechParams.minGapMs == 300, "Speech defaults");
    const auto refuse = [&](const char* text, Error expected)
    {
        ChainSettings untouched;
        untouched.plosive = true;
        check(afix::preset::decodeChain(String(text), untouched) == expected && untouched.plosive && !untouched.speech,
              std::string("Chain preset should be refused: ") + text);
    };
    refuse(R"({"name":"x","modules":["separate"]})", Error::unsupportedModule);
    refuse(R"({"name":"x","modules":["denoise"],"params":{"denoise":{"strength":50}}})", Error::invalid);
    refuse(R"({"name":"x","modules":["speech"],"params":{"speech":{"sensitivity":"max"}}})", Error::invalid);
    refuse(R"({"name":"x","modules":["speech"],"params":{"speech":{"pad_before_ms":1001}}})", Error::invalid);
    refuse(R"({"name":"x","modules":["speech"],"params":{"speech":{"min_gap_ms":2.5}}})", Error::invalid);
    refuse(R"({"name":"x","modules":["speech"],"params":{"speech":{"strength":50}}})", Error::invalid);
    refuse(R"({"name":"x","modules":["declip"],"params":{"declip":{"strength":50}}})", Error::invalid);

    // The values reach the parameters and come back unchanged.
    VoicePlugin voice;
    voice.applyFullSettings(chain);
    const auto applied = voice.fullSettings();
    check(applied.speech && applied.speechParams.sensitivity == "high" && applied.speechParams.padBeforeMs == 20
          && applied.speechParams.padAfterMs == 250 && applied.speechParams.minGapMs == 1500 && applied.declip
          && applied.glitch && applied.denoise && applied.humParams.harmonics == 3, "Chain settings through the parameters");
}

void checkComparison()
{
    VoicePlugin source, restored;
    source.applySettings(studio);
    check(!source.usingB(), "New instance should start on A");
    source.copyToOther();
    source.selectB(true);
    expectSettings(source.settings(), studio, "Copy A to B");

    source.applySettings(alternate);
    source.selectB(true);
    expectSettings(source.settings(), alternate, "Re-select B");
    auto fromA = studio;
    fromA.bypass = fromA.difference = false;
    source.selectB(false);
    expectSettings(source.settings(), fromA, "Compare without changing monitoring");
    source.selectB(true);
    expectSettings(source.settings(), alternate, "Return to B");
    juce::MemoryBlock bytes;
    source.getStateInformation(bytes);
    restored.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    check(restored.usingB(), "Active comparison lost in session");
    expectSettings(restored.settings(), alternate, "Restored B");
    restored.selectB(false);
    expectSettings(restored.settings(), fromA, "Inactive A lost in session");
    restored.applySettings(studio);
    restored.selectB(true);
    auto monitored = alternate;
    monitored.bypass = monitored.difference = true;
    expectSettings(restored.settings(), monitored, "Preserve monitoring");
    restored.copyToOther();
    restored.selectB(false);
    expectSettings(restored.settings(), monitored, "Copy B to A");

    const auto xml = juce::AudioProcessor::getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize()));
    check(xml != nullptr && xml->getChildByName("Comparison") != nullptr, "Missing backup state");
    auto* backup = xml->getChildByName("Comparison");
    backup->setAttribute("harmonics", 0);
    juce::AudioProcessor::copyXmlToBinary(*xml, bytes);
    restored.applySettings(studio);
    restored.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    expectSettings(restored.settings(), studio, "Rejected backup");
    check(!restored.usingB(), "Corrupt backup changed active state");
    xml->removeChildElement(backup, true);
    juce::AudioProcessor::copyXmlToBinary(*xml, bytes);
    restored.setStateInformation(bytes.getData(), static_cast<int>(bytes.getSize()));
    expectSettings(restored.settings(), alternate, "Single-slot v1 session");
    check(!restored.usingB(), "A single-slot session should open on A");
    restored.selectB(true);
    expectSettings(restored.settings(), {}, "Single-slot session stale B");
}

// One independent native fixture followed by one result per Python JSON line.
// This runs the production codec in both directions without a second JUCE build.
void exchange()
{
    const auto write = [](const String& json)
    {
        std::cout << juce::JSON::toString(juce::JSON::fromString(json), true).toRawUTF8() << '\n';
    };
    write(studioJson());
    for (std::string line; std::getline(std::cin, line);)
    {
        const auto input = String::fromUTF8(line.c_str());
        VoiceSettings settings;
        const auto result = decode(input, settings);
        if (result == Error::none)
        {
            String json;
            check(encode(settings, juce::JSON::fromString(input)["name"].toString(), json) == Error::none,
                  "Could not re-export Python preset");
            write(json);
        }
        else
        {
            const char* reason = result == Error::unsupportedModule ? "unsupportedModule"
                               : result == Error::autoFrequency ? "autoFrequency" : "invalid";
            std::cout << "{\"error\":\"" << reason << "\"}\n";
        }
    }
}
} // namespace

int runPresetTests(const juce::StringArray& args)
{
    if (args.size() == 2 && args[1] == "--exchange")
    {
        exchange();
        return 0;
    }
    check(args.size() == 1, "Usage: afix_editor_snapshot --preset-tests [--exchange]");
    checkPresets();
    checkState();
    checkChains();
    checkComparison();
    std::cout << "PASS shared presets and DAW session state\n";
    return 0;
}
