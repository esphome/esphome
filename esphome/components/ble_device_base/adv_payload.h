#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "esphome/components/ble_device_base/ble_device.h"
#include "esphome/core/helpers.h"

namespace esphome::ble_device_base {

/// A 31 byte advertising or scan response payload, packed in the order and with the fit rules of Bluedroid's
/// btm_ble_build_adv_data, so the raw bytes match what the esp_ble_adv_data_t API put on air.
class AdvPayload {
 public:
  static constexpr size_t MAX_LEN = 31;

  /// How many UUIDs of each width went out, so the other packet only carries the rest.
  struct UuidsSent {
    uint8_t short16;
    uint8_t short32;
    uint8_t full;
  };

  const uint8_t *data() const { return this->buf_.data(); }
  size_t size() const { return this->len_; }

  void add_flags(uint8_t flags) {
    if (flags != 0 && this->left_() >= 3)
      this->add_(0x01, &flags, 1);
  }
  void add_appearance(uint16_t appearance) {
    if (appearance == 0 || this->left_() <= 3)
      return;
    uint8_t value[2];
    put_le16(value, appearance);
    this->add_(0x19, value, sizeof(value));
  }
  /// Complete name, or the shortened name type with what fits.
  void add_name(const char *name, size_t len) {
    if (this->left_() <= 2)
      return;
    const size_t fit = std::min(len, this->left_() - 2);
    this->add_(fit < len ? 0x08 : 0x09, reinterpret_cast<const uint8_t *>(name), fit);
  }
  /// Truncated to what fits.
  void add_manufacturer_data(std::span<const uint8_t> data) {
    if (!data.empty() && this->left_() > 2)
      this->add_(0xFF, data.data(), std::min(data.size(), this->left_() - 2));
  }
  void add_tx_power(int8_t dbm) {
    if (this->left_() > 2)
      this->add_(0x0A, reinterpret_cast<const uint8_t *>(&dbm), 1);
  }
  /// 16 and 32-bit lists, then the next 128-bit UUID, each marked complete only when this packet carries all of that
  /// width. Leaves out `skip` and the UUIDs counted in `sent`, and returns `sent` plus what this packet took.
  UuidsSent add_uuids(std::span<const ESPBTUUID> uuids, const ESPBTUUID &skip = {}, UuidsSent sent = {}) {
    this->add_short_uuids_(uuids, skip, 2, 0x02, sent.short16);
    this->add_short_uuids_(uuids, skip, 4, 0x04, sent.short32);
    if (this->left_() < 18)
      return sent;
    const auto count = std::count_if(uuids.begin(), uuids.end(), [&](const auto &u) { return listed(u, skip, 16); });
    size_t index = 0;
    for (const auto &uuid : uuids) {
      if (listed(uuid, skip, 16) && index++ == sent.full) {
        this->add_(count == 1 ? 0x07 : 0x06, uuid.uuid128(), 16);
        sent.full++;
        break;
      }
    }
    return sent;
  }
  /// Raw service data element (its first bytes are the UUID); dropped whole when it does not fit.
  bool add_service_data(std::span<const uint8_t> data) {
    if (data.empty() || this->left_() < data.size() + 2)
      return false;
    this->add_(0x16, data.data(), data.size());
    return true;
  }

  /// Bluedroid's width for `uuid`: 2 or 4 (and its value) when it has a 16 or 32-bit form, else 16.
  static size_t uuid_size(const ESPBTUUID &uuid, uint32_t *value = nullptr) {
    static constexpr uint8_t BASE[12] = {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00};
    uint32_t short_value;
    if (uuid.type() == ESPBTUUID::Type::UUID16) {
      short_value = uuid.uuid16();
    } else if (uuid.type() == ESPBTUUID::Type::UUID32) {
      short_value = uuid.uuid32();
    } else {
      const uint8_t *raw = uuid.uuid128();
      if (memcmp(raw, BASE, sizeof(BASE)) != 0)
        return 16;
      short_value = encode_value_le<uint32_t>(raw + 12);
    }
    if (value != nullptr)
      *value = short_value;
    return short_value <= 0xFFFF ? 2 : 4;
  }

 protected:
  size_t left_() const { return MAX_LEN - this->len_; }
  static bool listed(const ESPBTUUID &uuid, const ESPBTUUID &skip, size_t size) {
    return uuid != skip && uuid_size(uuid) == size;
  }
  void add_(uint8_t type, const uint8_t *value, size_t len) {
    this->buf_[this->len_++] = len + 1;
    this->buf_[this->len_++] = type;
    memcpy(this->buf_.data() + this->len_, value, len);
    this->len_ += len;
  }
  void add_short_uuids_(std::span<const ESPBTUUID> uuids, const ESPBTUUID &skip, size_t size, uint8_t partial_type,
                        uint8_t &sent) {
    const size_t count =
        std::count_if(uuids.begin(), uuids.end(), [&](const auto &u) { return listed(u, skip, size); }) - sent;
    if (count == 0 || this->left_() < 2 + size)
      return;
    size_t fit = std::min(count, (this->left_() - 2) / size);
    this->buf_[this->len_++] = 1 + fit * size;
    this->buf_[this->len_++] = sent == 0 && fit == count ? partial_type + 1 : partial_type;
    size_t index = 0;
    for (const auto &uuid : uuids) {
      if (fit == 0)
        break;
      uint32_t value;
      if (uuid == skip || uuid_size(uuid, &value) != size || index++ < sent)
        continue;
      if (size == 2) {
        put_le16(this->buf_.data() + this->len_, value);
      } else {
        put_le32(this->buf_.data() + this->len_, value);
      }
      this->len_ += size;
      sent++;
      fit--;
    }
  }

  std::array<uint8_t, MAX_LEN> buf_{};
  uint8_t len_{0};
};

/// AdvContent::tx_power_dbm when it is not known: the field is left out. 127 is HCI's "not available".
inline constexpr int8_t TX_POWER_UNKNOWN = 127;

/// What the services advertising carries. A set `priority_uuid` (also in `uuids`) gets the advertising packet.
struct AdvContent {
  std::span<const ESPBTUUID> uuids;
  ESPBTUUID priority_uuid;
  std::span<const uint8_t> manufacturer_data;
  std::span<const uint8_t> service_data;
  const char *name;
  size_t name_len;
  uint16_t appearance;
  int8_t tx_power_dbm;
  bool name_in_adv;
};

/// Split `content` between the advertising packet and the scan response; the scan response only carries the UUIDs
/// and service data that did not fit in `adv`. With a priority UUID, appearance, manufacturer data and the other
/// UUIDs move to the scan response, and the service data stays only in `adv`.
inline void build_adv_packets(const AdvContent &content, AdvPayload &adv, AdvPayload &rsp) {
  const bool priority = content.priority_uuid.is_set();
  AdvPayload &extras = priority ? rsp : adv;
  adv.add_flags(0x06);  // LE general discoverable, BR/EDR not supported
  extras.add_appearance(content.appearance);
  if (content.name_in_adv)
    adv.add_name(content.name, content.name_len);
  rsp.add_name(content.name, content.name_len);
  extras.add_manufacturer_data(content.manufacturer_data);
  if (content.tx_power_dbm != TX_POWER_UNKNOWN)
    rsp.add_tx_power(content.tx_power_dbm);
  AdvPayload::UuidsSent sent{};
  if (priority) {
    adv.add_uuids({&content.priority_uuid, 1});
  } else {
    sent = adv.add_uuids(content.uuids);
  }
  rsp.add_uuids(content.uuids, content.priority_uuid, sent);
  if (!adv.add_service_data(content.service_data) && !priority)
    rsp.add_service_data(content.service_data);
}

}  // namespace esphome::ble_device_base
