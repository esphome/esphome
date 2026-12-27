#include "tuya.h"
#include <cstring>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::tuya {

ESPHOME_LOG_TAG(TAG, "tuya");

void Tuya::dump_datapoints_() {
  for (auto &info : this->datapoints_) {
    if (info.type == TuyaDatapointType::RAW) {
      char hex_buf[format_hex_pretty_size(MAX_DATAPOINT_LOG_BYTES)];
      ESP_LOGCONFIG(TAG, "  Datapoint %u: raw (value: %s)", info.id,
                    format_hex_pretty_to(hex_buf, info.value_raw.data(), info.value_raw.size()));
    } else if (info.type == TuyaDatapointType::BOOLEAN) {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: switch (value: %s)", info.id, ONOFF(info.value_bool));
    } else if (info.type == TuyaDatapointType::INTEGER) {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: int value (value: %d)", info.id, info.value_int);
    } else if (info.type == TuyaDatapointType::STRING) {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: string value (value: %s)", info.id, info.value_string.c_str());
    } else if (info.type == TuyaDatapointType::ENUM) {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: enum (value: %d)", info.id, info.value_enum);
    } else if (info.type == TuyaDatapointType::BITMASK) {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: bitmask (value: %" PRIx32 ")", info.id, info.value_bitmask);
    } else {
      ESP_LOGCONFIG(TAG, "  Datapoint %u: unknown", info.id);
    }
  }
}

void Tuya::handle_datapoint_(const TuyaDatapoint &datapoint, bool republish) {
  // drop update if datapoint is in ignore_mcu_datapoint_update list
  for (auto i : this->ignore_mcu_update_on_datapoints_) {
    if (datapoint.id == i) {
      ESP_LOGV(TAG, "Datapoint %u found in ignore_mcu_update_on_datapoints list, dropping MCU update", datapoint.id);
      return;
    }
  }

  // Update internal datapoints; a republished one is the stored one
  bool found = republish;
  for (auto &other : this->datapoints_) {
    if (found)
      break;
    if (other.id == datapoint.id) {
      other = datapoint;
      found = true;
    }
  }
  if (!found) {
    this->datapoints_.push_back(datapoint);
  }

  // Run through listeners
  for (auto &listener : this->listeners_) {
    if (listener.datapoint_id == datapoint.id && !(republish && listener.reported_only))
      listener.on_datapoint.call(datapoint);
  }
}

void Tuya::set_raw_datapoint_value(uint8_t datapoint_id, const std::vector<uint8_t> &value) {
  this->set_raw_datapoint_value_(datapoint_id, value, false);
}

void Tuya::set_boolean_datapoint_value(uint8_t datapoint_id, bool value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::BOOLEAN, value, 1, false);
}

void Tuya::set_integer_datapoint_value(uint8_t datapoint_id, uint32_t value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::INTEGER, value, 4, false);
}

void Tuya::set_string_datapoint_value(uint8_t datapoint_id, const std::string &value) {
  this->set_string_datapoint_value_(datapoint_id, value.c_str(), value.size(), false);
}

void Tuya::set_string_datapoint_value(uint8_t datapoint_id, const char *value) {
  this->set_string_datapoint_value_(datapoint_id, value, strlen(value), false);
}

void Tuya::set_enum_datapoint_value(uint8_t datapoint_id, uint8_t value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::ENUM, value, 1, false);
}

void Tuya::set_bitmask_datapoint_value(uint8_t datapoint_id, uint32_t value, uint8_t length) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::BITMASK, value, length, false);
}

void Tuya::force_set_raw_datapoint_value(uint8_t datapoint_id, const std::vector<uint8_t> &value) {
  this->set_raw_datapoint_value_(datapoint_id, value, true);
}

void Tuya::force_set_boolean_datapoint_value(uint8_t datapoint_id, bool value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::BOOLEAN, value, 1, true);
}

void Tuya::force_set_integer_datapoint_value(uint8_t datapoint_id, uint32_t value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::INTEGER, value, 4, true);
}

void Tuya::force_set_string_datapoint_value(uint8_t datapoint_id, const std::string &value) {
  this->set_string_datapoint_value_(datapoint_id, value.c_str(), value.size(), true);
}

void Tuya::force_set_string_datapoint_value(uint8_t datapoint_id, const char *value) {
  this->set_string_datapoint_value_(datapoint_id, value, strlen(value), true);
}

void Tuya::force_set_enum_datapoint_value(uint8_t datapoint_id, uint8_t value) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::ENUM, value, 1, true);
}

void Tuya::force_set_bitmask_datapoint_value(uint8_t datapoint_id, uint32_t value, uint8_t length) {
  this->set_numeric_datapoint_value_(datapoint_id, TuyaDatapointType::BITMASK, value, length, true);
}

const TuyaDatapoint *Tuya::get_datapoint_(uint8_t datapoint_id) const {
  for (const auto &datapoint : this->datapoints_) {
    if (datapoint.id == datapoint_id)
      return &datapoint;
  }
  return nullptr;
}

void Tuya::set_numeric_datapoint_value_(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint32_t value,
                                        uint8_t length, bool forced) {
  ESP_LOGD(TAG, "Setting datapoint %u to %" PRIu32, datapoint_id, value);
  const TuyaDatapoint *datapoint = this->get_datapoint_(datapoint_id);
  if (datapoint == nullptr) {
    ESP_LOGW(TAG, "Setting unknown datapoint %u", datapoint_id);
  } else if (datapoint->type != datapoint_type) {
    ESP_LOGE(TAG, "Attempt to set datapoint %u with incorrect type", datapoint_id);
    return;
  } else if (!forced && datapoint->value_uint == value && !this->datapoint_write_waits(datapoint_id)) {
    ESP_LOGV(TAG, "Not sending unchanged value");
    return;
  }

  uint8_t data[4];
  switch (length) {
    case 4:
      put_be32(data, value);
      break;
    case 2:
      put_be16(data, value);
      break;
    case 1:
      data[0] = value;
      break;
    default:
      ESP_LOGE(TAG, "Unexpected datapoint length %u", length);
      return;
  }
  this->send_datapoint_write(datapoint_id, datapoint_type, data, length, forced);
  this->log_unknown_datapoint_(datapoint_id);
}

void Tuya::set_raw_datapoint_value_(uint8_t datapoint_id, const std::vector<uint8_t> &value, bool forced) {
  char hex_buf[format_hex_pretty_size(MAX_DATAPOINT_LOG_BYTES)];
  ESP_LOGD(TAG, "Setting datapoint %u to %s", datapoint_id, format_hex_pretty_to(hex_buf, value.data(), value.size()));
  const TuyaDatapoint *datapoint = this->get_datapoint_(datapoint_id);
  if (datapoint == nullptr) {
    ESP_LOGW(TAG, "Setting unknown datapoint %u", datapoint_id);
  } else if (datapoint->type != TuyaDatapointType::RAW) {
    ESP_LOGE(TAG, "Attempt to set datapoint %u with incorrect type", datapoint_id);
    return;
  } else if (!forced && datapoint->value_raw == value && !this->datapoint_write_waits(datapoint_id)) {
    ESP_LOGV(TAG, "Not sending unchanged value");
    return;
  }
  this->send_datapoint_write(datapoint_id, TuyaDatapointType::RAW, value.data(), value.size(), forced);
  this->log_unknown_datapoint_(datapoint_id);
}

void Tuya::set_string_datapoint_value_(uint8_t datapoint_id, const char *value, size_t len, bool forced) {
  ESP_LOGD(TAG, "Setting datapoint %u to %s", datapoint_id, value);
  const TuyaDatapoint *datapoint = this->get_datapoint_(datapoint_id);
  if (datapoint == nullptr) {
    ESP_LOGW(TAG, "Setting unknown datapoint %u", datapoint_id);
  } else if (datapoint->type != TuyaDatapointType::STRING) {
    ESP_LOGE(TAG, "Attempt to set datapoint %u with incorrect type", datapoint_id);
    return;
  } else if (!forced && datapoint->value_string.size() == len &&
             memcmp(datapoint->value_string.data(), value, len) == 0 && !this->datapoint_write_waits(datapoint_id)) {
    ESP_LOGV(TAG, "Not sending unchanged value");
    return;
  }
  this->send_datapoint_write(datapoint_id, TuyaDatapointType::STRING, reinterpret_cast<const uint8_t *>(value), len,
                             forced);
  this->log_unknown_datapoint_(datapoint_id);
}

void Tuya::register_listener_(uint8_t datapoint_id, Callback<void(const TuyaDatapoint &)> func, bool reported_only) {
  this->listeners_.push_back(TuyaDatapointListener{
      .datapoint_id = datapoint_id,
      .on_datapoint = func,
      .reported_only = reported_only,
  });

  // Run through existing datapoints
  for (auto &datapoint : this->datapoints_) {
    if (datapoint.id == datapoint_id)
      func.call(datapoint);
  }
}

void Tuya::log_unknown_datapoint_(uint8_t datapoint_id) const {
  if (this->expects_mcu_reports()) {
    ESP_LOGW(TAG, "Setting unknown datapoint %u", datapoint_id);
  } else {
    ESP_LOGV(TAG, "Setting datapoint %u without MCU report", datapoint_id);
  }
}

const TuyaDatapoint &TuyaDatapoint::expect_type(TuyaDatapointType expected) const {
  if (this->type != expected) {
    ESP_LOGW(TAG, "Tuya sensor %u expected datapoint type %#02hhX but got %#02hhX", this->id,
             static_cast<uint8_t>(expected), static_cast<uint8_t>(this->type));
  }
  return *this;
}

}  // namespace esphome::tuya
