#include "knx_hub.h"

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome::knx {

ESPHOME_LOG_TAG(TAG, "knx");

void KnxHub::setup() {
  this->transport_->set_on_telegram(
      {this, [](void *self, const Telegram &t) { static_cast<KnxHub *>(self)->on_telegram_(t); }});
}

void KnxHub::loop() { this->transport_->loop(App.get_loop_component_start_time()); }

void KnxHub::dump_config() {
  char buf[ADDRESS_STR_SIZE];
  ESP_LOGCONFIG(TAG,
                "KNX:\n"
                "  Individual Address: %s",
                format_individual_address(this->individual_address_, buf, sizeof(buf)));
  this->transport_->dump_config();
}

void KnxHub::on_telegram_(const Telegram &t) {
  // A router, a switch or multicast loopback may send this node's own telegrams back to it
  if (t.source == this->individual_address_) {
    if (this->own_address_log_.allow(App.get_loop_component_start_time())) {
      char buf[ADDRESS_STR_SIZE];
      ESP_LOGD(TAG, "Ignored a telegram that carries this node's own address %s",
               format_individual_address(t.source, buf, sizeof(buf)));
    }
    return;
  }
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
  if (!dpt_encode(dpt, value, t)) {
    char buf[ADDRESS_STR_SIZE];
    ESP_LOGW(TAG, "Value is not a number, sent nothing to %s", format_group_address(group_address, buf, sizeof(buf)));
    return false;
  }
  return this->send_(t);
}

bool KnxHub::group_read(uint16_t group_address) {
  Telegram t;
  t.destination = group_address;
  t.service = Service::SERVICE_READ;
  return this->send_(t);
}

}  // namespace esphome::knx
