#pragma once

// Core headers every rtttl test includes before it defines USE_ESP32 and USE_SPEAKER. No defines here: the
// test build includes every .h into one main.cpp, where they would leak into later headers.
#include "esphome/components/audio/audio.h"
#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
