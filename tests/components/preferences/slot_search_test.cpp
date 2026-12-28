#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/preferences_rtc.h"

namespace esphome::preferences::testing {

// Host models of the slot-based storages; flash writes reach the sector on sync. Offsets are in bytes.

static constexpr size_t STORAGE_BYTES = 256;
// ESP8266 RTC layout: preference offsets 0-77 map to RTC words 32-109, offsets 78-109 to RTC words 0-31
static constexpr size_t EBOOT_WORDS = 32;
static constexpr size_t NORMAL_WORDS = 78;
static constexpr size_t RTC_BYTES = (EBOOT_WORDS + NORMAL_WORDS) * 4;

enum class Kind { RTC, FLASH, ESP8266_RTC, RP2 };

struct Slot {
  uint32_t type;
  uint16_t offset;
  size_t size;             // the value's bytes in its record, padded to whole words except on RP2
  uint16_t old_offset{0};  // RP2: the offset older firmware gave the value
};

// Runs the real Application::setup() over a list of its own, so other test files' components are not set up.
class AppSetupState : public Application {
 public:
  static void setup() {
    static Component component;
    auto &components = App.*(&AppSetupState::components_);
    const auto saved = components;
    components.clear();
    components.push_back(&component);
    App.setup();
    App.scheduler.cancel_timeout(&App);  // the freelist trim setup() schedules, so other tests see an idle scheduler
    components = saved;
  }
  static void clear() {
    uint8_t Application::*state = &AppSetupState::app_state_;
    App.*state &= ~APP_STATE_SETUP_COMPLETE;
  }
};

static uint8_t byte_check(const uint8_t *data, size_t len, uint32_t type) {
  std::array<uint8_t, 4> type_array = decode_value(type);
  return xor_bytes(data, len, xor_bytes(type_array.data(), type_array.size()));
}

class Storage;
static Storage *s_storage = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

class Storage {
 public:
  explicit Storage(Kind kind) : kind_(kind) {
    s_storage = this;
    this->sector_.fill(0xFF);
    this->mirror_.fill(0xFF);
  }

  bool rp2() const { return this->kind_ == Kind::RP2; }
  bool rtc() const { return this->kind_ == Kind::RTC || this->kind_ == Kind::ESP8266_RTC; }
  size_t size() const { return this->kind_ == Kind::ESP8266_RTC ? RTC_BYTES : STORAGE_BYTES; }
  bool kept() const { return !this->rtc() || this->rtc_kept_; }
  uint8_t *live() { return this->rtc() ? this->rtc_.data() : this->mirror_.data(); }

  Slot make(uint32_t type) { return this->make(sizeof(uint32_t), type); }
  Slot make(size_t len, uint32_t type) {
    if (this->rp2()) {
      const size_t old_start = this->old_next_;
      if (old_start + len + 1 <= STORAGE_BYTES)
        this->old_next_ = old_start + len + 1;
      const size_t start = this->next_;
      this->next_ += len + RTC_PREF_CHECK_SIZE;
      return {type, static_cast<uint16_t>(start), len, static_cast<uint16_t>(old_start)};
    }
    const size_t words = rtc_pref_bytes_to_words(len);
    const size_t total = words + 1;
    size_t start = this->next_;
    if (this->kind_ != Kind::ESP8266_RTC) {
      this->next_ += total;
      return {type, static_cast<uint16_t>(start * 4), words * 4};
    }
    bool in_normal = start < NORMAL_WORDS;
    if (in_normal && start + total > NORMAL_WORDS) {
      start = NORMAL_WORDS;
      in_normal = false;
    }
    this->next_ = start + total;
    return {type, static_cast<uint16_t>((in_normal ? start + EBOOT_WORDS : start - NORMAL_WORDS) * 4), words * 4};
  }

  template<typename T> bool save(const Slot &slot, const T &value) {
    return this->save(slot, reinterpret_cast<const uint8_t *>(&value), sizeof(T));
  }
  bool save(const Slot &slot, const uint8_t *data, size_t len) {
    if (this->rp2()) {
      return rtc_pref_save(ByteStore{this}, slot.offset, rtc_pref_seed_with_length(slot.type, len), slot.size, data,
                           len);
    }
    return rtc_pref_save(WordStore{this}, slot.offset, slot.type, slot.size, data, len);
  }
  template<typename T> bool load(const Slot &slot, T *value) {
    return this->load(slot, reinterpret_cast<uint8_t *>(value), sizeof(T));
  }
  // As RP2PreferenceBackend::load()
  bool load(const Slot &slot, uint8_t *data, size_t len) {
    if (!this->rp2())
      return rtc_pref_load(WordStore{this}, slot.offset, slot.type, slot.size, data, len);
    if (rtc_pref_load(ByteStore{this}, slot.offset, rtc_pref_seed_with_length(slot.type, len), slot.size, data, len))
      return true;
    if (!rtc_pref_decode_byte_record(this->sector_.data(), STORAGE_BYTES, slot.old_offset, slot.type, data, len))
      return false;
    if (!rtc_pref_safe_mode())
      this->save(slot, data, len);
    return true;
  }

  void sync() {
    if (!this->rtc())
      memcpy(this->sector_.data() + (this->rp2() ? STORAGE_BYTES : 0), this->mirror_.data(), STORAGE_BYTES);
  }
  void finish_setup() {
    AppSetupState::setup();
    this->sync();
  }
  // RTC memory and the flash sector survive a soft reset; RTC memory does not survive a power-on
  void reboot(bool soft_reset = true) {
    AppSetupState::clear();
    rtc_pref_release_snapshot();
    this->rtc_kept_ = soft_reset;
    this->next_ = 0;
    this->old_next_ = 0;
    memcpy(this->mirror_.data(), this->sector_.data() + (this->rp2() ? STORAGE_BYTES : 0), STORAGE_BYTES);
  }

  // RP2: the sector as older firmware leaves it after a save
  void old_firmware_writes(std::initializer_list<std::pair<uint32_t, uint32_t>> records) {
    this->sector_.fill(0xFF);
    size_t pos = 0;
    for (const auto &[type, state] : records) {
      memcpy(&this->sector_[pos], &state, sizeof(state));
      this->sector_[pos + sizeof(state)] = byte_check(&this->sector_[pos], sizeof(state), type);
      pos += sizeof(state) + 1;
    }
  }
  // RP2: what older firmware loads for its n-th value
  bool old_firmware_loads(size_t index, uint32_t type, uint32_t *state) const {
    return rtc_pref_decode_byte_record(this->sector_.data(), STORAGE_BYTES, index * 5, type,
                                       reinterpret_cast<uint8_t *>(state), sizeof(*state));
  }

  const std::array<uint8_t, 2 * STORAGE_BYTES> &sector() const { return this->sector_; }
  std::array<uint8_t, RTC_BYTES> &rtc_memory() { return this->rtc_; }

 protected:
  static void fill(uint32_t *words) { memcpy(words, s_storage->live(), s_storage->size()); }

  struct WordStore {
    static constexpr size_t STEP = 4;
    static constexpr size_t MAX_RECORD = RTC_BYTES;
    Storage *storage;
    size_t size() const { return this->storage->size(); }
    bool kept() const { return this->storage->kept(); }
    bool read(size_t at, uint8_t *dest, size_t n) const {
      EXPECT_TRUE(at % 4 == 0 && n % 4 == 0 && reinterpret_cast<uintptr_t>(dest) % 4 == 0);
      memcpy(dest, this->storage->live() + at, n);
      return true;
    }
    bool write(size_t at, const uint8_t *src, size_t n) const {
      EXPECT_TRUE(at % 4 == 0 && n % 4 == 0 && reinterpret_cast<uintptr_t>(src) % 4 == 0);
      memcpy(this->storage->live() + at, src, n);
      return true;
    }
    const uint8_t *snapshot(bool take) const { return rtc_pref_snapshot(take, this->size() / 4, fill); }
  };

  struct ByteStore {
    static constexpr size_t STEP = 1;
    static constexpr size_t MAX_RECORD = STORAGE_BYTES;
    Storage *storage;
    size_t size() const { return STORAGE_BYTES; }
    bool kept() const { return true; }
    bool read(size_t at, uint8_t *dest, size_t n) const {
      memcpy(dest, this->storage->mirror_.data() + at, n);
      return true;
    }
    bool write(size_t at, const uint8_t *src, size_t n) const {
      memcpy(this->storage->mirror_.data() + at, src, n);
      return true;
    }
    const uint8_t *snapshot(bool take) const { return rtc_pref_snapshot(take, STORAGE_BYTES / 4, fill); }
  };

  Kind kind_;
  size_t next_{0};
  size_t old_next_{0};
  bool rtc_kept_{true};
  std::array<uint8_t, RTC_BYTES> rtc_{};
  std::array<uint8_t, 2 * STORAGE_BYTES> sector_{};
  std::array<uint8_t, STORAGE_BYTES> mirror_{};
};

static bool snapshot_taken() { return rtc_pref_snapshot_words() != nullptr; }

// Keys whose bytes XOR to different values, so the RP2 8-bit check tells them apart
static constexpr uint32_t LAMP = 0x1101;
static constexpr uint32_t PUMP = 0x2202;
static constexpr uint32_t RELAY = 0x3303;
static constexpr uint32_t LEVEL = 0x4404;
static constexpr uint32_t COUNTER = 0x5505;
static constexpr uint32_t WIFI = 0x6606;

// A switch saves during setup, a number only when it changes; the safe mode counter also syncs before others load
struct Value {
  uint32_t type;
  bool saves_in_setup;
  bool syncs_in_setup{false};
  uint8_t size{sizeof(uint32_t)};
};
static constexpr Value SAFE_MODE_COUNTER{COUNTER, true, true};
static constexpr Value SWITCH_LAMP{LAMP, true};
static constexpr Value SWITCH_PUMP{PUMP, true};
static constexpr Value SWITCH_RELAY{RELAY, true};
static constexpr Value SWITCH_RELAY_THEN_SYNC{RELAY, true, true};
static constexpr Value NUMBER_LEVEL{LEVEL, false};
static constexpr Value WIFI_CREDENTIALS{WIFI, false};
// Real payload sizes: a switch saves a bool, Wi-Fi its saved credentials
static constexpr Value BOOL_LAMP{LAMP, true, false, 1};
static constexpr Value BOOL_PUMP{PUMP, true, false, 1};
static constexpr Value BOOL_RELAY{RELAY, true, false, 1};
static constexpr Value SAVED_WIFI{WIFI, false, false, 98};

// A value's bytes: the state in the first word, then a pattern that shows a record cut short or shifted
struct Payload {
  explicit Payload(size_t size, uint32_t state = 0) : size(size) {
    memcpy(this->bytes.data(), &state, std::min<size_t>(this->size, sizeof(state)));
    for (size_t i = sizeof(state); i < this->size; i++)
      this->bytes[i] = static_cast<uint8_t>(state + i);
  }
  uint32_t state() const {
    uint32_t state = 0;
    memcpy(&state, this->bytes.data(), std::min<size_t>(this->size, sizeof(state)));
    EXPECT_EQ(Payload(this->size, state).bytes, this->bytes);
    return state;
  }
  size_t size;
  alignas(uint32_t) std::array<uint8_t, 100> bytes{};
};

// Boots a firmware with these values in creation order; returns what each loaded, 0 for the default.
// `copied` reports whether setup took the storage copy.
static std::vector<uint32_t> boot(Storage &storage, std::initializer_list<Value> values, bool soft_reset = true,
                                  bool *copied = nullptr) {
  storage.reboot(soft_reset);
  std::vector<uint32_t> loaded;
  for (const Value &value : values) {
    Slot slot = storage.make(value.size, value.type);
    Payload payload(value.size);
    storage.load(slot, payload.bytes.data(), payload.size);
    if (value.saves_in_setup)
      storage.save(slot, payload.bytes.data(), payload.size);
    if (value.syncs_in_setup)
      storage.sync();
    loaded.push_back(payload.state());
  }
  if (copied != nullptr)
    *copied = snapshot_taken();
  storage.finish_setup();
  return loaded;
}

// Boots a firmware and sets each value, as a user changing them after setup
static void set_values(Storage &storage, std::initializer_list<Value> values, std::initializer_list<uint32_t> states) {
  storage.reboot();
  std::vector<Slot> slots;
  for (const Value &value : values)
    slots.push_back(storage.make(value.size, value.type));
  storage.finish_setup();
  const auto *state = states.begin();
  const auto *value = values.begin();
  for (const Slot &slot : slots) {
    const Payload payload((value++)->size, *state++);
    EXPECT_TRUE(storage.save(slot, payload.bytes.data(), payload.size));
  }
  storage.sync();
}

template<typename Base> class SlotSearchTest : public Base {
 protected:
  void TearDown() override {
    rtc_pref_set_safe_mode(false);
    rtc_pref_release_snapshot();
    AppSetupState::clear();
  }
};

using PreferenceSlotSearch = SlotSearchTest<::testing::TestWithParam<Kind>>;

TEST_P(PreferenceSlotSearch, ValueAddedAboveKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // The pump takes the relay's old slot and saves there before the relay loads
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
  // Going back to the old firmware moves them back
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, SyncDuringSetupKeepsTheValuesStillToLoad) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // The relay moves over the level's old record, and a sync writes that to the sector before the level loads
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY_THEN_SYNC, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
}

TEST_P(PreferenceSlotSearch, SaveBeforeAnyLoadKeepsTheValuesStillToLoad) {
  // factory_reset saves and syncs its counter without loading it first, here over the relay's old record
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
  storage.reboot();
  EXPECT_TRUE(storage.save(storage.make(PUMP), uint32_t{3}));
  EXPECT_TRUE(snapshot_taken());
  storage.sync();
  Slot relay = storage.make(RELAY);
  Slot level = storage.make(LEVEL);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
  EXPECT_TRUE(storage.load(level, &state));
  EXPECT_EQ(state, 42u);
}

TEST_P(PreferenceSlotSearch, NeverWrittenValueTakesNoCopy) {
  // Wi-Fi credentials from the YAML are never saved, so they miss on every boot
  Storage storage(GetParam());
  set_values(storage, {BOOL_LAMP, BOOL_RELAY}, {1, 1});
  bool copied = false;
  EXPECT_EQ(boot(storage, {BOOL_LAMP, SAVED_WIFI, BOOL_RELAY}, true, &copied), (std::vector<uint32_t>{1, 0, 1}));
  EXPECT_TRUE(copied);
  for (int i = 0; i < 2; i++) {
    EXPECT_EQ(boot(storage, {BOOL_LAMP, SAVED_WIFI, BOOL_RELAY}, true, &copied), (std::vector<uint32_t>{1, 0, 1}));
    EXPECT_FALSE(copied);
  }
}

TEST_P(PreferenceSlotSearch, ValueRemovedAboveKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 1, 42});

  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, MixedSizeValueAddedKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {BOOL_LAMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}, {1, 7, 1, 42});

  // The pump saves over the start of Wi-Fi's old record before Wi-Fi moves up by one small record
  EXPECT_EQ(boot(storage, {BOOL_LAMP, BOOL_PUMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 7, 1, 42}));
  EXPECT_EQ(boot(storage, {BOOL_LAMP, BOOL_PUMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 7, 1, 42}));
  // Wi-Fi added first shifts every switch past its old slot
  EXPECT_EQ(boot(storage, {SAVED_WIFI, BOOL_LAMP, BOOL_PUMP, BOOL_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{7, 1, 0, 1, 42}));
}

TEST_P(PreferenceSlotSearch, MixedSizeValueRemovedKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {BOOL_LAMP, BOOL_PUMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}, {1, 1, 7, 1, 42});

  // Wi-Fi moves down by one small record, over most of its own old record
  EXPECT_EQ(boot(storage, {BOOL_LAMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 7, 1, 42}));
  EXPECT_EQ(boot(storage, {BOOL_LAMP, SAVED_WIFI, BOOL_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 7, 1, 42}));
  // Without Wi-Fi the relay and level move down past its whole record
  EXPECT_EQ(boot(storage, {BOOL_LAMP, BOOL_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, ValueWithAnotherLengthStartsFromDefault) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_PUMP, SWITCH_RELAY}, {1, 7});

  storage.reboot();
  Slot slot = storage.make(sizeof(uint64_t), RELAY);
  uint64_t wide = 0;
  EXPECT_FALSE(storage.load(slot, &wide));
}

TEST_P(PreferenceSlotSearch, SafeModeLoadsMovedRecordsWithoutMovingThem) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // Safe mode creates only the level, which lands in the lamp's slot
  rtc_pref_set_safe_mode(true);
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}), (std::vector<uint32_t>{42}));
  rtc_pref_set_safe_mode(false);
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, MovedRecordLeavesNoStaleCopy) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY}, {1, 1});

  // The level never saves, so a stale lamp record would reappear once the level is removed
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL, SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{0, 1, 1}));
  storage.reboot();
  storage.make(LEVEL);
  Slot lamp = storage.make(LAMP);
  storage.make(RELAY);
  storage.finish_setup();
  storage.save(lamp, uint32_t{5});
  storage.sync();
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{5, 1}));
}

TEST_P(PreferenceSlotSearch, ValueRemovedAndAddedBackAboveKeepsTheNewestValue) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_PUMP, SWITCH_RELAY}, {1, 1});

  // The relay moves up when the pump is removed and is changed there, then moves back when the pump returns
  EXPECT_EQ(boot(storage, {SWITCH_RELAY}), (std::vector<uint32_t>{1}));
  set_values(storage, {SWITCH_RELAY}, {5});
  EXPECT_EQ(boot(storage, {SWITCH_PUMP, SWITCH_RELAY}), (std::vector<uint32_t>{0, 5}));
}

TEST_P(PreferenceSlotSearch, OldSlotWrittenByAnotherValueIsKept) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY}, {1, 1});

  // The pump saves in the relay's old slot before the relay moves, so that slot is not cleared
  storage.reboot();
  uint32_t state = 0;
  Slot lamp = storage.make(LAMP);
  EXPECT_TRUE(storage.load(lamp, &state));
  Slot pump = storage.make(PUMP);
  EXPECT_FALSE(storage.load(pump, &state));
  storage.save(pump, uint32_t{7});
  Slot relay = storage.make(RELAY);
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
  storage.finish_setup();
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 7, 1}));
}

TEST_P(PreferenceSlotSearch, CopyIsTakenBeforeTheFirstOverwriteAndFreedWhenSetupCompletes) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
  storage.reboot();
  Slot relay = storage.make(RELAY);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_TRUE(storage.save(relay, uint32_t{0}));
  EXPECT_FALSE(snapshot_taken());
  // The pump misses without a copy, then its save replaces the level's old record
  Slot pump = storage.make(PUMP);
  EXPECT_FALSE(storage.load(pump, &state));
  EXPECT_FALSE(snapshot_taken());
  EXPECT_TRUE(storage.save(pump, uint32_t{1}));
  EXPECT_TRUE(snapshot_taken());
  Slot level = storage.make(LEVEL);
  EXPECT_TRUE(storage.load(level, &state));
  EXPECT_EQ(state, 42u);
  AppSetupState::setup();
  EXPECT_FALSE(snapshot_taken());
}

TEST_P(PreferenceSlotSearch, ValueCreatedAfterSetupFindsItsMovedRecord) {
  // Wi-Fi with enable_on_boot: false creates its preference after setup
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, SWITCH_PUMP, WIFI_CREDENTIALS}, {1, 1, 7});
  EXPECT_EQ(boot(storage, {SWITCH_RELAY}), (std::vector<uint32_t>{1}));
  EXPECT_FALSE(snapshot_taken());
  Slot wifi = storage.make(WIFI);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(wifi, &state));
  EXPECT_EQ(state, 7u);
  EXPECT_FALSE(snapshot_taken());
  storage.sync();
  EXPECT_EQ(boot(storage, {SWITCH_RELAY, WIFI_CREDENTIALS}), (std::vector<uint32_t>{1, 7}));
}

INSTANTIATE_TEST_SUITE_P(Storage, PreferenceSlotSearch,
                         ::testing::Values(Kind::RTC, Kind::FLASH, Kind::ESP8266_RTC, Kind::RP2));

using RtcSlotSearch = SlotSearchTest<::testing::TestWithParam<Kind>>;

TEST_P(RtcSlotSearch, SearchesTheLayoutFromBeforeTheBoot) {
  // Without the copy, the pump's save would destroy the relay's record before the relay loads
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY}, {1});
  storage.reboot();
  Slot pump = storage.make(PUMP);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(pump, &state));
  storage.save(pump, uint32_t{1});
  EXPECT_EQ(storage.rtc_memory()[pump.offset], 1u);
  Slot relay = storage.make(RELAY);
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
}

TEST_P(RtcSlotSearch, IsNotSearchedAfterAPowerOn) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}, false), (std::vector<uint32_t>{0}));
  storage.reboot(false);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(storage.make(PUMP), &state));
  EXPECT_FALSE(snapshot_taken());
}

INSTANTIATE_TEST_SUITE_P(Storage, RtcSlotSearch, ::testing::Values(Kind::RTC, Kind::ESP8266_RTC));

// ESP8266 and ESP32 records keep the format of older firmware
using WordRecords = SlotSearchTest<::testing::TestWithParam<Kind>>;

TEST_P(WordRecords, KeepTheFormatOfOlderFirmware) {
  Storage storage(GetParam());
  storage.reboot();
  storage.make(PUMP);
  Slot relay = storage.make(RELAY);
  EXPECT_TRUE(storage.save(relay, uint32_t{7}));
  const std::array<uint32_t, 2> expected{7, RELAY ^ ((UINT32_C(7) * UINT32_C(2654435769)) >> 1)};
  EXPECT_EQ(memcmp(storage.live() + relay.offset, expected.data(), sizeof(expected)), 0);
}

TEST_P(WordRecords, OverlappingMoveRetiresTheOldRecord) {
  // A record moved from 8 to 0 overlaps its old slot; the old check past the new record must be retired, or a
  // later layout that puts the value back at 8 loads the stale record left in the old slot
  using Pair = std::array<uint32_t, 2>;
  const Slot first{0x3303, 8, 8};
  const Slot moved{0x3303, 0, 8};
  Storage storage(GetParam());
  storage.finish_setup();
  storage.save(first, Pair{0, 216727862});
  storage.sync();
  storage.reboot();
  Pair value{};
  EXPECT_TRUE(storage.load(moved, &value));
  EXPECT_EQ(value, (Pair{0, 216727862}));
  storage.finish_setup();
  storage.save(moved, Pair{216727862, 0});
  storage.sync();
  storage.reboot();
  EXPECT_TRUE(storage.load(first, &value));
  EXPECT_EQ(value, (Pair{216727862, 0}));
}

INSTANTIATE_TEST_SUITE_P(Storage, WordRecords, ::testing::Values(Kind::RTC, Kind::FLASH, Kind::ESP8266_RTC));

using PreferenceSnapshot = SlotSearchTest<::testing::Test>;

TEST_F(PreferenceSnapshot, IsTakenOnceDuringSetup) {
  int fills = 0;
  static int *s_fills = nullptr;
  s_fills = &fills;
  auto fill = [](uint32_t *words) {
    (*s_fills)++;
    words[0] = 7;
  };
  EXPECT_EQ(rtc_pref_snapshot(false, 1, fill), nullptr);
  const uint8_t *copy = rtc_pref_snapshot(true, 1, fill);
  ASSERT_NE(copy, nullptr);
  EXPECT_EQ(rtc_pref_snapshot(true, 1, fill), copy);
  EXPECT_EQ(rtc_pref_snapshot(false, 1, fill), copy);
  EXPECT_EQ(fills, 1);
  AppSetupState::setup();
  EXPECT_FALSE(snapshot_taken());
}

using Rp2OldRecords = SlotSearchTest<::testing::Test>;

TEST_F(Rp2OldRecords, AreMovedToCheckedRecords) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{COUNTER, 2}, {LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});

  const std::vector<uint32_t> all{2, 1, 1, 42};
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  // The number does not save during setup but was rewritten as it loaded
  storage.reboot();
  for (uint32_t type : {COUNTER, LAMP, RELAY})
    storage.make(type);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(storage.make(LEVEL), &state));
  EXPECT_EQ(state, 42u);
  EXPECT_FALSE(snapshot_taken());
}

TEST_F(Rp2OldRecords, ResetDuringTheFirstBootKeepsThem) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{COUNTER, 2}, {LAMP, 1}, {WIFI, 7}});
  storage.reboot();
  Slot counter = storage.make(COUNTER);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(counter, &state));
  EXPECT_TRUE(storage.save(counter, state + 1));
  storage.sync();
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, WIFI_CREDENTIALS}), (std::vector<uint32_t>{3, 1, 7}));
}

TEST_F(Rp2OldRecords, SafeModeBootKeepsThem) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{COUNTER, 5}, {LAMP, 1}, {RELAY, 1}, {WIFI, 7}});
  // Safe mode creates only Wi-Fi, which is not in its old slot
  storage.reboot();
  Slot counter = storage.make(COUNTER);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(counter, &state));
  EXPECT_TRUE(storage.save(counter, uint32_t{0}));
  storage.sync();
  rtc_pref_set_safe_mode(true);
  Slot wifi = storage.make(WIFI);
  EXPECT_FALSE(storage.load(wifi, &state));
  storage.finish_setup();
  rtc_pref_set_safe_mode(false);
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, WIFI_CREDENTIALS}),
            (std::vector<uint32_t>{0, 1, 1, 7}));
}

TEST_F(Rp2OldRecords, ValueCreatedAfterSetupLoadsItsOldRecord) {
  // Wi-Fi with enable_on_boot: false creates its preference after setup
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{LAMP, 1}, {WIFI, 7}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP}), (std::vector<uint32_t>{1}));
  EXPECT_EQ(boot(storage, {SWITCH_LAMP}), (std::vector<uint32_t>{1}));
  Slot wifi = storage.make(WIFI);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(wifi, &state));
  EXPECT_EQ(state, 7u);
  storage.sync();
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, WIFI_CREDENTIALS}), (std::vector<uint32_t>{1, 7}));
}

TEST_F(Rp2OldRecords, ErasedFlashIsNoRecord) {
  // The 8-bit check of an erased slot matches this key, whose bytes XOR to 0xFF
  static constexpr uint32_t ERASED_MATCH = 0xFF;
  Storage storage(Kind::RP2);
  storage.reboot();
  Slot slot = storage.make(ERASED_MATCH);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(slot, &state));
  EXPECT_EQ(state, 0u);
}

TEST_F(Rp2OldRecords, ValueAddedInTheSameUpdateShiftsTheOnesAfterIt) {
  // Old records are read only from the value's old slot; the 8-bit check is too weak to search for
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 0, 0, 0}));
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 0}));
}

TEST_F(Rp2OldRecords, StayForADowngrade) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{LAMP, 1}, {RELAY, 1}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 1}));
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY}, {0, 0});
  uint32_t state = 0;
  EXPECT_TRUE(storage.old_firmware_loads(1, RELAY, &state));
  EXPECT_EQ(state, 1u);
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{0, 0}));
}

TEST_F(Rp2OldRecords, WrittenAfterADowngradeAreLoaded) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{LAMP, 1}, {RELAY, 1}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 1}));
  storage.old_firmware_writes({{LAMP, 0}, {RELAY, 5}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{0, 5}));
}

TEST_F(Rp2OldRecords, SafeModeLoadsWithoutMoving) {
  Storage storage(Kind::RP2);
  storage.old_firmware_writes({{LAMP, 1}, {RELAY, 1}});
  const auto old = storage.sector();
  rtc_pref_set_safe_mode(true);
  storage.reboot();
  Slot lamp = storage.make(LAMP);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(lamp, &state));
  EXPECT_EQ(state, 1u);
  storage.finish_setup();
  EXPECT_EQ(storage.sector(), old);
}

using PreferenceRecordSearch = SlotSearchTest<::testing::Test>;

TEST_F(PreferenceRecordSearch, Esp8266RtcFindsRecordsAcrossTheEbootRegion) {
  // A 76-word value fills the normal region, so the relay goes to the eboot region at RTC word 0
  static constexpr uint32_t BIG = 0x5555;
  Storage storage(Kind::ESP8266_RTC);
  storage.reboot();
  std::array<uint32_t, 76> big{};
  big[0] = 9;
  Slot big_slot = storage.make(sizeof(big), BIG);
  EXPECT_EQ(big_slot.offset, EBOOT_WORDS * 4);
  storage.save(big_slot, big);
  Slot relay = storage.make(RELAY);
  EXPECT_EQ(relay.offset, 0u);
  storage.save(relay, uint32_t{1});
  storage.finish_setup();

  // Without the big value the relay moves to the start of the normal region, RTC word 32
  storage.reboot();
  relay = storage.make(RELAY);
  EXPECT_EQ(relay.offset, EBOOT_WORDS * 4);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
}

TEST_F(PreferenceRecordSearch, FindsTheLowestOffsetAndPackedRecords) {
  // Two records with the same key and length cannot be told apart, so the first one wins
  Storage storage(Kind::RP2);
  storage.reboot();
  storage.make(3, LAMP);
  Slot first = storage.make(RELAY);
  Slot second = storage.make(RELAY);
  EXPECT_EQ(first.offset, 7u);
  storage.save(first, uint32_t{5});
  storage.save(second, uint32_t{6});
  storage.finish_setup();
  storage.reboot();
  Slot relay = storage.make(RELAY);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 5u);
}

TEST(PreferenceSeed, SeparatesKeysDifferingLikeTheirLengths) {
  const uint32_t key = 0x12345670;
  EXPECT_NE(rtc_pref_seed_with_length(key ^ 4u, 1), rtc_pref_seed_with_length(key ^ 1u, 4));
  EXPECT_NE(rtc_pref_seed_with_length(key, 4), rtc_pref_seed_with_length(key ^ 5u, 1));
}

}  // namespace esphome::preferences::testing
