#pragma once

#include <cmath>
#include <optional>

#include "daikin_madoka_protocol.h"

namespace esphome::daikin_madoka {

// Profile and bounds belong to one controller and one 0x0040 response.
// In particular, equal current temperatures do not imply linked controls.
enum class TargetProfile : uint8_t {
  TARGET_PROFILE_UNKNOWN,
  TARGET_PROFILE_LINKED,
  TARGET_PROFILE_EQUAL,
  TARGET_PROFILE_INDEPENDENT
};

struct SetpointConfig {
  TargetProfile profile{TargetProfile::TARGET_PROFILE_UNKNOWN};
  float heat_min{}, heat_max{}, cool_min{}, cool_max{};

  bool operator==(const SetpointConfig &) const = default;

  const char *description() const {
    switch (this->profile) {
      case TargetProfile::TARGET_PROFILE_LINKED:
        return "Linked (1 °C gap)";
      case TargetProfile::TARGET_PROFILE_EQUAL:
        return "Linked (equal)";
      case TargetProfile::TARGET_PROFILE_INDEPENDENT:
        return "Independent";
      default:
        return nullptr;
    }
  }

  static SetpointConfig from_reply(std::span<const uint8_t> msg, float &heat_out, float &cool_out) {
    heat_out = cool_out = NAN;
    if (!is_valid_message(msg) || message_function_id(msg) != 0x0040) {
      return {};
    }
    // Validate the entire record stream before trusting any of its settings.
    // Auxiliary tags differ between firmware versions and are ignored.
    constexpr std::array<uint8_t, 9> tags{0x30, 0x31, 0x32, 0x21, 0x20, 0xA3, 0xB3, 0xA2, 0xB2};
    std::array<float, tags.size()> fields{};
    uint16_t seen = 0;
    for (size_t pos = MESSAGE_HEADER_SIZE; pos < msg.size();) {
      if (msg.size() - pos < 2) {
        return {};
      }
      const auto tag = msg[pos++];
      const size_t size = msg[pos] == EMPTY_ARG_LENGTH ? 0 : msg[pos];
      ++pos;
      if (size > msg.size() - pos) {
        return {};
      }
      const auto *const it = std::find(tags.begin(), tags.end(), tag);
      if (it != tags.end()) {
        const auto index = static_cast<size_t>(it - tags.begin());
        const uint16_t bit = 1U << index;
        if (size != (index < 3 ? 1U : 2U)) {
          return {};
        }
        // Some controllers repeat fields in a second block. Both encodings
        // are exact in float, so a conflicting copy always invalidates the reply.
        const float value = index < 3 ? msg[pos] : decode_setpoint(msg.subspan(pos, size));
        if ((seen & bit) && fields[index] != value) {
          return {};
        }
        seen |= bit;
        fields[index] = value;
      }
      pos += size;
    }
    const auto [range, mode, gap, heat, cool, heat_min, heat_max, cool_min, cool_max] = fields;
    if (seen != (1U << tags.size()) - 1 || heat < MIN_TEMP || heat > MAX_TEMP || cool < MIN_TEMP || cool > MAX_TEMP) {
      return {};
    }
    // Report complete pairs even when this controller's rules only allow readback.
    heat_out = heat;
    cool_out = cool;
    if (range != 0) {
      return {};
    }
    SetpointConfig result;
    if (mode == 0 && gap == 1) {
      result.profile = TargetProfile::TARGET_PROFILE_LINKED;
    } else if (mode == 1 && gap == 0) {
      result.profile = TargetProfile::TARGET_PROFILE_EQUAL;
    } else if (mode == 2 && gap == 0) {
      result.profile = TargetProfile::TARGET_PROFILE_INDEPENDENT;
    } else {
      return {};
    }
    result.heat_min = heat_min;
    result.heat_max = heat_max;
    result.cool_min = cool_min;
    result.cool_max = cool_max;
    if (heat_min < MIN_TEMP || cool_min < MIN_TEMP || heat_max > MAX_TEMP || cool_max > MAX_TEMP ||
        !result.accepts(heat, cool)) {
      return {};
    }
    return result;
  }

  bool accepts(float heat, float cool) const {
    if (heat < this->heat_min || heat > this->heat_max || cool < this->cool_min || cool > this->cool_max ||
        std::floor(heat) != heat || std::floor(cool) != cool) {
      return false;
    }
    switch (this->profile) {
      case TargetProfile::TARGET_PROFILE_LINKED:
        return cool - heat == 1;
      case TargetProfile::TARGET_PROFILE_EQUAL:
        return cool == heat;
      case TargetProfile::TARGET_PROFILE_INDEPENDENT:
        // Off, Heat and Cool can remember crossed values.
        return true;
      default:
        return false;
    }
  }

  // Home Assistant sends either bound for Heat or Cool, both in Heat/Cool.
  // When a range editor sends an unchanged bound too, honor the edited end.
  QueryArgs encode(std::optional<float> low, std::optional<float> high, float heat, float cool) const {
    if ((!low && !high) || !this->accepts(heat, cool)) {
      return {};
    }
    float new_heat = low.value_or(heat);
    float new_cool = high.value_or(cool);
    const bool paired = this->profile != TargetProfile::TARGET_PROFILE_INDEPENDENT;
    if (paired) {
      const float gap = this->profile == TargetProfile::TARGET_PROFILE_LINKED ? 1.0f : 0.0f;
      if (!high || new_cool == cool) {
        new_cool = new_heat + gap;
      } else if (!low || new_heat == heat) {
        new_heat = new_cool - gap;
      }
    }
    if (!this->accepts(new_heat, new_cool)) {
      return {};
    }
    QueryArgs args;
    if (paired || high) {
      append_setpoint(args, 0x20, new_cool);
    }
    if (paired || low) {
      append_setpoint(args, 0x21, new_heat);
    }
    return args;
  }
};

}  // namespace esphome::daikin_madoka
