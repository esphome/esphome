#include <gtest/gtest.h>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "esphome/components/fusb302b/pd.h"
#include "esphome/core/hal.h"

namespace esphome::fusb302b::testing {

static constexpr uint32_t fixed_pdo(uint16_t mv, uint16_t ma) { return ((mv / 50u) << 10) | (ma / 10u); }
// A PPS object with a 0-0 V range, so it covers no request
static constexpr uint32_t AUGMENTED_PDO = static_cast<uint32_t>(PD_PDO_TYPE_AUGMENTED) << 30;
// Source SPR PPS APDO; voltages in 100 mV units, current in 50 mA units
static constexpr uint32_t pps_apdo(uint8_t min_v, uint8_t max_v, uint8_t current) {
  return (3u << 30) | (static_cast<uint32_t>(max_v) << 17) | (static_cast<uint32_t>(min_v) << 8) | current;
}
// 3.3-11 V at 3 A
static constexpr uint32_t PPS_3V3_11V = pps_apdo(33, 110, 60);
// Unknown to the sink, so it must be answered with Reject (PD 2.0) or Not_Supported (PD 3.0)
static constexpr uint8_t PD_CNTRL_DR_SWAP = 0x09;
static constexpr uint8_t PD_CNTRL_GET_STATUS = 0x12;
static constexpr uint8_t PD_CNTRL_GET_SINK_CAP_EXTENDED = 0x16;
static constexpr uint8_t PD_DATA_VENDOR_DEFINED = 0x0F;
// Extended message types
static constexpr uint8_t PD_EXT_SOURCE_CAP_EXTENDED = 0x01;
static constexpr uint8_t PD_EXT_GET_MANUFACTURER_INFO = 0x06;
static constexpr uint8_t PD_EXT_MANUFACTURER_INFO = 0x07;
static constexpr uint8_t PD_CNTRL_GET_SOURCE_CAP_EXTENDED = 0x11;

// An extended message body: the extended header in bytes 0-1, then the data block, packed little endian
static std::vector<uint32_t> extended_objects(const std::vector<uint8_t> &data, uint16_t header) {
  std::vector<uint32_t> objects((data.size() + 2 + 3) / 4, 0);
  objects[0] = header;
  for (size_t i = 0; i < data.size(); i++)
    objects[(i + 2) / 4] |= static_cast<uint32_t>(data[i]) << (((i + 2) % 4) * 8);
  return objects;
}
// Chunk 0 of a chunked message that holds the whole data block
static std::vector<uint32_t> extended_objects(const std::vector<uint8_t> &data) {
  return extended_objects(data, static_cast<uint16_t>(0x8000 | data.size()));
}
// Source_Capabilities_Extended data block: PID 0x1234, FW 3, HW 1
static std::vector<uint8_t> source_cap_extended(uint16_t vid, uint8_t inputs, uint8_t pdp) {
  std::vector<uint8_t> data(25, 0);
  data[0] = vid & 0xFF;
  data[1] = vid >> 8;
  data[2] = 0x34;
  data[3] = 0x12;
  data[8] = 3;
  data[9] = 1;
  data[21] = inputs;
  data[23] = pdp;
  return data;
}
// Manufacturer_Info data block: PID 0x1234
static std::vector<uint8_t> manufacturer_info(uint16_t vid, const char *name) {
  std::vector<uint8_t> data{static_cast<uint8_t>(vid & 0xFF), static_cast<uint8_t>(vid >> 8), 0x34, 0x12};
  data.insert(data.end(), name, name + strlen(name));
  return data;
}

class FakePhy : public PowerDelivery {
 public:
  using PowerDelivery::can_start_ams_;
  using PowerDelivery::check_ams_;
  using PowerDelivery::check_transition_timeout_;
  using PowerDelivery::check_pps_keepalive_;
  using PowerDelivery::check_request_retry_;
  using PowerDelivery::check_source_info_;
  using PowerDelivery::check_source_info_queries_;
  using PowerDelivery::contract_;
  using PowerDelivery::get_spec_revision_;
  using PowerDelivery::handle_message_;
  using PowerDelivery::handle_transmit_failed_;
  using PowerDelivery::make_control_msg_;
  using PowerDelivery::pps_keepalive_due_in_;
  using PowerDelivery::pps_keepalive_due_within_;
  using PowerDelivery::pps_keepalive_lost_;
  using PowerDelivery::reset_protocol_;
  using PowerDelivery::retry_request_pending_;
  using PowerDelivery::set_state_and_contract_;
  using PowerDelivery::skip_source_info_queries_;
  using PowerDelivery::source_info_;
  using PowerDelivery::uses_sink_tx_ok_;

  std::vector<PdMsg> sent;
  // What the main loop saw at the last on_source_info_changed(), and at the last one that raised `changes`
  SourceInfo notified_info;
  SourceInfo notified_info_at_change;
  // State and contract the main loop could read at the last on_source_info_changed()
  PdState notified_state{PdState::PD_STATE_DISCONNECTED};
  uint32_t notified_contract{0};
  bool send_ok{true};
  int send_attempts{0};
  int state_changes{0};
  int soft_resets{0};
  int source_caps{0};
  int transition_timeouts{0};
  int request_failures{0};
  bool tx_ok{true};
  int tx_ok_checks{0};
  size_t sent_at_source_caps{0};
  int source_info_changes{0};

  void receive(uint8_t type, uint8_t id, std::vector<uint32_t> objects = {}, PdSpecRevision rev = PD_SPEC_REV_2,
               bool extended = false) {
    PdMsg msg;
    msg.type = type;
    msg.spec_rev = rev;
    msg.extended = extended;
    msg.id = id;
    msg.num_of_obj = objects.size();
    for (size_t i = 0; i < objects.size(); i++)
      msg.data_objects[i] = objects[i];
    const size_t sent_before = this->sent.size();
    const int source_caps_before = this->source_caps;
    this->handle_message_(msg);
    // The source capabilities hook runs before the request for them is sent
    if (this->source_caps != source_caps_before)
      EXPECT_EQ(this->sent_at_source_caps, sent_before);
  }
  void receive_source_caps(uint8_t id, PdSpecRevision rev = PD_SPEC_REV_2) {
    this->receive(PD_DATA_SOURCE_CAP, id,
                  {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000), fixed_pdo(15000, 3000), fixed_pdo(20000, 2250)}, rev);
  }
  // Negotiates the revision with Source_Capabilities and completes the contract, so only later messages are sent
  void negotiate(PdSpecRevision rev) {
    this->receive_source_caps(0, rev);
    this->receive(PD_CNTRL_ACCEPT, 1);
    this->receive(PD_CNTRL_PS_RDY, 2);
    this->sent.clear();
  }
  // A PD 3.0 source offering 5 V, 9 V and PPS 3.3-11 V at 3 A (object 3)
  void receive_pps_caps(uint8_t id) {
    this->receive(PD_DATA_SOURCE_CAP, id, {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000), PPS_3V3_11V}, PD_SPEC_REV_3);
  }
  // A PPS contract in place; the source's next MessageID is 3
  void negotiate_pps(float voltage) {
    this->set_pps(true);
    this->set_request_voltage(voltage);
    this->attach();
    this->receive_pps_caps(0);
    this->receive(PD_CNTRL_ACCEPT, 1);
    this->receive(PD_CNTRL_PS_RDY, 2);
  }
  // A revision 3 contract with the charger queries enabled; the source's next MessageID is 3
  void negotiate_with_queries() {
    this->set_query_source_info(true);
    this->attach();
    this->negotiate(PD_SPEC_REV_3);
  }
  // The offer of a multi-port charger while another port is in use
  void receive_shared_caps(uint8_t id) {
    this->receive(PD_DATA_SOURCE_CAP, id, {fixed_pdo(5000, 3000), fixed_pdo(9000, 2000)}, PD_SPEC_REV_3);
  }
  void receive_extended(uint8_t type, uint8_t id, const std::vector<uint8_t> &data) {
    this->receive(type, id, extended_objects(data), PD_SPEC_REV_3, true);
  }
  // Get_Source_Cap_Extended (false) or Get_Manufacturer_Info (true) messages sent
  size_t count_source_info_queries(bool manufacturer) const {
    size_t count = 0;
    for (const auto &msg : this->sent) {
      if (manufacturer ? msg.extended && msg.type == PD_EXT_GET_MANUFACTURER_INFO
                       : !msg.extended && msg.num_of_obj == 0 && msg.type == PD_CNTRL_GET_SOURCE_CAP_EXTENDED)
        count++;
    }
    return count;
  }
  PackedContract contract() const { return PackedContract{this->contract_}; }
  // What the PHY does when a source is attached
  void attach() { this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT); }
  // What the PHY does on detach, hard reset and a chip error
  void detach() {
    this->source_power_lost_();
    this->reset_protocol_();
    this->clear_contract_();
    this->set_state_(PdState::PD_STATE_DISCONNECTED);
  }
  void hard_reset() {
    this->source_power_lost_();
    this->reset_protocol_();
    this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT);
  }
  void chip_error() {
    this->reset_protocol_();
    this->clear_contract_();
    this->set_state_(PdState::PD_STATE_ERROR);
  }
  // delay() moves the test clock on without sleeping
  void advance_ms(uint32_t ms) { delay(ms); }

 protected:
  bool send_message(const PdMsg &msg) override {
    this->send_attempts++;
    if (!this->send_ok)
      return false;
    this->sent.push_back(msg);
    return true;
  }
  bool sink_tx_ok() override {
    this->tx_ok_checks++;
    return this->tx_ok;
  }
  void on_state_changed() override { this->state_changes++; }
  void on_soft_reset_received() override { this->soft_resets++; }
  void on_source_caps_received() override {
    this->sent_at_source_caps = this->sent.size();
    this->source_caps++;
  }
  void on_transition_timeout() override { this->transition_timeouts++; }
  void on_request_failed() override { this->request_failures++; }
  void on_source_info_changed() override {
    this->source_info_changes++;
    this->notified_info = this->source_info_;
    this->notified_state = this->get_state();
    this->notified_contract = this->contract().value;
    if (this->source_info_.changes != this->notified_info_at_change.changes)
      this->notified_info_at_change = this->source_info_;
  }
};

TEST(FUSB302BPd, HeaderRoundTrip) {
  PdMsg msg;
  msg.type = PD_DATA_REQUEST;
  msg.spec_rev = PD_SPEC_REV_2;
  msg.id = 5;
  msg.num_of_obj = 1;
  // Type 2, spec revision 1 at bit 6, MessageID 5 at bit 9, one object at bit 12
  EXPECT_EQ(msg.get_coded_header(), 0x1A42);

  PdMsg decoded;
  decoded.set_header(0x1A42 | (1u << 15));
  EXPECT_EQ(decoded.type, PD_DATA_REQUEST);
  EXPECT_EQ(decoded.spec_rev, PD_SPEC_REV_2);
  EXPECT_EQ(decoded.id, 5);
  EXPECT_EQ(decoded.num_of_obj, 1);
  EXPECT_TRUE(decoded.extended);
}

TEST(FUSB302BPd, RequestsHighestVoltageNotAboveLimit) {
  FakePhy pd;
  pd.set_request_voltage(18);
  pd.receive_source_caps(0);
  EXPECT_EQ(pd.source_caps, 1);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[0].data_objects[0] >> 28, 3u);  // 15 V is object 3
  EXPECT_EQ(pd.sent[0].data_objects[0] & 0x3FF, 300u);
}

TEST(FUSB302BPd, LowestRequestPicksFirstObject) {
  FakePhy pd;
  pd.set_request_voltage(5);
  pd.receive_source_caps(0);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].data_objects[0] >> 28, 1u);
}

TEST(FUSB302BPd, NonFixedObjectKeepsItsPosition) {
  FakePhy pd;
  pd.set_request_voltage(9);
  pd.receive(PD_DATA_SOURCE_CAP, 0, {fixed_pdo(5000, 3000), AUGMENTED_PDO, fixed_pdo(9000, 2000)});
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].data_objects[0] >> 28, 3u);
  EXPECT_EQ(pd.sent[0].data_objects[0] & 0x3FF, 200u);
}

TEST(FUSB302BPd, NoFixedObjectFallsBackToObjectOne) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive(PD_DATA_SOURCE_CAP, 0, {AUGMENTED_PDO, AUGMENTED_PDO});
  ASSERT_EQ(pd.sent.size(), 1u);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  EXPECT_EQ(rdo >> 28, 1u);
  EXPECT_EQ(rdo & 0x3FF, 30u);          // 300 mA maximum
  EXPECT_EQ((rdo >> 10) & 0x3FF, 10u);  // 100 mA operating
}

TEST(FUSB302BPd, AcceptThenPsRdyReachesExplicitContract) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 20.0f);
  EXPECT_FLOAT_EQ(pd.contract().current(), 2.25f);
}

TEST(FUSB302BPd, AcceptPublishesStateAndContractOnce) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.state_changes = 0;
  pd.receive(PD_CNTRL_ACCEPT, 1);
  EXPECT_EQ(pd.state_changes, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 20.0f);
}

TEST(FUSB302BPd, AcceptForSameContractSkipsTransition) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  pd.receive_source_caps(3);
  pd.receive(PD_CNTRL_ACCEPT, 4);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  pd.receive(PD_CNTRL_PS_RDY, 5);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_FALSE(pd.check_ams_());
}

TEST(FUSB302BPd, PsRdyWithoutAcceptIsIgnored) {
  FakePhy pd;
  pd.receive(PD_CNTRL_PS_RDY, 0);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DISCONNECTED);

  pd.receive_source_caps(1);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DISCONNECTED);
}

TEST(FUSB302BPd, PsRdyAfterRejectIsIgnored) {
  FakePhy pd;
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_REJECT, 1);
  EXPECT_FALSE(pd.check_ams_());
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DISCONNECTED);
}

TEST(FUSB302BPd, PsRdyAfterSequenceTimeoutIsIgnored) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.advance_ms(2001);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
  // The missing PS_RDY is a transition timeout, not a failed request
  EXPECT_EQ(pd.request_failures, 0);
}

TEST(FUSB302BPd, UnansweredFirstRequestEndsNegotiation) {
  FakePhy pd;
  pd.attach();
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  EXPECT_TRUE(pd.check_ams_());
  pd.advance_ms(2001);
  EXPECT_FALSE(pd.check_ams_());
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.request_failures, 1);
  // Reported once
  EXPECT_FALSE(pd.check_ams_());
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, MissingPsRdyForSameContractFailsRequest) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  pd.receive_source_caps(3);
  pd.receive(PD_CNTRL_ACCEPT, 4);
  pd.advance_ms(2001);
  EXPECT_FALSE(pd.check_ams_());
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 20.0f);
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, TransitionTimeoutFallsBackToDefault) {
  FakePhy pd;
  pd.attach();
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.check_transition_timeout_();
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
  EXPECT_EQ(pd.transition_timeouts, 0);

  pd.advance_ms(2001);
  pd.state_changes = 0;
  pd.check_transition_timeout_();
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 5.0f);
  EXPECT_FLOAT_EQ(pd.contract().current(), 0.5f);
  EXPECT_EQ(pd.state_changes, 1);
  EXPECT_EQ(pd.transition_timeouts, 1);

  // Reported once, and a late PS_RDY does not bring back the unconfirmed contract
  pd.check_transition_timeout_();
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.transition_timeouts, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
}

TEST(FUSB302BPd, WaitRepeatsRequestAfterSinkRequestTime) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0, PD_SPEC_REV_2);
  pd.receive(PD_CNTRL_WAIT, 1);
  // PD 2.0 has no SinkTxOk, so it is never asked
  pd.tx_ok = false;
  EXPECT_FALSE(pd.check_ams_());
  pd.check_request_retry_();
  EXPECT_EQ(pd.sent.size(), 1u);
  pd.advance_ms(101);
  pd.check_request_retry_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[1].data_objects[0], pd.sent[0].data_objects[0]);
  EXPECT_TRUE(pd.check_ams_());
  EXPECT_EQ(pd.tx_ok_checks, 0);
}

TEST(FUSB302BPd, WaitRetriesStopAtLimit) {
  FakePhy pd;
  pd.attach();
  pd.receive_source_caps(0);
  for (uint8_t i = 1; i <= 10; i++) {
    pd.receive(PD_CNTRL_WAIT, i % 8);
    pd.advance_ms(101);
    pd.check_request_retry_();
  }
  EXPECT_EQ(pd.sent.size(), 11u);
  EXPECT_EQ(pd.request_failures, 0);
  pd.receive(PD_CNTRL_WAIT, 3);
  EXPECT_FALSE(pd.retry_request_pending_);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.request_failures, 1);
  pd.advance_ms(101);
  pd.check_request_retry_();
  EXPECT_EQ(pd.sent.size(), 11u);
}

TEST(FUSB302BPd, FailedRequestEndsNegotiation) {
  FakePhy pd;
  pd.attach();
  pd.set_request_voltage(20);
  pd.send_ok = false;
  pd.receive_source_caps(0);
  EXPECT_EQ(pd.send_attempts, 1);
  EXPECT_FALSE(pd.check_ams_());
  EXPECT_FALSE(pd.retry_request_pending_);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.request_failures, 1);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 5.0f);
}

TEST(FUSB302BPd, FailedRetryIsTriedAgain) {
  FakePhy pd;
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_WAIT, 1);
  pd.send_ok = false;
  pd.advance_ms(101);
  pd.check_request_retry_();
  EXPECT_EQ(pd.send_attempts, 2);
  EXPECT_TRUE(pd.retry_request_pending_);
  EXPECT_FALSE(pd.check_ams_());

  pd.send_ok = true;
  pd.check_request_retry_();
  EXPECT_EQ(pd.send_attempts, 2);  // waits another tSinkRequest first
  pd.advance_ms(101);
  pd.check_request_retry_();
  EXPECT_EQ(pd.sent.size(), 2u);
  EXPECT_FALSE(pd.retry_request_pending_);
}

TEST(FUSB302BPd, FailedRetriesStopAtLimit) {
  FakePhy pd;
  pd.attach();
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_WAIT, 1);
  pd.send_ok = false;
  for (int i = 0; i < 20 && pd.retry_request_pending_; i++) {
    pd.advance_ms(101);
    pd.check_request_retry_();
  }
  EXPECT_FALSE(pd.retry_request_pending_);
  // The first request, then one attempt for each of the 10 allowed repeats
  EXPECT_EQ(pd.send_attempts, 11);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, RejectedFirstRequestEndsNegotiation) {
  FakePhy pd;
  pd.attach();
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_REJECT, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 5.0f);
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, RejectedRenegotiationKeepsContract) {
  FakePhy pd;
  pd.attach();
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  pd.set_request_voltage(9);
  pd.receive_source_caps(3);
  EXPECT_EQ(pd.request_failures, 0);
  pd.receive(PD_CNTRL_REJECT, 4);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 20.0f);
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, RejectAndWaitOutsideRequestAreIgnored) {
  FakePhy pd;
  pd.attach();
  pd.receive(PD_CNTRL_REJECT, 0);
  pd.receive(PD_CNTRL_WAIT, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
  EXPECT_FALSE(pd.retry_request_pending_);
  EXPECT_EQ(pd.request_failures, 0);
}

TEST(FUSB302BPd, AcceptOutsideSequenceIsIgnored) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_REJECT, 1);
  pd.receive(PD_CNTRL_ACCEPT, 2);
  pd.receive(PD_CNTRL_PS_RDY, 3);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DISCONNECTED);
  EXPECT_FALSE(pd.contract().is_set());
}

TEST(FUSB302BPd, GoodCrcMustMatchMessageId) {
  FakePhy pd;
  pd.receive(PD_CNTRL_DR_SWAP, 0);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].id, 0);

  pd.receive(PD_CNTRL_GOODCRC, 1);
  pd.receive(PD_CNTRL_DR_SWAP, 1);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].id, 0);

  pd.receive(PD_CNTRL_GOODCRC, 0);
  pd.receive(PD_CNTRL_GOODCRC, 0);  // duplicate
  pd.receive(PD_CNTRL_DR_SWAP, 2);
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].id, 1);
}

TEST(FUSB302BPd, FailedTransmitAdvancesMessageId) {
  FakePhy pd;
  pd.receive_source_caps(0);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].id, 0);
  pd.handle_transmit_failed_();
  // A late GoodCRC for the failed message must not advance the counter a second time
  pd.receive(PD_CNTRL_GOODCRC, 0);
  pd.receive(PD_CNTRL_DR_SWAP, 1);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].id, 1);
}

TEST(FUSB302BPd, RetransmissionIsAnsweredOnce) {
  struct Case {
    const char *name;
    void (*setup)(FakePhy &pd);
    void (*receive)(FakePhy &pd);  // a message with the MessageID of the one before is a retransmission
    int source_caps;
  };
  static constexpr Case CASES[] = {
      {"Source_Capabilities", [](FakePhy &) {}, [](FakePhy &pd) { pd.receive_source_caps(0); }, 1},
      {"extended message under revision 3", [](FakePhy &pd) { pd.negotiate(PD_SPEC_REV_3); },
       [](FakePhy &pd) { pd.receive(PD_EXT_SOURCE_CAP_EXTENDED, 3, {0}, PD_SPEC_REV_3, true); }, 1},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    c.setup(pd);
    const size_t sent = pd.sent.size();
    c.receive(pd);
    c.receive(pd);
    EXPECT_EQ(pd.sent.size(), sent + 1);
    EXPECT_EQ(pd.source_caps, c.source_caps);
  }
}

TEST(FUSB302BPd, SoftResetIsAccepted) {
  FakePhy pd;
  pd.receive(PD_CNTRL_SOFT_RESET, 0);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_CNTRL_ACCEPT);
  EXPECT_EQ(pd.soft_resets, 1);
}

TEST(FUSB302BPd, SoftResetHookRunsWhenAcceptFails) {
  FakePhy pd;
  pd.send_ok = false;
  pd.receive(PD_CNTRL_SOFT_RESET, 0);
  EXPECT_EQ(pd.send_attempts, 1);
  EXPECT_EQ(pd.soft_resets, 1);
}

TEST(FUSB302BPd, SoftResetDuringTransitionFallsBackToDefault) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.state_changes = 0;
  pd.receive(PD_CNTRL_SOFT_RESET, 0);
  EXPECT_EQ(pd.state_changes, 1);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 5.0f);
  EXPECT_FLOAT_EQ(pd.contract().current(), 0.5f);
}

TEST(FUSB302BPd, SinkCapAt5VHasOneObject) {
  FakePhy pd;
  pd.receive(PD_CNTRL_GET_SINK_CAP, 0);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_DATA_SINK_CAP);
  ASSERT_EQ(pd.sent[0].num_of_obj, 1);
  const uint32_t pdo = pd.sent[0].data_objects[0];
  EXPECT_EQ((pdo >> 10) & 0x3FF, 100u);
  EXPECT_EQ(pdo & 0x3FF, 300u);
  EXPECT_FALSE(pdo & (1u << 28));
  EXPECT_TRUE(pdo & (1u << 26));
}

TEST(FUSB302BPd, SinkCapListsRequestedVoltage) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive(PD_CNTRL_GET_SINK_CAP, 0);
  ASSERT_EQ(pd.sent.size(), 1u);
  ASSERT_EQ(pd.sent[0].num_of_obj, 2);
  EXPECT_TRUE(pd.sent[0].data_objects[0] & (1u << 28));
  const uint32_t pdo = pd.sent[0].data_objects[1];
  EXPECT_EQ(pdo >> 30, 0u);
  EXPECT_EQ((pdo >> 10) & 0x3FF, 400u);
  EXPECT_EQ(pdo & 0x3FF, 300u);
  EXPECT_EQ(pdo >> 25, 0u);  // capability flags are only valid in the first object
}

TEST(FUSB302BPd, SinkCapForOutOfRangeVoltageStaysValid) {
  FakePhy pd;
  pd.set_request_voltage(255);
  pd.receive(PD_CNTRL_GET_SINK_CAP, 0);
  ASSERT_EQ(pd.sent.size(), 1u);
  ASSERT_EQ(pd.sent[0].num_of_obj, 2);
  const uint32_t pdo = pd.sent[0].data_objects[1];
  EXPECT_EQ((pdo >> 10) & 0x3FF, 400u);
  EXPECT_EQ(pdo >> 20, 0u);  // nothing spills into the peak current or flag bits
}

// USB PD 3.0: revision negotiation, Not_Supported and SinkTxOk

TEST(FUSB302BPd, RevisionStartsAt3) {
  FakePhy pd;
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_3);
  // The sink's own first message, sent before the source has said anything
  EXPECT_EQ(pd.make_control_msg_(PD_CNTRL_GET_SOURCE_CAP).spec_rev, PD_SPEC_REV_3);
}

// Source capabilities still set the revision of the connection after an earlier message
static void expect_source_caps_set_revision_3(FakePhy &pd) {
  pd.sent.clear();
  pd.receive_source_caps(2, PD_SPEC_REV_3);
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_3);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].spec_rev, PD_SPEC_REV_3);
}

// USB PD 6.2.1.1.5: before source capabilities set the revision, for example after the sink restarted under a
// contract, each answer uses the lower of the sender's revision and 3.0
TEST(FUSB302BPd, EarlyAnswersUseSenderRevision) {
  struct Case {
    const char *name;
    PdSpecRevision rev;
    uint8_t type;
    uint8_t num_of_obj;
    uint8_t answer;
    bool data_answer;  // Reject and Sink_Capabilities share type 0x04, so the object count tells them apart
    PdSpecRevision answer_rev;
  };
  static constexpr Case CASES[] = {
      {"Soft_Reset", PD_SPEC_REV_2, PD_CNTRL_SOFT_RESET, 0, PD_CNTRL_ACCEPT, false, PD_SPEC_REV_2},
      {"Soft_Reset", PD_SPEC_REV_3, PD_CNTRL_SOFT_RESET, 0, PD_CNTRL_ACCEPT, false, PD_SPEC_REV_3},
      {"DR_Swap", PD_SPEC_REV_2, PD_CNTRL_DR_SWAP, 0, PD_CNTRL_REJECT, false, PD_SPEC_REV_2},
      {"DR_Swap", PD_SPEC_REV_3, PD_CNTRL_DR_SWAP, 0, PD_CNTRL_NOT_SUPPORTED, false, PD_SPEC_REV_3},
      // Reserved, newer than the sink
      {"DR_Swap", static_cast<PdSpecRevision>(3), PD_CNTRL_DR_SWAP, 0, PD_CNTRL_NOT_SUPPORTED, false, PD_SPEC_REV_3},
      {"Get_Sink_Cap", PD_SPEC_REV_2, PD_CNTRL_GET_SINK_CAP, 0, PD_DATA_SINK_CAP, true, PD_SPEC_REV_2},
      {"Vendor_Defined", PD_SPEC_REV_3, PD_DATA_VENDOR_DEFINED, 1, PD_CNTRL_NOT_SUPPORTED, false, PD_SPEC_REV_3},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.name << " with header revision field " << int(c.rev));
    FakePhy pd;
    pd.attach();
    pd.receive(c.type, 1, std::vector<uint32_t>(c.num_of_obj, 0), c.rev);
    EXPECT_EQ(pd.get_spec_revision_(), c.answer_rev);
    // Not taken from the source capabilities, so SinkTxOk is not used yet
    EXPECT_FALSE(pd.uses_sink_tx_ok_());
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, c.answer);
    EXPECT_EQ(pd.sent[0].num_of_obj > 0, c.data_answer);
    EXPECT_EQ(pd.sent[0].spec_rev, c.answer_rev);
    expect_source_caps_set_revision_3(pd);
  }
}

TEST(FUSB302BPd, EarlyVendorDefinedInRevision2IsIgnored) {
  FakePhy pd;
  pd.attach();
  pd.receive(PD_DATA_VENDOR_DEFINED, 1, {0}, PD_SPEC_REV_2);
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_2);
  EXPECT_FALSE(pd.uses_sink_tx_ok_());
  EXPECT_TRUE(pd.sent.empty());
  expect_source_caps_set_revision_3(pd);
}

TEST(FUSB302BPd, RevisionFromSourceCapsIsNotChangedByLaterMessages) {
  FakePhy pd;
  pd.negotiate(PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_DR_SWAP, 3, {}, PD_SPEC_REV_2);
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_CNTRL_NOT_SUPPORTED);
  EXPECT_EQ(pd.sent[0].spec_rev, PD_SPEC_REV_3);
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_3);
}

TEST(FUSB302BPd, SentMessagesCarryNegotiatedRevision) {
  struct Case {
    PdSpecRevision source;
    PdSpecRevision negotiated;
    uint8_t unknown_answer;  // answer to an unknown control message
  };
  static constexpr Case CASES[] = {
      {PD_SPEC_REV_2, PD_SPEC_REV_2, PD_CNTRL_REJECT},
      {PD_SPEC_REV_3, PD_SPEC_REV_3, PD_CNTRL_NOT_SUPPORTED},
      {static_cast<PdSpecRevision>(3), PD_SPEC_REV_3, PD_CNTRL_NOT_SUPPORTED},  // reserved, newer than the sink
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << "header revision field " << int(c.source));
    FakePhy pd;
    // Responses are part of the source's sequence, so they never wait for SinkTxOk
    pd.tx_ok = false;
    pd.receive_source_caps(0, c.source);
    EXPECT_EQ(pd.get_spec_revision_(), c.negotiated);
    pd.receive(PD_CNTRL_ACCEPT, 1);
    pd.receive(PD_CNTRL_PS_RDY, 2);
    pd.receive(PD_CNTRL_GET_SINK_CAP, 3);
    pd.receive(PD_CNTRL_DR_SWAP, 4);
    pd.receive(PD_CNTRL_SOFT_RESET, 0);
    ASSERT_EQ(pd.sent.size(), 4u);
    EXPECT_EQ(pd.sent[0].type, PD_DATA_REQUEST);
    EXPECT_EQ(pd.sent[1].type, PD_DATA_SINK_CAP);
    EXPECT_EQ(pd.sent[2].type, c.unknown_answer);
    EXPECT_EQ(pd.sent[3].type, PD_CNTRL_ACCEPT);
    EXPECT_EQ(pd.tx_ok_checks, 0);
    for (const auto &msg : pd.sent)
      EXPECT_EQ(msg.spec_rev, c.negotiated);
    // Get_Source_Cap and Soft_Reset are built the same way by the PHY; a soft reset keeps the revision
    EXPECT_EQ(pd.make_control_msg_(PD_CNTRL_GET_SOURCE_CAP).spec_rev, c.negotiated);
    EXPECT_EQ(pd.make_control_msg_(PD_CNTRL_SOFT_RESET).spec_rev, c.negotiated);
    EXPECT_EQ(pd.get_spec_revision_(), c.negotiated);
  }
}

TEST(FUSB302BPd, UnsupportedMessageAnswerDependsOnRevision) {
  struct Case {
    const char *name;
    PdSpecRevision rev;
    uint8_t type;
    uint8_t num_of_obj;
    bool extended;
    uint8_t answer;
  };
  static constexpr Case CASES[] = {
      {"DR_Swap", PD_SPEC_REV_2, PD_CNTRL_DR_SWAP, 0, false, PD_CNTRL_REJECT},
      {"DR_Swap", PD_SPEC_REV_3, PD_CNTRL_DR_SWAP, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Get_Status", PD_SPEC_REV_3, PD_CNTRL_GET_STATUS, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Get_Sink_Cap_Extended", PD_SPEC_REV_3, PD_CNTRL_GET_SINK_CAP_EXTENDED, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Request", PD_SPEC_REV_3, PD_DATA_REQUEST, 1, false, PD_CNTRL_NOT_SUPPORTED},
      {"Vendor_Defined", PD_SPEC_REV_3, PD_DATA_VENDOR_DEFINED, 1, false, PD_CNTRL_NOT_SUPPORTED},
      {"Source_Capabilities_Extended", PD_SPEC_REV_3, PD_EXT_SOURCE_CAP_EXTENDED, 1, true, PD_CNTRL_NOT_SUPPORTED},
      // Same type number as Alert, but extended
      {"Get_Manufacturer_Info", PD_SPEC_REV_3, PD_EXT_GET_MANUFACTURER_INFO, 1, true, PD_CNTRL_NOT_SUPPORTED},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.name << " in revision " << int(c.rev) + 1);
    FakePhy pd;
    pd.negotiate(c.rev);
    pd.receive(c.type, 3, std::vector<uint32_t>(c.num_of_obj, 0), c.rev, c.extended);
    EXPECT_EQ(pd.source_caps, 1);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, c.answer);
    EXPECT_EQ(pd.sent[0].num_of_obj, 0);
    EXPECT_EQ(pd.sent[0].spec_rev, c.rev);
  }
}

TEST(FUSB302BPd, MessagesWithoutAnswerAreIgnored) {
  struct Case {
    const char *name;
    PdSpecRevision rev;
    uint8_t type;
    uint8_t num_of_obj;
    bool extended;
  };
  static constexpr Case CASES[] = {
      {"Not_Supported", PD_SPEC_REV_3, PD_CNTRL_NOT_SUPPORTED, 0, false},
      {"Request", PD_SPEC_REV_2, PD_DATA_REQUEST, 1, false},
      {"Vendor_Defined", PD_SPEC_REV_2, PD_DATA_VENDOR_DEFINED, 1, false},
      {"Alert", PD_SPEC_REV_2, PD_DATA_ALERT, 1, false},
      {"Alert", PD_SPEC_REV_3, PD_DATA_ALERT, 1, false},
      {"BIST", PD_SPEC_REV_2, PD_DATA_BIST, 1, false},
      {"BIST", PD_SPEC_REV_3, PD_DATA_BIST, 1, false},
      {"Source_Capabilities_Extended", PD_SPEC_REV_2, PD_EXT_SOURCE_CAP_EXTENDED, 1, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.name << " in revision " << int(c.rev) + 1);
    FakePhy pd;
    pd.negotiate(c.rev);
    pd.receive(c.type, 3, std::vector<uint32_t>(c.num_of_obj, 0), c.rev, c.extended);
    EXPECT_EQ(pd.source_caps, 1);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_TRUE(pd.sent.empty());
  }
}

TEST(FUSB302BPd, ProtocolResetRestoresRevision3) {
  FakePhy pd;
  pd.negotiate(PD_SPEC_REV_2);
  pd.reset_protocol_(false);
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_2);
  pd.reset_protocol_();
  EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_3);
  EXPECT_EQ(pd.make_control_msg_(PD_CNTRL_GET_SOURCE_CAP).spec_rev, PD_SPEC_REV_3);
}

TEST(FUSB302BPd, WaitRetryWaitsForSinkTxOk) {
  FakePhy pd;
  pd.negotiate(PD_SPEC_REV_3);
  pd.receive_source_caps(3, PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_WAIT, 4);
  pd.tx_ok = false;
  pd.advance_ms(101);
  pd.check_request_retry_();
  pd.check_request_retry_();
  EXPECT_EQ(pd.sent.size(), 1u);
  EXPECT_GT(pd.tx_ok_checks, 0);
  EXPECT_TRUE(pd.retry_request_pending_);
  EXPECT_EQ(pd.request_failures, 0);

  pd.tx_ok = true;
  pd.check_request_retry_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[1].spec_rev, PD_SPEC_REV_3);
  EXPECT_FALSE(pd.retry_request_pending_);
  EXPECT_TRUE(pd.check_ams_());
}

TEST(FUSB302BPd, WaitRetryWithoutSinkTxOkTimesOut) {
  FakePhy pd;
  pd.negotiate(PD_SPEC_REV_3);
  const uint32_t contract = pd.contract().value;
  pd.receive_source_caps(3, PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_WAIT, 4);
  pd.tx_ok = false;
  pd.advance_ms(101);
  pd.check_request_retry_();
  EXPECT_EQ(pd.request_failures, 0);

  pd.advance_ms(1900);  // 2001 ms after Wait
  pd.check_request_retry_();
  EXPECT_EQ(pd.sent.size(), 1u);
  EXPECT_FALSE(pd.retry_request_pending_);
  // The contract in place stays
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_EQ(pd.contract().value, contract);
  EXPECT_EQ(pd.request_failures, 1);
  // Reported once
  pd.check_request_retry_();
  EXPECT_EQ(pd.request_failures, 1);
}

TEST(FUSB302BPd, SinkTxOkOnlyAfterRevision3FromSource) {
  struct Case {
    const char *name;
    void (*setup)(FakePhy &pd);
    bool uses_sink_tx_ok;
    int tx_ok_checks;  // by can_start_ams_()
  };
  static constexpr Case CASES[] = {
      {"before Source_Capabilities", [](FakePhy &) {}, false, 0},
      {"revision 3 contract", [](FakePhy &pd) { pd.negotiate(PD_SPEC_REV_3); }, true, 1},
      {"revision 2 contract", [](FakePhy &pd) { pd.negotiate(PD_SPEC_REV_2); }, false, 0},
      {"soft reset in a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_SOFT_RESET, 0);
       },
       true, 1},
      // Detach, hard reset and chip errors all reset the protocol this way
      {"protocol reset after a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.reset_protocol_();
       },
       false, 0},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.tx_ok = false;
    c.setup(pd);
    EXPECT_FALSE(pd.retry_request_pending_);
    pd.tx_ok_checks = 0;
    EXPECT_EQ(pd.uses_sink_tx_ok_(), c.uses_sink_tx_ok);
    EXPECT_EQ(pd.can_start_ams_(), !c.uses_sink_tx_ok);
    EXPECT_EQ(pd.tx_ok_checks, c.tx_ok_checks);
  }
}

// Without SinkTxOk the repeat after Wait goes out at once; with it, it waits for the source
TEST(FUSB302BPd, WaitRetryUsesSinkTxOkOnlyAfterRevision3FromSource) {
  struct Case {
    const char *name;
    void (*setup)(FakePhy &pd);  // ends with the source answering the last request with Wait
    bool uses_sink_tx_ok;
    int tx_ok_checks;      // by can_start_ams_()
    size_t repeats_sent;   // by the retry check with SinkTxOk held back
    int tx_ok_checks_end;  // after the retry check
  };
  static constexpr Case CASES[] = {
      // Before the first contract the source does not signal SinkTxOk
      {"Wait in the first revision 3 negotiation",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 1);
         ASSERT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
       },
       false, 0, 1, 0},
      {"Wait after a rejected revision 3 request",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_REJECT, 1);
         pd.receive_source_caps(2, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 3);
         ASSERT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
       },
       false, 0, 1, 0},
      {"Wait in a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.receive_source_caps(3, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 4);
       },
       true, 1, 0, 2},
      {"Wait in a revision 2 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_2);
         pd.receive_source_caps(3, PD_SPEC_REV_2);
         pd.receive(PD_CNTRL_WAIT, 4);
       },
       false, 0, 1, 0},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.tx_ok = false;
    c.setup(pd);
    EXPECT_TRUE(pd.retry_request_pending_);
    pd.tx_ok_checks = 0;
    EXPECT_EQ(pd.uses_sink_tx_ok_(), c.uses_sink_tx_ok);
    EXPECT_EQ(pd.can_start_ams_(), !c.uses_sink_tx_ok);
    EXPECT_EQ(pd.tx_ok_checks, c.tx_ok_checks);
    const size_t sent = pd.sent.size();
    pd.advance_ms(101);
    pd.check_request_retry_();
    EXPECT_EQ(pd.sent.size(), sent + c.repeats_sent);
    EXPECT_EQ(pd.tx_ok_checks, c.tx_ok_checks_end);
  }
}

// PPS (Programmable Power Supply)

TEST(FUSB302BPd, RequestVoltageIsRoundedAndClamped) {
  struct Case {
    float in;
    float out;
  };
  static constexpr float INF = std::numeric_limits<float>::infinity();
  static constexpr Case CASES[] = {
      {7.4f, 7.4f},  {7.44f, 7.4f},   {7.46f, 7.5f},   {11.0f, 11.0f},
      {4.9f, 5.0f},  {20.04f, 20.0f}, {255.0f, 20.0f}, {0.0f, 5.0f},
      {-3.0f, 5.0f}, {INF, 20.0f},    {-INF, 5.0f},    {std::numeric_limits<float>::quiet_NaN(), 5.0f},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << "set " << c.in);
    FakePhy pd;
    pd.set_request_voltage(c.in);
    EXPECT_FLOAT_EQ(pd.get_request_voltage(), c.out);
  }
}

static constexpr uint32_t PDO_5V = fixed_pdo(5000, 3000);
static constexpr uint32_t PDO_9V = fixed_pdo(9000, 3000);

TEST(FUSB302BPd, PpsSelectionPicksFixedSupply) {
  struct Case {
    const char *name;
    std::vector<uint32_t> objects;
    float request;
    PdSpecRevision rev;
    bool pps;
    uint8_t position;
  };
  const Case cases[] = {
      {"exact fixed supply wins", {PDO_5V, PDO_9V, PPS_3V3_11V}, 9.0f, PD_SPEC_REV_3, true, 2},
      {"exact 5 V fixed supply wins", {PDO_5V, PDO_9V, PPS_3V3_11V}, 5.0f, PD_SPEC_REV_3, true, 1},
      {"PPS not enabled", {PDO_5V, PDO_9V, PPS_3V3_11V}, 7.4f, PD_SPEC_REV_3, false, 1},
      {"revision 2", {PDO_5V, PDO_9V, PPS_3V3_11V}, 7.4f, PD_SPEC_REV_2, true, 1},
      {"EPR AVS is ignored", {PDO_5V, PDO_9V, PPS_3V3_11V | (1u << 28)}, 7.4f, PD_SPEC_REV_3, true, 1},
      {"SPR AVS is ignored", {PDO_5V, PDO_9V, PPS_3V3_11V | (2u << 28)}, 7.4f, PD_SPEC_REV_3, true, 1},
      {"request above the PPS range", {PDO_5V, PDO_9V, PPS_3V3_11V}, 12.0f, PD_SPEC_REV_3, true, 2},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.set_pps(c.pps);
    pd.set_request_voltage(c.request);
    pd.receive(PD_DATA_SOURCE_CAP, 0, c.objects, c.rev);
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].data_objects[0] >> 28, c.position);
    pd.receive(PD_CNTRL_ACCEPT, 1);
    EXPECT_FALSE(pd.contract().is_pps());
  }
}

TEST(FUSB302BPd, PpsSelectionPicksPps) {
  struct Case {
    const char *name;
    std::vector<uint32_t> objects;
    float request;
    uint8_t position;
    uint8_t pps_current;  // 50 mA units
  };
  const Case cases[] = {
      {"PPS covers the request", {PDO_5V, PDO_9V, PPS_3V3_11V}, 7.4f, 3, 60},
      {"PPS minimum is inclusive", {PDO_5V, PDO_9V, pps_apdo(74, 110, 60)}, 7.4f, 3, 60},
      {"PPS maximum is inclusive", {PDO_5V, PDO_9V, PPS_3V3_11V}, 11.0f, 3, 60},
      {"first covering APDO wins",
       {PDO_5V, pps_apdo(33, 59, 60), pps_apdo(33, 110, 40), pps_apdo(33, 160, 60)},
       7.4f,
       3,
       40},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.set_pps(true);
    pd.set_request_voltage(c.request);
    pd.receive(PD_DATA_SOURCE_CAP, 0, c.objects, PD_SPEC_REV_3);
    ASSERT_EQ(pd.sent.size(), 1u);
    const uint32_t rdo = pd.sent[0].data_objects[0];
    EXPECT_EQ(rdo >> 28, c.position);
    pd.receive(PD_CNTRL_ACCEPT, 1);
    EXPECT_TRUE(pd.contract().is_pps());
    EXPECT_EQ((rdo >> 9) & 0xFFF, static_cast<uint32_t>(std::lround(c.request * 50.0f)));  // 20 mV units
    EXPECT_EQ(rdo & 0x7F, c.pps_current);
    EXPECT_FLOAT_EQ(pd.contract().current(), c.pps_current * 0.05f);
  }
}

TEST(FUSB302BPd, PpsRequestEncodingAndContract) {
  struct Case {
    float request;
    uint32_t output_voltage;  // 20 mV units
  };
  static constexpr Case CASES[] = {{7.4f, 370}, {8.2f, 410}, {11.0f, 550}};
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.request << " V");
    FakePhy pd;
    pd.set_pps(true);
    pd.set_request_voltage(c.request);
    pd.receive_pps_caps(0);
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, PD_DATA_REQUEST);
    ASSERT_EQ(pd.sent[0].num_of_obj, 1);
    // Object 3, USB communications capable, no USB suspend, voltage, 3 A; nothing else set
    EXPECT_EQ(pd.sent[0].data_objects[0], (3u << 28) | (1u << 25) | (1u << 24) | (c.output_voltage << 9) | 60u);

    pd.receive(PD_CNTRL_ACCEPT, 1);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
    pd.receive(PD_CNTRL_PS_RDY, 2);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_TRUE(pd.contract().is_pps());
    EXPECT_FLOAT_EQ(pd.contract().voltage(), c.request);
    EXPECT_FLOAT_EQ(pd.contract().current(), 3.0f);
  }
}

TEST(FUSB302BPd, FixedContractIsNotPps) {
  FakePhy pd;
  pd.set_request_voltage(9);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  EXPECT_TRUE(pd.contract().is_set());
  EXPECT_FALSE(pd.contract().is_pps());
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 9.0f);
}

TEST(FUSB302BPd, PpsKeepaliveRepeatsRequestEvery8Seconds) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  ASSERT_EQ(pd.sent.size(), 1u);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  const uint32_t contract = pd.contract().value;
  pd.state_changes = 0;

  pd.advance_ms(7900);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 1u);
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[1].data_objects[0], rdo);
  EXPECT_EQ(pd.sent[1].spec_rev, PD_SPEC_REV_3);

  // The answer publishes nothing, so no trigger fires
  pd.receive(PD_CNTRL_ACCEPT, 3);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  pd.receive(PD_CNTRL_PS_RDY, 4);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_EQ(pd.contract().value, contract);
  EXPECT_EQ(pd.state_changes, 0);
  EXPECT_EQ(pd.request_failures, 0);
  EXPECT_EQ(pd.source_caps, 1);

  pd.advance_ms(7900);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 2u);
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].data_objects[0], rdo);
}

TEST(FUSB302BPd, PpsKeepaliveRepeatsAcceptedRequestAfterRejectedOne) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  pd.set_request_voltage(8.2f);
  pd.receive_pps_caps(3);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_NE(pd.sent[1].data_objects[0], rdo);
  pd.receive(PD_CNTRL_REJECT, 4);
  EXPECT_EQ(pd.request_failures, 1);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 7.4f);

  pd.advance_ms(8000);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].data_objects[0], rdo);
}

TEST(FUSB302BPd, PpsKeepaliveNamesObjectInNewestCapabilities) {
  struct Case {
    const char *name;
    std::vector<uint32_t> caps;
    uint32_t position;  // of the contract's object in the keepalive
  };
  const Case cases[] = {
      // A 15 V supply moves the PPS range to object 4
      {"moved", {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000), fixed_pdo(15000, 3000), PPS_3V3_11V}, 4},
      // The object of the contract keeps its place, although an earlier one also covers it
      {"kept", {fixed_pdo(5000, 3000), PPS_3V3_11V, PPS_3V3_11V}, 3},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    const uint32_t rdo = pd.sent[0].data_objects[0];
    ASSERT_EQ(rdo >> 28, 3u);
    // A new request from the new capabilities that does not lead to a new contract
    pd.set_request_voltage(8.2f);
    pd.receive(PD_DATA_SOURCE_CAP, 3, c.caps, PD_SPEC_REV_3);
    ASSERT_EQ(pd.sent.size(), 2u);
    pd.receive(PD_CNTRL_REJECT, 4);
    EXPECT_FLOAT_EQ(pd.contract().voltage(), 7.4f);
    // The contract is still offered, so it stays without a 5 V fallback
    EXPECT_FALSE(pd.retry_request_pending_);

    pd.advance_ms(8000);
    pd.check_pps_keepalive_();
    ASSERT_EQ(pd.sent.size(), 3u);
    EXPECT_EQ(pd.sent[2].data_objects[0], (rdo & 0x0FFFFFFF) | (c.position << 28));
  }
}

// vSafe5V from object 1 at its full 3 A
static constexpr uint32_t REQUEST_5V_3A = (1u << 28) | (1u << 25) | (1u << 24) | (300u << 10) | 300u;

TEST(FUSB302BPd, CapabilitiesThatNoLongerCoverPpsContractFallBackTo5V) {
  struct Case {
    const char *name;
    std::vector<uint32_t> caps;
    float request_voltage;
    // Ends the request for the new capabilities without a contract; id is the next MessageID from the source
    void (*end)(FakePhy &pd, uint8_t &id);
    // Requests sent after the one for the new capabilities, other than repeats of it
    std::vector<uint32_t> then_sent;
  };
  // Object 3 of the old contract is now the 15 V fixed supply, which no request may name
  const std::vector<uint32_t> too_little_current = {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000),
                                                    fixed_pdo(15000, 3000), pps_apdo(33, 110, 40)};
  const std::vector<uint32_t> voltage_outside = {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000), fixed_pdo(15000, 3000),
                                                 pps_apdo(33, 59, 60)};
  const auto reject = [](FakePhy &pd, uint8_t &id) { pd.receive(PD_CNTRL_REJECT, id++ % 8); };
  const Case cases[] = {
      {"too little current, rejected", too_little_current, 7.4f, reject, {REQUEST_5V_3A}},
      {"too little current, Wait until giving up",
       too_little_current,
       7.4f,
       [](FakePhy &pd, uint8_t &id) {
         pd.receive(PD_CNTRL_WAIT, id++ % 8);
         for (int i = 0; i < 20 && pd.request_failures == 0; i++) {
           pd.advance_ms(101);
           pd.check_request_retry_();
           pd.receive(PD_CNTRL_WAIT, id++ % 8);
         }
       },
       {REQUEST_5V_3A}},
      {"too little current, no answer",
       too_little_current,
       7.4f,
       [](FakePhy &pd, uint8_t &) {
         pd.advance_ms(2001);
         pd.check_ams_();
       },
       {REQUEST_5V_3A}},
      // The 5 V request stays due while the source holds SinkTxNG and goes out once it allows it
      {"too little current, rejected, SinkTxNG held for 3 s",
       too_little_current,
       7.4f,
       [](FakePhy &pd, uint8_t &id) {
         pd.receive(PD_CNTRL_REJECT, id++ % 8);
         pd.tx_ok = false;
         for (int i = 0; i < 30; i++) {
           pd.advance_ms(100);
           pd.check_request_retry_();
         }
         EXPECT_TRUE(pd.retry_request_pending_);
         pd.tx_ok = true;
       },
       {REQUEST_5V_3A}},
      {"voltage outside, 9 V request rejected", voltage_outside, 9.0f, reject, {REQUEST_5V_3A}},
      // That request was already for vSafe5V, so it is not repeated
      {"voltage outside, 5 V request rejected", voltage_outside, 7.4f, reject, {}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    pd.set_request_voltage(c.request_voltage);
    uint8_t id = 3;
    pd.receive(PD_DATA_SOURCE_CAP, id++, c.caps, PD_SPEC_REV_3);
    ASSERT_EQ(pd.sent.size(), 2u);
    const size_t caps_request_sent = pd.sent.size();
    c.end(pd, id);
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.pps_keepalive_due_in_(), UINT32_MAX);
    pd.advance_ms(100);
    pd.check_request_retry_();
    pd.advance_ms(15000);
    pd.check_pps_keepalive_();
    pd.check_request_retry_();

    std::vector<uint32_t> then_sent;
    for (size_t i = caps_request_sent; i < pd.sent.size(); i++)
      then_sent.push_back(pd.sent[i].data_objects[0]);
    std::erase(then_sent, pd.sent[1].data_objects[0]);
    EXPECT_EQ(then_sent, c.then_sent);
    // Every request after the new capabilities, the one for them included
    for (size_t i = 1; i < pd.sent.size(); i++)
      EXPECT_NE(pd.sent[i].data_objects[0] >> 28, 3u);
    // The 5 V request got no answer either, so the source is at default power
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
    EXPECT_EQ(pd.contract().value, PackedContract::from(DEFAULT_CONTRACT).value);
  }
}

TEST(FUSB302BPd, FallbackTo5VIsAnsweredLikeAnyRequest) {
  struct Case {
    const char *name;
    void (*answer)(FakePhy &pd);
    PdState state;
    PdContract contract;
    int request_failures;
  };
  static constexpr Case CASES[] = {
      {"accepted",
       [](FakePhy &pd) {
         pd.receive(PD_CNTRL_ACCEPT, 5);
         pd.receive(PD_CNTRL_PS_RDY, 6);
       },
       PdState::PD_STATE_EXPLICIT_CONTRACT, PdContract{PD_PDO_TYPE_FIXED_SUPPLY, 100, 300}, 1},
      // Not followed by another one; the source returns to default power on its own
      {"rejected", [](FakePhy &pd) { pd.receive(PD_CNTRL_REJECT, 5); }, PdState::PD_STATE_PD_TIMEOUT, DEFAULT_CONTRACT,
       2},
      {"no answer",
       [](FakePhy &pd) {
         pd.advance_ms(2001);
         pd.check_ams_();
       },
       PdState::PD_STATE_PD_TIMEOUT, DEFAULT_CONTRACT, 2},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    pd.receive(PD_DATA_SOURCE_CAP, 3,
               {fixed_pdo(5000, 3000), fixed_pdo(9000, 3000), fixed_pdo(15000, 3000), pps_apdo(33, 110, 40)},
               PD_SPEC_REV_3);
    pd.receive(PD_CNTRL_REJECT, 4);
    pd.advance_ms(100);
    pd.check_request_retry_();
    ASSERT_EQ(pd.sent.size(), 3u);
    EXPECT_EQ(pd.sent[2].data_objects[0], REQUEST_5V_3A);
    c.answer(pd);
    EXPECT_EQ(pd.get_state(), c.state);
    EXPECT_EQ(pd.contract().value, PackedContract::from(c.contract).value);
    EXPECT_EQ(pd.request_failures, c.request_failures);
    EXPECT_FALSE(pd.retry_request_pending_);
    pd.advance_ms(15000);
    pd.check_request_retry_();
    pd.check_pps_keepalive_();
    EXPECT_EQ(pd.sent.size(), 3u);
  }
}

TEST(FUSB302BPd, FailedPpsKeepaliveKeepsContract) {
  struct Case {
    const char *name;
    bool send_ok;
    void (*fail)(FakePhy &pd);  // after the keepalive was sent
  };
  static constexpr Case CASES[] = {
      {"Reject", true, [](FakePhy &pd) { pd.receive(PD_CNTRL_REJECT, 3); }},
      {"no answer", true,
       [](FakePhy &pd) {
         EXPECT_EQ(pd.request_failures, 0);
         pd.advance_ms(2001);
         pd.check_pps_keepalive_();
       }},
      {"send fails", false, [](FakePhy &) {}},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    const uint32_t contract = pd.contract().value;
    pd.state_changes = 0;
    pd.send_ok = c.send_ok;
    pd.advance_ms(8000);
    pd.check_pps_keepalive_();
    EXPECT_EQ(pd.send_attempts, 2);
    c.fail(pd);
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.contract().value, contract);
    EXPECT_EQ(pd.state_changes, 0);
    EXPECT_EQ(pd.send_attempts, 2);
  }
}

// The source answers the keepalive with Wait, and the sink repeats it
static void wait_and_repeat(FakePhy &pd, uint8_t &id, uint32_t &since_accepted) {
  const int attempts = pd.send_attempts;
  pd.receive(PD_CNTRL_WAIT, id++ % 8);
  pd.advance_ms(101);
  since_accepted += 101;
  pd.check_request_retry_();
  EXPECT_EQ(pd.send_attempts, attempts + 1);
}

// The request in flight gets no answer in time
static void no_answer(FakePhy &pd, uint32_t &since_accepted) {
  pd.advance_ms(2001);
  since_accepted += 2001;
  pd.check_pps_keepalive_();
}

TEST(FUSB302BPd, LostPpsKeepaliveIsRepeatedSoon) {
  struct Case {
    const char *name;
    bool send_ok;
    // Loses the keepalive just sent; id is the next MessageID from the source
    void (*lose)(FakePhy &pd, uint8_t &id, uint32_t &since_accepted);
  };
  static constexpr Case CASES[] = {
      {"send fails", false, [](FakePhy &, uint8_t &, uint32_t &) {}},
      {"no GoodCRC", true, [](FakePhy &pd, uint8_t &, uint32_t &) { pd.handle_transmit_failed_(); }},
      {"no answer", true, [](FakePhy &pd, uint8_t &, uint32_t &since) { no_answer(pd, since); }},
      {"Wait, then no GoodCRC for the repeat", true,
       [](FakePhy &pd, uint8_t &id, uint32_t &since) {
         wait_and_repeat(pd, id, since);
         pd.handle_transmit_failed_();
       }},
      {"Wait, then Accept without PS_RDY for the repeat", true,
       [](FakePhy &pd, uint8_t &id, uint32_t &since) {
         wait_and_repeat(pd, id, since);
         pd.receive(PD_CNTRL_ACCEPT, id++ % 8);
         no_answer(pd, since);
       }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    EXPECT_FALSE(pd.pps_keepalive_lost_());
    const uint32_t contract = pd.contract().value;
    pd.state_changes = 0;
    uint8_t id = 3;               // next MessageID from the source
    uint32_t since_accepted = 0;  // ms since the last request the source answered
    // Sends the keepalive that is due now and loses it
    auto send_and_lose = [&]() {
      const int attempts = pd.send_attempts;
      pd.send_ok = c.send_ok;
      pd.check_pps_keepalive_();
      pd.send_ok = true;
      EXPECT_EQ(pd.send_attempts, attempts + 1);
      c.lose(pd, id, since_accepted);
    };

    pd.advance_ms(8000);
    since_accepted += 8000;
    send_and_lose();
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_TRUE(pd.pps_keepalive_lost_());

    // Repeated 1 s later, well before the source drops the contract
    int attempts = pd.send_attempts;
    pd.advance_ms(900);
    pd.check_pps_keepalive_();
    pd.check_request_retry_();
    EXPECT_EQ(pd.send_attempts, attempts);
    pd.advance_ms(100);
    since_accepted += 1000;
    EXPECT_LT(since_accepted, 12000u);
    send_and_lose();
    EXPECT_EQ(pd.request_failures, 1);  // reported once per series

    // A keepalive that gets through ends the series
    attempts = pd.send_attempts;
    pd.advance_ms(1000);
    pd.check_pps_keepalive_();
    EXPECT_EQ(pd.send_attempts, attempts + 1);
    pd.receive(PD_CNTRL_ACCEPT, id++ % 8);
    EXPECT_TRUE(pd.pps_keepalive_lost_());  // until PS_RDY
    pd.receive(PD_CNTRL_PS_RDY, id++ % 8);
    EXPECT_FALSE(pd.pps_keepalive_lost_());
    EXPECT_EQ(pd.request_failures, 1);
    pd.advance_ms(8000);
    send_and_lose();
    EXPECT_EQ(pd.request_failures, 2);

    // So does a protocol reset
    pd.reset_protocol_(false);
    EXPECT_FALSE(pd.pps_keepalive_lost_());
    pd.advance_ms(1000);
    send_and_lose();
    EXPECT_EQ(pd.request_failures, 3);

    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.contract().value, contract);
    EXPECT_EQ(pd.state_changes, 0);
  }
}

TEST(FUSB302BPd, KeepaliveWaitRetryThatNeverCompletesIsAKeepaliveLoss) {
  struct Case {
    const char *name;
    // Keeps the repeat after Wait from completing; id is the next MessageID from the source
    void (*end)(FakePhy &pd, uint8_t &id);
  };
  static constexpr Case CASES[] = {
      {"repeat cannot be sent",
       [](FakePhy &pd, uint8_t &) {
         pd.send_ok = false;
         for (int i = 0; i < 20 && pd.retry_request_pending_; i++) {
           pd.advance_ms(101);
           pd.check_request_retry_();
         }
       }},
      {"source never allows the repeat",
       [](FakePhy &pd, uint8_t &) {
         pd.tx_ok = false;
         pd.advance_ms(2001);
         pd.check_request_retry_();
       }},
      {"source keeps answering Wait",
       [](FakePhy &pd, uint8_t &id) {
         for (int i = 0; i < 20 && pd.request_failures == 0; i++) {
           pd.advance_ms(101);
           pd.check_request_retry_();
           pd.receive(PD_CNTRL_WAIT, id++ % 8);
         }
       }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    const uint32_t contract = pd.contract().value;
    pd.state_changes = 0;
    uint8_t id = 3;
    pd.advance_ms(8000);
    pd.check_pps_keepalive_();
    pd.receive(PD_CNTRL_WAIT, id++ % 8);
    ASSERT_TRUE(pd.retry_request_pending_);
    c.end(pd, id);
    EXPECT_FALSE(pd.retry_request_pending_);
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.contract().value, contract);

    // Repeated 1 s later like any lost keepalive
    pd.send_ok = true;
    pd.tx_ok = true;
    const int attempts = pd.send_attempts;
    pd.advance_ms(900);
    pd.check_pps_keepalive_();
    EXPECT_EQ(pd.send_attempts, attempts);
    pd.advance_ms(100);
    pd.check_pps_keepalive_();
    ASSERT_EQ(pd.send_attempts, attempts + 1);
    EXPECT_EQ(pd.sent.back().type, PD_DATA_REQUEST);
    // Losing that one too is the same series, so it is not reported again
    pd.handle_transmit_failed_();
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.contract().value, contract);
    EXPECT_EQ(pd.state_changes, 0);
  }
}

TEST(FUSB302BPd, UnfinishedNewRequestKeepsKeepaliveDeadline) {
  struct Case {
    const char *name;
    void (*answer)(FakePhy &pd);  // the source's answer to the request for a new voltage, MessageIDs from 4
    uint32_t caps_after_ms;       // Source_Capabilities this long after the Accept of the PPS contract
    uint32_t answer_ms;           // time the answer takes
  };
  static constexpr Case CASES[] = {
      {"no answer",
       [](FakePhy &pd) {
         pd.advance_ms(2001);
         pd.check_ams_();
       },
       5000, 2001},
      {"Reject", [](FakePhy &pd) { pd.receive(PD_CNTRL_REJECT, 4); }, 7000, 0},
      {"Wait, then Reject for the repeat",
       [](FakePhy &pd) {
         pd.receive(PD_CNTRL_WAIT, 4);
         pd.advance_ms(101);
         pd.check_request_retry_();
         ASSERT_EQ(pd.sent.size(), 3u);
         pd.receive(PD_CNTRL_REJECT, 5);
       },
       7000, 101},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    const uint32_t rdo = pd.sent[0].data_objects[0];
    const uint32_t contract = pd.contract().value;
    pd.advance_ms(c.caps_after_ms);
    pd.set_request_voltage(8.2f);
    pd.receive_pps_caps(3);
    ASSERT_EQ(pd.sent.size(), 2u);
    c.answer(pd);
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.contract().value, contract);

    // The keepalive is still due 8 s after the Accept
    const size_t sent = pd.sent.size();
    pd.advance_ms(7900 - c.caps_after_ms - c.answer_ms);
    pd.check_pps_keepalive_();
    EXPECT_EQ(pd.sent.size(), sent);
    pd.advance_ms(100);
    pd.check_pps_keepalive_();
    ASSERT_EQ(pd.sent.size(), sent + 1);
    EXPECT_EQ(pd.sent.back().data_objects[0], rdo);
  }
}

TEST(FUSB302BPd, UnansweredNewRequestPastKeepaliveDeadlineSendsKeepaliveAtOnce) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  const uint32_t contract = pd.contract().value;
  pd.advance_ms(7000);
  pd.set_request_voltage(8.2f);
  pd.receive_pps_caps(3);
  ASSERT_EQ(pd.sent.size(), 2u);
  // 9001 ms after the Accept of the PPS contract
  pd.advance_ms(2001);
  pd.check_ams_();
  EXPECT_EQ(pd.request_failures, 1);
  EXPECT_EQ(pd.contract().value, contract);

  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent.back().data_objects[0], rdo);
}

TEST(FUSB302BPd, AcceptedNewRequestMovesKeepaliveDeadline) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  pd.advance_ms(7000);
  pd.set_request_voltage(8.2f);
  pd.receive_pps_caps(3);
  ASSERT_EQ(pd.sent.size(), 2u);
  const uint32_t rdo = pd.sent[1].data_objects[0];
  pd.receive(PD_CNTRL_ACCEPT, 4);
  // The deadline follows the Accept, not PS_RDY
  pd.advance_ms(300);
  pd.receive(PD_CNTRL_PS_RDY, 5);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 8.2f);
  pd.advance_ms(7600);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 2u);
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].data_objects[0], rdo);
}

TEST(FUSB302BPd, LostRequestForNewSourceCapsIsNotAKeepalive) {
  struct Case {
    const char *name;
    std::vector<uint32_t> caps;
    void (*lose)(FakePhy &pd);  // the request is acknowledged but not answered when this does nothing
  };
  const Case cases[] = {
      {"PPS offered, no GoodCRC", {PDO_5V, PDO_9V, PPS_3V3_11V}, [](FakePhy &pd) { pd.handle_transmit_failed_(); }},
      {"PPS offered, no answer", {PDO_5V, PDO_9V, PPS_3V3_11V}, [](FakePhy &) {}},
      {"fixed only, no GoodCRC", {PDO_5V, PDO_9V}, [](FakePhy &pd) { pd.handle_transmit_failed_(); }},
      {"fixed only, no answer", {PDO_5V, PDO_9V}, [](FakePhy &) {}},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    // One keepalive that gets through
    pd.advance_ms(8000);
    pd.check_pps_keepalive_();
    pd.receive(PD_CNTRL_ACCEPT, 3);
    pd.receive(PD_CNTRL_PS_RDY, 4);
    ASSERT_EQ(pd.sent.size(), 2u);
    uint8_t id = 5;
    // The source sends new capabilities by itself, twice, and both requests for them get lost
    for (int series = 1; series <= 2; series++) {
      SCOPED_TRACE(::testing::Message() << "series " << series);
      const int attempts = pd.send_attempts;
      pd.receive(PD_DATA_SOURCE_CAP, id++ % 8, c.caps, PD_SPEC_REV_3);
      ASSERT_EQ(pd.send_attempts, attempts + 1);
      EXPECT_EQ(pd.sent.back().type, PD_DATA_REQUEST);
      c.lose(pd);
      pd.advance_ms(2001);
      pd.check_ams_();
      // A failed request, reported every time
      EXPECT_EQ(pd.request_failures, series);
      // And no keepalive repeat 1 s later
      pd.advance_ms(1000);
      pd.check_pps_keepalive_();
      pd.check_request_retry_();
      EXPECT_EQ(pd.send_attempts, attempts + 1);
    }
  }
}

TEST(FUSB302BPd, RejectedPpsKeepaliveIsRepeatedAfter8Seconds) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  pd.advance_ms(8000);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 2u);
  pd.receive(PD_CNTRL_REJECT, 3);
  EXPECT_EQ(pd.request_failures, 1);
  pd.advance_ms(7900);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 2u);
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 3u);
}

TEST(FUSB302BPd, PpsKeepaliveWaitIsRetried) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  pd.state_changes = 0;
  pd.advance_ms(8000);
  pd.check_pps_keepalive_();
  pd.receive(PD_CNTRL_WAIT, 3);
  EXPECT_TRUE(pd.retry_request_pending_);
  pd.advance_ms(101);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 2u);
  pd.check_request_retry_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].data_objects[0], rdo);
  pd.receive(PD_CNTRL_ACCEPT, 4);
  pd.receive(PD_CNTRL_PS_RDY, 5);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_EQ(pd.state_changes, 0);
  EXPECT_EQ(pd.request_failures, 0);
}

TEST(FUSB302BPd, PpsKeepaliveWaitsForSinkTxOk) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  pd.tx_ok = false;
  pd.advance_ms(8000);
  pd.check_pps_keepalive_();
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 1u);
  EXPECT_GT(pd.tx_ok_checks, 0);
  EXPECT_EQ(pd.request_failures, 0);

  // Held back for more than 2 s past its due time, it counts as lost
  pd.advance_ms(1950);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.request_failures, 0);
  pd.advance_ms(51);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.request_failures, 1);
  EXPECT_TRUE(pd.pps_keepalive_lost_());
  // Reported once while the source keeps holding it back
  for (int i = 0; i < 6; i++) {
    pd.advance_ms(500);
    pd.check_pps_keepalive_();
  }
  EXPECT_EQ(pd.request_failures, 1);
  EXPECT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);

  pd.tx_ok = true;
  pd.advance_ms(1000);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].data_objects[0], pd.sent[0].data_objects[0]);
}

TEST(FUSB302BPd, HeldBackPpsKeepaliveGoesOutAsSoonAsAllowed) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  pd.tx_ok = false;
  pd.advance_ms(8000);
  pd.check_pps_keepalive_();
  pd.advance_ms(2001);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.request_failures, 1);
  ASSERT_EQ(pd.sent.size(), 1u);

  // Nothing was sent, so it stays due
  pd.tx_ok = true;
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].data_objects[0], pd.sent[0].data_objects[0]);
}

TEST(FUSB302BPd, PpsKeepaliveDueWithin) {
  struct Case {
    uint32_t since_request;  // ms since the Accept
    uint32_t within;
    bool due;
  };
  // Time on the host keeps running, so cases that are not due keep 50 ms of margin
  static constexpr Case CASES[] = {
      {2950, 5000, false}, {3000, 5000, true}, {0, 8000, true}, {0, 9000, true}, {7950, 0, false}, {8000, 0, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.since_request << " ms after the Accept, within " << c.within << " ms");
    FakePhy pd;
    pd.negotiate_pps(7.4f);
    pd.advance_ms(c.since_request);
    EXPECT_EQ(pd.pps_keepalive_due_within_(c.within), c.due);
  }
}

TEST(FUSB302BPd, PpsKeepaliveDueIn) {
  // Time on the host keeps running, so each check allows 50 ms
  FakePhy fixed;
  EXPECT_EQ(fixed.pps_keepalive_due_in_(), UINT32_MAX);
  fixed.attach();
  fixed.negotiate(PD_SPEC_REV_3);
  EXPECT_EQ(fixed.pps_keepalive_due_in_(), UINT32_MAX);

  FakePhy pd;
  pd.negotiate_pps(7.4f);
  EXPECT_GT(pd.pps_keepalive_due_in_(), 7950u);
  EXPECT_LE(pd.pps_keepalive_due_in_(), 8000u);
  pd.advance_ms(7000);
  EXPECT_GT(pd.pps_keepalive_due_in_(), 950u);
  EXPECT_LE(pd.pps_keepalive_due_in_(), 1000u);
  pd.advance_ms(1000);
  EXPECT_EQ(pd.pps_keepalive_due_in_(), 0u);
  pd.advance_ms(5000);
  EXPECT_EQ(pd.pps_keepalive_due_in_(), 0u);

  // A lost keepalive is due again after the retry delay
  pd.send_ok = false;
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.request_failures, 1);
  EXPECT_GT(pd.pps_keepalive_due_in_(), 950u);
  EXPECT_LE(pd.pps_keepalive_due_in_(), 1000u);
}

TEST(FUSB302BPd, PpsKeepaliveSentEarlyWithLead) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  pd.advance_ms(2950);
  pd.check_pps_keepalive_(5000);
  EXPECT_EQ(pd.sent.size(), 1u);
  pd.advance_ms(50);  // 3000 ms after the Accept
  pd.check_pps_keepalive_(5000);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].data_objects[0], rdo);
  pd.check_pps_keepalive_(5000);
  EXPECT_EQ(pd.sent.size(), 2u);

  // The next one counts from this keepalive
  pd.receive(PD_CNTRL_ACCEPT, 3);
  pd.receive(PD_CNTRL_PS_RDY, 4);
  EXPECT_FALSE(pd.pps_keepalive_due_within_(0));
  pd.advance_ms(7900);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 2u);
  pd.advance_ms(100);
  pd.check_pps_keepalive_();
  EXPECT_EQ(pd.sent.size(), 3u);
}

TEST(FUSB302BPd, NoPpsKeepaliveOutsidePpsContract) {
  struct Case {
    const char *name;
    void (*setup)(FakePhy &pd);
  };
  static constexpr Case CASES[] = {
      {"fixed contract",
       [](FakePhy &pd) {
         pd.set_pps(true);
         pd.set_request_voltage(9);
         pd.receive_pps_caps(0);
         pd.receive(PD_CNTRL_ACCEPT, 1);
         pd.receive(PD_CNTRL_PS_RDY, 2);
       }},
      {"new fixed contract",
       [](FakePhy &pd) {
         pd.negotiate_pps(7.4f);
         pd.set_request_voltage(9);
         pd.receive_pps_caps(3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         pd.receive(PD_CNTRL_PS_RDY, 5);
       }},
      {"PPS accepted, no PS_RDY yet",
       [](FakePhy &pd) {
         pd.set_pps(true);
         pd.set_request_voltage(7.4f);
         pd.receive_pps_caps(0);
         pd.receive(PD_CNTRL_ACCEPT, 1);
       }},
      {"detach",
       [](FakePhy &pd) {
         pd.negotiate_pps(7.4f);
         pd.detach();
       }},
      {"hard reset",
       [](FakePhy &pd) {
         pd.negotiate_pps(7.4f);
         pd.hard_reset();
       }},
      {"chip error",
       [](FakePhy &pd) {
         pd.negotiate_pps(7.4f);
         pd.chip_error();
       }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    c.setup(pd);
    EXPECT_FALSE(pd.pps_keepalive_due_within_(8000));
    const size_t sent = pd.sent.size();
    for (int i = 0; i < 3; i++) {
      pd.advance_ms(8000);
      pd.check_pps_keepalive_();
    }
    EXPECT_EQ(pd.sent.size(), sent);
  }
}

TEST(FUSB302BPd, SinkCapUsesPpsObjectForNonFixedVoltage) {
  struct Case {
    float request;
    PdSpecRevision rev;
    bool pps;
    uint32_t object;  // the second object, after the 5 V one
  };
  // Sink SPR PPS APDO: min = max = request, 3 A, nothing else set; or a fixed supply at the request, 3 A
  static constexpr Case CASES[] = {
      {7.4f, PD_SPEC_REV_3, true, pps_apdo(74, 74, 60)},
      {11.0f, PD_SPEC_REV_3, true, pps_apdo(110, 110, 60)},
      {9.0f, PD_SPEC_REV_3, true, fixed_pdo(9000, 3000)},
      {12.0f, PD_SPEC_REV_3, true, fixed_pdo(12000, 3000)},
      {15.0f, PD_SPEC_REV_3, true, fixed_pdo(15000, 3000)},
      {20.0f, PD_SPEC_REV_3, true, fixed_pdo(20000, 3000)},
      {7.4f, PD_SPEC_REV_3, false, fixed_pdo(7400, 3000)},
      // PD 2.0 has no augmented objects
      {7.4f, PD_SPEC_REV_2, true, fixed_pdo(7400, 3000)},
      {11.0f, PD_SPEC_REV_2, true, fixed_pdo(11000, 3000)},
      {9.0f, PD_SPEC_REV_2, true, fixed_pdo(9000, 3000)},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.request << " V, pps " << c.pps << ", revision " << int(c.rev) + 1);
    FakePhy pd;
    pd.set_pps(c.pps);
    pd.set_request_voltage(c.request);
    pd.receive_source_caps(0, c.rev);
    pd.receive(PD_CNTRL_GET_SINK_CAP, 1);
    ASSERT_EQ(pd.sent.size(), 2u);
    const PdMsg &caps = pd.sent[1];
    ASSERT_EQ(caps.type, PD_DATA_SINK_CAP);
    ASSERT_EQ(caps.num_of_obj, 2);
    // 5 V fixed supply with Higher Capability first
    EXPECT_EQ(caps.data_objects[0] >> 30, 0u);
    EXPECT_EQ((caps.data_objects[0] >> 10) & 0x3FF, 100u);
    EXPECT_TRUE(caps.data_objects[0] & (1u << 28));
    EXPECT_EQ(caps.data_objects[1], c.object);
  }
}

// Charger description: source capabilities, extended information and power sharing

static constexpr uint32_t variable_pdo(uint16_t min_mv, uint16_t max_mv, uint16_t ma) {
  return (static_cast<uint32_t>(PD_PDO_TYPE_VARIABLE_SUPPLY) << 30) | ((max_mv / 50u) << 20) | ((min_mv / 50u) << 10) |
         (ma / 10u);
}
static constexpr uint32_t battery_pdo(uint16_t min_mv, uint16_t max_mv, uint32_t mw) {
  return (static_cast<uint32_t>(PD_PDO_TYPE_BATTERY) << 30) | ((max_mv / 50u) << 20) | ((min_mv / 50u) << 10) |
         (mw / 250u);
}
// Fixed supply flags, only valid in the first object
static constexpr uint32_t DUAL_ROLE_POWER = 1u << 29;
static constexpr uint32_t USB_SUSPEND = 1u << 28;
static constexpr uint32_t UNCONSTRAINED_POWER = 1u << 27;
static constexpr uint32_t USB_COMMUNICATIONS = 1u << 26;
static constexpr uint32_t DUAL_ROLE_DATA = 1u << 25;
static constexpr uint32_t UNCHUNKED_EXTENDED = 1u << 24;
static constexpr uint32_t EPR_MODE = 1u << 23;
static constexpr uint32_t ALL_FLAGS =
    DUAL_ROLE_POWER | UNCONSTRAINED_POWER | USB_COMMUNICATIONS | DUAL_ROLE_DATA | UNCHUNKED_EXTENDED | EPR_MODE;
// Source_Capabilities_Extended source inputs field
static constexpr uint8_t EXTERNAL_SUPPLY = 1u << 0;
static constexpr uint8_t INTERNAL_BATTERY = 1u << 2;
static constexpr uint32_t PDO_5V_3A = fixed_pdo(5000, 3000);
static constexpr uint32_t PDO_9V_3A = fixed_pdo(9000, 3000);
static constexpr uint32_t PDO_20V_3A25 = fixed_pdo(20000, 3250);
static constexpr uint32_t PPS_3V3_11V_5A = pps_apdo(33, 110, 100);
static constexpr uint32_t PPS_3V3_21V_3A25 = pps_apdo(33, 210, 65);
static constexpr uint32_t BAT_5_20V_60W = battery_pdo(5000, 20000, 60000);
// Adjustable voltage supplies are augmented objects but not SPR PPS
static constexpr uint32_t EPR_AVS_APDO = pps_apdo(150, 210, 100) | (1u << 28);
static constexpr uint32_t SPR_AVS_APDO = pps_apdo(90, 200, 100) | (2u << 28);

static SourceCapabilities make_caps(const std::vector<uint32_t> &objects, PdSpecRevision rev = PD_SPEC_REV_3) {
  SourceCapabilities caps;
  caps.count = objects.size();
  caps.revision = rev;
  for (size_t i = 0; i < objects.size(); i++)
    caps.objects[i] = objects[i];
  return caps;
}
static SourceCapabilities seven_object_caps() {
  return make_caps(
      {PDO_5V_3A, PDO_9V_3A, fixed_pdo(15000, 3000), PDO_20V_3A25, PPS_3V3_11V_5A, PPS_3V3_21V_3A25, BAT_5_20V_60W});
}
static void set_extended(SourceInfo &info, uint16_t vid, uint8_t inputs, uint8_t pdp) {
  const auto data = source_cap_extended(vid, inputs, pdp);
  memcpy(info.extended, data.data(), data.size());
  info.extended_valid = true;
}
static void set_manufacturer(SourceInfo &info, uint16_t vid, uint16_t pid, const char *name) {
  info.manufacturer_vid = vid;
  info.manufacturer_pid = pid;
  strncpy(info.manufacturer, name, sizeof(info.manufacturer) - 1);
  info.manufacturer_valid = true;
}
// A PD 3.0 charger in an explicit contract offering 5 V 3 A, 9 V 3 A and 20 V 3.25 A (65 W)
static SourceInfo charger_info() {
  SourceInfo info;
  info.caps = make_caps({PDO_5V_3A, PDO_9V_3A, PDO_20V_3A25});
  info.connected = true;
  info.explicit_contract = true;
  info.caps_current = true;
  return info;
}
// Everything a charger can report, with the longest name
static SourceInfo full_charger_info() {
  SourceInfo info = charger_info();
  info.caps.objects[0] |= ALL_FLAGS;
  set_extended(info, 0x2B01, EXTERNAL_SUPPLY | INTERNAL_BATTERY, 255);
  info.extended[8] = 255;
  info.extended[9] = 255;
  set_manufacturer(info, 0x2B01, 0x1234, "ABCDEFGHIJKLMNOPQRSTUV");
  return info;
}
static std::string capabilities_text(const SourceCapabilities &caps) {
  char buffer[256];
  format_source_capabilities(caps, buffer, sizeof(buffer));
  return buffer;
}
static std::string charger_text(const SourceInfo &info) {
  char buffer[256];
  format_charger(info, buffer, sizeof(buffer));
  return buffer;
}

TEST(FUSB302BPd, SourceCapabilitiesText) {
  struct Case {
    std::vector<uint32_t> objects;
    const char *text;
  };
  const Case cases[] = {
      {{PDO_5V_3A}, "5V 3A"},
      {{PDO_20V_3A25}, "20V 3.25A"},
      {{fixed_pdo(9000, 2220)}, "9V 2.22A"},
      {{fixed_pdo(5050, 500)}, "5.05V 0.5A"},
      // Flags and peak current are not part of the offer
      {{PDO_5V_3A | ALL_FLAGS | USB_SUSPEND | (3u << 20)}, "5V 3A"},
      {{variable_pdo(5000, 12000, 2000)}, "VAR 5-12V 2A"},
      {{variable_pdo(3300, 5050, 500)}, "VAR 3.3-5.05V 0.5A"},
      {{BAT_5_20V_60W}, "BAT 5-20V 60W"},
      {{battery_pdo(5000, 20000, 15250)}, "BAT 5-20V 15.25W"},
      {{PPS_3V3_11V_5A}, "PPS 3.3-11V 5A"},
      {{PPS_3V3_21V_3A25}, "PPS 3.3-21V 3.25A"},
      {{pps_apdo(50, 59, 60)}, "PPS 5-5.9V 3A"},
      {{PPS_3V3_11V | (1u << 27)}, "PPS 3.3-11V 3A"},  // PPS power limited
      {{EPR_AVS_APDO}, "APDO"},
      {{SPR_AVS_APDO}, "APDO"},
      {{PDO_5V_3A, SPR_AVS_APDO, variable_pdo(5000, 12000, 2000)}, "5V 3A, APDO, VAR 5-12V 2A"},
      {{PDO_5V_3A, PDO_9V_3A, fixed_pdo(15000, 3000), PDO_20V_3A25, PPS_3V3_11V_5A, PPS_3V3_21V_3A25, BAT_5_20V_60W},
       "5V 3A, 9V 3A, 15V 3A, 20V 3.25A, PPS 3.3-11V 5A, PPS 3.3-21V 3.25A, BAT 5-20V 60W"},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.text);
    EXPECT_EQ(capabilities_text(make_caps(c.objects)), c.text);
  }
}

TEST(FUSB302BPd, TextIsCutToTheBuffer) {
  struct Case {
    const char *name;
    void (*format)(char *buffer, size_t size);
  };
  static constexpr Case CASES[] = {
      {"source capabilities",
       [](char *buffer, size_t size) { format_source_capabilities(seven_object_caps(), buffer, size); }},
      {"charger", [](char *buffer, size_t size) { format_charger(full_charger_info(), buffer, size); }},
  };
  static constexpr size_t SIZES[] = {0, 1, 2, 9, 30};
  for (const auto &c : CASES) {
    char full[256];
    c.format(full, sizeof(full));
    const std::string text = full;
    ASSERT_GT(text.size(), 30u);
    for (const size_t size : SIZES) {
      SCOPED_TRACE(::testing::Message() << c.name << " in " << size << " bytes");
      char buffer[64];
      memset(buffer, '#', sizeof(buffer));
      c.format(buffer, size);
      if (size != 0)
        EXPECT_EQ(std::string(buffer), text.substr(0, size - 1));
      for (size_t i = size; i < sizeof(buffer); i++)
        EXPECT_EQ(buffer[i], '#');
    }
  }
}

TEST(FUSB302BPd, SourceCapabilityMaxima) {
  struct Case {
    std::vector<uint32_t> objects;
    const char *name;
    float voltage;
    float current;
    float power;
  };
  const Case cases[] = {
      {{PDO_5V_3A, PDO_9V_3A, fixed_pdo(20000, 2250)}, "fixed", 20.0f, 3.0f, 45.0f},
      {{fixed_pdo(5000, 1000), variable_pdo(5000, 12000, 2000)},
       "variable uses its maximum voltage",
       12.0f,
       2.0f,
       24.0f},
      {{fixed_pdo(5000, 1000), BAT_5_20V_60W}, "battery gives power, not current", 20.0f, 1.0f, 60.0f},
      {{PDO_5V_3A, PPS_3V3_11V_5A}, "PPS uses maximum voltage and current", 11.0f, 5.0f, 55.0f},
      {{PDO_5V_3A, PDO_20V_3A25, pps_apdo(33, 210, 100) | (1u << 27)},
       "power limited PPS gives voltage and current, not power",
       21.0f,
       5.0f,
       65.0f},
      {{PDO_5V_3A, EPR_AVS_APDO, SPR_AVS_APDO}, "other APDOs are not offers", 5.0f, 3.0f, 15.0f},
      {{PDO_5V_3A, PDO_9V_3A, fixed_pdo(15000, 3000), PDO_20V_3A25, PPS_3V3_11V_5A, PPS_3V3_21V_3A25, BAT_5_20V_60W},
       "seven objects",
       21.0f,
       5.0f,
       68.25f},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    const auto maxima = source_capability_maxima(make_caps(c.objects));
    EXPECT_FLOAT_EQ(maxima.voltage, c.voltage);
    EXPECT_FLOAT_EQ(maxima.current, c.current);
    EXPECT_FLOAT_EQ(maxima.power, c.power);
  }
}

TEST(FUSB302BPd, SourceCapabilitiesEquality) {
  struct Case {
    const char *name;
    void (*change)(SourceCapabilities &caps);
    bool equal;
  };
  static constexpr Case CASES[] = {
      {"same offer", [](SourceCapabilities &) {}, true},
      {"one object differs", [](SourceCapabilities &caps) { caps.objects[1] = fixed_pdo(9000, 2000); }, false},
      {"one object more",
       [](SourceCapabilities &caps) {
         caps.objects[caps.count] = PDO_20V_3A25;
         caps.count++;
       },
       false},
      {"one object less", [](SourceCapabilities &caps) { caps.count--; }, false},
      // The revision is in the message header, not in the offer
      {"other revision", [](SourceCapabilities &caps) { caps.revision = PD_SPEC_REV_2; }, true},
      {"other flags", [](SourceCapabilities &caps) { caps.objects[0] ^= ALL_FLAGS; }, true},
      {"other peak current", [](SourceCapabilities &caps) { caps.objects[1] |= 3u << 20; }, true},
      {"unused objects differ", [](SourceCapabilities &caps) { caps.objects[6] = PDO_9V_3A; }, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    const SourceCapabilities caps = make_caps({PDO_5V_3A, PDO_9V_3A, PDO_20V_3A25});
    SourceCapabilities other = caps;
    c.change(other);
    EXPECT_EQ(caps == other, c.equal);
    EXPECT_EQ(other == caps, c.equal);
  }
}

TEST(FUSB302BPd, ChargerText) {
  struct Case {
    const char *name;
    const char *text;
    void (*setup)(SourceInfo &info);
  };
  static constexpr Case CASES[] = {
      {"detached", "Detached",
       [](SourceInfo &info) {
         info.connected = false;
         info.explicit_contract = false;
       }},
      // Known capabilities stay visible without a contract
      {"negotiation ended without PD", "PD 3.0, 65W",
       [](SourceInfo &info) {
         info.explicit_contract = false;
         info.pd_timeout = true;
       }},
      {"negotiation ended without PD, extended block known", "VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1",
       [](SourceInfo &info) {
         info.explicit_contract = false;
         info.pd_timeout = true;
         set_extended(info, 0x2B01, 0, 45);
       }},
      {"negotiation ended without capabilities", "USB-C, no PD",
       [](SourceInfo &info) {
         info.explicit_contract = false;
         info.pd_timeout = true;
         info.caps_current = false;
         info.caps = {};
       }},
      // Empty text is not published
      {"capabilities not known yet", "",
       [](SourceInfo &info) {
         info.explicit_contract = false;
         info.caps_current = false;
         info.caps = {};
       }},
      {"PD 2.0", "PD 2.0, 65W", [](SourceInfo &info) { info.caps.revision = PD_SPEC_REV_2; }},
      {"PD 3.0", "PD 3.0, 65W", [](SourceInfo &) {}},
      {"rated power of the offers keeps its decimals", "PD 3.0, 19.98W",
       [](SourceInfo &info) { info.caps = make_caps({PDO_5V_3A, fixed_pdo(9000, 2220)}); }},
      {"rated power of a PPS offer", "PD 3.0, 105W",
       [](SourceInfo &info) { info.caps = make_caps({PDO_5V_3A, pps_apdo(33, 210, 100)}); }},
      {"power limited PPS offer", "PD 3.0, 65W",
       [](SourceInfo &info) { info.caps = make_caps({PDO_5V_3A, PDO_20V_3A25, pps_apdo(33, 210, 100) | (1u << 27)}); }},
      {"rated power from the extended block", "VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1",
       [](SourceInfo &info) { set_extended(info, 0x2B01, 0, 45); }},
      {"extended block without a rating", "VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1",
       [](SourceInfo &info) { set_extended(info, 0x2B01, 0, 0); }},
      {"extended block without a vendor", "PD 3.0, 45W, FW 3 HW 1",
       [](SourceInfo &info) { set_extended(info, 0xFFFF, 0, 45); }},
      {"manufacturer name", "Anker, VID 0x291A PID 0x0001, PD 3.0, 65W",
       [](SourceInfo &info) { set_manufacturer(info, 0x291A, 0x0001, "Anker"); }},
      {"internal battery", "VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1, internal battery",
       [](SourceInfo &info) { set_extended(info, 0x2B01, INTERNAL_BATTERY, 45); }},
      {"external supply", "VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1, external supply",
       [](SourceInfo &info) { set_extended(info, 0x2B01, EXTERNAL_SUPPLY, 45); }},
      // Bit 1 (external supply unconstrained) is not shown
      {"both inputs", "VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1, external supply, internal battery",
       [](SourceInfo &info) { set_extended(info, 0x2B01, 0x07, 45); }},
      {"everything",
       "Anker, VID 0x2B01 PID 0x1234, PD 3.0, 45W, FW 3 HW 1, unconstrained power, USB data, dual role power, dual "
       "role "
       "data, unchunked messages, EPR, internal battery",
       [](SourceInfo &info) {
         info.caps.objects[0] |= ALL_FLAGS | USB_SUSPEND;
         set_extended(info, 0x2B01, INTERNAL_BATTERY, 45);
         set_manufacturer(info, 0x2B01, 0x1234, "Anker");
       }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    SourceInfo info = charger_info();
    c.setup(info);
    EXPECT_EQ(charger_text(info), c.text);
  }
}

TEST(FUSB302BPd, ChargerListsFirstObjectFlags) {
  struct Case {
    const char *text;  // empty: no flag shown
    uint32_t flags;
    bool second_object;
  };
  static constexpr Case CASES[] = {
      {"unconstrained power", UNCONSTRAINED_POWER, false},
      {"USB data", USB_COMMUNICATIONS, false},
      {"dual role power", DUAL_ROLE_POWER, false},
      {"dual role data", DUAL_ROLE_DATA, false},
      {"unchunked messages", UNCHUNKED_EXTENDED, false},
      {"EPR", EPR_MODE, false},
      {"", USB_SUSPEND, false},
      // Only the first object carries flags
      {"", ALL_FLAGS, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << "flags 0x" << std::hex << c.flags << " in object " << (c.second_object + 1));
    SourceInfo info = charger_info();
    info.caps.objects[c.second_object ? 1 : 0] |= c.flags;
    EXPECT_EQ(charger_text(info), std::string("PD 3.0, 65W") + (c.text[0] != '\0' ? ", " : "") + c.text);
  }
}

TEST(FUSB302BPd, ChargerTextFitsHomeAssistant) {
  char buffer[400];
  memset(buffer, '#', sizeof(buffer));
  format_charger(full_charger_info(), buffer, sizeof(buffer));
  const size_t length = strnlen(buffer, sizeof(buffer));
  EXPECT_LE(length, 255u);
  EXPECT_EQ(std::string(buffer).rfind("ABCDEFGHIJKLMNOPQRSTUV, VID 0x2B01 PID 0x1234, PD 3.0, 255W, FW 255 HW 255", 0),
            0u);
  for (size_t i = 256; i < sizeof(buffer); i++)
    EXPECT_EQ(buffer[i], '#');
}

TEST(FUSB302BPd, PowerSharingNames) {
  struct Case {
    const char *name;
    PowerSharing sharing;
  };
  static constexpr Case CASES[] = {
      {"unknown", PowerSharing::POWER_SHARING_UNKNOWN},
      {"seamless", PowerSharing::POWER_SHARING_SEAMLESS},
      {"interrupts power", PowerSharing::POWER_SHARING_INTERRUPTS_POWER},
  };
  for (const auto &c : CASES)
    EXPECT_STREQ(power_sharing_name(c.sharing), c.name);
}

TEST(FUSB302BPd, ExtendedHeaderForChunkZero) {
  struct Case {
    uint16_t size;
    uint16_t header;  // chunked, chunk 0, no chunk request, data size
  };
  static constexpr Case CASES[] = {{0, 0x8000}, {2, 0x8002}, {25, 0x8019}, {26, 0x801A}};
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.size << " bytes");
    EXPECT_EQ(make_extended_header(c.size), c.header);
  }
}

TEST(FUSB302BPd, ParseExtendedData) {
  struct Case {
    const char *name;
    uint16_t header;
    uint8_t data_size;  // bytes of data packed into the message
    uint8_t objects;
    uint8_t capacity;
    bool extended;
    bool ok;
  };
  static constexpr Case CASES[] = {
      {"Source_Capabilities_Extended, 25 bytes", 0x8019, 25, 7, 26, true, true},
      {"Source_Capabilities_Extended, 24 bytes", 0x8018, 24, 7, 26, true, true},
      {"Manufacturer_Info, 9 bytes", 0x8009, 9, 3, 26, true, true},
      {"data block fills the capacity", 0x8019, 25, 7, 25, true, true},
      {"request for the next chunk", 0x8419, 25, 7, 26, true, false},
      {"chunk 1", 0x8819, 25, 7, 26, true, false},
      {"data size beyond the message", 0x8019, 25, 4, 26, true, false},
      {"data size beyond the capacity", 0x8019, 25, 7, 24, true, false},
      {"not an extended message", 0x8019, 25, 7, 26, false, false},
      {"no data objects", 0x8019, 25, 0, 26, true, false},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    std::vector<uint8_t> data(c.data_size);
    for (size_t i = 0; i < data.size(); i++)
      data[i] = 0x40 + i;
    const auto objects = extended_objects(data, c.header);
    PdMsg msg;
    msg.type = PD_EXT_SOURCE_CAP_EXTENDED;
    msg.spec_rev = PD_SPEC_REV_3;
    msg.extended = c.extended;
    msg.num_of_obj = c.objects;
    for (size_t i = 0; i < c.objects && i < objects.size(); i++)
      msg.data_objects[i] = objects[i];
    uint8_t out[32];
    memset(out, 0xEE, sizeof(out));
    size_t size = 99;
    EXPECT_EQ(parse_extended_data(msg, out, c.capacity, size), c.ok);
    for (size_t i = c.capacity; i < sizeof(out); i++)
      EXPECT_EQ(out[i], 0xEE);
    if (!c.ok)
      continue;
    ASSERT_EQ(size, c.data_size);
    for (size_t i = 0; i < size; i++)
      EXPECT_EQ(out[i], data[i]);
  }
}

TEST(FUSB302BPd, SourceInfoQueriesFillCharger) {
  FakePhy pd;
  pd.set_query_source_info(true);
  pd.attach();
  pd.receive_source_caps(0, PD_SPEC_REV_3);
  pd.check_source_info_queries_();
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.check_source_info_queries_();
  // Only the request so far: the queries wait for the first PS_RDY
  ASSERT_EQ(pd.sent.size(), 1u);
  // Not published while the contract is open
  EXPECT_EQ(charger_text(pd.source_info_), "");
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(charger_text(pd.source_info_), "PD 3.0, 45W");
  pd.sent.clear();

  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
  EXPECT_FALSE(pd.sent[0].extended);
  EXPECT_EQ(pd.sent[0].num_of_obj, 0);
  EXPECT_EQ(pd.sent[0].spec_rev, PD_SPEC_REV_3);
  pd.check_source_info_queries_();
  EXPECT_EQ(pd.sent.size(), 1u);
  int changes = pd.source_info_changes;
  pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, 3, source_cap_extended(0x2B01, 0, 65));
  EXPECT_EQ(pd.sent.size(), 1u);
  EXPECT_GT(pd.source_info_changes, changes);

  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_EXT_GET_MANUFACTURER_INFO);
  EXPECT_TRUE(pd.sent[1].extended);
  EXPECT_EQ(pd.sent[1].spec_rev, PD_SPEC_REV_3);
  ASSERT_EQ(pd.sent[1].num_of_obj, 1);
  // Chunked, chunk 0, 2 data bytes: target 0 (port), reference 0
  EXPECT_EQ(pd.sent[1].data_objects[0], 0x8002u);
  changes = pd.source_info_changes;
  pd.receive_extended(PD_EXT_MANUFACTURER_INFO, 4, manufacturer_info(0x2B01, "Anker"));
  EXPECT_EQ(pd.sent.size(), 2u);
  EXPECT_GT(pd.source_info_changes, changes);

  // Once per attach
  for (int i = 0; i < 3; i++) {
    pd.advance_ms(2001);
    pd.check_source_info_queries_();
  }
  EXPECT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.request_failures, 0);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_EQ(charger_text(pd.source_info_), "Anker, VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1");
  EXPECT_EQ(charger_text(pd.notified_info), charger_text(pd.source_info_));
}

TEST(FUSB302BPd, MissingSourceInfoIsLeftOut) {
  enum Answer { ANSWER, NOT_SUPPORTED, REJECT, NO_ANSWER, NO_VENDOR, NAME_NOT_SUPPORTED };
  struct Case {
    const char *charger;
    Answer source_cap;
    Answer manufacturer;
  };
  static constexpr Case CASES[] = {
      {"Anker, VID 0x2B01 PID 0x1234, PD 3.0, 45W", NOT_SUPPORTED, ANSWER},
      {"VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1", ANSWER, NOT_SUPPORTED},
      {"PD 3.0, 45W", REJECT, REJECT},
      {"PD 3.0, 45W", NO_ANSWER, NO_ANSWER},
      {"Anker, VID 0x2B01 PID 0x1234, PD 3.0, 45W", NO_ANSWER, ANSWER},
      {"VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1", ANSWER, NO_VENDOR},
      {"PD 3.0, 45W", NOT_SUPPORTED, NO_VENDOR},
      {"VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1", ANSWER, NAME_NOT_SUPPORTED},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << "answers " << c.source_cap << " and " << c.manufacturer);
    FakePhy pd;
    pd.negotiate_with_queries();
    const uint32_t contract = pd.contract().value;
    uint8_t id = 3;
    for (const bool source_cap : {true, false}) {
      pd.check_source_info_queries_();
      ASSERT_EQ(pd.sent.size(), source_cap ? 1u : 2u);
      EXPECT_EQ(pd.sent.back().type, source_cap ? PD_CNTRL_GET_SOURCE_CAP_EXTENDED : PD_EXT_GET_MANUFACTURER_INFO);
      switch (source_cap ? c.source_cap : c.manufacturer) {
        case ANSWER:
          if (source_cap) {
            pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, id++, source_cap_extended(0x2B01, 0, 65));
          } else {
            pd.receive_extended(PD_EXT_MANUFACTURER_INFO, id++, manufacturer_info(0x2B01, "Anker"));
          }
          break;
        case NOT_SUPPORTED:
          pd.receive(PD_CNTRL_NOT_SUPPORTED, id++, {}, PD_SPEC_REV_3);
          break;
        case REJECT:
          pd.receive(PD_CNTRL_REJECT, id++, {}, PD_SPEC_REV_3);
          break;
        case NO_ANSWER:
          pd.advance_ms(2001);
          break;
        case NO_VENDOR:
          pd.receive_extended(PD_EXT_MANUFACTURER_INFO, id++, manufacturer_info(0xFFFF, "Anker"));
          break;
        case NAME_NOT_SUPPORTED:
          pd.receive_extended(PD_EXT_MANUFACTURER_INFO, id++, manufacturer_info(0x2B01, "Not Supported"));
          break;
      }
    }
    // No retry, no failure, no answer to the answers
    for (int i = 0; i < 3; i++) {
      pd.check_source_info_queries_();
      pd.advance_ms(2001);
    }
    EXPECT_EQ(pd.sent.size(), 2u);
    EXPECT_EQ(pd.request_failures, 0);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.contract().value, contract);
    EXPECT_EQ(charger_text(pd.source_info_), c.charger);
  }
}

TEST(FUSB302BPd, SourceInfoQueriesNeedRevision3AndCharger) {
  struct Case {
    const char *name;
    PdSpecRevision rev;
    bool query;
    size_t queries;
  };
  static constexpr Case CASES[] = {
      {"revision 2", PD_SPEC_REV_2, true, 0},
      {"charger not configured", PD_SPEC_REV_3, false, 0},
      {"revision 3 with charger", PD_SPEC_REV_3, true, 2},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.set_query_source_info(c.query);
    pd.attach();
    pd.negotiate(c.rev);
    // Unanswered queries time out and are not repeated
    for (int i = 0; i < 4; i++) {
      pd.check_source_info_queries_();
      pd.advance_ms(2001);
    }
    EXPECT_EQ(pd.sent.size(), c.queries);
    EXPECT_EQ(pd.request_failures, 0);
  }
}

TEST(FUSB302BPd, SourceInfoQueriesWaitForSinkTxOk) {
  FakePhy pd;
  pd.tx_ok = false;
  pd.negotiate_with_queries();
  pd.check_source_info_queries_();
  pd.check_source_info_queries_();
  EXPECT_TRUE(pd.sent.empty());
  EXPECT_GT(pd.tx_ok_checks, 0);

  pd.tx_ok = true;
  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 1u);
  EXPECT_EQ(pd.sent[0].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
  pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, 3, source_cap_extended(0x2B01, 0, 65));

  pd.tx_ok = false;
  pd.check_source_info_queries_();
  EXPECT_EQ(pd.sent.size(), 1u);
  pd.tx_ok = true;
  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_EXT_GET_MANUFACTURER_INFO);
}

TEST(FUSB302BPd, SourceInfoQueriesWaitForDuePpsKeepalive) {
  struct Case {
    uint32_t since_accept_ms;
    bool query;
  };
  // Time on the host keeps running, so the cases keep 50 ms of margin to the 1 s lead
  static constexpr Case CASES[] = {{6900, true}, {7050, false}, {8000, false}};
  for (const auto &c : CASES) {
    SCOPED_TRACE(::testing::Message() << c.since_accept_ms << " ms after the Accept");
    FakePhy pd;
    pd.set_query_source_info(true);
    pd.negotiate_pps(7.4f);
    const uint32_t rdo = pd.sent[0].data_objects[0];
    pd.advance_ms(c.since_accept_ms);
    pd.check_source_info_queries_();
    if (c.query) {
      ASSERT_EQ(pd.sent.size(), 2u);
      EXPECT_EQ(pd.sent[1].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
      continue;
    }
    EXPECT_EQ(pd.sent.size(), 1u);
    // The keepalive goes first, and the queries follow its answer
    pd.advance_ms(8000 - c.since_accept_ms);
    pd.check_pps_keepalive_();
    ASSERT_EQ(pd.sent.size(), 2u);
    EXPECT_EQ(pd.sent[1].type, PD_DATA_REQUEST);
    EXPECT_EQ(pd.sent[1].data_objects[0], rdo);
    pd.receive(PD_CNTRL_ACCEPT, 3);
    pd.receive(PD_CNTRL_PS_RDY, 4);
    pd.check_source_info_queries_();
    ASSERT_EQ(pd.sent.size(), 3u);
    EXPECT_EQ(pd.sent[2].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
  }
}

TEST(FUSB302BPd, PpsKeepaliveIsNotDelayedBySourceInfoQuery) {
  FakePhy pd;
  pd.set_query_source_info(true);
  pd.negotiate_pps(7.4f);
  const uint32_t rdo = pd.sent[0].data_objects[0];
  const uint32_t contract = pd.contract().value;
  pd.advance_ms(6900);
  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);

  // The source has not answered when the keepalive is due
  pd.advance_ms(1100);
  pd.check_pps_keepalive_();
  ASSERT_EQ(pd.sent.size(), 3u);
  EXPECT_EQ(pd.sent[2].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[2].data_objects[0], rdo);
  pd.receive(PD_CNTRL_ACCEPT, 3);
  pd.receive(PD_CNTRL_PS_RDY, 4);
  EXPECT_FALSE(pd.pps_keepalive_due_within_(7000));
  EXPECT_FALSE(pd.pps_keepalive_lost_());
  EXPECT_EQ(pd.request_failures, 0);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_EQ(pd.contract().value, contract);
}

TEST(FUSB302BPd, NewSourceCapsDuringSourceInfoQueryAreAnswered) {
  FakePhy pd;
  pd.negotiate_with_queries();
  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 1u);
  pd.set_request_voltage(9);
  pd.receive_source_caps(3, PD_SPEC_REV_3);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_DATA_REQUEST);
  EXPECT_EQ(pd.sent[1].data_objects[0] >> 28, 2u);
  pd.receive(PD_CNTRL_ACCEPT, 4);
  pd.receive(PD_CNTRL_PS_RDY, 5);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
  EXPECT_FLOAT_EQ(pd.contract().voltage(), 9.0f);
  EXPECT_EQ(pd.request_failures, 0);
}

TEST(FUSB302BPd, UserRequestSkipsSourceInfoQuery) {
  FakePhy pd;
  pd.negotiate_with_queries();
  pd.check_source_info_queries_();
  ASSERT_EQ(pd.sent.size(), 1u);
  ASSERT_TRUE(pd.check_ams_());
  // What the PHY does when a new voltage is requested: the request's sequence can start at once
  pd.skip_source_info_queries_();
  EXPECT_FALSE(pd.check_ams_());
  pd.advance_ms(2001);
  EXPECT_FALSE(pd.check_ams_());
  EXPECT_EQ(pd.request_failures, 0);
  EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
}

TEST(FUSB302BPd, SourceInfoIsClearedOnReset) {
  struct Case {
    const char *name;
    void (*reset)(FakePhy &pd);
  };
  static constexpr Case CASES[] = {
      {"detach",
       [](FakePhy &pd) {
         pd.detach();
         pd.attach();
       }},
      {"hard reset", [](FakePhy &pd) { pd.hard_reset(); }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.negotiate_with_queries();
    pd.check_source_info_queries_();
    pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, 3, source_cap_extended(0x2B01, 0, 65));
    pd.check_source_info_queries_();
    pd.receive_extended(PD_EXT_MANUFACTURER_INFO, 4, manufacturer_info(0x2B01, "Anker"));
    ASSERT_EQ(charger_text(pd.source_info_), "Anker, VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1");

    c.reset(pd);
    // Nothing to publish until the new capabilities are known
    EXPECT_EQ(charger_text(pd.source_info_), "");
    EXPECT_EQ(charger_text(pd.notified_info), "");
    pd.negotiate(PD_SPEC_REV_3);
    EXPECT_EQ(charger_text(pd.source_info_), "PD 3.0, 45W");
    // The next contract queries again
    pd.check_source_info_queries_();
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
  }
}

TEST(FUSB302BPd, ChargerTextFollowsState) {
  struct Case {
    const char *name;
    void (*steps)(FakePhy &pd);
    const char *charger;  // empty: not published
  };
  static constexpr Case CASES[] = {
      {"waiting for capabilities", [](FakePhy &pd) { pd.attach(); }, ""},
      {"request rejected",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_REJECT, 1);
       },
       "PD 3.0, 45W"},
      {"request not answered",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.advance_ms(2001);
         pd.check_ams_();
       },
       "PD 3.0, 45W"},
      {"no capabilities",
       [](FakePhy &pd) {
         pd.attach();
         pd.set_state_and_contract_(PdState::PD_STATE_PD_TIMEOUT, DEFAULT_CONTRACT);
       },
       "USB-C, no PD"},
      // The stored caps are kept for the power sharing decision, but none arrived in this attach
      {"no capabilities after a short loss",
       [](FakePhy &pd) {
         pd.negotiate_with_queries();
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
         pd.set_state_and_contract_(PdState::PD_STATE_PD_TIMEOUT, DEFAULT_CONTRACT);
       },
       "USB-C, no PD"},
      {"contract after a rejected request",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_REJECT, 1);
         pd.receive_source_caps(2, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 3);
         pd.receive(PD_CNTRL_PS_RDY, 4);
       },
       "PD 3.0, 45W"},
      {"detached after a contract",
       [](FakePhy &pd) {
         pd.negotiate_with_queries();
         pd.detach();
       },
       "Detached"},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    c.steps(pd);
    EXPECT_EQ(charger_text(pd.source_info_), c.charger);
    EXPECT_EQ(charger_text(pd.notified_info), c.charger);
  }
}

// Ways to abort a query in flight, each ending in a new explicit contract; `id` is the source's next MessageID
struct QueryAbort {
  const char *name;
  void (*abort)(FakePhy &pd, uint8_t &id);
};
static constexpr QueryAbort QUERY_ABORTS[] = {
    {"user request",
     [](FakePhy &pd, uint8_t &id) {
       // What the PHY does for a new voltage, before it asks for the capabilities
       pd.skip_source_info_queries_();
       pd.receive_source_caps(id++, PD_SPEC_REV_3);
       pd.receive(PD_CNTRL_ACCEPT, id++);
       pd.receive(PD_CNTRL_PS_RDY, id++);
     }},
    {"new source capabilities",
     [](FakePhy &pd, uint8_t &id) {
       pd.receive_source_caps(id++, PD_SPEC_REV_3);
       pd.receive(PD_CNTRL_ACCEPT, id++);
       pd.receive(PD_CNTRL_PS_RDY, id++);
     }},
    {"soft reset from the source",
     [](FakePhy &pd, uint8_t &id) {
       pd.receive(PD_CNTRL_SOFT_RESET, 0, {}, PD_SPEC_REV_3);
       id = 1;
       pd.receive_source_caps(id++, PD_SPEC_REV_3);
       pd.receive(PD_CNTRL_ACCEPT, id++);
       pd.receive(PD_CNTRL_PS_RDY, id++);
     }},
    {"soft reset from the sink",
     [](FakePhy &pd, uint8_t &id) {
       pd.reset_protocol_(false);
       id = 0;
       pd.receive_source_caps(id++, PD_SPEC_REV_3);
       pd.receive(PD_CNTRL_ACCEPT, id++);
       pd.receive(PD_CNTRL_PS_RDY, id++);
     }},
};

TEST(FUSB302BPd, SourceInfoQueriesAfterEarlyInterruption) {
  struct Case {
    const char *name;
    uint8_t (*negotiate)(FakePhy &pd);  // returns the source's next MessageID
  };
  static constexpr Case CASES[] = {
      {"user request before Source_Capabilities",
       [](FakePhy &pd) -> uint8_t {
         pd.skip_source_info_queries_();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 1);
         pd.receive(PD_CNTRL_PS_RDY, 2);
         return 3;
       }},
      {"user request before PS_RDY",
       [](FakePhy &pd) -> uint8_t {
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 1);
         pd.skip_source_info_queries_();
         pd.receive(PD_CNTRL_PS_RDY, 2);
         return 3;
       }},
      {"soft reset from the source before the first contract",
       [](FakePhy &pd) -> uint8_t {
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_SOFT_RESET, 0, {}, PD_SPEC_REV_3);
         pd.receive_source_caps(1, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 2);
         pd.receive(PD_CNTRL_PS_RDY, 3);
         return 4;
       }},
      // After a cold start the charger sends no capabilities until the sink sends Soft_Reset
      {"soft reset from the sink after a cold start",
       [](FakePhy &pd) -> uint8_t {
         pd.reset_protocol_(false);
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 1);
         pd.receive(PD_CNTRL_PS_RDY, 2);
         return 3;
       }},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.set_query_source_info(true);
    pd.attach();
    uint8_t id = c.negotiate(pd);
    ASSERT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    pd.sent.clear();
    pd.check_source_info_queries_();
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
    pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, id++, source_cap_extended(0x2B01, 0, 65));
    pd.check_source_info_queries_();
    ASSERT_EQ(pd.sent.size(), 2u);
    EXPECT_EQ(pd.sent[1].type, PD_EXT_GET_MANUFACTURER_INFO);
    pd.receive_extended(PD_EXT_MANUFACTURER_INFO, id++, manufacturer_info(0x2B01, "Anker"));
    EXPECT_EQ(charger_text(pd.source_info_), "Anker, VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1");
    EXPECT_EQ(pd.request_failures, 0);
  }
}

TEST(FUSB302BPd, AbortedSourceInfoQueryIsSentAgain) {
  for (const auto &a : QUERY_ABORTS) {
    for (const bool manufacturer : {false, true}) {
      SCOPED_TRACE(::testing::Message() << a.name << " during "
                                        << (manufacturer ? "Get_Manufacturer_Info" : "Get_Source_Cap_Extended"));
      FakePhy pd;
      pd.negotiate_with_queries();
      uint8_t id = 3;
      pd.check_source_info_queries_();
      if (manufacturer) {
        pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, id++, source_cap_extended(0x2B01, 0, 65));
        pd.check_source_info_queries_();
      }
      ASSERT_EQ(pd.count_source_info_queries(manufacturer), 1u);

      a.abort(pd, id);
      ASSERT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
      pd.check_source_info_queries_();
      EXPECT_EQ(pd.count_source_info_queries(manufacturer), 2u);
      if (!manufacturer) {
        pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, id++, source_cap_extended(0x2B01, 0, 65));
        pd.check_source_info_queries_();
      }
      pd.receive_extended(PD_EXT_MANUFACTURER_INFO, id++, manufacturer_info(0x2B01, "Anker"));
      for (int i = 0; i < 3; i++) {
        pd.advance_ms(2001);
        pd.check_source_info_queries_();
      }
      EXPECT_EQ(pd.count_source_info_queries(false), manufacturer ? 1u : 2u);
      EXPECT_EQ(pd.count_source_info_queries(true), manufacturer ? 2u : 1u);
      EXPECT_EQ(pd.request_failures, 0);
      EXPECT_EQ(charger_text(pd.source_info_), "Anker, VID 0x2B01 PID 0x1234, PD 3.0, 65W, FW 3 HW 1");
    }
  }
}

TEST(FUSB302BPd, SourceInfoQuerySentAtMostTwicePerAttach) {
  for (const auto &a : QUERY_ABORTS) {
    for (const bool manufacturer : {false, true}) {
      SCOPED_TRACE(::testing::Message() << a.name << " during "
                                        << (manufacturer ? "Get_Manufacturer_Info" : "Get_Source_Cap_Extended"));
      FakePhy pd;
      pd.negotiate_with_queries();
      uint8_t id = 3;
      pd.check_source_info_queries_();
      if (manufacturer) {
        pd.receive_extended(PD_EXT_SOURCE_CAP_EXTENDED, id++, source_cap_extended(0x2B01, 0, 65));
        pd.check_source_info_queries_();
      }
      // Aborted in flight twice
      for (int i = 0; i < 2; i++) {
        a.abort(pd, id);
        pd.check_source_info_queries_();
      }
      EXPECT_EQ(pd.count_source_info_queries(manufacturer), 2u);
      // The other query still runs; Get_Manufacturer_Info follows a given-up Get_Source_Cap_Extended
      EXPECT_EQ(pd.count_source_info_queries(!manufacturer), 1u);
      if (!manufacturer)
        EXPECT_EQ(pd.sent.back().type, PD_EXT_GET_MANUFACTURER_INFO);
      for (int i = 0; i < 3; i++) {
        pd.advance_ms(2001);
        pd.check_source_info_queries_();
      }
      EXPECT_EQ(pd.count_source_info_queries(manufacturer), 2u);
      EXPECT_EQ(pd.request_failures, 0);

      // A new attach starts over
      pd.detach();
      pd.attach();
      pd.negotiate(PD_SPEC_REV_3);
      pd.check_source_info_queries_();
      ASSERT_EQ(pd.sent.size(), 1u);
      EXPECT_EQ(pd.sent[0].type, PD_CNTRL_GET_SOURCE_CAP_EXTENDED);
    }
  }
}

TEST(FUSB302BPd, PowerSharing) {
  struct Case {
    const char *name;
    // Runs after the start below and returns the source's next MessageID for the final Source_Capabilities
    uint8_t (*steps)(FakePhy &pd);
    uint32_t changes;  // on_source_capabilities_change in total
    PowerSharing sharing;
    bool contract;  // false: the request for the full offer was rejected, else a revision 3 contract
    bool shared;    // the final offer is the shared one (2 objects), else the full one (4 objects)
    bool reject;    // the request for the final offer is rejected (PD_TIMEOUT after a loss), else accepted
  };
  static constexpr Case CASES[] = {
      {"seamless", [](FakePhy &) -> uint8_t { return 3; }, 1, PowerSharing::POWER_SHARING_SEAMLESS, true, true, false},
      {"same offer again", [](FakePhy &) -> uint8_t { return 3; }, 0, PowerSharing::POWER_SHARING_UNKNOWN, true, false,
       false},
      {"seamless, then the same offer again",
       [](FakePhy &pd) -> uint8_t {
         pd.receive_shared_caps(3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         pd.receive(PD_CNTRL_PS_RDY, 5);
         return 6;
       },
       1, PowerSharing::POWER_SHARING_SEAMLESS, true, true, false},
      {"different offer during a transition",
       [](FakePhy &pd) -> uint8_t {
         pd.set_request_voltage(9);
         pd.receive_source_caps(3, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
         return 5;
       },
       1, PowerSharing::POWER_SHARING_SEAMLESS, true, true, false},
      {"different offer without a contract", [](FakePhy &) -> uint8_t { return 2; }, 0,
       PowerSharing::POWER_SHARING_UNKNOWN, false, true, false},
      {"VBUS lost, different offer within 5 s",
       [](FakePhy &pd) -> uint8_t {
         pd.detach();
         pd.advance_ms(4900);
         pd.check_source_info_();
         pd.attach();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true, false},
      {"hard reset, different offer",
       [](FakePhy &pd) -> uint8_t {
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true, false},
      {"hard reset, different offer, negotiation ends without PD",
       [](FakePhy &pd) -> uint8_t {
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true, true},
      // Accept for a new voltage received, PS_RDY still missing: the explicit contract ends with the loss
      {"VBUS lost during a transition, different offer",
       [](FakePhy &pd) -> uint8_t {
         pd.set_request_voltage(9);
         pd.receive_source_caps(3, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true, false},
      {"hard reset during a transition, different offer",
       [](FakePhy &pd) -> uint8_t {
         pd.set_request_voltage(9);
         pd.receive_source_caps(3, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true, false},
      {"VBUS lost, same offer",
       [](FakePhy &pd) -> uint8_t {
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
         return 0;
       },
       0, PowerSharing::POWER_SHARING_UNKNOWN, true, false, false},
      {"hard reset, same offer",
       [](FakePhy &pd) -> uint8_t {
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
         return 0;
       },
       0, PowerSharing::POWER_SHARING_UNKNOWN, true, false, false},
      {"VBUS lost without a contract",
       [](FakePhy &pd) -> uint8_t {
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
         return 0;
       },
       0, PowerSharing::POWER_SHARING_UNKNOWN, false, true, false},
      {"detached longer than 5 s",
       [](FakePhy &pd) -> uint8_t {
         pd.detach();
         pd.advance_ms(5100);
         pd.check_source_info_();
         EXPECT_EQ(pd.source_info_.caps.count, 0);
         pd.attach();
         return 0;
       },
       0, PowerSharing::POWER_SHARING_UNKNOWN, true, true, false},
      {"detached longer than 5 s after a seamless change",
       [](FakePhy &pd) -> uint8_t {
         pd.receive_shared_caps(3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         pd.receive(PD_CNTRL_PS_RDY, 5);
         pd.detach();
         EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_SEAMLESS);
         pd.advance_ms(5100);
         pd.check_source_info_();
         EXPECT_EQ(pd.source_info_.caps.count, 0);
         EXPECT_EQ(pd.notified_info.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
         pd.attach();
         return 0;
       },
       1, PowerSharing::POWER_SHARING_UNKNOWN, true, false, false},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    pd.attach();
    if (c.contract) {
      pd.negotiate(PD_SPEC_REV_3);
    } else {
      pd.receive_source_caps(0, PD_SPEC_REV_3);
      pd.receive(PD_CNTRL_REJECT, 1);
      ASSERT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
    }
    uint8_t id = c.steps(pd);
    const PowerSharing sharing_before = pd.source_info_.power_sharing;
    const uint32_t changes_before = pd.source_info_.changes;
    if (c.shared) {
      pd.receive_shared_caps(id++);
    } else {
      pd.receive_source_caps(id++, PD_SPEC_REV_3);
    }
    // The supply selection works as before: a request for the new offer
    EXPECT_EQ(pd.sent.back().type, PD_DATA_REQUEST);
    EXPECT_EQ(pd.source_info_.caps.count, c.shared ? 2 : 4);
    // The change completes with the negotiation, so the charger text is up to date when the trigger fires
    EXPECT_EQ(pd.source_info_.power_sharing, sharing_before);
    EXPECT_EQ(pd.source_info_.changes, changes_before);
    EXPECT_EQ(pd.notified_info.changes, changes_before);
    if (c.reject) {
      pd.receive(PD_CNTRL_REJECT, id++);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
    } else {
      pd.receive(PD_CNTRL_ACCEPT, id++);
      EXPECT_EQ(pd.source_info_.changes, changes_before);
      pd.receive(PD_CNTRL_PS_RDY, id++);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    }
    EXPECT_EQ(pd.source_info_.power_sharing, c.sharing);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_LE(pd.source_info_.changes, changes_before + 1);
    // The main loop is told after the new offer is stored, so the trigger sees it
    EXPECT_EQ(pd.notified_info.power_sharing, c.sharing);
    EXPECT_EQ(pd.notified_info.changes, c.changes);
    EXPECT_TRUE(pd.notified_info.caps == pd.source_info_.caps);
    if (pd.source_info_.changes == changes_before)
      continue;
    // The snapshot that raises `changes` already has a charger text to publish in the same pass
    EXPECT_TRUE(pd.notified_info_at_change.caps == pd.source_info_.caps);
    EXPECT_EQ(pd.notified_info_at_change.power_sharing, c.sharing);
    EXPECT_NE(charger_text(pd.notified_info_at_change), "");
  }
}

TEST(FUSB302BPd, ChangedFlagsAreNotAChangedOffer) {
  FakePhy pd;
  pd.attach();
  pd.receive_shared_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(charger_text(pd.notified_info), "PD 3.0, 18W");
  pd.receive(PD_DATA_SOURCE_CAP, 3, {fixed_pdo(5000, 3000) | UNCONSTRAINED_POWER, fixed_pdo(9000, 2000)},
             PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_ACCEPT, 4);
  pd.receive(PD_CNTRL_PS_RDY, 5);
  EXPECT_EQ(pd.source_info_.changes, 0u);
  EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
  // The charger description still shows the new flag
  EXPECT_EQ(charger_text(pd.notified_info), "PD 3.0, 18W, unconstrained power");
}

TEST(FUSB302BPd, SourceInfoIsNotifiedAfterStateAndContract) {
  FakePhy pd;
  pd.negotiate_pps(7.4f);
  ASSERT_TRUE(pd.contract().is_pps());
  // The PPS contract is no longer offered and the 5 V request is rejected, so the source is at default power
  pd.receive(PD_DATA_SOURCE_CAP, 3, {fixed_pdo(5000, 3000)}, PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_REJECT, 4);
  ASSERT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.notified_info.changes, 1u);
  EXPECT_EQ(pd.notified_state, PdState::PD_STATE_PD_TIMEOUT);
  EXPECT_EQ(pd.notified_contract, PackedContract::from(DEFAULT_CONTRACT).value);

  pd.detach();
  EXPECT_FALSE(pd.notified_info.connected);
  EXPECT_EQ(pd.notified_state, PdState::PD_STATE_DISCONNECTED);
  EXPECT_EQ(pd.notified_contract, 0u);
}

TEST(FUSB302BPd, SeamlessChangeCompletesWhenRequestFails) {
  struct Case {
    const char *name;
    // Ends the request for the new offer without a new contract; `id` is the source's next MessageID
    void (*fail)(FakePhy &pd, uint8_t &id);
    bool send_fails;
  };
  static constexpr Case CASES[] = {
      {"Reject", [](FakePhy &pd, uint8_t &id) { pd.receive(PD_CNTRL_REJECT, id++ % 8); }, false},
      {"no answer",
       [](FakePhy &pd, uint8_t &) {
         pd.advance_ms(2001);
         pd.check_ams_();
       },
       false},
      {"Wait retries exhausted",
       [](FakePhy &pd, uint8_t &id) {
         for (int i = 0; i < 20 && pd.request_failures == 0; i++) {
           pd.receive(PD_CNTRL_WAIT, id++ % 8);
           pd.advance_ms(101);
           pd.check_request_retry_();
         }
       },
       false},
      {"send failure", [](FakePhy &, uint8_t &) {}, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.attach();
    pd.negotiate(PD_SPEC_REV_3);
    const uint32_t contract = pd.contract().value;
    uint8_t id = 3;
    pd.send_ok = !c.send_fails;
    pd.receive_shared_caps(id++);
    pd.send_ok = true;
    EXPECT_EQ(pd.send_attempts, 2);
    c.fail(pd, id);
    EXPECT_FALSE(pd.check_ams_());
    // The old contract stays, and the failure is reported as before
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.contract().value, contract);
    EXPECT_EQ(pd.request_failures, 1);
    // The change of offer completes with the failed request, once
    EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_SEAMLESS);
    EXPECT_EQ(pd.source_info_.changes, 1u);
    EXPECT_EQ(pd.notified_info.changes, 1u);
    EXPECT_EQ(pd.notified_info_at_change.changes, 1u);
    EXPECT_EQ(pd.notified_info_at_change.power_sharing, PowerSharing::POWER_SHARING_SEAMLESS);
    EXPECT_EQ(pd.notified_info_at_change.caps.count, 2);
    EXPECT_NE(charger_text(pd.notified_info_at_change), "");

    // A later successful negotiation for the same offer does not count it again
    pd.receive_shared_caps(id++ % 8);
    pd.receive(PD_CNTRL_ACCEPT, id++ % 8);
    pd.receive(PD_CNTRL_PS_RDY, id++ % 8);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.request_failures, 1);
    EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_SEAMLESS);
    EXPECT_EQ(pd.source_info_.changes, 1u);
    EXPECT_EQ(pd.notified_info.changes, 1u);
  }
}

TEST(FUSB302BPd, ChangeInNegotiationSurvivesPowerLoss) {
  enum Offer : uint8_t { OFFER_B, OFFER_C };
  struct Case {
    const char *name;
    void (*loss)(FakePhy &pd);  // ends with the source attached again, its next MessageID 0
    uint32_t changes;
    Offer offer_after_loss;
    PowerSharing sharing;
    bool accepted;  // the loss comes after the Accept for offer B (TRANSITION), else while waiting for it
    bool reject;    // the request after the loss is rejected (PD_TIMEOUT), else accepted
  };
  static constexpr Case CASES[] = {
      {"VBUS lost in transition, back with B",
       [](FakePhy &pd) {
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
       },
       1, OFFER_B, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, false},
      {"hard reset in transition, back with B",
       [](FakePhy &pd) {
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
       },
       1, OFFER_B, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, false},
      {"VBUS lost in transition, back with C",
       [](FakePhy &pd) {
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
       },
       1, OFFER_C, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, false},
      {"VBUS lost in transition, back after more than 5 s",
       [](FakePhy &pd) {
         pd.detach();
         pd.advance_ms(5100);
         pd.check_source_info_();
         EXPECT_EQ(pd.source_info_.caps.count, 0);
         EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
         pd.attach();
       },
       0, OFFER_B, PowerSharing::POWER_SHARING_UNKNOWN, true, false},
      {"VBUS lost while waiting for Accept, back with B",
       [](FakePhy &pd) {
         pd.detach();
         pd.advance_ms(1000);
         pd.check_source_info_();
         pd.attach();
       },
       1, OFFER_B, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, false, false},
      {"hard reset in transition, back with B, request rejected",
       [](FakePhy &pd) {
         pd.hard_reset();
         pd.advance_ms(1000);
         pd.check_source_info_();
       },
       1, OFFER_B, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true, true},
  };
  // Offer B is the shared offer; offer C is a third one
  auto receive_offer = [](FakePhy &pd, Offer offer, uint8_t id) {
    if (offer == OFFER_B) {
      pd.receive_shared_caps(id);
    } else {
      pd.receive(PD_DATA_SOURCE_CAP, id, {fixed_pdo(5000, 3000), fixed_pdo(9000, 1500), fixed_pdo(15000, 2000)},
                 PD_SPEC_REV_3);
    }
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.attach();
    pd.negotiate(PD_SPEC_REV_3);  // offer A, 5 V
    // A new voltage, so the Accept for offer B starts a transition
    pd.set_request_voltage(9);
    pd.receive_shared_caps(3);
    if (c.accepted) {
      pd.receive(PD_CNTRL_ACCEPT, 4);
      ASSERT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
    }
    EXPECT_EQ(pd.source_info_.changes, 0u);
    c.loss(pd);

    receive_offer(pd, c.offer_after_loss, 0);
    EXPECT_EQ(pd.sent.back().type, PD_DATA_REQUEST);
    EXPECT_EQ(pd.source_info_.changes, 0u);
    if (c.reject) {
      pd.receive(PD_CNTRL_REJECT, 1);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
    } else {
      pd.receive(PD_CNTRL_ACCEPT, 1);
      EXPECT_EQ(pd.source_info_.changes, 0u);
      pd.receive(PD_CNTRL_PS_RDY, 2);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    }
    EXPECT_EQ(pd.source_info_.power_sharing, c.sharing);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_EQ(pd.notified_info.power_sharing, c.sharing);
    EXPECT_EQ(pd.notified_info.changes, c.changes);
    if (c.changes != 0) {
      EXPECT_EQ(pd.notified_info_at_change.power_sharing, c.sharing);
      EXPECT_TRUE(pd.notified_info_at_change.caps == pd.source_info_.caps);
      EXPECT_NE(charger_text(pd.notified_info_at_change), "");
    }

    // The same offer again later is not counted a second time
    receive_offer(pd, c.offer_after_loss, 3);
    pd.receive(PD_CNTRL_ACCEPT, 4);
    pd.receive(PD_CNTRL_PS_RDY, 5);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.source_info_.power_sharing, c.sharing);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_EQ(pd.notified_info.changes, c.changes);
  }
}

TEST(FUSB302BPd, CapabilitiesWithinWindowEndIt) {
  struct Case {
    const char *name;
    uint32_t caps_after_ms;  // after the hard reset; 0: no capabilities within 5 s
    uint32_t changes;
    PowerSharing sharing;
    bool reject;  // the request for the changed offer is rejected (PD_TIMEOUT), else PS_RDY
  };
  static constexpr Case CASES[] = {
      {"changed caps at 4.9 s, PS_RDY at 5.1 s", 4900, 1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, false},
      {"changed caps at 4.9 s, Reject at 5.1 s", 4900, 1, PowerSharing::POWER_SHARING_INTERRUPTS_POWER, true},
      {"no caps within 5 s", 0, 0, PowerSharing::POWER_SHARING_UNKNOWN, false},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.attach();
    pd.negotiate(PD_SPEC_REV_3);
    pd.hard_reset();
    if (c.caps_after_ms == 0) {
      pd.advance_ms(5100);
      pd.check_source_info_();
      EXPECT_EQ(pd.source_info_.caps.count, 0);
      EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    } else {
      pd.advance_ms(c.caps_after_ms);
      pd.check_source_info_();
    }
    pd.receive_shared_caps(0);
    // Past the 5 s after the hard reset; what the PHY checks on every pass
    if (c.caps_after_ms != 0)
      pd.advance_ms(5100 - c.caps_after_ms);
    pd.check_source_info_();
    EXPECT_EQ(pd.source_info_.caps.count, 2);
    if (c.reject) {
      pd.receive(PD_CNTRL_REJECT, 1);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
    } else {
      pd.receive(PD_CNTRL_ACCEPT, 1);
      pd.receive(PD_CNTRL_PS_RDY, 2);
      EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    }
    pd.check_source_info_();
    EXPECT_EQ(pd.source_info_.power_sharing, c.sharing);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_EQ(pd.notified_info.power_sharing, c.sharing);
    EXPECT_EQ(pd.notified_info.changes, c.changes);
    EXPECT_EQ(pd.source_info_.caps.count, 2);
    EXPECT_EQ(charger_text(pd.source_info_).rfind("PD 3.0", 0), 0u);
    if (c.changes != 0) {
      EXPECT_TRUE(pd.notified_info_at_change.caps == pd.source_info_.caps);
      EXPECT_EQ(charger_text(pd.notified_info_at_change).rfind("PD 3.0", 0), 0u);
    }
  }
}

TEST(FUSB302BPd, ChipErrorForgetsAttachment) {
  struct Case {
    const char *name;
    void (*before)(FakePhy &pd);  // runs in a revision 3 contract for the full offer, next MessageID 3
    uint32_t changes;             // counted before the chip error
    bool shared_after;            // the offer after recovery is the shared one, else the full one
  };
  static constexpr Case CASES[] = {
      {"after a seamless change",
       [](FakePhy &pd) {
         pd.receive_shared_caps(3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         pd.receive(PD_CNTRL_PS_RDY, 5);
         EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_SEAMLESS);
       },
       1, false},
      {"while a change is pending",
       [](FakePhy &pd) {
         pd.set_request_voltage(9);
         pd.receive_shared_caps(3);
         pd.receive(PD_CNTRL_ACCEPT, 4);
         EXPECT_EQ(pd.get_state(), PdState::PD_STATE_TRANSITION);
       },
       0, true},
      {"in the loss window after a hard reset", [](FakePhy &pd) { pd.hard_reset(); }, 0, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.attach();
    pd.negotiate(PD_SPEC_REV_3);
    c.before(pd);
    ASSERT_EQ(pd.source_info_.changes, c.changes);

    pd.chip_error();
    EXPECT_EQ(pd.source_info_.caps.count, 0);
    EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_EQ(pd.notified_info.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    EXPECT_EQ(pd.notified_info.caps.count, 0);
    EXPECT_EQ(pd.notified_info.changes, c.changes);

    // Recovered and attached again within 5 s, with a different offer than before the error
    pd.advance_ms(1000);
    pd.check_source_info_();
    pd.attach();
    if (c.shared_after) {
      pd.receive_shared_caps(0);
    } else {
      pd.receive_source_caps(0, PD_SPEC_REV_3);
    }
    pd.receive(PD_CNTRL_ACCEPT, 1);
    pd.receive(PD_CNTRL_PS_RDY, 2);
    EXPECT_EQ(pd.get_state(), PdState::PD_STATE_EXPLICIT_CONTRACT);
    EXPECT_EQ(pd.source_info_.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    EXPECT_EQ(pd.source_info_.changes, c.changes);
    EXPECT_EQ(pd.notified_info.power_sharing, PowerSharing::POWER_SHARING_UNKNOWN);
    EXPECT_EQ(pd.notified_info.changes, c.changes);
  }
}

TEST(FUSB302BPd, SinkCapAt5VHasOnlyThe5VObject) {
  FakePhy pd;
  pd.set_pps(true);
  pd.set_request_voltage(5.0f);
  pd.receive_source_caps(0, PD_SPEC_REV_3);
  pd.receive(PD_CNTRL_GET_SINK_CAP, 1);
  ASSERT_EQ(pd.sent.size(), 2u);
  EXPECT_EQ(pd.sent[1].type, PD_DATA_SINK_CAP);
  EXPECT_EQ(pd.sent[1].num_of_obj, 1);
}

}  // namespace esphome::fusb302b::testing
