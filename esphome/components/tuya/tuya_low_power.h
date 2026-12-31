#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "tuya_uart.h"

namespace esphome::tuya {

/// Whether the MCU's state is known and it takes a write. The state comes as a series of frames without end marker
/// (version 0: CMD05 after "online" and after a write; version 3: CMD07 after CMD08), complete once quiet for QUIET_MS.
class TuyaLowPowerSession {
 public:
  static constexpr uint32_t QUIET_MS = 500;
  static constexpr uint32_t REPORT_TIMEOUT_MS = 12000;
  static constexpr uint32_t ACK_TIMEOUT_MS = 1500;
  enum class Event : uint8_t { EVENT_NONE, EVENT_SYNCHRONIZED, EVENT_TIMED_OUT };
  void product_received() { this->product_ = true; }
  bool has_product() const { return this->product_; }
  bool synchronized() const { return this->synced_; }
  bool faulted() const { return this->fault_; }
  bool busy() const { return this->status_pending_ || this->write_pending_; }
  bool ready() const { return this->product_ && this->synced_ && !this->fault_ && !this->busy(); }
  /// No report within QUIET_MS: a report series the MCU started on its own is over.
  bool quiet(uint32_t now) const { return now - this->last_report_ms_ >= QUIET_MS; }

  /// The MCU or the network changed: the known state is no longer current.
  void reset_status() {
    this->synced_ = false;
    this->status_pending_ = false;
    this->write_pending_ = false;
  }

  /// The module asked for the full state (version 0: online status, version 3: CMD08); its report series follows.
  void begin_full_status(uint32_t now, bool keep_synced = false) {  // keep_synced: a poll keeps the known state
    this->synced_ = this->synced_ && keep_synced;
    this->status_pending_ = true;
    this->reported_ = false;
    this->started_ms_ = now;
  }

  /// A write (CMD09) was sent. It ends after the MCU's ACK and the reports that follow it.
  void begin_write(uint32_t now) {
    this->write_pending_ = true;
    this->acked_ = false;
    this->started_ms_ = now;
  }
  void write_ack(uint32_t now) {
    if (!this->write_pending_)
      return;
    this->acked_ = true;
    this->last_report_ms_ = now;
  }

  /// A datapoint report (CMD05) arrived.
  void observe_report(uint32_t now) {
    this->reported_ = true;
    this->last_report_ms_ = now;
  }

  /// Ends a status series or write after QUIET_MS without reports, or with a fault after REPORT_TIMEOUT_MS.
  Event update(uint32_t now) {
    if (this->status_pending_) {
      if (this->reported_ && now - this->last_report_ms_ >= QUIET_MS) {
        this->status_pending_ = false;
        this->synced_ = true;
        this->fault_ = false;
        return Event::EVENT_SYNCHRONIZED;
      }
      if (now - this->started_ms_ >= (this->synced_ && !this->reported_ ? ACK_TIMEOUT_MS : REPORT_TIMEOUT_MS)) {
        this->status_pending_ = false;  // An unanswered poll of a synchronized MCU keeps its state, writes go on
        if (!this->synced_) {
          this->command_timeout();
          return Event::EVENT_TIMED_OUT;
        }
      }
    }
    if (this->write_pending_) {
      if (this->acked_ && now - this->last_report_ms_ >= QUIET_MS) {
        this->write_pending_ = false;
      } else if (now - this->started_ms_ >= REPORT_TIMEOUT_MS) {
        this->command_timeout();
        return Event::EVENT_TIMED_OUT;
      }
    }
    return Event::EVENT_NONE;
  }

  /// No answer to a command: the state is unknown until the next full status.
  void command_timeout() {
    this->reset_status();
    this->fault_ = true;
  }

 protected:
  uint32_t started_ms_{0};
  uint32_t last_report_ms_{0};
  bool product_{false};
  bool synced_{false};
  bool fault_{false};
  bool status_pending_{false};
  bool reported_{false};
  bool write_pending_{false};
  bool acked_{false};
};

// The one MCU command (CMD01, CMD02, CMD06, CMD08 or CMD09) waiting for its answer. Without sequence numbers a late
// answer cannot be matched, so after a timeout no command is sent until the MCU answers a product query again.
class TuyaLowPowerWireTransactions {
 public:
  static constexpr uint32_t ACK_TIMEOUT_MS = TuyaLowPowerSession::ACK_TIMEOUT_MS;
  bool begin(uint8_t command, uint32_t now, uint8_t datapoint = 0) {
    if (this->active_ || this->faulted_ ||
        (command != 0x01 && command != 0x02 && command != 0x06 && command != 0x08 && command != 0x09))
      return false;
    this->command_ = command;
    this->datapoint_ = datapoint;
    this->active_ = true;
    this->started_ms_ = now;
    return true;
  }
  /// Whether this frame answers the waiting command: the product info, an empty CMD09 ACK, a CMD02 answer (empty, or
  /// two pin bytes on version 3), or a CMD07 answering CMD08, or CMD06 if it reports the written datapoint.
  bool accepts(uint8_t command, const uint8_t *data, size_t len, bool v3) const {
    if (!this->active_)
      return false;
    if (this->command_ == 0x06 || this->command_ == 0x08) {
      return command == 0x07 && len >= 4 &&
             (this->command_ == 0x08 || report_has_datapoint(data, len, this->datapoint_));
    }
    if (command == 0x02)
      return this->command_ == 0x02 && (len == 0 || (v3 && len == 2));
    return command == this->command_ && (command == 0x01) == (len != 0);
  }
  bool complete(uint8_t command, const uint8_t *data, size_t len, bool v3) {
    if (!this->accepts(command, data, len, v3))
      return false;
    this->active_ = false;
    return true;
  }
  bool overdue(uint32_t now) const { return this->active_ && now - this->started_ms_ >= ACK_TIMEOUT_MS; }
  bool expire(uint32_t now) {
    if (!this->overdue(now))
      return false;
    this->transport_fault();
    return true;
  }
  /// A version-3 write or query without its CMD07 report: a late report carries its own values, so no quarantine.
  bool abandon_report(uint32_t now) {
    if (!this->overdue(now) || (this->command_ != 0x06 && this->command_ != 0x08))
      return false;
    this->active_ = false;
    return true;
  }
  void transport_fault() {
    this->active_ = false;
    this->faulted_ = true;
  }

  /// The MCU answered a product query again.
  void recovered() {
    if (!this->active_)
      this->faulted_ = false;
  }
  bool active() const { return this->active_; }
  bool faulted() const { return this->faulted_; }
  bool idle() const { return !this->active_ && !this->faulted_; }
  /// The waiting command, valid while active().
  uint8_t command() const { return this->command_; }

 protected:
  uint32_t started_ms_{0};
  uint8_t command_{0};
  uint8_t datapoint_{0};  // Of a waiting write
  bool active_{false};
  bool faulted_{false};
};

// Strict, bounded extraction of the fields of the MCU's product info (CMD01) that low_power needs, without JSON library
struct TuyaLowPowerProductInfo {
  static constexpr size_t FIELD_SIZE = 49;  // Product fields are at most 48 characters; one more for the terminator.
  static constexpr size_t LEGACY_PID_SIZE = 16;

  std::array<char, FIELD_SIZE> pid{};
  std::array<char, FIELD_SIZE> version{};
  uint8_t mcu_wake_pulse_ms{50};  // mwkpt; like the original module firmware 50 ms if missing, else 5..200 ms

  /// Index of the value after `"key":` in s[0..len), or len if the key is missing or malformed.
  static size_t find_key(const char *s, size_t len, const char *key) {
    const size_t key_len = std::strlen(key);
    for (size_t pos = 0; pos + key_len + 2 <= len; ++pos) {
      if (s[pos] != '"' || s[pos + key_len + 1] != '"' || std::memcmp(s + pos + 1, key, key_len) != 0)
        continue;
      size_t i = pos + key_len + 2;
      while (i < len && (s[i] == ' ' || s[i] == '\t'))
        ++i;
      if (i >= len || s[i] != ':')
        continue;  // A string value equal to the key, not the key itself
      ++i;
      while (i < len && (s[i] == ' ' || s[i] == '\t'))
        ++i;
      return i;
    }
    return len;
  }
  static bool get_string(const char *s, size_t len, const char *key, std::array<char, FIELD_SIZE> &value) {
    size_t i = find_key(s, len, key);
    if (i >= len || s[i] != '"')
      return false;
    ++i;
    const size_t begin = i;
    while (i < len && s[i] != '"') {
      if (s[i] == '\\' || static_cast<unsigned char>(s[i]) < 32)
        return false;  // No escape sequences in the product fields.
      ++i;
    }
    if (i >= len || i == begin || i - begin >= FIELD_SIZE)
      return false;
    std::memcpy(value.data(), s + begin, i - begin);
    value[i - begin] = '\0';
    return true;
  }
  static bool get_integer(const char *s, size_t len, const char *key, int &value) {
    size_t i = find_key(s, len, key);
    if (i >= len || !std::isdigit(static_cast<unsigned char>(s[i])))
      return false;
    unsigned n = 0;
    while (i < len && std::isdigit(static_cast<unsigned char>(s[i]))) {
      n = 10 * n + static_cast<unsigned>(s[i++] - '0');
      if (n > 255)
        n = 256;  // Saturated: parse() clamps the value
    }
    value = static_cast<int>(n);
    return true;
  }
  bool parse(const uint8_t *data, size_t len) {
    *this = {};
    if (data == nullptr || len < 12)
      return false;
    const char *s = reinterpret_cast<const char *>(data);
    if (s[0] != '{') {
      // Older MCU firmware sends the 16 characters of the product ID and then the version, without JSON
      if (len <= LEGACY_PID_SIZE || len - LEGACY_PID_SIZE >= FIELD_SIZE ||
          !std::all_of(s, s + len, [](char c) { return std::isgraph(static_cast<unsigned char>(c)) != 0; }))
        return false;
      std::memcpy(this->pid.data(), s, LEGACY_PID_SIZE);
      std::memcpy(this->version.data(), s + LEGACY_PID_SIZE, len - LEGACY_PID_SIZE);
      return true;
    }
    if (s[len - 1] != '}')
      return false;
    // Like the original module firmware, only p and v are required; MCU firmware versions differ in the rest.
    if (!get_string(s, len, "p", this->pid) || !get_string(s, len, "v", this->version)) {
      *this = {};
      return false;
    }
    int pulse_ms = 0;
    if (get_integer(s, len, "mwkpt", pulse_ms))
      this->mcu_wake_pulse_ms = pulse_ms < 5 ? 5 : (pulse_ms > 200 ? 200 : static_cast<uint8_t>(pulse_ms));
    return true;
  }
};

}  // namespace esphome::tuya
