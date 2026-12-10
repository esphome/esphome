#include "knx_hub.h"

#include <algorithm>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::knx {

ESPHOME_LOG_TAG(TAG, "knx");

// Time for switches and routers to learn that this node joined, so that the answers find their way back
static constexpr uint32_t READ_ON_BOOT_DELAY_MS = 3000;

void KnxHub::setup() {
  this->group_filter_.init(this->listen_addresses_.size() + this->listeners_.size());
  for (uint16_t address : this->listen_addresses_)
    this->group_filter_.push_back(address);
  for (const Listener &listener : this->listeners_)
    this->group_filter_.push_back(listener.group_address);
  std::sort(this->group_filter_.begin(), this->group_filter_.end());
  const auto *last = std::unique(this->group_filter_.begin(), this->group_filter_.end());
  this->transport_->set_group_filter({this->group_filter_.begin(), last});
  this->transport_->set_on_telegram(
      {this, [](void *self, const Telegram &t) { static_cast<KnxHub *>(self)->on_telegram_(t); }});
  this->transport_->setup();
}

void KnxHub::loop() {
  this->transport_->loop(App.get_loop_component_start_time());
  if (!this->transport_->is_ready())
    return;
  if (this->read_index_ == READ_NOT_STARTED) {
    this->read_index_ = READ_WAITING;
    this->set_timeout(READ_ON_BOOT_DELAY_MS, [this]() { this->read_index_ = 0; });
  }
  // Stops when the send queue is full and carries on in the next pass
  while (this->read_index_ < this->listeners_.size()) {
    const Listener &listener = this->listeners_[this->read_index_];
    if (listener.read_on_boot && !this->group_read(listener.group_address))
      break;
    this->read_index_++;
  }
}

void KnxHub::dump_config() {
  char buf[ADDRESS_STR_SIZE];
  ESP_LOGCONFIG(TAG,
                "KNX:\n"
                "  Individual Address: %s\n"
                "  Listeners: %u",
                format_individual_address(this->individual_address_, buf, sizeof(buf)),
                static_cast<unsigned>(this->listeners_.size()));
  this->transport_->dump_config();
}

void KnxHub::on_telegram_(const Telegram &t) {
  // A router or a switch may send this node's own telegrams back to it
  if (t.source == this->individual_address_)
    return;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char source[ADDRESS_STR_SIZE];
  char destination[ADDRESS_STR_SIZE];
  char hex[format_hex_pretty_size(MAX_PAYLOAD)];
  ESP_LOGV(TAG, "Received service %u from %s to %s: %s", static_cast<unsigned>(t.service),
           format_individual_address(t.source, source, sizeof(source)),
           format_group_address(t.destination, destination, sizeof(destination)),
           format_hex_pretty_to(hex, t.payload, t.payload_len));
#endif
  this->telegram_callback_.call(t);
  for (const Listener &listener : this->listeners_) {
    if (listener.group_address == t.destination)
      listener.callback.invoke(t);
  }
}

bool KnxHub::send_(Telegram &t) {
  t.source = this->individual_address_;
  char buf[ADDRESS_STR_SIZE];
  if (this->transport_->send(t)) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
    char hex[format_hex_pretty_size(MAX_PAYLOAD)];
    ESP_LOGV(TAG, "Sending service %u to %s: %s", static_cast<unsigned>(t.service),
             format_group_address(t.destination, buf, sizeof(buf)),
             format_hex_pretty_to(hex, t.payload, t.payload_len));
#endif
    return true;
  }
  ESP_LOGW(TAG, "Not connected or send queue full, dropped a telegram to %s",
           format_group_address(t.destination, buf, sizeof(buf)));
  return false;
}

bool KnxHub::send_value_(uint16_t group_address, Service service, Dpt dpt, float value) {
  Telegram t;
  t.destination = group_address;
  t.service = service;
  return dpt_encode(dpt, value, t) && this->send_(t);
}

bool KnxHub::send_raw_(uint16_t group_address, Service service, const uint8_t *data, size_t len, bool small_payload) {
  if (len > MAX_PAYLOAD || (small_payload && len != 1))
    return false;
  Telegram t;
  t.destination = group_address;
  t.service = service;
  t.small_payload = small_payload;
  t.payload_len = static_cast<uint8_t>(len);
  std::copy_n(data, len, t.payload);
  return this->send_(t);
}

bool KnxHub::group_read(uint16_t group_address) {
  Telegram t;
  t.destination = group_address;
  t.service = Service::SERVICE_READ;
  return this->send_(t);
}

bool KnxHub::decode_value(const Telegram &t, Dpt dpt, float &value) {
  if (t.service == Service::SERVICE_READ)
    return false;
  if (!dpt_matches(dpt, t)) {
    char buf[ADDRESS_STR_SIZE];
    ESP_LOGW(TAG, "%s: a payload of %u byte(s) does not match the configured DPT",
             format_group_address(t.destination, buf, sizeof(buf)), t.payload_len);
    return false;
  }
  return dpt_decode(dpt, t, value);
}

}  // namespace esphome::knx
