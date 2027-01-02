#include "homematicip_monitor.h"

#include <algorithm>
#include <cinttypes>
#include <utility>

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
// How the log shows a membership: the network key and the address
static constexpr size_t KEY_SIZE = std::tuple_size_v<Key> + 3;

HomematicIPMonitor::HomematicIPMonitor(packet_interface::PacketInterface *interface) {
  interface->add_packet_interface_listener(
      [this](const packet_interface::PacketBuffer &data, const packet_interface::PacketMetaData &) {
        this->receive_(data.as_span());  // Final validation allows no layers, which would add other parts
      });
}

void HomematicIPMonitor::start(const std::string &code, bool shows_key) {
  this->forget_();
  const auto label = homematicip::Label::parse(code);
  if (!label.has_value()) {
    ESP_LOGE(TAG, "This is not the text of a QR code");
    return;
  }
  this->label_ = *label;
  this->shows_key_ = shows_key;
  this->listen_();
  ESP_LOGI(TAG,
           "Now pair the device with its controller. If nothing follows, reset the device first, and check the radio "
           "settings");
#ifdef ESPHOME_LOG_HAS_VERBOSE  // Then the packet interface shows how each packet starts
  ESP_LOGW(TAG, "Do not publish a verbose log, as it contains the serial number of the device");
#endif
}

void HomematicIPMonitor::resume(const std::string &key) {
  this->forget_();
  std::array<uint8_t, KEY_SIZE> data;
  if (key.size() != 2 * KEY_SIZE || !parse_hex(key, data.data(), data.size())) {
    ESP_LOGE(TAG, "This is not a key that the log showed");
    return;
  }
  Key &network_key = this->membership_.network_key;
  std::copy_n(data.begin(), network_key.size(), network_key.begin());
  const uint8_t *address = &data[network_key.size()];
  this->membership_.address = encode_uint24(address[0], address[1], address[2]);
  this->listen_();
  ESP_LOGI(TAG, "The messages of the device follow, for a day or until the board restarts");
}

void HomematicIPMonitor::stop() {
  this->forget_();
  ESP_LOGI(TAG, "Stopped");
}

void HomematicIPMonitor::listen_() {
  this->is_started_ = true;
  this->set_timeout(STOP_TIMEOUT_ID, MAX_TIME_MS, [this]() {
    this->forget_();
    ESP_LOGI(TAG, "Stopped after a day");
  });
}

void HomematicIPMonitor::forget_() {
  this->cancel_timeout(STOP_TIMEOUT_ID);
  this->cancel_timeout(REPLY_TIMEOUT_ID);
  this->is_started_ = false;
  this->shows_key_ = false;
  this->has_told_of_format_ = false;
  this->other_device_ = 0;
  this->label_ = {};  // Overwrites the keys
  this->membership_ = {};
  this->request_ = {};
  this->last_counters_ = {};
}

void HomematicIPMonitor::receive_(std::span<const uint8_t> packet) {
  if (!this->is_started_)
    return;
  Frame frame;
  const bool is_known_format = frame.decode(packet);  // If not, its addresses can still be read
  if (frame.is_acknowledgement())
    return;
  if (is_known_format && !frame.is_encrypted()) {
    this->receive_pairing_(frame);
    return;
  }
  // Nothing is decrypted for other devices, so a hub on the same radio answers its own ones as fast as without this
  const uint32_t address = this->membership_.address;
  const bool is_from_device = frame.source() == address;
  if (address == 0 || (!is_from_device && frame.destination() != address))
    return;
  if (!is_known_format) {
    if (!std::exchange(this->has_told_of_format_, true)) {
      ESP_LOGW(TAG, "Device also uses a format that is not supported, so some messages are missing here");
    }
    return;
  }
  // Counter frames can come between a frame and its repetition, so they do not count as the last one
  if (!frame.decrypt(this->membership_.network_key) || frame.content() == Content::CONTENT_COUNTER)
    return;
  // Without an acknowledgement, the same frame is sent again
  if (std::exchange(this->last_counters_[is_from_device], frame.counter()) == frame.counter())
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
  this->membership_ = *membership;
  ESP_LOGI(TAG, "Device is paired. Its messages follow, for a day or until the board restarts");
  if (this->shows_key_)
    this->log_key_();
}

void HomematicIPMonitor::log_key_() {
  std::array<uint8_t, KEY_SIZE> data;
  put_be24(std::ranges::copy(this->membership_.network_key, data.data()).out, this->membership_.address);
  char hex[format_hex_size(KEY_SIZE)];
  format_hex_to(hex, data);
  // Without the word that the lines to publish have
  ESP_LOGW(TAG, "Never share this key. It lets you listen again without pairing: %s", hex);
}

}  // namespace esphome::homematicip_monitor
