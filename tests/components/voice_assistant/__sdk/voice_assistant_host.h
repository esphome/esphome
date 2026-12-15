#pragma once

// Stands in for voice_assistant.h in the host build, see __init__.py. The header holds pointers to two classes
// that only an ESP32 build declares, and the api sources include it.
namespace esphome::audio {
class RingBufferAudioSource;
}  // namespace esphome::audio
namespace esphome::ring_buffer {
class RingBuffer;
}  // namespace esphome::ring_buffer

#include "esphome/components/voice_assistant/voice_assistant.h.inc"
