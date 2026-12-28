#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <memory>
#include <new>

// Before USE_ESP32: the host defines and queue, without ESP-IDF headers or FreeRTOS
#include "esphome/core/defines.h"
#include "esphome/core/event_pool.h"

// Compile the ESP32-only event code against the host doubles in __sdk
#define USE_ESP32
#define USE_ESP32_BLE_WORD_ONLY_EVENTS
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise production code with the host IDF doubles.
#include "esphome/components/esp32_ble/ble_event.cpp"

namespace esphome::esp32_ble::testing {

namespace {

// Each event goes the way the queue takes it: built in ordinary RAM, copied into a pooled event, copied out
std::unique_ptr<BLEEvent> round_trip(BLEEvent &built, BLEEventWords &pooled) {
  built.move_to(pooled);
  // The producer's event gave its heap data away
  EXPECT_EQ(built.type(), BLEEvent::GAP);
  return std::make_unique<BLEEvent>(pooled);
}

std::array<uint8_t, 64> pattern(uint8_t seed) {
  std::array<uint8_t, 64> data{};
  for (size_t i = 0; i < data.size(); i++)
    data[i] = static_cast<uint8_t>(seed + i * 7);
  return data;
}

}  // namespace

struct ScanCase {
  uint8_t adv_len;
  uint8_t rsp_len;
  size_t data_words;  // words of ble_adv the pooled copy carries after the header words
};

esp_ble_gap_cb_param_t scan_param(uint8_t adv_len, uint8_t rsp_len, const std::array<uint8_t, 64> &adv) {
  esp_ble_gap_cb_param_t param{};
  const esp_bd_addr_t bda = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
  memcpy(param.scan_rst.bda, bda, sizeof(bda));
  param.scan_rst.ble_addr_type = BLE_ADDR_TYPE_RANDOM;
  param.scan_rst.rssi = -71;
  param.scan_rst.adv_data_len = adv_len;
  param.scan_rst.scan_rsp_len = rsp_len;
  param.scan_rst.search_evt = ESP_GAP_SEARCH_INQ_RES_EVT;
  memcpy(param.scan_rst.ble_adv, adv.data(), sizeof(param.scan_rst.ble_adv));
  return param;
}

constexpr uint32_t STALE = 0xA5A5A5A5;
constexpr size_t WORDS = BLEEventWords::WORDS;
constexpr size_t SCAN_HEADER_WORDS = SCAN_DATA_OFFSET / sizeof(uint32_t);

// The bytes of word 0 a pooled event keeps type_ and its word count in
uint8_t type_byte(const BLEEventWords &pooled) {
  return reinterpret_cast<const uint8_t *>(pooled.words)[offsetof(BLEEvent, type_)];
}
size_t stored_count(const BLEEventWords &pooled) {
  return reinterpret_cast<const uint8_t *>(pooled.words)[offsetof(BLEEvent, pooled_words_)];
}

class BLEEventWordsScan : public ::testing::TestWithParam<ScanCase> {};

TEST_P(BLEEventWordsScan, RoundTripsTheUsedFields) {
  const auto [adv_len, rsp_len, data_words] = GetParam();
  const auto adv = pattern(3);
  auto param = scan_param(adv_len, rsp_len, adv);
  BLEEventWords pooled{};
  BLEEvent::pool_gap_event(pooled, ESP_GAP_BLE_SCAN_RESULT_EVT, &param);
  auto copy = std::make_unique<BLEEvent>(pooled);

  ASSERT_EQ(copy->type(), BLEEvent::GAP);
  EXPECT_EQ(copy->gap_event_type(), ESP_GAP_BLE_SCAN_RESULT_EVT);
  const auto &result = copy->scan_result();
  EXPECT_EQ(memcmp(result.bda, param.scan_rst.bda, sizeof(esp_bd_addr_t)), 0);
  EXPECT_EQ(result.ble_addr_type, BLE_ADDR_TYPE_RANDOM);
  EXPECT_EQ(result.rssi, -71);
  EXPECT_EQ(result.adv_data_len, adv_len);
  EXPECT_EQ(result.scan_rsp_len, rsp_len);
  EXPECT_EQ(result.search_evt, ESP_GAP_SEARCH_INQ_RES_EVT);
  EXPECT_EQ(memcmp(result.ble_adv, adv.data(), adv_len + rsp_len), 0);
}

TEST_P(BLEEventWordsScan, CopyInStoresOnlyTheUsedWords) {
  const auto [adv_len, rsp_len, data_words] = GetParam();
  const size_t words = SCAN_HEADER_WORDS + data_words;
  auto param = scan_param(adv_len, rsp_len, pattern(3));
  struct {
    BLEEventWords pooled;
    uint32_t guard;
  } slot;
  std::fill(std::begin(slot.pooled.words), std::end(slot.pooled.words), STALE);
  slot.guard = STALE;
  BLEEvent::pool_gap_event(slot.pooled, ESP_GAP_BLE_SCAN_RESULT_EVT, &param);
  EXPECT_EQ(std::count(slot.pooled.words, slot.pooled.words + words, STALE), 0);
  EXPECT_EQ(std::count(slot.pooled.words + words, slot.pooled.words + WORDS, STALE), WORDS - words);
  EXPECT_EQ(slot.guard, STALE);
  EXPECT_EQ(type_byte(slot.pooled), BLEEvent::GAP);
  EXPECT_EQ(stored_count(slot.pooled), words);
}

TEST_P(BLEEventWordsScan, CopyOutLoadsOnlyTheUsedWords) {
  const auto [adv_len, rsp_len, data_words] = GetParam();
  const size_t words = SCAN_HEADER_WORDS + data_words;
  auto param = scan_param(adv_len, rsp_len, pattern(3));
  BLEEventWords pooled{};
  BLEEvent::pool_gap_event(pooled, ESP_GAP_BLE_SCAN_RESULT_EVT, &param);
  // Copy out over stale words: those past the used data are never written
  alignas(BLEEvent) std::array<uint32_t, BLEEventWords::WORDS> storage;
  storage.fill(STALE);
  auto *copy = new (storage.data()) BLEEvent(pooled);
  EXPECT_EQ(std::count(storage.begin(), storage.begin() + words, STALE), 0);
  EXPECT_EQ(std::count(storage.begin() + words, storage.end(), STALE), WORDS - words);
  EXPECT_EQ(copy->type(), BLEEvent::GAP);
  copy->~BLEEvent();
}

// ble_adv starts on a word boundary after the header words (5 on the ESP32); the advertisement comes straight from
// the stack's buffer
INSTANTIATE_TEST_SUITE_P(Lengths, BLEEventWordsScan,
                         ::testing::Values(ScanCase{0, 0, 0}, ScanCase{1, 0, 1}, ScanCase{0, 1, 1}, ScanCase{1, 1, 1},
                                           ScanCase{4, 0, 1}, ScanCase{5, 0, 2}, ScanCase{31, 0, 8}, ScanCase{0, 31, 8},
                                           ScanCase{31, 12, 11}, ScanCase{31, 31, 16}, ScanCase{62, 0, 16},
                                           ScanCase{0, 62, 16}));

TEST(BLEEventWords, ScanLengthsPastTheDataStopAtTheEvent) {
  auto param = scan_param(200, 200, pattern(3));
  struct {
    BLEEventWords pooled;
    uint32_t guard;
  } slot;
  slot.guard = STALE;
  BLEEvent::pool_gap_event(slot.pooled, ESP_GAP_BLE_SCAN_RESULT_EVT, &param);
  // The header and a full ble_adv, no more: the copy never reads past the stack's buffer
  EXPECT_EQ(stored_count(slot.pooled), SCAN_HEADER_WORDS + (sizeof(param.scan_rst.ble_adv) + 3) / 4);
  EXPECT_EQ(slot.guard, STALE);
  BLEEvent copy(slot.pooled);
  EXPECT_EQ(copy.scan_result().adv_data_len, 200);
  EXPECT_EQ(memcmp(copy.scan_result().ble_adv, param.scan_rst.ble_adv, sizeof(copy.scan_result().ble_adv)), 0);
}

class BLEEventWordsStatus : public ::testing::TestWithParam<esp_gap_ble_cb_event_t> {};

TEST_P(BLEEventWordsStatus, StatusRoundTrip) {
  esp_ble_gap_cb_param_t param{};
  // Every status-only event has the status at offset 0
  param.scan_param_cmpl.status = ESP_BT_STATUS_FAIL;
  BLEEvent built(GetParam(), &param);
  BLEEventWords pooled{};
  auto copy = round_trip(built, pooled);
  EXPECT_EQ(copy->gap_event_type(), GetParam());
  EXPECT_EQ(copy->scan_complete_status(), ESP_BT_STATUS_FAIL);
  EXPECT_EQ(copy->adv_complete_status(), ESP_BT_STATUS_FAIL);
}

INSTANTIATE_TEST_SUITE_P(GapStatusEvents, BLEEventWordsStatus,
                         ::testing::Values(ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT, ESP_GAP_BLE_SCAN_START_COMPLETE_EVT,
                                           ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT, ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT,
                                           ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT,
                                           ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT,
                                           ESP_GAP_BLE_SCAN_RSP_DATA_RAW_SET_COMPLETE_EVT,
                                           ESP_GAP_BLE_ADV_START_COMPLETE_EVT, ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT));

TEST(BLEEventWords, ReadRssiRoundTrip) {
  esp_ble_gap_cb_param_t param{};
  const esp_bd_addr_t addr = {1, 2, 3, 4, 5, 6};
  param.read_rssi_cmpl.status = ESP_BT_STATUS_SUCCESS;
  param.read_rssi_cmpl.rssi = -42;
  memcpy(param.read_rssi_cmpl.remote_addr, addr, sizeof(addr));
  BLEEvent built(ESP_GAP_BLE_READ_RSSI_COMPLETE_EVT, &param);
  BLEEventWords pooled{};
  auto copy = round_trip(built, pooled);
  EXPECT_EQ(copy->read_rssi_complete().status, ESP_BT_STATUS_SUCCESS);
  EXPECT_EQ(copy->read_rssi_complete().rssi, -42);
  EXPECT_EQ(memcmp(copy->read_rssi_complete().remote_addr, addr, sizeof(addr)), 0);
}

class BLEEventWordsSecurity : public ::testing::TestWithParam<esp_gap_ble_cb_event_t> {};

TEST_P(BLEEventWordsSecurity, SecurityRoundTrip) {
  esp_ble_gap_cb_param_t param{};
  const esp_bd_addr_t addr = {9, 8, 7, 6, 5, 4};
  memcpy(param.ble_security.auth_cmpl.bd_addr, addr, sizeof(addr));
  param.ble_security.auth_cmpl.success = true;
  param.ble_security.auth_cmpl.fail_reason = 0x61;
  param.ble_security.auth_cmpl.auth_mode = 0x0d;
  BLEEvent built(GetParam(), &param);
  BLEEventWords pooled{};
  auto copy = round_trip(built, pooled);
  EXPECT_EQ(copy->gap_event_type(), GetParam());
  EXPECT_EQ(memcmp(&copy->security(), &param.ble_security, sizeof(esp_ble_sec_t)), 0);
}

INSTANTIATE_TEST_SUITE_P(GapSecurityEvents, BLEEventWordsSecurity,
                         ::testing::Values(ESP_GAP_BLE_AUTH_CMPL_EVT, ESP_GAP_BLE_SEC_REQ_EVT,
                                           ESP_GAP_BLE_PASSKEY_NOTIF_EVT, ESP_GAP_BLE_PASSKEY_REQ_EVT,
                                           ESP_GAP_BLE_NC_REQ_EVT));

// The producer's event is gone before the copy is checked: its heap data must not go with it
std::unique_ptr<BLEEvent> gattc_copy(esp_gattc_cb_event_t event, esp_ble_gattc_cb_param_t &param,
                                     BLEEventWords &pooled) {
  BLEEvent built(event, 5, &param);
  return round_trip(built, pooled);
}

esp_ble_gattc_cb_param_t notify_param(uint8_t *data, uint16_t len) {
  esp_ble_gattc_cb_param_t param{};
  param.notify.conn_id = 3;
  param.notify.handle = 0x2a;
  param.notify.value_len = len;
  param.notify.value = data;
  param.notify.is_notify = true;
  return param;
}

esp_ble_gattc_cb_param_t read_param(uint8_t *data, uint16_t len) {
  esp_ble_gattc_cb_param_t param{};
  param.read.status = ESP_GATT_OK;
  param.read.conn_id = 3;
  param.read.handle = 0x2a;
  param.read.value_len = len;
  param.read.value = data;
  return param;
}

class BLEEventWordsNotifyInline : public ::testing::TestWithParam<uint16_t> {};

TEST_P(BLEEventWordsNotifyInline, ValuePointsAtTheCopy) {
  const uint16_t len = GetParam();
  auto data = pattern(static_cast<uint8_t>(len));
  auto param = notify_param(data.data(), len);
  BLEEventWords pooled{};
  auto out = gattc_copy(ESP_GATTC_NOTIFY_EVT, param, pooled);
  const auto &gattc = out->event_.gattc;
  EXPECT_EQ(gattc.gattc_event, ESP_GATTC_NOTIFY_EVT);
  EXPECT_EQ(gattc.gattc_if, 5);
  EXPECT_TRUE(gattc.is_inline);
  EXPECT_EQ(gattc.gattc_param.notify.handle, 0x2a);
  EXPECT_EQ(gattc.gattc_param.notify.value_len, len);
  // Not the pooled event's or the producer's inline data
  EXPECT_EQ(gattc.gattc_param.notify.value, gattc.data.inline_data);
  EXPECT_EQ(memcmp(gattc.gattc_param.notify.value, data.data(), len), 0);
}

INSTANTIATE_TEST_SUITE_P(Lengths, BLEEventWordsNotifyInline, ::testing::Values(uint16_t{1}, GATTC_INLINE_DATA_SIZE));

class BLEEventWordsNotifyHeap : public ::testing::TestWithParam<uint16_t> {};

TEST_P(BLEEventWordsNotifyHeap, HeapDataMovesWithTheCopy) {
  const uint16_t len = GetParam();
  auto data = pattern(static_cast<uint8_t>(len));
  auto param = notify_param(data.data(), len);
  BLEEventWords pooled{};
  auto out = gattc_copy(ESP_GATTC_NOTIFY_EVT, param, pooled);
  const auto &gattc = out->event_.gattc;
  EXPECT_FALSE(gattc.is_inline);
  EXPECT_EQ(gattc.gattc_param.notify.value_len, len);
  EXPECT_EQ(gattc.gattc_param.notify.value, gattc.data.heap_data);
  EXPECT_EQ(memcmp(gattc.gattc_param.notify.value, data.data(), len), 0);
}

INSTANTIATE_TEST_SUITE_P(Lengths, BLEEventWordsNotifyHeap,
                         ::testing::Values(uint16_t{GATTC_INLINE_DATA_SIZE + 1}, uint16_t{60}));

struct ReadCase {
  esp_gattc_cb_event_t event;
  uint16_t len;
};

class BLEEventWordsReadInline : public ::testing::TestWithParam<ReadCase> {};

TEST_P(BLEEventWordsReadInline, ValuePointsAtTheCopy) {
  const auto [event, len] = GetParam();
  auto data = pattern(static_cast<uint8_t>(len));
  auto param = read_param(data.data(), len);
  BLEEventWords pooled{};
  auto out = gattc_copy(event, param, pooled);
  const auto &gattc = out->event_.gattc;
  EXPECT_EQ(gattc.gattc_event, event);
  EXPECT_TRUE(gattc.is_inline);
  EXPECT_EQ(gattc.gattc_param.read.handle, 0x2a);
  EXPECT_EQ(gattc.gattc_param.read.value_len, len);
  EXPECT_EQ(gattc.gattc_param.read.value, gattc.data.inline_data);
  EXPECT_EQ(memcmp(gattc.gattc_param.read.value, data.data(), len), 0);
}

INSTANTIATE_TEST_SUITE_P(Events, BLEEventWordsReadInline,
                         ::testing::Values(ReadCase{ESP_GATTC_READ_CHAR_EVT, 7},
                                           ReadCase{ESP_GATTC_READ_DESCR_EVT, 2}));

class BLEEventWordsReadHeap : public ::testing::TestWithParam<ReadCase> {};

TEST_P(BLEEventWordsReadHeap, HeapDataMovesWithTheCopy) {
  const auto [event, len] = GetParam();
  auto data = pattern(static_cast<uint8_t>(len));
  auto param = read_param(data.data(), len);
  BLEEventWords pooled{};
  auto out = gattc_copy(event, param, pooled);
  const auto &gattc = out->event_.gattc;
  EXPECT_EQ(gattc.gattc_event, event);
  EXPECT_FALSE(gattc.is_inline);
  EXPECT_EQ(gattc.gattc_param.read.value_len, len);
  EXPECT_EQ(gattc.gattc_param.read.value, gattc.data.heap_data);
  EXPECT_EQ(memcmp(gattc.gattc_param.read.value, data.data(), len), 0);
}

INSTANTIATE_TEST_SUITE_P(Events, BLEEventWordsReadHeap,
                         ::testing::Values(ReadCase{ESP_GATTC_READ_CHAR_EVT, 60},
                                           ReadCase{ESP_GATTC_READ_DESCR_EVT, 50}));

TEST(BLEEventWords, GattcWithoutDataRoundTrip) {
  esp_ble_gattc_cb_param_t param{};
  param.disconnect.reason = 0x13;
  param.disconnect.conn_id = 2;
  BLEEvent built(ESP_GATTC_DISCONNECT_EVT, 4, &param);
  BLEEventWords pooled{};
  auto copy = round_trip(built, pooled);
  EXPECT_EQ(copy->event_.gattc.gattc_event, ESP_GATTC_DISCONNECT_EVT);
  EXPECT_EQ(copy->event_.gattc.gattc_param.disconnect.reason, 0x13);
  EXPECT_EQ(copy->event_.gattc.data_len, 0);
  EXPECT_EQ(copy->event_.gattc.data.heap_data, nullptr);

  BLEEvent null_param(ESP_GATTC_NOTIFY_EVT, 4, nullptr);
  auto copy2 = round_trip(null_param, pooled);
  EXPECT_EQ(copy2->event_.gattc.data.heap_data, nullptr);
}

std::unique_ptr<BLEEvent> gatts_write_copy(uint8_t *data, uint16_t len, BLEEventWords &pooled) {
  esp_ble_gatts_cb_param_t param{};
  param.write.conn_id = 1;
  param.write.trans_id = 0xdeadbeef;
  param.write.handle = 0x30;
  param.write.need_rsp = true;
  param.write.len = len;
  param.write.value = data;
  BLEEvent built(ESP_GATTS_WRITE_EVT, 6, &param);
  return round_trip(built, pooled);
}

class BLEEventWordsWriteInline : public ::testing::TestWithParam<uint16_t> {};

TEST_P(BLEEventWordsWriteInline, ValuePointsAtTheCopy) {
  const uint16_t len = GetParam();
  auto data = pattern(static_cast<uint8_t>(len + 1));
  BLEEventWords pooled{};
  auto out = gatts_write_copy(data.data(), len, pooled);
  const auto &gatts = out->event_.gatts;
  EXPECT_EQ(out->type(), BLEEvent::GATTS);
  EXPECT_EQ(gatts.gatts_if, 6);
  EXPECT_EQ(gatts.gatts_param.write.trans_id, 0xdeadbeef);
  EXPECT_EQ(gatts.gatts_param.write.len, len);
  EXPECT_EQ(gatts.gatts_param.write.value, gatts.data.inline_data);
  EXPECT_EQ(memcmp(gatts.gatts_param.write.value, data.data(), len), 0);
}

INSTANTIATE_TEST_SUITE_P(Lengths, BLEEventWordsWriteInline, ::testing::Values(uint16_t{3}, GATTS_INLINE_DATA_SIZE));

TEST(BLEEventWords, GattsWriteHeapDataMovesWithTheCopy) {
  const uint16_t len = GATTS_INLINE_DATA_SIZE + 1;
  auto data = pattern(static_cast<uint8_t>(len + 1));
  BLEEventWords pooled{};
  auto out = gatts_write_copy(data.data(), len, pooled);
  const auto &gatts = out->event_.gatts;
  EXPECT_EQ(gatts.gatts_param.write.len, len);
  EXPECT_EQ(gatts.gatts_param.write.value, gatts.data.heap_data);
  EXPECT_EQ(memcmp(gatts.gatts_param.write.value, data.data(), len), 0);
}

TEST(BLEEventWords, GattsWithoutDataRoundTrip) {
  esp_ble_gatts_cb_param_t param{};
  param.connect.conn_id = 7;
  param.connect.link_role = 1;
  BLEEvent built(ESP_GATTS_CONNECT_EVT, 2, &param);
  BLEEventWords pooled{};
  auto copy = round_trip(built, pooled);
  EXPECT_EQ(copy->event_.gatts.gatts_event, ESP_GATTS_CONNECT_EVT);
  EXPECT_EQ(copy->event_.gatts.gatts_param.connect.link_role, 1);
  EXPECT_EQ(copy->event_.gatts.data.heap_data, nullptr);
}

// GATT events through the pool: header and fields, then only the inline bytes held (or the heap pointer)
struct GattCase {
  std::unique_ptr<BLEEvent> (*make)(uint8_t *data, uint16_t len);
  const uint8_t *(*value)(const BLEEvent &event);
  uint16_t (*value_len)(const BLEEvent &event);
  size_t data_offset;  // where the event's data starts
  uint16_t len;
  size_t data_bytes;  // what the copy carries of the data: len when inline, the pointer otherwise
};

std::unique_ptr<BLEEvent> make_notify(uint8_t *data, uint16_t len) {
  auto param = notify_param(data, len);
  return std::make_unique<BLEEvent>(ESP_GATTC_NOTIFY_EVT, 5, &param);
}
std::unique_ptr<BLEEvent> make_read(uint8_t *data, uint16_t len) {
  auto param = read_param(data, len);
  return std::make_unique<BLEEvent>(ESP_GATTC_READ_CHAR_EVT, 5, &param);
}
std::unique_ptr<BLEEvent> make_write(uint8_t *data, uint16_t len) {
  esp_ble_gatts_cb_param_t param{};
  param.write.handle = 0x30;
  param.write.len = len;
  param.write.value = data;
  return std::make_unique<BLEEvent>(ESP_GATTS_WRITE_EVT, 6, &param);
}
const uint8_t *notify_value(const BLEEvent &e) { return e.event_.gattc.gattc_param.notify.value; }
uint16_t notify_len(const BLEEvent &e) { return e.event_.gattc.gattc_param.notify.value_len; }
const uint8_t *read_value(const BLEEvent &e) { return e.event_.gattc.gattc_param.read.value; }
uint16_t read_len(const BLEEvent &e) { return e.event_.gattc.gattc_param.read.value_len; }
const uint8_t *write_value(const BLEEvent &e) { return e.event_.gatts.gatts_param.write.value; }
uint16_t write_len(const BLEEvent &e) { return e.event_.gatts.gatts_param.write.len; }

size_t gatt_words(const GattCase &c) {
  return (c.data_offset + c.data_bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t);
}

class BLEEventWordsGatt : public ::testing::TestWithParam<GattCase> {};

TEST_P(BLEEventWordsGatt, CopyInStoresOnlyTheUsedWords) {
  const auto &c = GetParam();
  const size_t words = gatt_words(c);
  auto data = pattern(static_cast<uint8_t>(c.len + 1));
  auto built = c.make(data.data(), c.len);
  struct {
    BLEEventWords pooled;
    uint32_t guard;
  } slot;
  std::fill(std::begin(slot.pooled.words), std::end(slot.pooled.words), STALE);
  slot.guard = STALE;
  built->move_to(slot.pooled);
  EXPECT_EQ(std::count(slot.pooled.words, slot.pooled.words + words, STALE), 0);
  EXPECT_EQ(std::count(slot.pooled.words + words, slot.pooled.words + WORDS, STALE), WORDS - words);
  EXPECT_EQ(slot.guard, STALE);
  EXPECT_EQ(stored_count(slot.pooled), words);
  BLEEvent taken(slot.pooled);  // frees any heap data the pooled event holds
}

TEST_P(BLEEventWordsGatt, CopyOutRoundTripsOnlyTheUsedWords) {
  const auto &c = GetParam();
  const size_t words = gatt_words(c);
  auto data = pattern(static_cast<uint8_t>(c.len + 1));
  auto built = c.make(data.data(), c.len);
  BLEEventWords pooled{};
  built->move_to(pooled);
  alignas(BLEEvent) std::array<uint32_t, BLEEventWords::WORDS> storage;
  storage.fill(STALE);
  auto *copy = new (storage.data()) BLEEvent(pooled);
  EXPECT_EQ(std::count(storage.begin() + words, storage.end(), STALE), WORDS - words);
  EXPECT_EQ(c.value_len(*copy), c.len);
  EXPECT_TRUE(std::equal(c.value(*copy), c.value(*copy) + c.len, data.data()));
  copy->~BLEEvent();
}

constexpr size_t PTR = sizeof(uint8_t *);
INSTANTIATE_TEST_SUITE_P(Events, BLEEventWordsGatt,
                         ::testing::Values(GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 0, PTR},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 1, 1},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 4, 4},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 5, 5},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 20, 20},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 44, 44},
                                           GattCase{make_notify, notify_value, notify_len, GATTC_DATA_OFFSET, 60, PTR},
                                           GattCase{make_read, read_value, read_len, GATTC_DATA_OFFSET, 5, 5},
                                           GattCase{make_read, read_value, read_len, GATTC_DATA_OFFSET, 50, PTR},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 0, PTR},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 1, 1},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 4, 4},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 5, 5},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 20, 20},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 40, 40},
                                           GattCase{make_write, write_value, write_len, GATTS_DATA_OFFSET, 41, PTR}));

TEST(BLEEventWords, PoolNeverTouchesTheEvents) {
  // The word-only pool hands out zeroed words and leaves what the caller stored there alone
  EventPool<BLEEventWords, 3, EventPoolStorage::EVENT_POOL_STORAGE_WORD_ONLY> pool;
  BLEEventWords *pooled = pool.allocate();
  ASSERT_NE(pooled, nullptr);
  for (uint32_t word : pooled->words)
    EXPECT_EQ(word, 0u);

  esp_ble_gattc_cb_param_t param{};
  auto data = pattern(9);
  param.notify.value_len = 60;
  param.notify.value = data.data();
  BLEEvent built(ESP_GATTC_NOTIFY_EVT, 1, &param);
  built.move_to(*pooled);
  BLEEventWords before = *pooled;
  {
    BLEEvent consumed(*pooled);  // takes and frees the heap data
    pool.release(pooled);
  }
  EXPECT_EQ(memcmp(&before, pooled, sizeof(before)), 0);
  EXPECT_EQ(pool.allocate(), pooled);
}

}  // namespace esphome::esp32_ble::testing

#endif  // USE_HOST
