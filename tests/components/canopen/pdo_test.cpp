#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "esphome/components/canopen/canopen.h"
#include "fake_canbus.h"

namespace esphome::canopen::testing {

struct Value : OdObject {
  uint32_t value{0};
  int writes{0};
  OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
    this->writes++;
    return stream.write_original(buf, count, done);
  }
};

TEST(CanopenPdo, TpdoAndRpdo) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Value state, command;
  state.value = 0x11223344;
  auto &od = hub.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  od.set_object(0x2011, &state);
  od.add_var(0x2012, OD_READ_WRITE | OD_RPDO, &command.value, 4);
  od.set_object(0x2012, &command);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  // TPDO 1 is not configured: a disabled placeholder, so the records stay contiguous
  ASSERT_TRUE(hub.configure_tpdo(2, 0x290, {{0x2011, 0, 32}}));
  ASSERT_TRUE(hub.configure_rpdo(0, 0x1B2, {{0x2012, 0, 32}}));
  // no mappings: disabled (an enabled empty PDO would be a mapping error, EMCY)
  ASSERT_TRUE(hub.configure_tpdo(3, 0x390, {}));
  EXPECT_FALSE(hub.request_tpdo(static_cast<uint8_t>(0)));  // before setup()
  hub.setup();
  ASSERT_FALSE(hub.is_failed());

  uint32_t cob_id = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1801), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x80000000u);
  uint32_t mapping = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1A00), 1, &mapping, true), ODR_OK);
  EXPECT_EQ(mapping, 0x20110020u);
  EXPECT_EQ(OD_get_u32(od.find(0x1400), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x1B2u);

  // NMT -> operational; every TPDO goes out once (CANopenNode's initial send request)
  hub.loop();
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(bus.count(0x190), 1u);
  EXPECT_EQ(bus.find(0x190)->data, (std::vector<uint8_t>{0x44, 0x33, 0x22, 0x11}));
  EXPECT_EQ(bus.count(0x290), 1u);
  EXPECT_EQ(bus.count(0x390), 0u);
  EXPECT_EQ(OD_get_u32(od.find(0x1803), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x80000390u);
  EXPECT_EQ(bus.count(0x90), 0u);  // no EMCY (0x80 + node id)

  // a changed object: the TPDO that maps it (one request flag per sub-entry: only the first of TPDO 0 / 2)
  bus.sent.clear();
  state.value = 5;
  ASSERT_TRUE(hub.request_tpdo(0x2011, 0));
  hub.loop();
  EXPECT_EQ(bus.count(0x190), 1u);
  EXPECT_EQ(bus.count(0x290), 0u);
  EXPECT_EQ(bus.find(0x190)->data, (std::vector<uint8_t>{5, 0, 0, 0}));

  // one TPDO
  bus.sent.clear();
  EXPECT_TRUE(hub.request_tpdo(static_cast<uint8_t>(2)));
  EXPECT_FALSE(hub.request_tpdo(static_cast<uint8_t>(4)));  // past the configured ones
  hub.loop();
  EXPECT_EQ(bus.count(0x190), 0u);
  EXPECT_EQ(bus.count(0x290), 1u);

  // RPDO data goes through the handler
  hub.frame(0x1B2, {0x78, 0x56, 0x34, 0x12});
  EXPECT_EQ(command.value, 0x12345678u);
  EXPECT_EQ(command.writes, 1);
  // too short for the mapping: not written
  hub.frame(0x1B2, {0x01});
  hub.loop();
  EXPECT_EQ(command.value, 0x12345678u);
  EXPECT_EQ(command.writes, 1);

  // no handler: no request flags
  EXPECT_FALSE(hub.request_tpdo(0x1001, 0));
}

TEST(CanopenPdo, NotOperational) {
  FakeCanbus bus;
  TestHub hub(&bus);
  hub.set_start_operational(false);
  uint32_t value = 1;
  hub.get_od().add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  hub.setup();
  hub.loop();
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(bus.count(0x190), 0u);
  // the initial send request is still pending
  hub.set_nmt_state(NMTState::NMT_STATE_OPERATIONAL);
  hub.loop();
  hub.loop();
  EXPECT_EQ(bus.count(0x190), 1u);
}

TEST(CanopenPdo, InvalidConfiguration) {
  FakeCanbus bus;
  TestHub hub(&bus);
  EXPECT_FALSE(hub.configure_tpdo(CANopenComponent::MAX_PDO, 0x190, {}));
  EXPECT_FALSE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 12}}));                   // not whole bytes
  EXPECT_FALSE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}, {0x2012, 0, 40}}));  // more than 8 bytes
  EXPECT_FALSE(hub.configure_rpdo(0, 0x000, {{0x2012, 0, 8}}));                    // no CAN ID
  EXPECT_FALSE(hub.configure_tpdo(0, 0x990, {{0x2011, 0, 8}}));                    // more than 11 bits
  // CAN IDs CiA 301 restricts: a host couldn't enable such a PDO again over SDO
  for (uint32_t cob_id : {0x07Fu, 0x101u, 0x180u, 0x581u, 0x601u, 0x6E0u, 0x701u, 0x7FFu})
    EXPECT_FALSE(hub.configure_tpdo(0, cob_id, {{0x2011, 0, 8}})) << cob_id;
  // SYNC transmission types aren't built: CANopenNode would treat them as 254 while the record says otherwise
  EXPECT_FALSE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}, 0, 0, 1));
  EXPECT_FALSE(hub.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}, 0, 240));
  EXPECT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}, 0, 0, 255));
  EXPECT_TRUE(hub.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}));
}

// COB-IDs are used as given: CANopenNode's predefined IDs of PDO 0-3 would add the node id to a COB-ID that equals the
// bare base (0x280 for TPDO 1, 0x200 for RPDO 0)
TEST(CanopenPdo, CobIdsAsConfigured) {
  FakeCanbus bus;
  TestHub hub(&bus);  // node 0x10
  Value state, command;
  auto &od = hub.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  od.add_var(0x2012, OD_READ_WRITE | OD_RPDO, &command.value, 4);
  od.set_object(0x2012, &command);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  ASSERT_TRUE(hub.configure_tpdo(1, 0x280, {{0x2011, 0, 32}}));
  ASSERT_TRUE(hub.configure_rpdo(0, 0x200, {{0x2012, 0, 32}}));
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  hub.loop();  // operational: every TPDO goes out once
  EXPECT_EQ(bus.count(0x190), 1u);
  EXPECT_EQ(bus.count(0x280), 1u);
  EXPECT_EQ(bus.count(0x290), 0u);
  uint32_t cob_id = 0;
  EXPECT_EQ(OD_get_u32(od.find(0x1801), 1, &cob_id, true), ODR_OK);
  EXPECT_EQ(cob_id, 0x280u);
  hub.frame(0x200, {0x78, 0x56, 0x34, 0x12});
  EXPECT_EQ(command.value, 0x12345678u);
  hub.frame(0x210, {1, 0, 0, 0});
  EXPECT_EQ(command.value, 0x12345678u);
}

// a client-only hub has no PDO objects: request_tpdo() would reach a TPDO array CANopenNode never allocated
TEST(CanopenPdo, ClientOnlyHubRejectsPdos) {
  FakeCanbus bus;
  TestHub hub(&bus, CANopenComponent::NO_NODE_ID);
  EXPECT_FALSE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 8}}));
  EXPECT_FALSE(hub.configure_rpdo(0, 0x1B2, {{0x2012, 0, 8}}));
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  EXPECT_FALSE(hub.request_tpdo(static_cast<uint8_t>(1)));
  EXPECT_FALSE(hub.request_tpdo(0x1280, 1));
  hub.loop();
}

// request_tpdo(index, sub) reports false when no TPDO exists that could send it
TEST(CanopenPdo, RequestWithoutTpdos) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Value state;
  hub.get_od().add_var(0x2011, OD_READ | OD_TPDO, &state.value, 4);
  hub.get_od().set_object(0x2011, &state);
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  EXPECT_FALSE(hub.request_tpdo(0x2011, 0));
}

// a TPDO the controller refused waits in the queue; leaving OPERATIONAL drops it instead of sending it later
TEST(CanopenPdo, QueuedTpdoDroppedOnLeavingOperational) {
  FakeCanbus bus;
  TestHub hub(&bus);
  uint32_t value = 1;
  hub.get_od().add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  hub.setup();
  hub.loop();
  ASSERT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(bus.count(0x190), 1u);  // the initial send
  bus.busy = true;
  hub.request_tpdo(static_cast<uint8_t>(0));
  hub.loop();
  ASSERT_EQ(bus.count(0x190), 1u);
  ASSERT_GT(hub.tx_count(), 0u);  // queued
  ASSERT_TRUE(hub.set_nmt_state(NMTState::NMT_STATE_PRE_OPERATIONAL));
  bus.busy = false;
  hub.loop();
  hub.loop();
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(bus.count(0x190), 1u);
}

// A log handler inside the flush's send (here the canbus driver) leaving OPERATIONAL drops the queued TPDO being sent.
// The flush counts it out once: counted twice, the queue count was off by one, and the next frame queued behind it
// (the heartbeat for the new state) was never sent, nor anything after it.
TEST(CanopenPdo, TpdoDroppedDuringItsFlush) {
  FakeCanbus bus;
  TestHub hub(&bus);
  uint32_t value = 1;
  hub.get_od().add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  hub.setup();
  hub.loop();
  ASSERT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);
  ASSERT_EQ(bus.count(0x190), 1u);  // the initial send
  bus.busy = true;
  ASSERT_TRUE(hub.request_tpdo(static_cast<uint8_t>(0)));
  hub.loop();
  ASSERT_EQ(hub.tx_count(), 1u);  // queued
  bus.busy = false;
  bus.on_send = [&](uint32_t can_id) {
    if (can_id != 0x190)
      return;
    bus.on_send = nullptr;
    EXPECT_TRUE(hub.set_nmt_state(NMTState::NMT_STATE_PRE_OPERATIONAL));
  };
  hub.loop();
  hub.loop();
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
  EXPECT_EQ(bus.count(0x190), 2u);  // the driver had it already
  auto heartbeats = [&](uint8_t state) {
    return std::count_if(bus.sent.begin(), bus.sent.end(), [state](const FakeCanbus::Frame &f) {
      return f.can_id == 0x710 && f.data == std::vector<uint8_t>{state};
    });
  };
  EXPECT_EQ(heartbeats(0x7F), 1);  // PRE_OPERATIONAL
  EXPECT_EQ(hub.tx_count(), 0u);
  // back in OPERATIONAL: its heartbeat, and the TPDO's initial send
  ASSERT_TRUE(hub.set_nmt_state(NMTState::NMT_STATE_OPERATIONAL));
  hub.loop();
  hub.loop();
  EXPECT_EQ(heartbeats(0x05), 1);
  EXPECT_EQ(bus.count(0x190), 3u);
  EXPECT_EQ(hub.tx_count(), 0u);
}

// Configured again with fewer mappings: no entries are left from before. CANopenNode checks all 8 slots, so an old
// entry that can't be mapped would disable the PDO.
TEST(CanopenPdo, ReconfiguredMappingReplacesTheOld) {
  FakeCanbus bus;
  TestHub hub(&bus);
  uint32_t value = 0x11223344, other = 0;
  auto &od = hub.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  od.add_var(0x2013, OD_READ, &other, 4);  // not mappable
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 16}, {0x2013, 0, 16}}));
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  uint32_t mapping = 1;
  EXPECT_EQ(OD_get_u32(od.find(0x1A00), 2, &mapping, true), ODR_OK);
  EXPECT_EQ(mapping, 0u);
  hub.loop();
  hub.loop();  // an EMCY would go out by now
  ASSERT_EQ(bus.count(0x190), 1u);
  EXPECT_EQ(bus.find(0x190)->data, (std::vector<uint8_t>{0x44, 0x33, 0x22, 0x11}));
  EXPECT_EQ(bus.count(0x90), 0u);  // no EMCY
}

// A mapping that doesn't match the OD isn't a setup error: CANopenNode disables the PDO and sends an EMCY (the hub
// logs the PDO and the entries at fault). The other PDOs run.
TEST(CanopenPdo, MappingNotMatchingTheOd) {
  FakeCanbus bus;
  TestHub hub(&bus);
  uint32_t value = 1, other = 0;
  uint16_t small = 0;
  auto &od = hub.get_od();
  od.add_var(0x2011, OD_READ | OD_TPDO, &value, 4);
  od.add_var(0x2013, OD_READ, &other, 4);
  od.add_var(0x2014, OD_READ_WRITE | OD_RPDO, &small, 2);
  ASSERT_TRUE(hub.configure_tpdo(0, 0x190, {{0x2011, 0, 32}}));
  ASSERT_TRUE(hub.configure_tpdo(1, 0x290, {{0x2013, 0, 32}}));  // no OD_TPDO
  ASSERT_TRUE(hub.configure_tpdo(2, 0x390, {{0x2015, 0, 8}}));   // no such entry
  ASSERT_TRUE(hub.configure_rpdo(0, 0x1B2, {{0x2014, 0, 32}}));  // longer than the entry
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  hub.loop();
  hub.loop();  // EMCY frames go out from PRE_OPERATIONAL / OPERATIONAL on: the pass after the first
  EXPECT_EQ(bus.count(0x190), 1u);
  EXPECT_EQ(bus.count(0x290), 0u);
  EXPECT_EQ(bus.count(0x390), 0u);
  EXPECT_GT(bus.count(0x90), 0u);  // EMCY (0x80 + node id)
  hub.frame(0x1B2, {1, 2, 3, 4});
  hub.loop();
  EXPECT_EQ(small, 0u);
}

}  // namespace esphome::canopen::testing
