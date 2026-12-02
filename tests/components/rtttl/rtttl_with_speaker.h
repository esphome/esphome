#pragma once

// Every rtttl test includes this before rtttl.h or rtttl.cpp, so Rtttl has the same layout in each of them. Speaker
// gets the USE_ESP32 layout the speaker tests build it with, since they share the test binary.
#include "esphome/components/audio/audio.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

#define USE_ESP32
#define USE_SPEAKER
#include "esphome/components/speaker/speaker.h"
