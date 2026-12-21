#pragma once

#include <juce_core/juce_core.h>
#include "Core.h"
#include "VoiceProcessor.h"

namespace afix::preset {

// Shared JSON v1 exchanges repair controls with the offline app. DAW session
// state (including monitoring, mix and bypass) is stored by the processor.
inline constexpr juce::int64 maxBytes = 64 * 1024;

enum class Error { none, invalid, unsupportedModule, autoFrequency, noRepair };
Error decode(const juce::String& json, VoiceSettings& destination);
Error decodeBytes(const juce::MemoryBlock&, VoiceSettings& destination);
Error encode(const VoiceSettings& settings, juce::String name, juce::String& json);

// Full repair accepts every module of the offline app that the repair core runs:
// declip, glitch, hum (with automatic frequency), mouth, plosive and sibilance.
Error decodeChain(const juce::MemoryBlock&, core::ChainSettings& destination);
Error decodeChain(const juce::String& json, core::ChainSettings& destination);
Error encodeChain(const core::ChainSettings& settings, juce::String name, juce::String& json);

} // namespace afix::preset
