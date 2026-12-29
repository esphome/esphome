#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "esphome/core/defines.h"
#include "esphome/core/progmem.h"

namespace esphome::fusb302b {

static constexpr uint8_t PD_MAX_NUM_DATA_OBJECTS = 7;
// Standard Power Range, for fixed supplies and PPS
static constexpr uint8_t MIN_REQUEST_VOLTAGE = 5;
static constexpr uint8_t MAX_REQUEST_VOLTAGE = 20;

enum PdSpecRevision : uint8_t {
  PD_SPEC_REV_1 = 0,
  PD_SPEC_REV_2 = 1,
  PD_SPEC_REV_3 = 2,
};

enum PdDataMsgType : uint8_t {
  PD_DATA_SOURCE_CAP = 0x01,
  PD_DATA_REQUEST = 0x02,
  PD_DATA_BIST = 0x03,
  PD_DATA_SINK_CAP = 0x04,
  PD_DATA_ALERT = 0x06,
};

enum PdControlMsgType : uint8_t {
  PD_CNTRL_GOODCRC = 0x01,
  PD_CNTRL_ACCEPT = 0x03,
  PD_CNTRL_REJECT = 0x04,
  PD_CNTRL_PING = 0x05,
  PD_CNTRL_PS_RDY = 0x06,
  PD_CNTRL_GET_SOURCE_CAP = 0x07,
  PD_CNTRL_GET_SINK_CAP = 0x08,
  PD_CNTRL_WAIT = 0x0C,
  PD_CNTRL_SOFT_RESET = 0x0D,
  PD_CNTRL_NOT_SUPPORTED = 0x10,
};

enum PdPdoType : uint8_t {
  PD_PDO_TYPE_FIXED_SUPPLY = 0,
  PD_PDO_TYPE_BATTERY = 1,
  PD_PDO_TYPE_VARIABLE_SUPPLY = 2,
  PD_PDO_TYPE_AUGMENTED = 3,
};

enum class PdState : uint8_t {
  PD_STATE_DISCONNECTED,
  /// Negotiation is over without a PD contract (no capabilities, or the request was not accepted); the source
  /// supplies Type-C default power.
  PD_STATE_PD_TIMEOUT,
  PD_STATE_DEFAULT_CONTRACT,
  PD_STATE_TRANSITION,
  PD_STATE_EXPLICIT_CONTRACT,
  PD_STATE_ERROR,
};

/// Returns true for the states in which a source is attached and supplying power.
inline bool is_connected_state(PdState state) {
  return state == PdState::PD_STATE_DEFAULT_CONTRACT || state == PdState::PD_STATE_TRANSITION ||
         state == PdState::PD_STATE_EXPLICIT_CONTRACT || state == PdState::PD_STATE_PD_TIMEOUT;
}

struct PdContract {
  PdPdoType type{PD_PDO_TYPE_FIXED_SUPPLY};
  uint16_t max_v{0};  // 50 mV units
  uint16_t max_i{0};  // 10 mA units

  bool operator==(const PdContract &other) const {
    return this->max_v == other.max_v && this->max_i == other.max_i && this->type == other.type;
  }
  bool operator!=(const PdContract &other) const { return !(*this == other); }
};

// Type-C default power: 5 V (100 x 50 mV) at 500 mA (50 x 10 mA)
static constexpr PdContract DEFAULT_CONTRACT{PD_PDO_TYPE_FIXED_SUPPLY, 100, 50};

/// A contract packed into one word so it can be shared between tasks as an atomic.
/// 0 means there is no contract (nothing attached).
struct PackedContract {
  uint32_t value{0};

  static PackedContract from(const PdContract &contract) {
    return {(static_cast<uint32_t>(contract.type) << 30) | (static_cast<uint32_t>(contract.max_v) << 16) |
            contract.max_i};
  }
  bool is_set() const { return this->value != 0; }
  bool is_pps() const { return (this->value >> 30) == PD_PDO_TYPE_AUGMENTED; }
  float voltage() const { return ((this->value >> 16) & 0x3FFF) * 0.05f; }
  float current() const { return (this->value & 0xFFFF) * 0.01f; }
};

struct PdMsg {
  uint8_t type{0};
  PdSpecRevision spec_rev{PD_SPEC_REV_2};
  uint8_t id{0};
  uint8_t num_of_obj{0};
  bool extended{false};
  uint32_t data_objects[PD_MAX_NUM_DATA_OBJECTS]{};

  void set_header(uint16_t header);
  uint16_t get_coded_header() const;
};

#ifdef USE_FUSB302B_SOURCE_INFO
struct SourceCapabilities {
  uint32_t objects[PD_MAX_NUM_DATA_OBJECTS]{};
  uint8_t count{0};
  PdSpecRevision revision{PD_SPEC_REV_2};

  bool operator==(const SourceCapabilities &other) const;
};

struct SourceCapabilityMaxima {
  float voltage{0};
  float current{0};
  float power{0};
};

enum class PowerSharing : uint8_t {
  POWER_SHARING_UNKNOWN,
  POWER_SHARING_SEAMLESS,
  POWER_SHARING_INTERRUPTS_POWER,
};

struct SourceInfo {
  SourceCapabilities caps;
  uint32_t changes{0};
  uint16_t manufacturer_vid{0};
  uint16_t manufacturer_pid{0};
  uint8_t extended[25]{};
  char manufacturer[23]{};
  PowerSharing power_sharing{PowerSharing::POWER_SHARING_UNKNOWN};
  bool connected : 1 {false};
  bool explicit_contract : 1 {false};
  bool pd_timeout : 1 {false};
  bool caps_current : 1 {false};
  bool extended_valid : 1 {false};
  bool manufacturer_valid : 1 {false};
};

SourceCapabilityMaxima source_capability_maxima(const SourceCapabilities &caps);
void format_source_capabilities(const SourceCapabilities &caps, char *buffer, size_t size);
void format_charger(const SourceInfo &info, char *buffer, size_t size);
ProgmemStr power_sharing_name(PowerSharing sharing);
uint16_t make_extended_header(uint16_t size);
bool parse_extended_data(const PdMsg &msg, uint8_t *data, size_t capacity, size_t &size);
#endif

/// USB-PD sink protocol logic, independent of the PHY chip.
/// Everything except the getters and setters runs in the PHY task, which must also call check_transition_timeout_(),
/// check_request_retry_() and, with PPS, check_pps_keepalive_() regularly; the protocol has no timers of its own.
class PowerDelivery {
 public:
  /// Rounded to 100 mV and clamped to 5-20 V
  void set_request_voltage(float voltage) {
    // Written so that NaN ends up at the minimum
    voltage = voltage >= MIN_REQUEST_VOLTAGE ? std::min<float>(voltage, MAX_REQUEST_VOLTAGE) : MIN_REQUEST_VOLTAGE;
    this->request_voltage_ = static_cast<uint16_t>(lroundf(voltage * 10.0f));
  }
  float get_request_voltage() const { return this->request_voltage_ / 10.0f; }
#ifdef USE_FUSB302B_PPS
  /// Allows requesting a voltage from a Programmable Power Supply. Set before the PHY task starts.
  void set_pps(bool pps) { this->pps_ = pps; }
#endif
#ifdef USE_FUSB302B_SOURCE_INFO
  /// Set before the PHY task starts; only the charger entity needs these queries.
  void set_query_source_info(bool query) { this->query_source_info_ = query; }
#endif

  PdState get_state() const { return this->state_; }
  bool is_connected() const { return is_connected_state(this->state_); }

 protected:
  /// Returns false when the message could not be handed to the chip; the PHY logs the failure.
  virtual bool send_message(const PdMsg &msg) = 0;
  /// Returns true while the source allows the sink to start a sequence of its own (PD 3.0 SinkTxOk, Rp at 3 A).
  /// Only asked once source capabilities in this session set revision 3.
  virtual bool sink_tx_ok() { return true; }
  PdSpecRevision get_spec_revision_() const { return this->spec_revision_; }
  /// A source only signals SinkTxOk in an explicit PD 3.0 contract, so the start value 3 alone does not count. The
  /// state only leaves EXPLICIT_CONTRACT between Accept and PS_RDY, when no sequence of our own can start.
  bool uses_sink_tx_ok_() const {
    return this->revision_from_source_ && this->spec_revision_ == PD_SPEC_REV_3 &&
           this->state_ == PdState::PD_STATE_EXPLICIT_CONTRACT;
  }
  /// Returns false while a sequence of our own must wait; the caller tries again on a later pass.
  bool can_start_ams_() { return !this->uses_sink_tx_ok_() || this->sink_tx_ok(); }
  /// Called after state_ or contract_ changed, to let the main loop publish it.
  virtual void on_state_changed() = 0;
  /// Called after the source soft reset the protocol; it sends new source capabilities next.
  virtual void on_soft_reset_received() = 0;
  /// Called when source capabilities arrive, before the request for them is sent.
  virtual void on_source_caps_received() = 0;
  /// Called after an accepted request was not followed by PS_RDY in time and the state fell back to default power;
  /// the PHY sends a soft reset so the source offers its capabilities again.
  virtual void on_transition_timeout() = 0;
  /// Called when a request ended without a new contract: it was rejected, the source kept answering Wait or did not
  /// answer in time, or it could not be sent. A contract already in place stays valid. Lost PPS keepalives are
  /// reported once per series, until the next PS_RDY.
  virtual void on_request_failed() = 0;

  void handle_message_(const PdMsg &msg);
  /// Called by the PHY when the chip gave up on a message after its retries without receiving a GoodCRC.
  void handle_transmit_failed_();
  /// A soft reset keeps the negotiated revision (reset_revision false); other resets start again at revision 3.
  void reset_protocol_(bool reset_revision = true);
  void set_state_(PdState state);
  void set_contract_(const PdContract &contract);
  void clear_contract_();
  /// Stores both before calling on_state_changed() once, so the main loop never sees the new state with the old
  /// contract.
  void set_state_and_contract_(PdState state, const PdContract &contract);
  void set_ams_(bool active);
  /// Returns true while an atomic message sequence is in progress. Ends it after a timeout, which fails the
  /// request unless the source already accepted a new contract.
  bool check_ams_();
  /// Falls back to default power when the source accepted a request but did not report the new supply ready in time.
  void check_transition_timeout_();
  /// Sends the last request again once tSinkRequest has passed after the source answered Wait.
  void check_request_retry_();
#ifdef USE_FUSB302B_PPS
  /// Repeats the request of a PPS contract in place, which the source drops after tPPSTimeout without one. With
  /// lead_ms, a keepalive due within that time is sent now.
  void check_pps_keepalive_(uint32_t lead_ms = 0);
  /// Returns the time in ms until the next keepalive is due: 0 once it is due, UINT32_MAX without a PPS contract.
  uint32_t pps_keepalive_due_in_() const;
  /// Returns true while a PPS contract is in place and its next keepalive is due within `ms`.
  bool pps_keepalive_due_within_(uint32_t ms) const;
  /// Returns true after a keepalive was lost, until the next PS_RDY.
  bool pps_keepalive_lost_() const { return this->keepalive_failure_reported_; }
#endif

#ifdef USE_FUSB302B_SOURCE_INFO
  virtual void on_source_info_changed() {}
  void source_power_lost_();
  void check_source_info_();
  void check_source_info_queries_();
  void skip_source_info_queries_();
  SourceInfo source_info_;
  uint32_t source_loss_ms_{0};
#endif

  PdMsg make_control_msg_(PdControlMsgType type) const;
  PdMsg make_data_msg_(PdDataMsgType type, const uint32_t *objects, uint8_t len) const;

  // Shared with the main loop
  std::atomic<PdState> state_{PdState::PD_STATE_DISCONNECTED};
  std::atomic<uint32_t> contract_{0};
  std::atomic<uint16_t> request_voltage_{50};  // 100 mV units
#ifdef USE_FUSB302B_PPS
  bool pps_{false};
#endif

  // PHY task only
  uint32_t ams_start_{0};
  uint32_t wait_received_ms_{0};
  bool retry_request_pending_{false};

 private:
#ifdef USE_FUSB302B_SOURCE_INFO
  enum class SourceInfoQuery : uint8_t {
    SOURCE_INFO_QUERY_SOURCE_CAP,
    SOURCE_INFO_QUERY_SOURCE_CAP_SENT,
    SOURCE_INFO_QUERY_MANUFACTURER,
    SOURCE_INFO_QUERY_MANUFACTURER_SENT,
    SOURCE_INFO_QUERY_DONE,
  };
  bool source_info_query_active_() const;
  void finish_source_info_query_();
  bool handle_source_info_message_(const PdMsg &msg);
  void store_source_capabilities_(const PdMsg &msg);
  void update_source_info_state_(PdState state);
  SourceInfoQuery source_info_query_{SourceInfoQuery::SOURCE_INFO_QUERY_SOURCE_CAP};
  uint8_t source_cap_query_attempts_{0};
  uint8_t manufacturer_query_attempts_{0};
  PowerSharing pending_power_sharing_{PowerSharing::POWER_SHARING_UNKNOWN};
  bool query_source_info_ : 1 {false};
  bool source_loss_pending_ : 1 {false};
  bool source_loss_explicit_ : 1 {false};
#endif
  void handle_data_message_(const PdMsg &msg);
  void handle_control_message_(const PdMsg &msg);
  void handle_soft_reset_(const PdMsg &msg);
  void respond_to_source_caps_(const PdMsg &msg);
  bool send_request_();
  void request_failed_();
  /// Repeats after Wait came to nothing: handled as a lost keepalive if the request was one, else as a failed request.
  void repeat_failed_();
#ifdef USE_FUSB302B_PPS
  /// A keepalive was not sent or not answered: repeats it soon and reports the first failure since the last PS_RDY.
  void keepalive_failed_();
  /// Fires the request failed trigger for the first keepalive failure since the last PS_RDY.
  void report_keepalive_failure_();
#endif
  /// Returns true while the pending repeat is the vSafe5V request that replaces a PPS contract the source dropped.
  bool fallback_pending_() const {
#ifdef USE_FUSB302B_PPS
    return this->fallback_rdo_ != 0 && this->last_rdo_ == this->fallback_rdo_;
#else
    return false;
#endif
  }

  PdContract requested_contract_{};
  PdContract accepted_contract_{};
  uint32_t last_rdo_{0};
#ifdef USE_FUSB302B_PPS
  // When the last keepalive was handed to the chip or a request was accepted; moved back after a lost keepalive so
  // that the next one goes out after PPS_KEEPALIVE_RETRY_MS
  uint32_t request_sent_ms_{0};
  // Request that led to the contract in place, repeated to keep a PPS contract alive
  uint32_t contract_rdo_{0};
  // vSafe5V request sent if the request for new capabilities that no longer cover the PPS contract ends without a
  // contract; kept while it is pending, until Accept, new capabilities or a reset; 0 = none
  uint32_t fallback_rdo_{0};
#endif
  // Before source capabilities, follows each received message (at most revision 3), so answers use its revision
  PdSpecRevision spec_revision_{PD_SPEC_REV_3};
  // Set when source capabilities set spec_revision_; kept over a soft reset like the revision
  bool revision_from_source_{false};
  bool active_ams_{false};
#ifdef USE_FUSB302B_PPS
  // The last request, and its repeats after Wait, keep the PPS contract alive; only used while a sequence runs
  bool keepalive_active_ : 1 {false};
  bool keepalive_failure_reported_ : 1 {false};
#endif
  // Set by Accept; PS_RDY is only valid after the source accepted the request of the current sequence
  bool ps_rdy_expected_{false};
  uint8_t last_received_msg_id_{255};
  uint8_t msg_counter_{0};
  uint8_t wait_retries_{0};
};

}  // namespace esphome::fusb302b
