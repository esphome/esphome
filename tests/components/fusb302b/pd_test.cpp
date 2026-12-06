#include <gtest/gtest.h>
#include <vector>

#include "esphome/components/fusb302b/pd.h"

namespace esphome::fusb302b::testing {

static constexpr uint32_t fixed_pdo(uint16_t mv, uint16_t ma) { return ((mv / 50u) << 10) | (ma / 10u); }
// An augmented (PPS) object; only its type matters to the sink
static constexpr uint32_t AUGMENTED_PDO = static_cast<uint32_t>(PD_PDO_TYPE_AUGMENTED) << 30;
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
  using PowerDelivery::ams_start_;
  using PowerDelivery::can_start_ams_;
  using PowerDelivery::check_ams_;
  using PowerDelivery::check_transition_timeout_;
  using PowerDelivery::check_request_retry_;
  using PowerDelivery::contract_;
  using PowerDelivery::get_spec_revision_;
  using PowerDelivery::handle_message_;
  using PowerDelivery::handle_transmit_failed_;
  using PowerDelivery::make_control_msg_;
  using PowerDelivery::reset_protocol_;
  using PowerDelivery::retry_request_pending_;
  using PowerDelivery::set_state_and_contract_;
  using PowerDelivery::uses_sink_tx_ok_;
  using PowerDelivery::wait_received_ms_;

  std::vector<PdMsg> sent;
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
  PackedContract contract() const { return PackedContract{this->contract_}; }
  // What the PHY does when a source is attached
  void attach() { this->set_state_and_contract_(PdState::PD_STATE_DEFAULT_CONTRACT, DEFAULT_CONTRACT); }
  // Moves the timestamps back instead of sleeping, since millis() is real time on the host
  void advance_ms(uint32_t ms) {
    this->ams_start_ -= ms;
    this->wait_received_ms_ -= ms;
  }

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

TEST(FUSB302BPd, RequestVoltageIsClamped) {
  FakePhy pd;
  pd.set_request_voltage(255);
  EXPECT_EQ(pd.get_request_voltage(), MAX_REQUEST_VOLTAGE);
  pd.set_request_voltage(0);
  EXPECT_EQ(pd.get_request_voltage(), MIN_REQUEST_VOLTAGE);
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

// USB PD 6.2.1.1.5: before source capabilities set the revision, for example after the sink restarted under a
// contract, each answer uses the lower of the sender's revision and 3.0
TEST(FUSB302BPd, EarlyAnswersUseSenderRevision) {
  struct Case {
    const char *name;
    PdSpecRevision rev;
    uint8_t type;
    uint8_t num_of_obj;
    uint8_t answer;    // 0: no answer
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
      {"Vendor_Defined", PD_SPEC_REV_2, PD_DATA_VENDOR_DEFINED, 1, 0, false, PD_SPEC_REV_2},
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
    if (c.answer == 0) {
      EXPECT_TRUE(pd.sent.empty());
    } else {
      ASSERT_EQ(pd.sent.size(), 1u);
      EXPECT_EQ(pd.sent[0].type, c.answer);
      EXPECT_EQ(pd.sent[0].num_of_obj > 0, c.data_answer);
      EXPECT_EQ(pd.sent[0].spec_rev, c.answer_rev);
    }
    // Source capabilities still set the revision of the connection
    pd.sent.clear();
    pd.receive_source_caps(2, PD_SPEC_REV_3);
    EXPECT_EQ(pd.get_spec_revision_(), PD_SPEC_REV_3);
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].spec_rev, PD_SPEC_REV_3);
  }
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
    uint8_t answer;  // 0: no answer
  };
  static constexpr Case CASES[] = {
      {"DR_Swap", PD_SPEC_REV_2, PD_CNTRL_DR_SWAP, 0, false, PD_CNTRL_REJECT},
      {"DR_Swap", PD_SPEC_REV_3, PD_CNTRL_DR_SWAP, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Get_Status", PD_SPEC_REV_3, PD_CNTRL_GET_STATUS, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Get_Sink_Cap_Extended", PD_SPEC_REV_3, PD_CNTRL_GET_SINK_CAP_EXTENDED, 0, false, PD_CNTRL_NOT_SUPPORTED},
      {"Not_Supported", PD_SPEC_REV_3, PD_CNTRL_NOT_SUPPORTED, 0, false, 0},
      {"Request", PD_SPEC_REV_2, PD_DATA_REQUEST, 1, false, 0},
      {"Request", PD_SPEC_REV_3, PD_DATA_REQUEST, 1, false, PD_CNTRL_NOT_SUPPORTED},
      {"Vendor_Defined", PD_SPEC_REV_2, PD_DATA_VENDOR_DEFINED, 1, false, 0},
      {"Vendor_Defined", PD_SPEC_REV_3, PD_DATA_VENDOR_DEFINED, 1, false, PD_CNTRL_NOT_SUPPORTED},
      {"Alert", PD_SPEC_REV_2, PD_DATA_ALERT, 1, false, 0},
      {"Alert", PD_SPEC_REV_3, PD_DATA_ALERT, 1, false, 0},
      {"BIST", PD_SPEC_REV_2, PD_DATA_BIST, 1, false, 0},
      {"BIST", PD_SPEC_REV_3, PD_DATA_BIST, 1, false, 0},
      {"Source_Capabilities_Extended", PD_SPEC_REV_2, PD_EXT_SOURCE_CAP_EXTENDED, 1, true, 0},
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
    if (c.answer == 0) {
      EXPECT_TRUE(pd.sent.empty());
      continue;
    }
    ASSERT_EQ(pd.sent.size(), 1u);
    EXPECT_EQ(pd.sent[0].type, c.answer);
    EXPECT_EQ(pd.sent[0].num_of_obj, 0);
    EXPECT_EQ(pd.sent[0].spec_rev, c.rev);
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
    bool wait_pending;  // the source answered the last request with Wait
  };
  static constexpr Case CASES[] = {
      {"before Source_Capabilities", [](FakePhy &) {}, false, false},
      {"revision 3 contract", [](FakePhy &pd) { pd.negotiate(PD_SPEC_REV_3); }, true, false},
      {"revision 2 contract", [](FakePhy &pd) { pd.negotiate(PD_SPEC_REV_2); }, false, false},
      {"soft reset in a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_SOFT_RESET, 0);
       },
       true, false},
      // Detach, hard reset and chip errors all reset the protocol this way
      {"protocol reset after a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.reset_protocol_();
       },
       false, false},
      // Before the first contract the source does not signal SinkTxOk
      {"Wait in the first revision 3 negotiation",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 1);
         ASSERT_EQ(pd.get_state(), PdState::PD_STATE_DEFAULT_CONTRACT);
       },
       false, true},
      {"Wait after a rejected revision 3 request",
       [](FakePhy &pd) {
         pd.attach();
         pd.receive_source_caps(0, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_REJECT, 1);
         pd.receive_source_caps(2, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 3);
         ASSERT_EQ(pd.get_state(), PdState::PD_STATE_PD_TIMEOUT);
       },
       false, true},
      {"Wait in a revision 3 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_3);
         pd.receive_source_caps(3, PD_SPEC_REV_3);
         pd.receive(PD_CNTRL_WAIT, 4);
       },
       true, true},
      {"Wait in a revision 2 contract",
       [](FakePhy &pd) {
         pd.negotiate(PD_SPEC_REV_2);
         pd.receive_source_caps(3, PD_SPEC_REV_2);
         pd.receive(PD_CNTRL_WAIT, 4);
       },
       false, true},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    FakePhy pd;
    pd.tx_ok = false;
    c.setup(pd);
    EXPECT_EQ(pd.retry_request_pending_, c.wait_pending);
    pd.tx_ok_checks = 0;
    EXPECT_EQ(pd.uses_sink_tx_ok_(), c.uses_sink_tx_ok);
    EXPECT_EQ(pd.can_start_ams_(), !c.uses_sink_tx_ok);
    EXPECT_EQ(pd.tx_ok_checks, c.uses_sink_tx_ok ? 1 : 0);
    if (!c.wait_pending)
      continue;
    // Without SinkTxOk the repeat goes out at once; with it, it waits for the source
    const size_t sent = pd.sent.size();
    pd.advance_ms(101);
    pd.check_request_retry_();
    EXPECT_EQ(pd.sent.size(), c.uses_sink_tx_ok ? sent : sent + 1);
    EXPECT_EQ(pd.tx_ok_checks, c.uses_sink_tx_ok ? 2 : 0);
  }
}

}  // namespace esphome::fusb302b::testing
