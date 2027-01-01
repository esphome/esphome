#include "toptronic.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace esphome::toptronic {

ESPHOME_LOG_TAG(TAG, "toptronic");

static constexpr uint8_t RESPONSE = 0x42;
static constexpr uint8_t RESPONSE_EXT = 0x56;  // same layout + 2 header bytes before value
static constexpr uint8_t GET_REQ = 0x40;
static constexpr uint8_t SET_REQ = 0x46;
static constexpr size_t MAX_FIRST_FRAME_PAYLOAD = 6;
static constexpr uint32_t CONTINUATION_ID_MASK = 0x003FFFFF;
static constexpr uint8_t START_OF_MESSAGE_ID = 0x1F;
static constexpr size_t MIN_MESSAGE_LEN = 5;  // cmd | fg | fn | dp_hi | dp_lo
static constexpr size_t CRC_LEN = 2;
static constexpr uint16_t CRC_INIT = 0x600D;
static constexpr uint16_t CRC_POLY = 0x8408;
// Keep in sync with DEVICE_TYPES["GW"] in __init__.py: the low 6 bits carry the hub address
static constexpr uint16_t GATEWAY_DEVICE_TYPE = 1152;  // GW
// Device types are 64 apart, so the low 6 bits of a device id are its address
static constexpr uint16_t DEVICE_ADDR_MASK = 0x3F;
static_assert((GATEWAY_DEVICE_TYPE & DEVICE_ADDR_MASK) == 0, "gateway type must leave the address bits clear");

static constexpr uint16_t sender_id(uint32_t can_id) { return (can_id >> 11) & 0x7FF; }

static constexpr uint32_t build_can_id(uint16_t sender_id, uint16_t receiver_mask) {
  return (0x7Fu << 22) | (static_cast<uint32_t>(sender_id) << 11) | receiver_mask;
}

static constexpr GetRequest build_get_request(uint8_t function_group, uint8_t function_number, uint16_t datapoint) {
  return {0x01,
          GET_REQ,
          function_group,
          function_number,
          static_cast<uint8_t>(datapoint >> 8),
          static_cast<uint8_t>(datapoint)};
}

/// Writes the SET request for value into out and returns its length.
static constexpr size_t build_set_request(uint8_t function_group, uint8_t function_number, uint16_t datapoint,
                                          const uint8_t *value, size_t value_len, SetRequest &out) {
  const GetRequest header = build_get_request(function_group, function_number, datapoint);
  for (size_t i = 0; i < GET_REQUEST_LEN; i++)
    out[i] = header[i];
  out[1] = SET_REQ;
  value_len = std::min(value_len, MAX_SET_VALUE_LEN);
  for (size_t i = 0; i < value_len; i++)
    out[GET_REQUEST_LEN + i] = value[i];
  return GET_REQUEST_LEN + value_len;
}

TopTronic::TopTronic(canbus::Canbus *canbus, uint16_t device_id)
    : canbus_(canbus),
      can_id_(build_can_id(GATEWAY_DEVICE_TYPE | (device_id & DEVICE_ADDR_MASK), device_id)),
      device_id_(device_id) {
  canbus->add_frame_callback([this](const canbus::CanFrame &frame) {
    // A remote frame has no payload; the bytes passed with it are left over from an earlier frame
    if (frame.remote_transmission_request || !frame.use_extended_id || sender_id(frame.can_id) != this->device_id_)
      return;
    const uint8_t *msg;
    size_t len;
    if (this->parse_frame_(frame.data, frame.payload_length(), frame.can_id, &msg, &len))
      this->interpret_message_(msg, len);
  });
}

uint32_t TopTronicBase::get_id() const {
  return this->function_group_ + (this->function_number_ << 8) + (static_cast<uint32_t>(this->datapoint_) << 16);
}
void TopTronicBase::cache_request_data() {
  this->request_data_ = build_get_request(this->function_group_, this->function_number_, this->datapoint_);
}
void TopTronicBase::update() {
  if (this->hub_ != nullptr)
    this->hub_->send_get_(this);
}

template<typename T> T bytes_to_number(const uint8_t *data, size_t len) {
  uint64_t u = 0;
  for (size_t i = 0; i < len; i++)
    u = (u << 8) | data[i];
  return static_cast<T>(u);
}

static size_t type_width(TypeName type) {
  switch (type) {
    case TypeName::TYPE_NAME_U8:
    case TypeName::TYPE_NAME_S8:
      return 1;
    case TypeName::TYPE_NAME_U16:
    case TypeName::TYPE_NAME_S16:
      return 2;
    case TypeName::TYPE_NAME_U32:
    case TypeName::TYPE_NAME_S32:
      return 4;
    case TypeName::TYPE_NAME_S64:
      return 8;
  }
  return 1;
}

// Rounds to the nearest integer, saturating before the cast so values beyond the int64 range (including
// the legitimate S64 endpoints) cannot wrap, then clamps to the wire type.
static int64_t encode_value(float value, TypeName type) {
  int64_t v;
  if (value >= 0x1p63f) {
    v = INT64_MAX;
  } else if (value <= -0x1p63f) {
    v = INT64_MIN;
  } else {
    v = static_cast<int64_t>(llroundf(value));
  }
  switch (type) {
    case TypeName::TYPE_NAME_U8:
      return std::clamp<int64_t>(v, 0, UINT8_MAX);
    case TypeName::TYPE_NAME_U16:
      return std::clamp<int64_t>(v, 0, UINT16_MAX);
    case TypeName::TYPE_NAME_U32:
      return std::clamp<int64_t>(v, 0, UINT32_MAX);
    case TypeName::TYPE_NAME_S8:
      return std::clamp<int64_t>(v, INT8_MIN, INT8_MAX);
    case TypeName::TYPE_NAME_S16:
      return std::clamp<int64_t>(v, INT16_MIN, INT16_MAX);
    case TypeName::TYPE_NAME_S32:
      return std::clamp<int64_t>(v, INT32_MIN, INT32_MAX);
    case TypeName::TYPE_NAME_S64:
      return v;
  }
  return v;
}

// Writes an encoded value big endian into out and returns its width.
static size_t write_value(int64_t v, TypeName type, uint8_t *out) {
  const size_t width = type_width(type);
  for (size_t i = 0; i < width; i++)
    out[i] = static_cast<uint8_t>(v >> (8 * (width - 1 - i)));
  return width;
}

bool TopTronicBase::send_set_(float value, TypeName type, float *encoded) {
  const int64_t v = encode_value(value, type);
  *encoded = static_cast<float>(v);
  uint8_t bytes[MAX_SET_VALUE_LEN];
  const size_t width = write_value(v, type, bytes);
  SetRequest data{};
  const size_t len =
      build_set_request(this->function_group_, this->function_number_, this->datapoint_, bytes, width, data);
  return this->hub_ != nullptr && this->hub_->send_frames_(this->hub_->can_id_, data.data(), len);
}

float TopTronicSensor::parse_value(const uint8_t *data, size_t len) {
  switch (this->type_) {
    case TypeName::TYPE_NAME_U8:
      return (float) bytes_to_number<uint8_t>(data, len);
    case TypeName::TYPE_NAME_U16:
      return (float) bytes_to_number<uint16_t>(data, len);
    case TypeName::TYPE_NAME_U32:
      return (float) bytes_to_number<uint32_t>(data, len);
    case TypeName::TYPE_NAME_S8:
      return (float) bytes_to_number<int8_t>(data, len);
    case TypeName::TYPE_NAME_S16:
      return (float) bytes_to_number<int16_t>(data, len);
    case TypeName::TYPE_NAME_S32:
      return (float) bytes_to_number<int32_t>(data, len);
    case TypeName::TYPE_NAME_S64:
      return (float) bytes_to_number<int64_t>(data, len);
  }
  return 0.0f;
}
size_t TopTronicSensor::value_width() const { return type_width(this->type_); }

#ifdef USE_NUMBER
void TopTronicNumber::control(float value) {
  const float scaled = this->multiplier_ * value;
  float encoded;
  if (this->send_set_(scaled, this->type_, &encoded) && this->optimistic_)
    this->publish_state(encoded / this->multiplier_);
  ESP_LOGD(TAG, "[SET] %s: %f", LOG_STR_ARG(this->get_log_name()), scaled);
}
#endif
#ifdef USE_TEXT_SENSOR
const char *TopTronicTextSensor::parse_value(const uint8_t *data, size_t len) const {
  if (len == 0)
    return nullptr;
  // The option list is keyed by uint8_t, so a wider value would be truncated into an unrelated
  // option. Leading zero bytes are padding; anything else does not fit and keeps the last state.
  for (size_t i = 0; i + 1 < len; i++) {
    if (data[i] != 0) {
      ESP_LOGW(TAG, "%s: %zu byte value does not fit U8, keeping the last state", LOG_STR_ARG(this->get_log_name()),
               len);
      return nullptr;
    }
  }
  const uint8_t raw = data[len - 1];
  for (const auto &entry : this->options_) {
    const auto &option = progmem_load(&entry);
    if (option.value == raw)
      return option.text;
  }
  ESP_LOGW(TAG, "%s: unknown value %u, keeping the last state", LOG_STR_ARG(this->get_log_name()), raw);
  return nullptr;
}
#endif
#ifdef USE_SELECT
void TopTronicSelect::control(size_t index) {
  if (index >= this->values_.size())
    return;
  float encoded;
  if (this->send_set_(static_cast<float>(progmem_read_byte(&this->values_[index])), this->type_, &encoded) &&
      this->optimistic_)
    this->publish_state(index);
}
#endif

void TopTronic::add_sensor(TopTronicBase *sensor) {
  const uint32_t id = sensor->get_id();
  for (TopTronicBase *existing : this->sensors_) {
    if (existing->get_id() == id) {
      // Config validation rejects two read entities on one datapoint, so only external components get here
      ESP_LOGW(TAG, "Duplicate datapoint: '%s' replaces '%s'", LOG_STR_ARG(sensor->get_log_name()),
               LOG_STR_ARG(existing->get_log_name()));
      break;
    }
  }
  sensor->set_hub(this);
  this->sensors_.push_back(sensor);
}

void TopTronic::add_input(TopTronicBase *input) {
  const uint32_t id = input->get_id();
  for (TopTronicBase *existing : this->inputs_) {
    if (existing->get_id() == id) {
      ESP_LOGW(TAG, "Duplicate input: '%s' replaces '%s'", LOG_STR_ARG(input->get_log_name()),
               LOG_STR_ARG(existing->get_log_name()));
      break;
    }
  }
  input->set_hub(this);
  this->inputs_.push_back(input);
}

void TopTronic::register_sensor_callbacks() {
  std::sort(this->sensors_.begin(), this->sensors_.end(),
            [](const TopTronicBase *a, const TopTronicBase *b) { return a->get_id() < b->get_id(); });
  for (TopTronicBase *sensor : this->sensors_)
    sensor->cache_request_data();
}

// A request longer than one frame goes out as a start frame plus continuation frames with a CRC appended,
// the same layout parse_frame_() reassembles.
bool TopTronic::send_frames_(uint32_t can_id, const uint8_t *data, size_t len) {
  if (len <= 8)
    return this->canbus_->send_data(can_id, true, false, data, len) == canbus::ERROR_OK;
  uint8_t msg_header = (++this->msg_counter_ == 0) ? ++this->msg_counter_ : this->msg_counter_;
  // Drop the single-frame header byte, append the CRC
  uint8_t msg[MAX_SET_REQUEST_LEN - 1 + CRC_LEN];
  const size_t body_len = std::min(len - 1, MAX_SET_REQUEST_LEN - 1);
  std::memcpy(msg, data + 1, body_len);
  put_be16(msg + body_len, crc16(msg, body_len, CRC_INIT, CRC_POLY));
  const size_t msg_len = body_len + CRC_LEN;
  const size_t first_chunk = std::min(MAX_FIRST_FRAME_PAYLOAD, msg_len);
  const size_t after_first = msg_len - first_chunk;
  const auto num_cont = static_cast<uint8_t>((after_first + MAX_CONT_FRAME_PAYLOAD - 1) / MAX_CONT_FRAME_PAYLOAD);
  uint8_t frame[8];
  frame[0] = static_cast<uint8_t>(((num_cont + 1) << 3) | 0x01);
  frame[1] = msg_header;
  std::memcpy(frame + 2, msg, first_chunk);
  if (this->canbus_->send_data(can_id, true, false, frame, first_chunk + 2) != canbus::ERROR_OK)
    return false;
  const uint32_t cont_id = can_id & CONTINUATION_ID_MASK;
  for (size_t offset = first_chunk; offset < msg_len;) {
    const size_t chunk = std::min(MAX_CONT_FRAME_PAYLOAD, msg_len - offset);
    frame[0] = msg_header;
    std::memcpy(frame + 1, msg + offset, chunk);
    offset += chunk;
    if (this->canbus_->send_data(cont_id, true, false, frame, chunk + 1) != canbus::ERROR_OK)
      return false;
  }
  return true;
}

void TopTronic::register_input_callbacks() {
  std::sort(this->sensors_.begin(), this->sensors_.end(),
            [](const TopTronicBase *a, const TopTronicBase *b) { return a->get_id() < b->get_id(); });
  // Numbers and selects are polling components too: component.update sends their GET
  for (TopTronicBase *input : this->inputs_)
    input->cache_request_data();
  this->link_inputs_();
}

bool TopTronic::send_get_(TopTronicBase *sensor) {
  const auto &data = sensor->get_request_data();
  return this->send_frames_(this->can_id_, data.data(), data.size());
}

TopTronicBase *TopTronic::get_sensor_(uint32_t sensor_id) const {
  const auto *it = std::lower_bound(this->sensors_.begin(), this->sensors_.end(), sensor_id,
                                    [](const TopTronicBase *sensor, uint32_t id) { return sensor->get_id() < id; });
  return it != this->sensors_.end() && (*it)->get_id() == sensor_id ? *it : nullptr;
}

void TopTronic::link_inputs_() {
  for (TopTronicBase *input_base : this->inputs_) {
    auto *sensor_base = this->get_sensor_(input_base->get_id());
    if (sensor_base == nullptr) {
      // A write-only input (for example a select with no readback) is valid, so this
      // stays at debug level rather than warning on every boot. It has to publish the
      // written value itself, or the UI snaps back after every write.
      input_base->set_optimistic(true);
      ESP_LOGD(TAG, "Input 0x%08X has no matching read entity, state sync skipped", (unsigned) input_base->get_id());
      continue;
    }
    // The two entities come from different maps, so the read entity's tag says nothing about the input class
    if (input_base->type() != sensor_base->type()) {
      ESP_LOGW(TAG, "Input '%s' and '%s' share one datapoint with different types, state sync skipped",
               LOG_STR_ARG(input_base->get_log_name()), LOG_STR_ARG(sensor_base->get_log_name()));
      continue;
    }
    if (sensor_base->type() == SensorType::SENSOR_TYPE_SENSOR) {
#ifdef USE_NUMBER
      auto *sensor = static_cast<TopTronicSensor *>(sensor_base);
      auto *input = static_cast<TopTronicNumber *>(input_base);
      sensor->add_on_raw_state_callback(
          [input](float state) -> void { input->publish_state(state / input->get_multiplier()); });
#endif
    } else if (sensor_base->type() == SensorType::SENSOR_TYPE_TEXT) {
#if defined(USE_TEXT_SENSOR) && defined(USE_SELECT)
      auto *sensor = static_cast<TopTronicTextSensor *>(sensor_base);
      auto *input = static_cast<TopTronicSelect *>(input_base);
      sensor->add_on_raw_state_callback([input](const std::string &state) -> void { input->publish_state(state); });
#endif
    }
  }
}

void TopTronic::setup() {
  // Wire the callbacks here, after every platform's add_sensor()/add_input() has run.
  this->register_sensor_callbacks();
  this->register_input_callbacks();
  ESP_LOGI(TAG, "Hub 0x%04X (%zu sensors, %zu inputs)", (unsigned) this->device_id_, this->sensors_.size(),
           this->inputs_.size());
}

void TopTronic::dump_config() {
  ESP_LOGCONFIG(TAG,
                "TopTronic 0x%04X:\n"
                "  Max pending messages: %u\n"
                "  Max frames per message: %u\n"
                "  Max pending age: %u ms",
                (unsigned) this->device_id_, (unsigned) this->max_pending_messages_,
                (unsigned) this->max_frames_per_message_, (unsigned) this->max_pending_age_ms_);
}

bool TopTronic::parse_frame_(const uint8_t *data, size_t size, uint32_t can_id, const uint8_t **msg, size_t *len) {
  if (size < 2)
    return false;
  const uint32_t now = App.get_loop_component_start_time();
  const bool start = (can_id >> 24) == START_OF_MESSAGE_ID;
  // Start frame: [0] total frame count << 3, [1] tag, payload. Continuation: [0] tag, payload.
  const uint8_t tag = start ? data[1] : data[0];
  const auto slots = std::span<Slot>(this->slots_.data(), this->max_pending_messages_);
  Slot *slot = nullptr;
  for (auto &s : slots) {
    if (s.tag == tag && s.is_live(now, this->max_pending_age_ms_)) {
      slot = &s;
      break;
    }
  }

  if (start) {
    const uint8_t total_frames = data[0] >> 3;
    if (total_frames == 0) {
      *msg = data + 1;
      *len = size - 1;
      return true;
    }
    // A message needs at least two frames; U32/S32 values use 2 and S64 uses 3, so a count above the
    // configured limit is a corrupted header
    if (total_frames == 1 || total_frames > this->max_frames_per_message_) {
      ESP_LOGD(TAG, "Dropping start frame with implausible frame count %u (header 0x%02X)", total_frames, data[0]);
      return false;
    }
    if (slot == nullptr) {
      // Take a free or stale slot, else evict the oldest
      slot = &this->slots_[0];
      for (auto &s : slots) {
        if (!s.is_live(now, this->max_pending_age_ms_)) {
          slot = &s;
          break;
        }
        if (now - s.last_update_ms > now - slot->last_update_ms)
          slot = &s;
      }
      if (slot->remaining != 0) {
        ESP_LOGD(TAG, "Expiring pending message 0x%02X (%u bytes, %u frames remaining)", slot->tag, slot->len,
                 slot->remaining);
      }
    }
    slot->tag = tag;
    slot->len = 0;
    slot->remaining = total_frames;  // the start frame is consumed below like a continuation
  } else if (slot == nullptr) {
    return false;
  }

  const size_t payload = size - (start ? 2 : 1);
  if (slot->len + payload > MAX_MESSAGE_LEN) {
    slot->remaining = 0;
    return false;
  }
  std::memcpy(slot->data + slot->len, data + (size - payload), payload);
  slot->len += payload;
  slot->last_update_ms = now;
  if (--slot->remaining != 0)
    return false;

  const uint8_t *buf = slot->data;
  const size_t buf_len = slot->len;
  if (buf_len < MIN_MESSAGE_LEN + CRC_LEN)
    return false;
  if (encode_uint16(buf[buf_len - 2], buf[buf_len - 1]) != crc16(buf, buf_len - CRC_LEN, CRC_INIT, CRC_POLY)) {
    ESP_LOGW(TAG, "CRC check failed");
    return false;
  }
  *msg = buf;
  *len = buf_len - CRC_LEN;
  return true;
}

// [0] cmd (0x40 GET, 0x46 SET, 0x42/0x56 RESPONSE), [1] fg, [2] fn,
// [3..4] datapoint, [5..] value (0x56 value starts at [7]).
void TopTronic::interpret_message_(const uint8_t *data, size_t len) {
  if (len == 0 || (data[0] != RESPONSE && data[0] != RESPONSE_EXT))
    return;
  const size_t value_off = data[0] == RESPONSE_EXT ? 7 : MIN_MESSAGE_LEN;
  if (len < value_off)
    return;
  uint32_t id = data[1] + (data[2] << 8) + (static_cast<uint32_t>(encode_uint16(data[3], data[4])) << 16);
  TopTronicBase *sensor_base = this->get_sensor_(id);
  if (sensor_base == nullptr)
    return;
  const size_t value_len = len - value_off;
  size_t required_value_len = 1;
  if (sensor_base->type() == SensorType::SENSOR_TYPE_SENSOR)
    required_value_len = static_cast<TopTronicSensor *>(sensor_base)->value_width();
  if (value_len < required_value_len)
    return;
  if (sensor_base->type() == SensorType::SENSOR_TYPE_SENSOR) {
    auto *sensor = static_cast<TopTronicSensor *>(sensor_base);
    sensor->publish_state(sensor->parse_value(data + value_off, required_value_len));
  }
#ifdef USE_TEXT_SENSOR
  if (sensor_base->type() == SensorType::SENSOR_TYPE_TEXT) {
    auto *sensor = static_cast<TopTronicTextSensor *>(sensor_base);
    if (const char *text = sensor->parse_value(data + value_off, value_len); text != nullptr)
      sensor->publish_state(text);
  }
#endif
}

}  // namespace esphome::toptronic
