#include <gtest/gtest.h>
#include <cmath>
#include <limits>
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

class FakePhy : public PowerDelivery {
 public:
  using PowerDelivery::can_start_ams_;
  using PowerDelivery::check_ams_;
  using PowerDelivery::check_transition_timeout_;
  using PowerDelivery::check_pps_keepalive_;
  using PowerDelivery::check_request_retry_;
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
  using PowerDelivery::uses_sink_tx_ok_;

  std::vector<PdMsg> sent;
  bool send_ok{true};
  int send_attempts{0};
  int state_changes{0};
  // Whether a sequence was still running at the last state change
  bool ams_at_last_change{false};
  int soft_resets{0};
  int source_caps{0};
  int transition_timeouts{0};
  int request_failures{0};
  bool tx_ok{true};
  int tx_ok_checks{0};
  size_t sent_at_source_caps{0};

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
  PackedContract contract() const { return PackedContract{this->contract_}; }
  // What the PHY does when a source is attached
  void attach() { this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT); }
  // What the PHY does on detach, hard reset and a chip error
  void detach() {
    this->reset_protocol_();
    this->clear_contract_();
    this->set_state_(PdState::PD_STATE_DISCONNECTED);
  }
  void hard_reset() {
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
  void on_state_changed() override {
    this->state_changes++;
    this->ams_at_last_change = this->check_ams_();
  }
  bool sink_tx_ok() override {
    this->tx_ok_checks++;
    return this->tx_ok;
  }
  void on_soft_reset_received() override { this->soft_resets++; }
  void on_source_caps_received() override {
    this->sent_at_source_caps = this->sent.size();
    this->source_caps++;
  }
  void on_transition_timeout() override { this->transition_timeouts++; }
  void on_request_failed() override { this->request_failures++; }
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

// The PHY measures VBUS again after this hook, but only once no sequence is running
TEST(FUSB302BPd, PsRdyReportsNewContractAfterSequenceEnds) {
  FakePhy pd;
  pd.set_request_voltage(20);
  pd.receive_source_caps(0);
  pd.receive(PD_CNTRL_ACCEPT, 1);
  EXPECT_TRUE(pd.ams_at_last_change);
  pd.state_changes = 0;
  pd.receive(PD_CNTRL_PS_RDY, 2);
  EXPECT_EQ(pd.state_changes, 1);
  EXPECT_FALSE(pd.ams_at_last_change);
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
