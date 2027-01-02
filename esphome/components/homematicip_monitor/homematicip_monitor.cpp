#include "homematicip_monitor.h"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <utility>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::homematicip_monitor {

using homematicip::Content;
using homematicip::Frame;
using homematicip::Key;
using homematicip::PairingRequest;

ESPHOME_LOG_TAG(TAG, "homematicip_monitor");

static constexpr uint32_t MAX_TIME_MS = 24 * 60 * 60 * 1000;
static constexpr uint32_t MAX_REPLY_TIME_MS = 1000;  // A controller takes about 0.1 s
static constexpr uint32_t STOP_TIMEOUT_ID = 0;
static constexpr uint32_t REPLY_TIMEOUT_ID = 1;
// The first byte of messages
static constexpr uint8_t TYPE_MASK = 0x3F;
static constexpr uint8_t TYPE_CONFIGURATION = 1;
static constexpr uint8_t TYPE_TIME = 35;
static constexpr uint8_t TYPE_UPDATE = 63;
// The fourth byte of configuration messages. An address of a linked device can follow, but not after the first one.
static constexpr size_t CONFIGURATION_KIND_OFFSET = 3;
static constexpr uint8_t CONFIGURATION_SET = 8;
static constexpr uint8_t CONFIGURATION_LINKS = 10;  // A list of them
static constexpr size_t LINK_OFFSET = 4;
static constexpr size_t LINK_SIZE = 3;

HomematicIPMonitor::HomematicIPMonitor(packet_interface::PacketInterface *interface) {
  interface->add_packet_interface_listener(
      [this](const packet_interface::PacketBuffer &data, const packet_interface::PacketMetaData &meta_data) {
        // Final validation allows no layers, which would add other parts
        this->receive_(data.as_span(), meta_data.rssi);
      });
}

static void warn_of_verbose_log() {
#ifdef ESPHOME_LOG_HAS_VERBOSE
  // The packet interface shows how each packet starts, and the API what an action gets
  ESP_LOGW(TAG, "Do not publish a verbose log, as it can contain the keys and the serial number of the device");
#endif
}

void HomematicIPMonitor::start(const std::string &code, bool shows_key) {
  this->forget_();
  const auto label = homematicip::Label::parse(code);
  if (!label.has_value()) {
    ESP_LOGE(TAG, "This is not the text of a QR code");
    return;
  }
  this->label_ = *label;
  this->has_label_ = true;
  this->shows_key_ = shows_key;
  this->stop_after_a_day_();
  ESP_LOGI(TAG,
           "Now pair the device with its controller. If nothing follows, reset the device first, and check the radio "
           "settings");
  warn_of_verbose_log();
}

void HomematicIPMonitor::resume(const std::string &network_key) {
  this->forget_();
  Key &key = this->membership_.network_key;
  if (network_key.size() != 2 * key.size() || !parse_hex(network_key, key.data(), key.size())) {
    key = {};  // It may have read a part
    ESP_LOGE(TAG, "This is not a network key, which has 32 hexadecimal digits");
    return;
  }
  this->has_network_key_ = true;
  this->stop_after_a_day_();
  ESP_LOGI(TAG, "Now use the device, then show the list and select the device");
  warn_of_verbose_log();
}

void HomematicIPMonitor::stop() {
  this->forget_();
  ESP_LOGI(TAG, "Stopped");
}

void HomematicIPMonitor::list() {
  const auto *const selected = std::ranges::find(this->devices_, this->membership_.address, &Device::address);
  if (selected != this->devices_.end()) {
    ESP_LOGI(TAG, "Number %u is selected", selected->number);
  } else if (this->has_network_key_) {
    ESP_LOGI(TAG, "No device is selected");
  } else if (this->has_label_) {
    ESP_LOGI(TAG, "The device is not paired yet");
  } else {
    ESP_LOGI(TAG, "Not started");
    return;
  }
  if (this->has_network_key_) {
    ESP_LOGI(TAG, "Heard %" PRIu32 " packets, %" PRIu32 " of them with this network key", this->packets_,
             this->packets_with_key_);
  } else {
    ESP_LOGI(TAG, "Heard %" PRIu32 " packets", this->packets_);
  }
  if (this->devices_.empty() && this->has_heard_other_key_) {
    ESP_LOGW(TAG, "If you have used the device, the network key is wrong, or the board is too far away and only hears "
                  "devices of others");
  } else if (this->devices_.empty() && (this->packets_ == 0 || this->has_network_key_)) {
    ESP_LOGW(TAG, "If you have used the device, check the radio settings, and put the board closer to the device");
  }
  const uint32_t now = millis();
  for (const Device &device : this->devices_) {
    const uint32_t seconds = (now - device.last_heard_ms) / 1000;
    if (std::isnan(device.rssi)) {
      ESP_LOGI(TAG, "Number %u: %" PRIu32 " s ago", device.number, seconds);
    } else {
      ESP_LOGI(TAG, "Number %u: %" PRIu32 " s ago, %.0f dBm", device.number, seconds, device.rssi);
    }
  }
}

void HomematicIPMonitor::select(int32_t number) {
  const auto *const device = std::ranges::find(this->devices_, number, &Device::number);
  if (device == this->devices_.end()) {
    ESP_LOGW(TAG, "The list has no number %" PRId32 ". Show it to see all numbers", number);
    return;
  }
  this->select_address_(device->address);
  ESP_LOGI(TAG,
           "From now on, the log shows the messages of number %" PRId32
           ". If some come when you use other devices, it is the controller",
           number);
}

void HomematicIPMonitor::select_address_(uint32_t address) {
  this->membership_.address = address;
  this->last_frames_ = {};
  this->has_told_of_format_ = false;
}

void HomematicIPMonitor::stop_after_a_day_() {
  this->set_timeout(STOP_TIMEOUT_ID, MAX_TIME_MS, [this]() {
    this->forget_();
    ESP_LOGI(TAG, "Stopped after a day");
  });
}

void HomematicIPMonitor::forget_() {
  this->cancel_timeout(STOP_TIMEOUT_ID);
  this->cancel_timeout(REPLY_TIMEOUT_ID);
  this->has_label_ = false;
  this->has_network_key_ = false;
  this->shows_key_ = false;
  this->has_told_of_format_ = false;
  this->other_device_ = 0;
  this->label_ = {};  // Overwrites the keys
  this->membership_ = {};
  this->request_ = {};
  this->last_frames_ = {};
  this->packets_ = 0;
  this->clear_list_();
}

void HomematicIPMonitor::clear_list_() {
  this->devices_.clear();
  this->packets_with_key_ = 0;
  this->has_told_of_full_list_ = false;
  this->has_heard_other_key_ = false;
}

void HomematicIPMonitor::receive_(std::span<const uint8_t> packet, float rssi) {
  if (!this->has_label_ && !this->has_network_key_)
    return;
  Frame frame;
  const bool is_known_format = frame.decode(packet);  // If not, its addresses can still be read
  if (frame.is_acknowledgement())
    return;
  this->packets_++;
  if (is_known_format && !frame.is_encrypted()) {
    if (this->has_label_)
      this->receive_pairing_(frame);
    return;
  }
  if (!this->has_network_key_)
    return;
  const uint32_t source = frame.source();
  const uint32_t address = this->membership_.address;
  const bool is_from_device = source == address;
  const bool is_selected = address != 0 && (is_from_device || frame.destination() == address);
  const bool is_in_list = std::ranges::find(this->devices_, source, &Device::address) != this->devices_.end();
  // Decrypts no more than it has to, so that a hub on the same radio answers its devices in time
  const bool is_decrypted =
      is_known_format && (is_selected || !is_in_list) && frame.decrypt(this->membership_.network_key);
  if (is_in_list || is_decrypted) {
    this->hear_device_(source, rssi);
  } else if (is_known_format) {
    this->has_heard_other_key_ = true;
  }
  if (!is_selected)
    return;
  if (!is_known_format) {
    if (!std::exchange(this->has_told_of_format_, true)) {
      ESP_LOGW(TAG, "Device also uses a format that is not supported, so some messages are missing here");
    }
    return;
  }
  // Counter frames can come between a frame and its repetition, so they do not count as the last one
  if (!is_decrypted || frame.content() == Content::CONTENT_COUNTER)
    return;
  // Without an acknowledgement, the same frame is sent again. Linked devices have their own counters.
  const FrameId id{.source = source, .counter = frame.counter()};
  if (std::exchange(this->last_frames_[is_from_device], id) == id)
    return;
  const LogString *verb = is_from_device ? LOG_STR("sent") : LOG_STR("is to get");
  if (frame.content() == Content::CONTENT_APPLICATION) {
    this->log_message_(frame.payload(), verb);
  } else if (!homematicip::confirms_pairing(frame)) {
    // The rest could be a key or a serial number
    ESP_LOGI(TAG, "Device %s something of content type %u, which starts with %02x", LOG_STR_ARG(verb),
             static_cast<uint8_t>(frame.content()), frame.payload()[0]);
  }
}

void HomematicIPMonitor::hear_device_(uint32_t address, float rssi) {
  this->packets_with_key_++;
  auto *device = std::ranges::find(this->devices_, address, &Device::address);
  if (device == this->devices_.end()) {
    if (this->devices_.size() == MAX_DEVICES) {
      if (!std::exchange(this->has_told_of_full_list_, true)) {
        ESP_LOGW(TAG, "The list is full, so more devices are missing there");
      }
      return;
    }
    const uint8_t number = this->devices_.size() + 1;
    this->devices_.push_back({.address = address, .number = number});
    device = this->devices_.end() - 1;
    if (this->membership_.address == 0) {  // Later, the log is only for the messages
      ESP_LOGI(TAG, "Number %u is new in the list", number);
    }
  }
  device->last_heard_ms = millis();
  device->rssi = rssi;
  std::rotate(this->devices_.begin(), device, device + 1);
}

// As people publish this log
static void hide_links(std::span<const uint8_t> message, char *hex) {
  if ((message[0] & TYPE_MASK) != TYPE_CONFIGURATION || message.size() < LINK_OFFSET + LINK_SIZE)
    return;
  const uint8_t kind = message[CONFIGURATION_KIND_OFFSET];
  const auto link = message.subspan(LINK_OFFSET, LINK_SIZE);
  if (kind == CONFIGURATION_LINKS) {
    std::fill_n(&hex[2 * LINK_OFFSET], 2 * (message.size() - LINK_OFFSET), 'x');
  } else if (kind != CONFIGURATION_SET &&
             std::ranges::any_of(link, [](uint8_t value) { return value != 0; })) {  // 0 is the device itself
    std::fill_n(&hex[2 * LINK_OFFSET], 2 * LINK_SIZE, 'x');
  }
}

void HomematicIPMonitor::log_message_(std::span<const uint8_t> message, const LogString *verb) {
  const uint8_t type = message[0] & TYPE_MASK;
  if (type == TYPE_TIME || type == TYPE_UPDATE)  // Neither helps, and an update is thousands of messages
    return;
  char hex[format_hex_size(Frame::MAX_SIZE)];
  format_hex_to(hex, message.data(), message.size());
  hide_links(message, hex);
  ESP_LOGI(TAG, "Device %s %s", LOG_STR_ARG(verb), hex);
}

void HomematicIPMonitor::expect_reply_() {
  this->set_timeout(REPLY_TIMEOUT_ID, MAX_REPLY_TIME_MS, []() {
    ESP_LOGW(
        TAG,
        "No reply that can be read. If the device is paired now, check the code, reset the device and pair it again");
  });
}

void HomematicIPMonitor::receive_pairing_(const Frame &frame) {
  if (const auto request = PairingRequest::parse(frame); request.has_value()) {
    if (!std::ranges::equal(request->sgtin, this->label_.sgtin)) {
      const bool is_new = std::exchange(this->other_device_, frame.source()) != frame.source();
      if (is_new && this->membership_.address == 0) {  // It keeps asking
        ESP_LOGW(TAG, "Another device asks to be paired, or the code is wrong");
      }
      return;
    }
    this->request_ = frame;
    // The highest bit of the version only marks a test version
    ESP_LOGI(TAG, "Device is of type %" PRIu32 ", firmware %u.%u.%u, mode %02x%02x", request->type,
             request->version[0] & 0x7F, request->version[1], request->version[2], request->mode[0], request->mode[1]);
    this->expect_reply_();
    return;
  }
  const auto payload = frame.payload();
  if (frame.content() != Content::CONTENT_NETWORK_MANAGEMENT || payload.size() < 2 ||
      payload[0] != homematicip::PAIRING_ACCEPT)
    return;
  const auto last_request = PairingRequest::parse(this->request_);
  if (!last_request.has_value()) {
    if (frame.destination() != this->other_device_) {  // The log already tells of that one
      ESP_LOGW(TAG, "A reply, but no request heard. If the device is paired now, reset it and pair it again");
    }
    return;
  }
  if (frame.destination() != this->request_.source())
    return;
  if (payload[1] != homematicip::VIA_LABEL_KEY) {
    ESP_LOGE(TAG, "Stopped, as this controller did not use the key on the label (kind %u)", payload[1]);
    this->forget_();
    return;
  }
  const auto membership = homematicip::read_pairing_accept(this->label_, *last_request, payload);
  if (!membership.has_value()) {  // It may be for another request of the device, so the right one may still follow
    this->expect_reply_();
    return;
  }
  this->cancel_timeout(REPLY_TIMEOUT_ID);
  this->clear_list_();  // The network key may be another one than before
  this->membership_ = *membership;
  this->has_network_key_ = true;
  this->select_address_(membership->address);
  this->hear_device_(membership->address, NAN);  // So far, only the controller used this address
  ESP_LOGI(TAG, "Device was accepted by its controller. Its messages follow, for a day or until the board restarts");
  if (this->shows_key_)
    this->log_key_();
}

void HomematicIPMonitor::log_key_() {
  char hex[format_hex_size(std::tuple_size_v<Key>)];
  format_hex_to(hex, this->membership_.network_key);
  // Without the word that the lines to publish have
  ESP_LOGW(TAG, "Never share this network key. It lets you listen again without pairing: %s", hex);
}

}  // namespace esphome::homematicip_monitor
