#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/optional.h"

#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <type_traits>
#include <vector>

namespace esphome::canbus {

enum Error : uint8_t {
  ERROR_OK = 0,
  ERROR_FAIL = 1,
  ERROR_ALLTXBUSY = 2,
  ERROR_FAILINIT = 3,
  ERROR_FAILTX = 4,
  ERROR_NOMSG = 5
};

enum CanSpeed : uint8_t {
  CAN_1KBPS,
  CAN_5KBPS,
  CAN_10KBPS,
  CAN_12K5BPS,
  CAN_16KBPS,
  CAN_20KBPS,
  CAN_25KBPS,
  CAN_31K25BPS,
  CAN_33KBPS,
  CAN_40KBPS,
  CAN_50KBPS,
  CAN_80KBPS,
  CAN_83K3BPS,
  CAN_95KBPS,
  CAN_100KBPS,
  CAN_125KBPS,
  CAN_200KBPS,
  CAN_250KBPS,
  CAN_500KBPS,
  CAN_800KBPS,
  CAN_1000KBPS,
#ifdef USE_CANBUS_FD
  // Data phase rates of a CAN FD controller
  CAN_2000KBPS,
  CAN_3000KBPS,
  CAN_4000KBPS,
  CAN_5000KBPS,
  CAN_6000KBPS,
  CAN_7000KBPS,
  CAN_8000KBPS,
#endif
};

template<typename... Ts> class CanbusSendAction;

/* CAN payload length definitions according to ISO 11898-1 */
static constexpr uint8_t CAN_MAX_DATA_LENGTH = 8;
#ifdef USE_CANBUS_FD
static constexpr uint8_t CAN_FD_MAX_DATA_LENGTH = 64;
/// Payload bytes a CanFrame holds: one CAN FD frame when a platform that supports it is configured
static constexpr uint8_t CAN_FRAME_DATA_LENGTH = CAN_FD_MAX_DATA_LENGTH;
#else
/// Payload bytes a CanFrame holds: one classic frame
static constexpr uint8_t CAN_FRAME_DATA_LENGTH = CAN_MAX_DATA_LENGTH;
#endif

static constexpr uint32_t CAN_STANDARD_ID_MAX = 0x7FF;
static constexpr uint32_t CAN_EXTENDED_ID_MAX = 0x1FFFFFFF;

static constexpr uint8_t CAN_ERROR_PASSIVE_THRESHOLD = 128;

#ifdef USE_CANBUS_FD
/// Returned by the length conversions for a value that cannot be represented
static constexpr uint8_t CAN_INVALID_DLC = UINT8_MAX;

/// Payload length of each CAN FD DLC; a classic frame carries min(DLC, 8) bytes
static constexpr uint8_t CAN_FD_DLC_COUNT = 16;
static constexpr uint8_t CAN_FD_DLC_LENGTHS[CAN_FD_DLC_COUNT] PROGMEM = {0, 1,  2,  3,  4,  5,  6,  7,
                                                                         8, 12, 16, 20, 24, 32, 48, 64};

/// CAN_FD_DLC_LENGTHS[dlc] for dlc below CAN_FD_DLC_COUNT; read from flash at run time
constexpr uint8_t can_fd_dlc_length(uint8_t dlc) {
  return std::is_constant_evaluated() ? CAN_FD_DLC_LENGTHS[dlc] : progmem_read_byte(&CAN_FD_DLC_LENGTHS[dlc]);
}

/// Payload length of a CAN FD DLC, or CAN_INVALID_DLC above 15
constexpr uint8_t can_dlc_to_len(uint8_t dlc) {
  return dlc < CAN_FD_DLC_COUNT ? can_fd_dlc_length(dlc) : CAN_INVALID_DLC;
}

/// CAN FD DLC for a payload length. With pad, the next longer length is used and the caller zero fills
/// the extra bytes; otherwise a length CAN FD cannot carry returns CAN_INVALID_DLC.
constexpr uint8_t can_len_to_dlc(size_t len, bool pad) {
  for (uint8_t dlc = 0; dlc < CAN_FD_DLC_COUNT; dlc++) {
    const uint8_t length = can_fd_dlc_length(dlc);
    if (length >= len)
      return (length == len || pad) ? dlc : CAN_INVALID_DLC;
  }
  return CAN_INVALID_DLC;
}
#else
/// Payload length of a classic DLC; 9 to 15 still carry 8 bytes
constexpr uint8_t can_dlc_to_len(uint8_t dlc) { return std::min(dlc, CAN_MAX_DATA_LENGTH); }
#endif

/// Frame payload without heap; converts to and from std::vector<uint8_t> for older lambdas.
class CanPayload : public StaticVector<uint8_t, CAN_FRAME_DATA_LENGTH> {
 public:
  using StaticVector<uint8_t, CAN_FRAME_DATA_LENGTH>::StaticVector;
  // Not = default, so value-init does not zero the buffer
  CanPayload() {}
  // Every constructor that can be given more than one frame records that it cut the rest
  template<typename InputIt> CanPayload(InputIt first, InputIt last) {
    for (; first != last; ++first) {
      if (this->size() == CAN_FRAME_DATA_LENGTH) {
        this->truncated_ = true;
        break;
      }
      this->push_back(*first);
    }
  }
  CanPayload(std::initializer_list<uint8_t> data) : CanPayload(data.begin(), data.end()) {}
  CanPayload(const std::vector<uint8_t> &data)  // NOLINT(google-explicit-constructor)
      : CanPayload(data.begin(), data.end()) {}
  operator std::vector<uint8_t>() const { return {this->begin(), this->end()}; }  // NOLINT(google-explicit-constructor)
  /// Whether it was built from more bytes than one frame can carry
  bool truncated() const { return this->truncated_; }

 protected:
  bool truncated_{false};
};

/// One CAN frame as passed between the bus and its driver. The CAN FD flags come after data, so code that
/// brace-initializes a classic frame keeps working.
struct CanFrame {
  bool use_extended_id = false;
  bool remote_transmission_request = false;
  uint32_t can_id;              /* 29 or 11 bit CAN_ID; drivers clear bits 29-31 (on_frame relies on it) */
  uint8_t can_data_length_code; /* DLC as on the wire, not a byte count (see payload_length()) */
  uint8_t data[CAN_FRAME_DATA_LENGTH] __attribute__((aligned(8)));
#ifdef USE_CANBUS_FD
  bool fd = false;                    /* CAN FD frame; it cannot be a remote transmission request */
  bool bit_rate_switch = false;       /* CAN FD only: data phase sent at the data bit rate */
  bool error_state_indicator = false; /* CAN FD only: received transmitter was error passive */
#endif

  /// Payload bytes for the DLC: at most 8 for a classic frame, 0 for an invalid CAN FD DLC
  uint8_t payload_length() const {
#ifdef USE_CANBUS_FD
    if (this->fd) {
      const uint8_t len = can_dlc_to_len(this->can_data_length_code);
      return len == CAN_INVALID_DLC ? 0 : len;
    }
#endif
    return std::min(this->can_data_length_code, CAN_MAX_DATA_LENGTH);
  }
  CanPayload payload() const {
    CanPayload out;
    std::memcpy(out.data(), this->data, CAN_FRAME_DATA_LENGTH);
    out.resize(this->payload_length());
    return out;
  }
};

enum CanEventFlags : uint8_t {
  CAN_EVENT_PASSIVE = 1 << 0,
  CAN_EVENT_ACTIVE = 1 << 1,
  CAN_EVENT_BUS_OFF = 1 << 2,
  CAN_EVENT_RX_QUEUE_FULL = 1 << 3,
};

static constexpr uint32_t CAN_STATUS_UNSET = UINT32_MAX;

struct CanStatus {
  // user-provided: with only member initializers GCC copies a constant template, which sits in RAM on ESP8266
  CanStatus() {}  // NOLINT(modernize-use-equals-default)
  bool bus_off{false};
  uint8_t rx_error_counter{0};
  uint8_t tx_error_counter{0};
  uint32_t tx_failed_count{CAN_STATUS_UNSET};
  uint32_t rx_missed_count{CAN_STATUS_UNSET};
  uint32_t rx_overrun_count{CAN_STATUS_UNSET};
  uint32_t arb_lost_count{CAN_STATUS_UNSET};
  uint32_t bus_error_count{CAN_STATUS_UNSET};
};

class Canbus : public Component {
 public:
  Canbus() {};
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void loop() override;

  /// Validates the frame and passes it to the driver.
  canbus::Error send_data(const CanFrame &frame);
#ifdef USE_CANBUS_FD
  /// Sends up to 8 bytes as a classic frame, longer data is cut. An fd frame carries up to 64 bytes; pad_data
  /// zero fills a length CAN FD cannot carry up to the next one.
  canbus::Error send_data(uint32_t can_id, bool use_extended_id, bool remote_transmission_request, const uint8_t *data,
                          size_t len, bool fd = false, bool bit_rate_switch = false, bool pad_data = false);
#else
  /// Sends up to 8 bytes as a classic frame, longer data is cut.
  canbus::Error send_data(uint32_t can_id, bool use_extended_id, bool remote_transmission_request, const uint8_t *data,
                          size_t len);
#endif
  canbus::Error send_data(uint32_t can_id, bool use_extended_id, bool remote_transmission_request,
                          const std::vector<uint8_t> &data) {
    return this->send_data(can_id, use_extended_id, remote_transmission_request, data.data(), data.size());
  }
  canbus::Error send_data(uint32_t can_id, bool use_extended_id, const std::vector<uint8_t> &data) {
    // for backwards compatibility only
    return this->send_data(can_id, use_extended_id, false, data);
  }
  void set_can_id(uint32_t can_id) { this->can_id_ = can_id; }
  void set_use_extended_id(bool use_extended_id) { this->use_extended_id_ = use_extended_id; }
  void set_bitrate(CanSpeed bit_rate) { this->bit_rate_ = bit_rate; }
  void set_max_frames_per_loop(uint32_t max_frames_per_loop) { this->max_frames_per_loop_ = max_frames_per_loop; }
#ifdef USE_CANBUS_FD
  // Defaults for canbus.send actions only, not for send_data()
  void set_default_fd(bool default_fd) { this->default_fd_ = default_fd; }
  void set_default_bit_rate_switch(bool default_bit_rate_switch) {
    this->default_bit_rate_switch_ = default_bit_rate_switch;
  }
  void set_default_pad_data(bool default_pad_data) { this->default_pad_data_ = default_pad_data; }
  void set_supports_fd(bool supports_fd) { this->supports_fd_ = supports_fd; }
#endif
  /// Whether this bus sends and receives CAN FD frames; a classic bus can share a build with a CAN FD one
  bool supports_fd() const {
#ifdef USE_CANBUS_FD
    return this->supports_fd_;
#else
    return false;
#endif
  }
  virtual CanStatus get_status() { return {}; }
  /// The last receive pass stopped at max_frames_per_loop; more frames may be waiting.
  bool rx_capped() const { return this->rx_capped_; }

  /// The frame is only valid during the call.
  template<typename F> void add_frame_callback(F &&callback) { this->frame_callbacks_.add(std::forward<F>(callback)); }

  /**
   * Add a callback to be called when a CAN message is received. All received messages
   * are passed to the callback without filtering.
   *
   * The callback function receives:
   * - can_id of the received data
   * - extended_id True if the can_id is an extended id
   * - rtr If this is a remote transmission request
   * - data The message data
   */
  template<typename F>
  ESPDEPRECATED("Use add_frame_callback(), which does not copy the payload. Removed in 2027.5.0.", "2026.11.0")
  void add_callback(F &&callback) {
    this->frame_callbacks_.add([cb = std::forward<F>(callback)](const CanFrame &frame) mutable {
      cb(frame.can_id, frame.use_extended_id, frame.remote_transmission_request,
         std::vector<uint8_t>(frame.data, frame.data + frame.payload_length()));
    });
  }

 protected:
  template<typename... Ts> friend class CanbusSendAction;
  uint32_t can_id_;
  uint32_t max_frames_per_loop_{50};  // Keep in sync with DEFAULT_MAX_FRAMES_PER_LOOP in __init__.py
  CanSpeed bit_rate_{CAN_125KBPS};    // Keep in sync with DEFAULT_BIT_RATE in __init__.py
  bool use_extended_id_{false};
#ifdef USE_CANBUS_FD
  bool default_fd_{false};
  bool default_bit_rate_switch_{false};
  bool default_pad_data_{false};
  bool supports_fd_{false};
#endif
  uint8_t events_to_log_{0};
  bool bus_off_ : 1 {false};  // bit fields: the byte fields above already fill their word
  bool rx_capped_ : 1 {false};
  CallbackManager<void(const CanFrame &frame)> frame_callbacks_{};

  // interval in which to check for new can bus events (bus-off, passive, active)
  static constexpr uint32_t EVENT_CHECK_INTERVAL_MS = 100;
  RateLimiter<EVENT_CHECK_INTERVAL_MS> event_check_;

  // time to wait after logging an event before logging the next event(s)
  static constexpr uint32_t EVENT_LOG_THROTTLE_MS = 1000;
  RateLimiter<EVENT_LOG_THROTTLE_MS> event_log_;

  // time span without bus-off events before the bus is declared recovered
  static constexpr uint32_t EVENT_LOG_BUS_OFF_HOLDOFF_MS = 1000;
  uint32_t last_bus_off_time_{0};

#ifdef ESPHOME_LOG_HAS_VERBOSE
  static constexpr uint32_t STATE_LOG_INTERVAL_MS = 1000;
  RateLimiter<STATE_LOG_INTERVAL_MS> state_log_;
#endif

  void log_events_(CanEventFlags events, uint32_t now);
  /// Logs and sends a frame that is already valid.
  canbus::Error send_frame_(const CanFrame &frame);
  /// For a canbus.send lambda: a CAN FD frame that did not fit is refused, a classic one is cut to 8 bytes.
  bool lambda_payload_fits_(const CanPayload &payload, [[maybe_unused]] bool fd);
  virtual bool setup_internal() = 0;
  virtual Error send_message(struct CanFrame *frame) = 0;
  virtual Error read_message(struct CanFrame *frame) = 0;
  virtual CanEventFlags get_events() { return CanEventFlags{}; }
};

template<typename... Ts> class CanbusSendAction final : public Action<Ts...>, public Parented<Canbus> {
  TEMPLATABLE_BUFFER(data, CanPayload)
#ifdef USE_CANBUS_FD
  TEMPLATABLE_VALUE(bool, fd)
  TEMPLATABLE_VALUE(bool, bit_rate_switch)
  TEMPLATABLE_VALUE(bool, pad_data)
#endif

  void set_can_id(uint32_t can_id) { this->can_id_ = can_id; }

  void set_use_extended_id(bool use_extended_id) { this->use_extended_id_ = use_extended_id; }

  void set_remote_transmission_request(bool remote_transmission_request) {
    this->remote_transmission_request_ = remote_transmission_request;
  }

  void play(const Ts &...x) override {
    auto can_id = this->can_id_.has_value() ? *this->can_id_ : this->parent_->can_id_;
    auto use_extended_id =
        this->use_extended_id_.has_value() ? *this->use_extended_id_ : this->parent_->use_extended_id_;
#ifdef USE_CANBUS_FD
    const bool fd = this->fd_.value_or(x..., this->parent_->default_fd_);
    const bool bit_rate_switch = this->bit_rate_switch_.value_or(x..., fd && this->parent_->default_bit_rate_switch_);
    const bool pad_data = this->pad_data_.value_or(x..., this->parent_->default_pad_data_);
#endif
#ifndef USE_CANBUS_FD
    const bool fd = false;
#endif
    auto send = [&](const uint8_t *data, size_t len) {
#ifdef USE_CANBUS_FD
      this->parent_->send_data(can_id, use_extended_id, this->remote_transmission_request_, data, len, fd,
                               bit_rate_switch, pad_data);
#else
      this->parent_->send_data(can_id, use_extended_id, this->remote_transmission_request_, data, len);
#endif
    };
    if (this->data_.is_static()) {
      this->data_.template visit<CAN_FRAME_DATA_LENGTH>(send, x...);
      return;
    }
    // The conversion from a lambda's vector cuts it to one frame, so the length it had is checked here
    const CanPayload payload = this->data_.value(x...);
    if (this->parent_->lambda_payload_fits_(payload, fd))
      send(payload.data(), payload.size());
  }

 protected:
  optional<uint32_t> can_id_{};
  optional<bool> use_extended_id_{};
  bool remote_transmission_request_{false};
};

}  // namespace esphome::canbus
