#pragma once
#include "Processor.h"

namespace afix {
juce::AudioProcessorEditor* makeVoiceEditor(VoicePlugin&);
}
