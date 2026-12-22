#include "Preset.h"

#include <cmath>
#include <cstring>

namespace afix::preset {
namespace {
using namespace juce;

bool validName(const String& name)
{
    if (name.trim().isEmpty() || name.length() > 100)
        return false;
    for (auto p = name.getCharPointer(); !p.isEmpty();)
        if (p.getAndAdvance() < 32)
            return false;
    return true;
}

// JUCE parses a prefix of a string. Require a single complete object before
// handing it to the JSON parser, even when a name contains escaped quotes.
bool singleObject(const String& input)
{
    const auto data = input.trim();
    if (!data.startsWithChar('{'))
        return false;
    int depth = 0;
    bool quoted = false, escaped = false;
    for (auto p = data.getCharPointer(); !p.isEmpty();)
    {
        const auto c = p.getAndAdvance();
        if (escaped)
            escaped = false;
        else if (quoted && c == '\\')
            escaped = true;
        else if (c == '"')
            quoted = !quoted;
        else if (!quoted && (c == '{' || c == '['))
        {
            // Legitimate v1 presets need only three levels. Bound the recursive JUCE parser.
            if (++depth > 16)
                return false;
        }
        else if (!quoted && (c == '}' || c == ']') && --depth == 0)
            return c == '}' && p.isEmpty();
    }
    return false;
}

bool integer(const var& value, int low, int high)
{
    if (!value.isInt() && !value.isInt64())
        return false;
    const auto n = static_cast<int64>(value);
    return n >= low && n <= high;
}

var object()
{
    return var(new DynamicObject());
}

int percent(float amount)
{
    return roundToInt(jlimit(0.0f, 1.0f, amount) * 100.0f);
}
}

namespace {
bool textOf(const juce::MemoryBlock& bytes, juce::String& text)
{
    if (bytes.getSize() == 0 || bytes.getSize() > maxBytes)
        return false;
    const auto* start = static_cast<const char*>(bytes.getData());
    auto count = static_cast<int>(bytes.getSize());
    if (std::memchr(start, 0, bytes.getSize()) != nullptr || !juce::CharPointer_UTF8::isValidString(start, count))
        return false;
    if (count >= 3 && std::memcmp(start, "\xef\xbb\xbf", 3) == 0)
    {
        start += 3;
        count -= 3;
    }
    text = juce::String::fromUTF8(start, count);
    return true;
}
}

Error decodeBytes(const juce::MemoryBlock& bytes, VoiceSettings& destination)
{
    juce::String text;
    return textOf(bytes, text) ? decode(text, destination) : Error::invalid;
}

Error decodeChain(const juce::MemoryBlock& bytes, core::ChainSettings& destination)
{
    juce::String text;
    return textOf(bytes, text) ? decodeChain(text, destination) : Error::invalid;
}

Error decodeChain(const juce::String& json, core::ChainSettings& destination)
{
    juce::var root;
    if (json.getNumBytesAsUTF8() > maxBytes || !singleObject(json)
        || juce::JSON::parse(json, root).failed()
        || !root.isObject() || !integer(root.getProperty("schema_version", 1), 1, 1)
        || !root["name"].isString() || !validName(root["name"].toString()))
        return Error::invalid;
    const auto* modules = root["modules"].getArray();
    const auto params = root.getProperty("params", object());
    if (modules == nullptr || modules->isEmpty() || !params.isObject())
        return Error::invalid;

    core::ChainSettings next;
    juce::StringArray seen;
    for (const auto& module : *modules)
    {
        if (!module.isString())
            return Error::invalid;
        const auto name = module.toString();
        if (!juce::StringArray { "declip", "glitch", "hum", "mouth", "plosive", "denoise", "sibilance", "speech" }.contains(name))
            return Error::unsupportedModule;
        if (seen.contains(name))
            return Error::invalid;
        seen.add(name);
        const auto opts = params.getProperty(name, object());
        if (!opts.isObject())
            return Error::invalid;
        if (name == "speech")
        {
            for (const auto& item : opts.getDynamicObject()->getProperties())
                if (!juce::StringArray { "sensitivity", "pad_before_ms", "pad_after_ms", "min_gap_ms" }
                         .contains(item.name.toString()))
                    return Error::invalid;
            const auto sensitivity = opts.getProperty("sensitivity", "mid");
            const auto before = opts.getProperty("pad_before_ms", 50), after = opts.getProperty("pad_after_ms", 100);
            const auto gap = opts.getProperty("min_gap_ms", 300);
            if (!sensitivity.isString() || !juce::StringArray { "low", "mid", "high" }.contains(sensitivity.toString())
                || !integer(before, 0, 1000) || !integer(after, 0, 1000) || !integer(gap, 0, 2000))
                return Error::invalid;
            next.speech = true;
            next.speechParams = { sensitivity.toString().toStdString(), static_cast<int>(before),
                                  static_cast<int>(after), static_cast<int>(gap) };
            continue;
        }
        const bool levelled = name != "declip" && name != "glitch" && name != "denoise";
        for (const auto& item : opts.getDynamicObject()->getProperties())
            if (!(levelled && item.name == juce::Identifier("strength"))
                && !(name == "hum" && (item.name == juce::Identifier("frequency")
                                        || item.name == juce::Identifier("harmonics"))))
                return Error::invalid;
        const auto strength = opts.getProperty("strength", name == "hum" ? 85 : 65);
        if (!integer(strength, 0, 100))
            return Error::invalid;
        const int level = static_cast<int>(strength);
        if (name == "declip")
            next.declip = true;
        else if (name == "glitch")
            next.glitch = true;
        else if (name == "denoise")
            next.denoise = true;
        else if (name == "hum")
        {
            const auto hz = opts.getProperty("frequency", "auto");
            const auto harmonics = opts.getProperty("harmonics", 5);
            if (!hz.isString() || !juce::StringArray { "auto", "50", "60" }.contains(hz.toString())
                || !integer(harmonics, 1, 8))
                return Error::invalid;
            // A level of zero changes nothing, and the plug-in shows it as off.
            next.hum = level > 0;
            next.humParams.frequency = hz.toString().toStdString();
            next.humParams.harmonics = static_cast<int>(harmonics);
            next.humParams.strength = level;
        }
        else if (name == "mouth")
            next.mouth = (next.mouthStrength = level) > 0;
        else if (name == "plosive")
            next.plosive = (next.plosiveStrength = level) > 0;
        else
            next.sibilance = (next.sibilanceStrength = level) > 0;
    }
    for (const auto& item : params.getDynamicObject()->getProperties())
        if (!seen.contains(item.name.toString()))
            return Error::invalid;
    destination = next;
    return Error::none;
}

Error encodeChain(const core::ChainSettings& settings, juce::String name, juce::String& json)
{
    name = name.trim();
    const auto level = [](int v) { return v >= 0 && v <= 100; };
    if (!validName(name) || settings.humParams.harmonics < 1 || settings.humParams.harmonics > 8
        || !level(settings.humParams.strength) || !level(settings.mouthStrength)
        || !level(settings.plosiveStrength) || !level(settings.sibilanceStrength)
        || !juce::StringArray { "auto", "50", "60" }.contains(juce::String(settings.humParams.frequency))
        || !juce::StringArray { "low", "mid", "high" }.contains(juce::String(settings.speechParams.sensitivity))
        || settings.speechParams.padBeforeMs < 0 || settings.speechParams.padBeforeMs > 1000
        || settings.speechParams.padAfterMs < 0 || settings.speechParams.padAfterMs > 1000
        || settings.speechParams.minGapMs < 0 || settings.speechParams.minGapMs > 2000)
        return Error::invalid;
    juce::Array<juce::var> modules;
    auto params = object();
    const auto add = [&](const char* id, int strength)
    {
        auto opts = object();
        if (strength >= 0)
            opts.getDynamicObject()->setProperty("strength", strength);
        if (juce::String(id) == "hum")
        {
            opts.getDynamicObject()->setProperty("frequency", juce::String(settings.humParams.frequency));
            opts.getDynamicObject()->setProperty("harmonics", settings.humParams.harmonics);
        }
        modules.add(juce::var(id));
        params.getDynamicObject()->setProperty(id, opts);
    };
    // The offline app's own order.
    if (settings.declip) add("declip", -1);
    if (settings.glitch) add("glitch", -1);
    if (settings.hum) add("hum", settings.humParams.strength);
    if (settings.mouth) add("mouth", settings.mouthStrength);
    if (settings.plosive) add("plosive", settings.plosiveStrength);
    if (settings.denoise) add("denoise", -1);
    if (settings.sibilance) add("sibilance", settings.sibilanceStrength);
    if (settings.speech)
    {
        auto opts = object();
        opts.getDynamicObject()->setProperty("sensitivity", juce::String(settings.speechParams.sensitivity));
        opts.getDynamicObject()->setProperty("pad_before_ms", settings.speechParams.padBeforeMs);
        opts.getDynamicObject()->setProperty("pad_after_ms", settings.speechParams.padAfterMs);
        opts.getDynamicObject()->setProperty("min_gap_ms", settings.speechParams.minGapMs);
        modules.add(juce::var("speech"));
        params.getDynamicObject()->setProperty("speech", opts);
    }
    if (modules.isEmpty())
        return Error::noRepair;
    auto root = object();
    root.getDynamicObject()->setProperty("schema_version", 1);
    root.getDynamicObject()->setProperty("name", name);
    root.getDynamicObject()->setProperty("modules", modules);
    root.getDynamicObject()->setProperty("params", params);
    json = juce::JSON::toString(root, false) + "\n";
    return Error::none;
}

Error decode(const juce::String& json, VoiceSettings& destination)
{
    juce::var root;
    if (json.getNumBytesAsUTF8() > maxBytes || !singleObject(json)
        || juce::JSON::parse(json, root).failed()
        || !root.isObject() || !integer(root.getProperty("schema_version", 1), 1, 1)
        || !root["name"].isString() || !validName(root["name"].toString()))
        return Error::invalid;

    const auto* modules = root["modules"].getArray();
    const auto params = root.getProperty("params", object());
    if (modules == nullptr || modules->isEmpty() || !params.isObject())
        return Error::invalid;

    // Keep the import atomic. An offline-only step or an unrecognised field
    // must not silently disappear from a shared preset.
    VoiceSettings next;
    juce::StringArray seen;
    for (const auto& module : *modules)
    {
        if (!module.isString())
            return Error::invalid;
        const auto name = module.toString();
        if (name != "hum" && name != "plosive" && name != "sibilance")
            return Error::unsupportedModule;
        if (seen.contains(name))
            return Error::invalid;
        seen.add(name);
        const auto opts = params.getProperty(name, object());
        if (!opts.isObject())
            return Error::invalid;
        for (const auto& item : opts.getDynamicObject()->getProperties())
            if (item.name != juce::Identifier("strength")
                && !(name == "hum" && (item.name == juce::Identifier("frequency")
                                        || item.name == juce::Identifier("harmonics"))))
                return Error::invalid;

        const auto strength = opts.getProperty("strength", name == "hum" ? 85 : 65);
        if (!integer(strength, 0, 100))
            return Error::invalid;
        const float amount = static_cast<float>(strength) / 100.0f;
        if (name == "hum")
        {
            const auto hz = opts.getProperty("frequency", "auto");
            const auto harmonics = opts.getProperty("harmonics", 5);
            if (hz.isString() && hz.toString() == "auto")
                return Error::autoFrequency;
            if (!hz.isString() || (hz.toString() != "50" && hz.toString() != "60")
                || !integer(harmonics, 1, 8))
                return Error::invalid;
            next.humHz = hz.toString().getIntValue();
            next.harmonics = static_cast<int>(harmonics);
            next.humAmount = amount;
        }
        else if (name == "plosive")
            next.plosive = amount;
        else
            next.sibilance = amount;
    }

    for (const auto& item : params.getDynamicObject()->getProperties())
        if (!seen.contains(item.name.toString()))
            return Error::invalid;

    destination = next;
    return Error::none;
}

Error encode(const VoiceSettings& settings, juce::String name, juce::String& json)
{
    name = name.trim();
    if (!validName(name) || (settings.humHz != 0 && settings.humHz != 50 && settings.humHz != 60)
        || settings.harmonics < 1 || settings.harmonics > 8)
        return Error::invalid;
    for (const auto amount : { settings.humAmount, settings.plosive, settings.sibilance, settings.mix })
        if (!std::isfinite(amount) || amount < 0.0f || amount > 1.0f)
            return Error::invalid;
    juce::Array<juce::var> modules;
    auto params = object();
    const auto add = [&](const char* id, float amount)
    {
        auto opts = object();
        opts.getDynamicObject()->setProperty("strength", percent(amount));
        if (juce::String(id) == "hum")
        {
            opts.getDynamicObject()->setProperty("frequency", juce::String(settings.humHz));
            opts.getDynamicObject()->setProperty("harmonics", settings.harmonics);
        }
        modules.add(juce::var(id));
        params.getDynamicObject()->setProperty(id, opts);
    };

    if (settings.humHz != 0)
        add("hum", settings.humAmount);
    if (percent(settings.plosive) > 0)
        add("plosive", settings.plosive);
    if (percent(settings.sibilance) > 0)
        add("sibilance", settings.sibilance);
    if (modules.isEmpty())
        return Error::noRepair;

    auto root = object();
    root.getDynamicObject()->setProperty("schema_version", 1);
    root.getDynamicObject()->setProperty("name", name);
    root.getDynamicObject()->setProperty("modules", modules);
    root.getDynamicObject()->setProperty("params", params);
    json = juce::JSON::toString(root, false) + "\n";
    return Error::none;
}
} // namespace afix::preset
