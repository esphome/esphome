#include "xxtea_encryption.h"
#ifdef USE_PACKET_INTERFACE_XXTEA
#include <algorithm>
#include <cstring>
#include "esphome/components/xxtea/xxtea.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::packet_interface {

ESPHOME_LOG_TAG(TAG, "packet_interface.xxtea");

#ifdef USE_PACKET_INTERFACE_XXTEA_PREFERENCES
static constexpr uint32_t PREF_HASH = fnv1a_hash("packet_interface.xxtea");
#endif
// Different for each mode, so devices set up differently drop each other's packets
static constexpr uint8_t CHECK_BYTES[3] PROGMEM = {0x58, 0x54, 0x45};
static constexpr uint8_t ROLLING_CHECK_BYTES[3] PROGMEM = {0x58, 0x54, 0x52};
static_assert(sizeof(CHECK_BYTES) == sizeof(ROLLING_CHECK_BYTES), "the receive check reads either table");
// XXTEA needs at least two words
static constexpr size_t MIN_LENGTH = 8;
static constexpr size_t MAX_PADDING = 4;

static uint32_t get_uint32(const uint8_t *buf) { return encode_uint32(buf[3], buf[2], buf[1], buf[0]); }

XxteaEncryption::XxteaEncryption(PacketInterface *lower, bool rolling_code, uint32_t *buffers)
    : PacketInterface(packet_size(lower->get_max_packet_size(), rolling_code)),
      lower_(lower),
      rx_buffer_(buffers),
      rolling_code_(rolling_code) {
  this->stack_on_(lower, CAPABILITY_ENCRYPTION);
}

void XxteaEncryption::set_key(std::initializer_list<uint32_t> key) {
  std::copy_n(key.begin(), std::min(key.size(), this->key_.size()), this->key_.begin());
}

void XxteaEncryption::setup() {
  if (!this->setup_check(this->max_packet_size_ != 0, LOG_STR("max_packet_size too small for the configured layers")))
    return;
  if (!this->setup_check(this->rx_buffer_ != nullptr, LOG_STR("Not enough memory for the packet buffers")))
    return;
  this->tx_buffer_ = this->rx_buffer_ + this->lower_->get_max_packet_size() / 4;
#ifdef USE_PACKET_INTERFACE_XXTEA_PREFERENCES
  if (this->rolling_code_) {
    this->pref_ = global_preferences->make_preference<uint32_t>(fnv1a_hash_extend(PREF_HASH, this->name_), true);
    this->pref_.load(&this->boot_);
    this->next_boot_();
  }
#endif
  this->lower_->add_packet_interface_listener(
      [this](const PacketBuffer &data, const PacketMetaData &meta_data) { this->receive_(data, meta_data); });
}

void XxteaEncryption::dump_config() {
  ESP_LOGCONFIG(TAG,
                "XXTEA Encryption on '%s':\n"
                "  Max Packet Size: %zu\n"
                "  Rolling Code: %s",
                this->name_, this->max_packet_size_, YESNO(this->rolling_code_));
  if (this->rolling_code_) {
    ESP_LOGCONFIG(TAG, "  Boot Number: %" PRIu32, this->boot_);
  }
}

// A new boot number must be saved before it is used, or a crash could make the peer see it again
void XxteaEncryption::next_boot_() {
  this->boot_++;
  this->counter_ = 0;
#ifdef USE_PACKET_INTERFACE_XXTEA_PREFERENCES
  if (!this->pref_.save(&this->boot_) || !this->pref_.sync()) {
    ESP_LOGW(TAG, "%s: Could not save the boot number, so a restart could reuse it", this->name_);
  }
#endif
}

bool XxteaEncryption::send_to_interface(const PacketBuffer &data, const PacketMetaData &meta_data) {
  return this->send_exclusive_([&] { return this->send_(data, meta_data); });
}

bool XxteaEncryption::send_(const PacketBuffer &data, const PacketMetaData &meta_data) {
  if (this->tx_buffer_ == nullptr)
    return false;
  size_t size = data.size();
  if (size > this->max_packet_size_) {
    ESP_LOGW(TAG, "%s: Packet of %zu bytes is larger than %zu", this->name_, size, this->max_packet_size_);
    return false;
  }
  const size_t trailer = trailer_size(this->rolling_code_);
  size_t padding = (4 - (size + trailer) % 4) % 4;
  if (size + padding + trailer < MIN_LENGTH)
    padding += 4;
  size_t length = size + padding + trailer;
  auto *buf = reinterpret_cast<uint8_t *>(this->tx_buffer_);
  data.copy_to(buf, size);
  memset(buf + size, 0, padding);
  uint8_t *check = buf + length - CHECK_SIZE;
  if (this->rolling_code_) {
    put_le32(check - ROLLING_SIZE, this->boot_);
    put_le32(check - ROLLING_SIZE + 4, this->counter_);
    put_le32(check - ROLLING_SIZE + 8, this->echo_boot_);
    progmem_memcpy(check, ROLLING_CHECK_BYTES, sizeof(ROLLING_CHECK_BYTES));
    if (++this->counter_ == 0)
      this->next_boot_();
  } else {
    progmem_memcpy(check, CHECK_BYTES, sizeof(CHECK_BYTES));
  }
  check[CHECK_SIZE - 1] = padding;
  xxtea::encrypt(this->tx_buffer_, length / 4, this->key_.data());
  return this->lower_->send_to_interface(PacketBuffer(buf, length), meta_data);
}

bool XxteaEncryption::accept_counter_(uint32_t boot, uint32_t counter) {
  if (this->peer_seen_ && (boot < this->peer_boot_ || (boot == this->peer_boot_ && counter <= this->peer_counter_)))
    return false;
  this->peer_seen_ = true;
  this->peer_boot_ = boot;
  this->peer_counter_ = counter;
  return true;
}

void XxteaEncryption::receive_(const PacketBuffer &data, const PacketMetaData &meta_data) {
  size_t length = data.size();
  const size_t trailer = trailer_size(this->rolling_code_);
  if (length % 4 != 0 || length < std::max(MIN_LENGTH, trailer) || length > this->lower_->get_max_packet_size()) {
    ESP_LOGV(TAG, "%s: Packet of %zu bytes dropped", this->name_, length);
    this->note_received_(false);
    return;
  }
  auto *buf = reinterpret_cast<uint8_t *>(this->rx_buffer_);
  data.copy_to(buf, length);
  xxtea::decrypt(this->rx_buffer_, length / 4, this->key_.data());
  const uint8_t *check = buf + length - CHECK_SIZE;
  uint8_t expected[sizeof(CHECK_BYTES)];
  progmem_memcpy(expected, this->rolling_code_ ? ROLLING_CHECK_BYTES : CHECK_BYTES, sizeof(expected));
  size_t padding = check[CHECK_SIZE - 1];
  if (memcmp(check, expected, sizeof(expected)) != 0 || padding > MAX_PADDING || padding > length - trailer) {
    ESP_LOGV(TAG, "%s: Packet failed authentication", this->name_);
    this->note_received_(false);
    return;
  }
  this->note_received_(true);
  if (this->rolling_code_) {
    uint32_t boot = get_uint32(check - ROLLING_SIZE);
    uint32_t counter = get_uint32(check - ROLLING_SIZE + 4);
    uint32_t echo = get_uint32(check - ROLLING_SIZE + 8);
    // Learn the peer's boot number even from a packet that is then dropped, so both sides can catch up
    if (boot > this->echo_boot_)
      this->echo_boot_ = boot;
    // A packet recorded before this boot cannot carry this boot's number
    if (echo != this->boot_) {
      ESP_LOGV(TAG, "%s: Packet for boot %" PRIu32 " dropped", this->name_, echo);
      return;
    }
    if (!this->accept_counter_(boot, counter)) {
      // A boot number lower than one already heard means the peer lost its saved boot number, or a replay
      if (boot < this->peer_boot_ && !this->old_boot_warned_) {
        this->old_boot_warned_ = true;
        ESP_LOGW(TAG,
                 "%s: Packets from an older boot %" PRIu32 " of the peer are dropped; if its flash was erased, "
                 "restart this device",
                 this->name_, boot);
      }
      ESP_LOGV(TAG, "%s: Old packet %" PRIu32 ":%" PRIu32 " dropped", this->name_, boot, counter);
      return;
    }
  }
  this->on_receive_from_interface_(PacketBuffer(buf, length - trailer - padding), meta_data);
}

}  // namespace esphome::packet_interface
#endif
