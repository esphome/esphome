#pragma once
#include <cstdint>
#include <cstddef>
#include <array>
#include <type_traits>
#include "esphome/core/hal.h"

namespace esphome::bthome {

static constexpr uint8_t BTHOME_VERSION_2 = 0x02;

struct BTHomeHeader {
  static constexpr uint8_t ENCRYPTED_FLAG = 0x01;
  // Reserved in the current BTHome v2 spec. Older firmware sets it to put the sender's MAC address,
  // least significant byte first, at the start of the (decrypted) payload.
  static constexpr uint8_t MAC_INCLUDED_FLAG = 0x02;
  // Bit 2: trigger-based device, bits 3-4: reserved, bits 5-7: BTHome version.
  static constexpr uint8_t VERSION_SHIFT = 5;

  uint8_t data;

  bool encrypted() const { return this->data & ENCRYPTED_FLAG; }
  bool mac_included() const { return this->data & MAC_INCLUDED_FLAG; }
  uint8_t version() const { return this->data >> VERSION_SHIFT; }
};

static_assert(sizeof(BTHomeHeader) == 1, "BTHomeHeader must be 1 byte");
static constexpr uint8_t BTHOME_SVC_UUID_LOW = 0xD2;   // BTHome service UUID low byte  (0xFCD2)
static constexpr uint8_t BTHOME_SVC_UUID_HIGH = 0xFC;  // BTHome service UUID high byte
// A COMMAND object is a length byte (low 5 bits: argument length), an opcode, then the arguments.
static constexpr uint8_t BTHOME_COMMAND_ARG_LENGTH_MASK = 0x1F;
static constexpr size_t BTHOME_COMMAND_HEADER_SIZE = 2;

enum class BTHomeObjectType : uint16_t {
  BTHOME_OBJECT_TYPE_ACCELERATION_MSS_E3 = 0x51,
  BTHOME_OBJECT_TYPE_ACCELERATION_MSS_I32_E6 = 0x63,
  BTHOME_OBJECT_TYPE_BATTERY_PCT = 0x01,
  BTHOME_OBJECT_TYPE_CHANNEL = 0x60,
  BTHOME_OBJECT_TYPE_CO2_PPM = 0x12,
  BTHOME_OBJECT_TYPE_CONDUCTIVITY_USCM = 0x56,
  BTHOME_OBJECT_TYPE_COUNT_U8 = 0x09,
  BTHOME_OBJECT_TYPE_COUNT_U16 = 0x3D,
  BTHOME_OBJECT_TYPE_COUNT_U32 = 0x3E,
  BTHOME_OBJECT_TYPE_COUNT_I8 = 0x59,
  BTHOME_OBJECT_TYPE_COUNT_I16 = 0x5A,
  BTHOME_OBJECT_TYPE_COUNT_I32 = 0x5B,
  BTHOME_OBJECT_TYPE_CURRENT_A_E3 = 0x43,
  BTHOME_OBJECT_TYPE_CURRENT_A_I16_E3 = 0x5D,
  BTHOME_OBJECT_TYPE_DEWPOINT_C_E2 = 0x08,
  BTHOME_OBJECT_TYPE_DIRECTION_DEG_E2 = 0x5E,
  BTHOME_OBJECT_TYPE_DISTANCE_MM = 0x40,
  BTHOME_OBJECT_TYPE_DISTANCE_M_E1 = 0x41,
  BTHOME_OBJECT_TYPE_DURATION_S_E3 = 0x42,
  BTHOME_OBJECT_TYPE_ENERGY_KWH_E3 = 0x0A,
  BTHOME_OBJECT_TYPE_ENERGY_KWH_U32_E3 = 0x4D,
  BTHOME_OBJECT_TYPE_FREQUENCY_HZ_E2 = 0x66,
  BTHOME_OBJECT_TYPE_GAS_M3_U24_E3 = 0x4B,
  BTHOME_OBJECT_TYPE_GAS_M3_U32_E3 = 0x4C,
  BTHOME_OBJECT_TYPE_GYROSCOPE_DEGS_E3 = 0x52,
  BTHOME_OBJECT_TYPE_HUMIDITY_PCT_E2 = 0x03,
  BTHOME_OBJECT_TYPE_HUMIDITY_PCT_U8 = 0x2E,
  BTHOME_OBJECT_TYPE_ILLUMINANCE_LX_E2 = 0x05,
  BTHOME_OBJECT_TYPE_LIGHT_LEVEL = 0x64,
  BTHOME_OBJECT_TYPE_MASS_KG_E2 = 0x06,
  BTHOME_OBJECT_TYPE_MASS_LB_E2 = 0x07,
  BTHOME_OBJECT_TYPE_MOISTURE_PCT_E2 = 0x14,
  BTHOME_OBJECT_TYPE_MOISTURE_PCT_U8 = 0x2F,
  BTHOME_OBJECT_TYPE_PACKET_ID = 0x00,
  BTHOME_OBJECT_TYPE_PM10_UGM3 = 0x0E,
  BTHOME_OBJECT_TYPE_PM2_5_UGM3 = 0x0D,
  BTHOME_OBJECT_TYPE_POWER_W_E2 = 0x0B,
  BTHOME_OBJECT_TYPE_POWER_W_I32_E2 = 0x5C,
  BTHOME_OBJECT_TYPE_PRECIPITATION_MM_E1 = 0x5F,
  BTHOME_OBJECT_TYPE_PRESSURE_HPA_E2 = 0x04,
  BTHOME_OBJECT_TYPE_PROGRESS_PCT = 0x67,
  BTHOME_OBJECT_TYPE_RAW = 0x54,
  BTHOME_OBJECT_TYPE_ROTATION_DEG_E1 = 0x3F,
  BTHOME_OBJECT_TYPE_ROTATIONAL_SPEED_RPM = 0x61,
  BTHOME_OBJECT_TYPE_SETTINGS_REVISION = 0x65,
  BTHOME_OBJECT_TYPE_SPEED_MS_E2 = 0x44,
  BTHOME_OBJECT_TYPE_SPEED_MS_I32_E6 = 0x62,
  BTHOME_OBJECT_TYPE_TEMPERATURE_C_E2 = 0x02,
  BTHOME_OBJECT_TYPE_TEMPERATURE_C_E1 = 0x45,
  BTHOME_OBJECT_TYPE_TEMPERATURE_C_I8 = 0x57,
  BTHOME_OBJECT_TYPE_TEMPERATURE_C_I8_0_35 = 0x58,
  BTHOME_OBJECT_TYPE_TEXT = 0x53,
  BTHOME_OBJECT_TYPE_TIMESTAMP = 0x50,
  BTHOME_OBJECT_TYPE_TVOC_UGM3 = 0x13,
  BTHOME_OBJECT_TYPE_UV_INDEX_E1 = 0x46,
  BTHOME_OBJECT_TYPE_VOLTAGE_V_E3 = 0x0C,
  BTHOME_OBJECT_TYPE_VOLTAGE_V_E1 = 0x4A,
  BTHOME_OBJECT_TYPE_VOLUME_FLOW_M3HR_E3 = 0x49,
  BTHOME_OBJECT_TYPE_VOLUME_L_E1 = 0x47,
  BTHOME_OBJECT_TYPE_VOLUME_ML = 0x48,
  BTHOME_OBJECT_TYPE_VOLUME_L_U32_E3 = 0x4E,
  BTHOME_OBJECT_TYPE_VOLUME_STORAGE_L_E3 = 0x55,
  BTHOME_OBJECT_TYPE_WATER_L_E3 = 0x4F,

  // Events:
  BTHOME_OBJECT_TYPE_BUTTON_EVENT = 0x3A,
  BTHOME_OBJECT_TYPE_COMMAND = 0x3B,
  BTHOME_OBJECT_TYPE_DIMMER_EVENT = 0x3C,

  // Device information:
  BTHOME_OBJECT_TYPE_DEVICE_TYPE_ID = 0xF0,
  BTHOME_OBJECT_TYPE_FIRMWARE_VERSION_U32 = 0xF1,
  BTHOME_OBJECT_TYPE_FIRMWARE_VERSION_U24 = 0xF2,

  // Values outside the wire-format range are derived from advertisement metadata.
  BTHOME_OBJECT_TYPE_SIGNAL_STRENGTH = 0x0100,

  // Binary sensors:

  BTHOME_OBJECT_TYPE_BATTERY_CHARGING = 0x16,
  BTHOME_OBJECT_TYPE_BATTERY_LOW = 0x15,
  BTHOME_OBJECT_TYPE_CO_DETECTED = 0x17,
  BTHOME_OBJECT_TYPE_COLD_DETECTED = 0x18,
  BTHOME_OBJECT_TYPE_CONNECTIVITY_CONNECTED = 0x19,
  BTHOME_OBJECT_TYPE_DOOR_OPEN = 0x1A,
  BTHOME_OBJECT_TYPE_GARAGE_DOOR_OPEN = 0x1B,
  BTHOME_OBJECT_TYPE_GAS_DETECTED = 0x1C,
  BTHOME_OBJECT_TYPE_GENERIC_BOOLEAN = 0x0F,
  BTHOME_OBJECT_TYPE_HEAT_DETECTED = 0x1D,
  BTHOME_OBJECT_TYPE_LIGHT_DETECTED = 0x1E,
  BTHOME_OBJECT_TYPE_LOCK_UNLOCKED = 0x1F,
  BTHOME_OBJECT_TYPE_MOISTURE_WET = 0x20,
  BTHOME_OBJECT_TYPE_MOTION_DETECTED = 0x21,
  BTHOME_OBJECT_TYPE_MOVING_ACTIVE = 0x22,
  BTHOME_OBJECT_TYPE_OCCUPANCY_DETECTED = 0x23,
  BTHOME_OBJECT_TYPE_OPENING_OPEN = 0x11,
  BTHOME_OBJECT_TYPE_PLUG_PLUGGED_IN = 0x24,
  BTHOME_OBJECT_TYPE_POWER_ON = 0x10,
  BTHOME_OBJECT_TYPE_PRESENCE_HOME = 0x25,
  BTHOME_OBJECT_TYPE_PROBLEM_DETECTED = 0x26,
  BTHOME_OBJECT_TYPE_RUNNING_ACTIVE = 0x27,
  BTHOME_OBJECT_TYPE_SAFETY_SAFE = 0x28,
  BTHOME_OBJECT_TYPE_SMOKE_DETECTED = 0x29,
  BTHOME_OBJECT_TYPE_SOUND_DETECTED = 0x2A,
  BTHOME_OBJECT_TYPE_TAMPER_ACTIVE = 0x2B,
  BTHOME_OBJECT_TYPE_VIBRATION_DETECTED = 0x2C,
  BTHOME_OBJECT_TYPE_WINDOW_OPEN = 0x2D,
};

// Scale factor applied to the raw integer value of an object; indexes BTHOME_SCALES.
enum class BTHomeScale : uint8_t {
  BTHOME_SCALE_1,
  BTHOME_SCALE_E1,
  BTHOME_SCALE_E2,
  BTHOME_SCALE_E3,
  BTHOME_SCALE_E6,
  BTHOME_SCALE_0_35,
};
alignas(4) inline constexpr float BTHOME_SCALES[] PROGMEM = {1.0f, 0.1f, 0.01f, 0.001f, 0.000001f, 0.35f};

// Wire format of one object type. A length of 0 means variable length (TEXT, RAW, COMMAND) or unknown type.
struct BTHomeObjectInfo {
  uint8_t length : 3;
  uint8_t is_signed : 1;
  uint8_t scale : 4;
};

namespace detail {

struct BTHomeObjectSpec {
  BTHomeObjectType type;
  uint8_t length;
  BTHomeScale scale;
  bool is_signed;
};

// Every object type a BTHome v2 packet can carry. Binary sensor types must be listed too:
// the decoder stops at the first object whose length it does not know.
inline constexpr BTHomeObjectSpec BTHOME_OBJECT_SPECS[] = {
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PACKET_ID, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_BATTERY_PCT, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TEMPERATURE_C_E2, 2, BTHomeScale::BTHOME_SCALE_E2, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_HUMIDITY_PCT_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PRESSURE_HPA_E2, 3, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ILLUMINANCE_LX_E2, 3, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MASS_KG_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MASS_LB_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DEWPOINT_C_E2, 2, BTHomeScale::BTHOME_SCALE_E2, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_U8, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ENERGY_KWH_E3, 3, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_POWER_W_E2, 3, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLTAGE_V_E3, 2, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PM2_5_UGM3, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PM10_UGM3, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GENERIC_BOOLEAN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_POWER_ON, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_OPENING_OPEN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CO2_PPM, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TVOC_UGM3, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MOISTURE_PCT_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_BATTERY_LOW, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_BATTERY_CHARGING, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CO_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COLD_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CONNECTIVITY_CONNECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DOOR_OPEN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GARAGE_DOOR_OPEN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GAS_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_HEAT_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_LIGHT_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_LOCK_UNLOCKED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MOISTURE_WET, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MOTION_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MOVING_ACTIVE, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_OCCUPANCY_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PLUG_PLUGGED_IN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PRESENCE_HOME, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PROBLEM_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_RUNNING_ACTIVE, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SAFETY_SAFE, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SMOKE_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SOUND_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TAMPER_ACTIVE, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VIBRATION_DETECTED, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_WINDOW_OPEN, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_HUMIDITY_PCT_U8, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_MOISTURE_PCT_U8, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_BUTTON_EVENT, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COMMAND, 0, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DIMMER_EVENT, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_U16, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_U32, 4, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ROTATION_DEG_E1, 2, BTHomeScale::BTHOME_SCALE_E1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DISTANCE_MM, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DISTANCE_M_E1, 2, BTHomeScale::BTHOME_SCALE_E1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DURATION_S_E3, 3, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CURRENT_A_E3, 2, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SPEED_MS_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TEMPERATURE_C_E1, 2, BTHomeScale::BTHOME_SCALE_E1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_UV_INDEX_E1, 1, BTHomeScale::BTHOME_SCALE_E1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLUME_L_E1, 2, BTHomeScale::BTHOME_SCALE_E1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLUME_ML, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLUME_FLOW_M3HR_E3, 2, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLTAGE_V_E1, 2, BTHomeScale::BTHOME_SCALE_E1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GAS_M3_U24_E3, 3, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GAS_M3_U32_E3, 4, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ENERGY_KWH_U32_E3, 4, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLUME_L_U32_E3, 4, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_WATER_L_E3, 4, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TIMESTAMP, 4, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ACCELERATION_MSS_E3, 2, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_GYROSCOPE_DEGS_E3, 2, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TEXT, 0, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_RAW, 0, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_VOLUME_STORAGE_L_E3, 4, BTHomeScale::BTHOME_SCALE_E3, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CONDUCTIVITY_USCM, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TEMPERATURE_C_I8, 1, BTHomeScale::BTHOME_SCALE_1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_TEMPERATURE_C_I8_0_35, 1, BTHomeScale::BTHOME_SCALE_0_35, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_I8, 1, BTHomeScale::BTHOME_SCALE_1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_I16, 2, BTHomeScale::BTHOME_SCALE_1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_COUNT_I32, 4, BTHomeScale::BTHOME_SCALE_1, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_POWER_W_I32_E2, 4, BTHomeScale::BTHOME_SCALE_E2, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CURRENT_A_I16_E3, 2, BTHomeScale::BTHOME_SCALE_E3, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_DIRECTION_DEG_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PRECIPITATION_MM_E1, 2, BTHomeScale::BTHOME_SCALE_E1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_CHANNEL, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ROTATIONAL_SPEED_RPM, 2, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SPEED_MS_I32_E6, 4, BTHomeScale::BTHOME_SCALE_E6, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_ACCELERATION_MSS_I32_E6, 4, BTHomeScale::BTHOME_SCALE_E6, true},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_LIGHT_LEVEL, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_SETTINGS_REVISION, 1, BTHomeScale::BTHOME_SCALE_1, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_FREQUENCY_HZ_E2, 2, BTHomeScale::BTHOME_SCALE_E2, false},
    {BTHomeObjectType::BTHOME_OBJECT_TYPE_PROGRESS_PCT, 1, BTHomeScale::BTHOME_SCALE_1, false},
};

inline constexpr size_t BTHOME_OBJECT_ID_COUNT =
    static_cast<size_t>(BTHomeObjectType::BTHOME_OBJECT_TYPE_PROGRESS_PCT) + 1;

constexpr std::array<BTHomeObjectInfo, BTHOME_OBJECT_ID_COUNT> make_object_info_table() {
  std::array<BTHomeObjectInfo, BTHOME_OBJECT_ID_COUNT> table{};
  for (const auto &spec : BTHOME_OBJECT_SPECS) {
    table[static_cast<size_t>(spec.type)] = {spec.length, spec.is_signed, static_cast<uint8_t>(spec.scale)};
  }
  return table;
}

}  // namespace detail

inline constexpr std::array<BTHomeObjectInfo, detail::BTHOME_OBJECT_ID_COUNT> BTHOME_OBJECT_INFO PROGMEM =
    detail::make_object_info_table();

namespace detail {
inline constexpr uint8_t UNSCALED = static_cast<uint8_t>(BTHomeScale::BTHOME_SCALE_1);
inline constexpr uint8_t UINT24_SIZE = 3;
inline constexpr unsigned UINT24_BITS = 24;
}  // namespace detail

constexpr BTHomeObjectInfo get_bthome_object_info(BTHomeObjectType type) {
  const auto id = static_cast<size_t>(type);
  if (id < BTHOME_OBJECT_INFO.size()) {
    if (std::is_constant_evaluated())
      return BTHOME_OBJECT_INFO[id];
    return progmem_load(&BTHOME_OBJECT_INFO[id]);
  }
  // Types far above the dense range are handled here so the table stays small.
  switch (type) {
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_DEVICE_TYPE_ID:
      return {sizeof(uint16_t), false, detail::UNSCALED};
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_FIRMWARE_VERSION_U32:
      return {sizeof(uint32_t), false, detail::UNSCALED};
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_FIRMWARE_VERSION_U24:
      return {detail::UINT24_SIZE, false, detail::UNSCALED};
    case BTHomeObjectType::BTHOME_OBJECT_TYPE_SIGNAL_STRENGTH:
      return {sizeof(int8_t), true, detail::UNSCALED};
    default:
      return {};
  }
}

// Returns the value byte count for a fixed-width BTHome type, or 0 for variable-length and unknown types.
constexpr size_t get_bthome_value_length(BTHomeObjectType type) { return get_bthome_object_info(type).length; }
constexpr float bthome_scaling_factor(BTHomeObjectType type) {
  const uint8_t scale = get_bthome_object_info(type).scale;
  if (std::is_constant_evaluated())
    return BTHOME_SCALES[scale];
  return progmem_load(&BTHOME_SCALES[scale]);
}
constexpr bool bthome_is_signed(BTHomeObjectType type) { return get_bthome_object_info(type).is_signed; }

static_assert(get_bthome_value_length(BTHomeObjectType::BTHOME_OBJECT_TYPE_PRESSURE_HPA_E2) == 3);
static_assert(get_bthome_value_length(BTHomeObjectType::BTHOME_OBJECT_TYPE_TEXT) == 0);
static_assert(get_bthome_value_length(BTHomeObjectType::BTHOME_OBJECT_TYPE_BUTTON_EVENT) == 1);
static_assert(get_bthome_value_length(BTHomeObjectType::BTHOME_OBJECT_TYPE_FIRMWARE_VERSION_U24) == 3);
static_assert(bthome_is_signed(BTHomeObjectType::BTHOME_OBJECT_TYPE_TEMPERATURE_C_E2));
static_assert(bthome_scaling_factor(BTHomeObjectType::BTHOME_OBJECT_TYPE_SPEED_MS_I32_E6) == 0.000001f);

}  // namespace esphome::bthome
