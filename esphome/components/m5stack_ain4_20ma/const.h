#pragma once

#include <cstdint>

namespace esphome::m5stack_ain4_20ma {

static constexpr uint8_t M5STACK_AIN4_20MA_CHANNEL_COUNT = 4;
static constexpr uint8_t M5STACK_AIN4_20MA_REG_ADC = 0x00;
static constexpr uint8_t M5STACK_AIN4_20MA_REG_CURRENT = 0x20;
static constexpr uint8_t M5STACK_AIN4_20MA_REG_CALIBRATION = 0x30;
static constexpr uint8_t M5STACK_AIN4_20MA_REG_FIRMWARE_VERSION = 0xFE;
static constexpr uint32_t M5STACK_AIN4_20MA_CALIBRATION_SETTLE_MS = 500;

}  // namespace esphome::m5stack_ain4_20ma
