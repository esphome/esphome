#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/canopen/canopen.h"
#include "fake_canbus.h"

namespace esphome::canopen::testing {

// A node (0x10) on a FakeCanbus, with the preferences its PDO storage uses
class CanopenPdo : public ::testing::Test {
 protected:
  FakeCanbus bus_;
  TestHub hub_{&this->bus_};
  uint32_t value_{1};

  void SetUp() override { setup_test_preferences(); }

  // TPDO 0 on 0x190 maps value_ (0x2011); setup() and the first loop()
  void start_one_tpdo_() {
    this->hub_.get_od().add_var(0x2011, OD_READ | OD_TPDO, &this->value_, 4);
    this->hub_.reserve_pdos(0, 1);
    ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
    this->hub_.setup();
    ASSERT_FALSE(this->hub_.is_failed());
    this->hub_.loop();
  }
};

TEST_F(CanopenPdo, TpdoAndRpdo) {
  CountingObject state, command;
  state.value = 0x11223344;
  auto &od = this->hub_.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  od.set_object(0x2011, &state);
  od.add_var(0x2012, OD_READ_WRITE | OD_RPDO, &command.value, 4);
  od.set_object(0x2012, &command);
  this->hub_.reserve_pdos(1, 4);
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  // TPDO 1 is not configured: it stays disabled
  ASSERT_TRUE(this->hub_.configure_tpdo(2, 0x290, {{0x2011, 0, 32}}));
  ASSERT_TRUE(this->hub_.configure_rpdo(0, 0x1B2, {{0x2012, 0, 32}}));
  // no mappings: disabled (an enabled empty PDO would be a mapping error, EMCY)
  ASSERT_TRUE(this->hub_.configure_tpdo(3, 0x390, {}));
  EXPECT_FALSE(this->hub_.request_tpdo(0));  // before setup()
  this->hub_.setup();
  ASSERT_FALSE(this->hub_.is_failed());

  uint32_t cob_id = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1801), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x80000000u);
  uint32_t mapping = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1A00), 1, &mapping, true), ODR_OK);
  EXPECT_EQ(mapping, 0x20110020u);
  EXPECT_EQ(OD_get_u32(od.find(0x1400), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x1B2u);

  // NMT -> operational; every TPDO goes out once (CANopenNode's initial send request)
  this->hub_.loop();
  EXPECT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.find(0x190)->data, (std::vector<uint8_t>{0x44, 0x33, 0x22, 0x11}));
  EXPECT_EQ(this->bus_.count(0x290), 1u);
  EXPECT_EQ(this->bus_.count(0x390), 0u);
  EXPECT_EQ(OD_get_u32(od.find(0x1803), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x80000390u);
  EXPECT_EQ(this->bus_.count(0x90), 0u);  // no EMCY (0x80 + node id)

  // a changed object: the TPDO that maps it (one request flag per sub-entry: only the first of TPDO 0 / 2)
  this->bus_.sent.clear();
  state.value = 5;
  ASSERT_TRUE(this->hub_.request_tpdo(0x2011, 0));
  this->hub_.loop();
  EXPECT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.count(0x290), 0u);
  EXPECT_EQ(this->bus_.find(0x190)->data, (std::vector<uint8_t>{5, 0, 0, 0}));

  // one TPDO
  this->bus_.sent.clear();
  EXPECT_TRUE(this->hub_.request_tpdo(2));
  EXPECT_FALSE(this->hub_.request_tpdo(4));  // past the reserved ones
  this->hub_.loop();
  EXPECT_EQ(this->bus_.count(0x190), 0u);
  EXPECT_EQ(this->bus_.count(0x290), 1u);

  // RPDO data goes through the handler
  this->hub_.frame(0x1B2, {0x78, 0x56, 0x34, 0x12});
  EXPECT_EQ(command.value, 0x12345678u);
  EXPECT_EQ(command.writes, 1);
  // too short for the mapping: not written
  this->hub_.frame(0x1B2, {0x01});
  this->hub_.loop();
  EXPECT_EQ(command.value, 0x12345678u);
  EXPECT_EQ(command.writes, 1);

  // no handler: no request flags
  EXPECT_FALSE(this->hub_.request_tpdo(0x1001, 0));
}

TEST_F(CanopenPdo, NotOperational) {
  this->hub_.set_start_operational(false);
  ASSERT_NO_FATAL_FAILURE(this->start_one_tpdo_());
  EXPECT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(this->bus_.count(0x190), 0u);
  // the initial send request is still pending
  this->hub_.set_nmt_state(NMTState::NMT_STATE_OPERATIONAL);
  this->hub_.loop();
  this->hub_.loop();
  EXPECT_EQ(this->bus_.count(0x190), 1u);
}

TEST_F(CanopenPdo, InvalidConfiguration) {
  // nothing reserved
  EXPECT_FALSE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}));
  EXPECT_FALSE(this->hub_.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}));
  this->hub_.reserve_pdos(1, 1);
  // past the reserved ones
  EXPECT_FALSE(this->hub_.configure_tpdo(1, 0x190, {{0x2011, 0, 8}}));
  EXPECT_FALSE(this->hub_.configure_rpdo(1, 0x1B2, {{0x2012, 0, 8}}));
  EXPECT_FALSE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 12}}));                   // not whole bytes
  EXPECT_FALSE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}, {0x2012, 0, 40}}));  // more than 8 bytes
  EXPECT_FALSE(this->hub_.configure_rpdo(0, 0x000, {{0x2012, 0, 8}}));                    // no CAN ID
  EXPECT_FALSE(this->hub_.configure_tpdo(0, 0x990, {{0x2011, 0, 8}}));                    // more than 11 bits
  // CAN IDs CiA 301 restricts: a host couldn't enable such a PDO again over SDO
  for (uint32_t cob_id : {0x07Fu, 0x101u, 0x180u, 0x581u, 0x601u, 0x6E0u, 0x701u, 0x7FFu})
    EXPECT_FALSE(this->hub_.configure_tpdo(0, cob_id, {{0x2011, 0, 8}})) << cob_id;
  // SYNC transmission types aren't built: CANopenNode would treat them as 254 while the record says otherwise
  EXPECT_FALSE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}, 0, 0, 1));
  EXPECT_FALSE(this->hub_.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}, 0, 240));
  EXPECT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}, 0, 0, 255));
  EXPECT_TRUE(this->hub_.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}));
}

// a PDO past the reserved ones: a component that didn't declare it with canopen.request_pdos() fails the hub's setup()
TEST_F(CanopenPdo, NotReservedFailsSetup) {
  this->hub_.get_od().add_var(0x2011, OD_READ | OD_TPDO, &this->value_, 4);
  this->hub_.reserve_pdos(0, 1);
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  EXPECT_FALSE(this->hub_.configure_tpdo(1, 0x290, {{0x2011, 0, 32}}));
  this->hub_.setup();
  EXPECT_TRUE(this->hub_.is_failed());
}

// COB-IDs are used as given: CANopenNode's predefined IDs of PDO 0-3 would add the node id to a COB-ID that equals the
// bare base (0x280 for TPDO 1, 0x200 for RPDO 0)
TEST_F(CanopenPdo, CobIdsAsConfigured) {
  CountingObject state, command;
  auto &od = this->hub_.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  od.add_var(0x2012, OD_READ_WRITE | OD_RPDO, &command.value, 4);
  od.set_object(0x2012, &command);
  this->hub_.reserve_pdos(1, 2);
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  ASSERT_TRUE(this->hub_.configure_tpdo(1, 0x280, {{0x2011, 0, 32}}));
  ASSERT_TRUE(this->hub_.configure_rpdo(0, 0x200, {{0x2012, 0, 32}}));
  this->hub_.setup();
  ASSERT_FALSE(this->hub_.is_failed());
  this->hub_.loop();  // operational: every TPDO goes out once
  EXPECT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.count(0x280), 1u);
  EXPECT_EQ(this->bus_.count(0x290), 0u);
  uint32_t cob_id = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1801), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x280u);
  this->hub_.frame(0x200, {0x78, 0x56, 0x34, 0x12});
  EXPECT_EQ(command.value, 0x12345678u);
  this->hub_.frame(0x210, {1, 0, 0, 0});
  EXPECT_EQ(command.value, 0x12345678u);
}

// a client-only hub has no PDO objects: request_tpdo() would reach a TPDO array CANopenNode never allocated
TEST_F(CanopenPdo, ClientOnlyHubRejectsPdos) {
  TestHub client(&this->bus_, CANopenComponent::NO_NODE_ID);
  EXPECT_FALSE(client.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}));
  EXPECT_FALSE(client.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}));
  client.setup();
  ASSERT_FALSE(client.is_failed());
  EXPECT_FALSE(client.request_tpdo(1));
  EXPECT_FALSE(client.request_tpdo(0x1280, 1));
  client.loop();
}

// request_tpdo(index, sub) reports false when no TPDO exists that could send it
TEST_F(CanopenPdo, RequestWithoutTpdos) {
  CountingObject state;
  this->hub_.get_od().add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  this->hub_.get_od().set_object(0x2011, &state);
  this->hub_.setup();
  ASSERT_FALSE(this->hub_.is_failed());
  EXPECT_FALSE(this->hub_.request_tpdo(0x2011, 0));
}

// a TPDO the controller refused waits in the queue; leaving OPERATIONAL drops it instead of sending it later
TEST_F(CanopenPdo, QueuedTpdoDroppedOnLeavingOperational) {
  ASSERT_NO_FATAL_FAILURE(this->start_one_tpdo_());
  ASSERT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(this->bus_.count(0x190), 1u);  // the initial send
  this->bus_.busy = true;
  this->hub_.request_tpdo(0);
  this->hub_.loop();
  ASSERT_EQ(this->bus_.count(0x190), 1u);
  ASSERT_GT(this->hub_.tx_count(), 0u);  // queued
  ASSERT_TRUE(this->hub_.set_nmt_state(NMTState::NMT_STATE_PRE_OPERATIONAL));
  this->bus_.busy = false;
  this->hub_.loop();
  this->hub_.loop();
  EXPECT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(this->bus_.count(0x190), 1u);
}

// A log handler inside the flush's send (here the canbus driver) leaving OPERATIONAL drops the queued TPDO being sent.
// The flush counts it out once: counted twice, the queue count was off by one, and the next frame queued behind it
// (the heartbeat for the new state) was never sent, nor anything after it.
TEST_F(CanopenPdo, TpdoDroppedDuringItsFlush) {
  ASSERT_NO_FATAL_FAILURE(this->start_one_tpdo_());
  ASSERT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(this->bus_.count(0x190), 1u);  // the initial send
  this->bus_.busy = true;
  ASSERT_TRUE(this->hub_.request_tpdo(0));
  this->hub_.loop();
  ASSERT_EQ(this->hub_.tx_count(), 1u);  // queued
  this->bus_.busy = false;
  this->bus_.on_send = [&](uint32_t can_id) {
    if (can_id != 0x190)
      return;
    this->bus_.on_send = nullptr;
    EXPECT_TRUE(this->hub_.set_nmt_state(NMTState::NMT_STATE_PRE_OPERATIONAL));
  };
  this->hub_.loop();
  this->hub_.loop();
  EXPECT_EQ(this->hub_.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(this->bus_.count(0x190), 2u);  // the driver had it already
  auto heartbeats = [&](uint8_t state) {
    return std::count_if(this->bus_.sent.begin(), this->bus_.sent.end(), [state](const FakeCanbus::Frame &f) {
      return f.can_id == 0x710 && f.data == std::vector<uint8_t>{state};
    });
  };
  EXPECT_EQ(heartbeats(0x7F), 1);  // PRE_OPERATIONAL
  EXPECT_EQ(this->hub_.tx_count(), 0u);
  // back in OPERATIONAL: its heartbeat, and the TPDO's initial send
  ASSERT_TRUE(this->hub_.set_nmt_state(NMTState::NMT_STATE_OPERATIONAL));
  this->hub_.loop();
  this->hub_.loop();
  EXPECT_EQ(heartbeats(0x05), 1);
  EXPECT_EQ(this->bus_.count(0x190), 3u);
  EXPECT_EQ(this->hub_.tx_count(), 0u);
}

// Configured again with fewer mappings: no entries are left from before. CANopenNode checks all 8 slots, so an old
// entry that can't be mapped would disable the PDO.
TEST_F(CanopenPdo, ReconfiguredMappingReplacesTheOld) {
  uint32_t value = 0x11223344, other = 0;
  auto &od = this->hub_.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  od.add_var(0x2013, OD_READ, &other, 4);  // not mappable
  this->hub_.reserve_pdos(0, 1);
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 16}, {0x2013, 0, 16}}));
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  this->hub_.setup();
  ASSERT_FALSE(this->hub_.is_failed());
  uint32_t mapping = 1;
  EXPECT_EQ(OD_get_u32(od.find(0x1A00), 2, &mapping, true), ODR_OK);
  EXPECT_EQ(mapping, 0u);
  this->hub_.loop();
  this->hub_.loop();  // an EMCY would go out by now
  ASSERT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.find(0x190)->data, (std::vector<uint8_t>{0x44, 0x33, 0x22, 0x11}));
  EXPECT_EQ(this->bus_.count(0x90), 0u);  // no EMCY
}

// CiA 301 remapping over SDO: disable, mapping count 0, the entries, the count, enable
TEST_F(CanopenPdo, RemapOverSdo) {
  uint16_t other = 0x5566;
  this->hub_.get_od().add_var(0x2016, OD_READ | OD_TPDO, &other, 2);
  ASSERT_NO_FATAL_FAILURE(this->start_one_tpdo_());
  auto &od = this->hub_.get_od();
  auto write_u32 = [&](uint16_t index, uint8_t sub, uint32_t v) { return od.write(index, sub, &v, sizeof(v)); };
  uint8_t count = 0;
  EXPECT_EQ(write_u32(0x1800, 1, 0x80000190), OdResult::OD_RESULT_OK);
  EXPECT_EQ(od.write(0x1A00, 0, &count, 1), OdResult::OD_RESULT_OK);
  EXPECT_EQ(write_u32(0x1A00, 1, 0x20160010), OdResult::OD_RESULT_OK);
  count = 1;
  EXPECT_EQ(od.write(0x1A00, 0, &count, 1), OdResult::OD_RESULT_OK);
  EXPECT_EQ(write_u32(0x1800, 1, 0x190), OdResult::OD_RESULT_OK);
  this->bus_.sent.clear();
  ASSERT_TRUE(this->hub_.request_tpdo(0));
  this->hub_.loop();
  ASSERT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.find(0x190)->data, (std::vector<uint8_t>{0x66, 0x55}));
}

// A mapping that doesn't match the OD isn't a setup error: CANopenNode disables the PDO and sends an EMCY (the hub
// logs the PDO and the entries at fault). The other PDOs run.
TEST_F(CanopenPdo, MappingNotMatchingTheOd) {
  uint32_t value = 1, other = 0;
  uint16_t small = 0;
  auto &od = this->hub_.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  od.add_var(0x2013, OD_READ, &other, 4);
  od.add_var(0x2014, OD_READ_WRITE | OD_RPDO, &small, 2);
  this->hub_.reserve_pdos(1, 3);
  ASSERT_TRUE(this->hub_.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  ASSERT_TRUE(this->hub_.configure_tpdo(1, 0x290, {{0x2013, 0, 32}}));  // no OD_TPDO
  ASSERT_TRUE(this->hub_.configure_tpdo(2, 0x390, {{0x2015, 0, 8}}));   // no such entry
  ASSERT_TRUE(this->hub_.configure_rpdo(0, 0x1B2, {{0x2014, 0, 32}}));  // longer than the entry
  this->hub_.setup();
  ASSERT_FALSE(this->hub_.is_failed());
  this->hub_.loop();
  this->hub_.loop();  // EMCY frames go out from PRE_OPERATIONAL / OPERATIONAL on: the pass after the first
  EXPECT_EQ(this->bus_.count(0x190), 1u);
  EXPECT_EQ(this->bus_.count(0x290), 0u);
  EXPECT_EQ(this->bus_.count(0x390), 0u);
  EXPECT_GT(this->bus_.count(0x90), 0u);  // EMCY (0x80 + node id)
  this->hub_.frame(0x1B2, {1, 2, 3, 4});
  this->hub_.loop();
  EXPECT_EQ(small, 0u);
}

}  // namespace esphome::canopen::testing
