#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

#include "esphome/core/preferences_rtc.h"

namespace esphome::preferences::testing {

// Replays the make_preference() order of a firmware, as the slot-based backends do: RTC memory on ESP32 and
// ESP8266 (writes are immediate), and the ESP8266 and RP2 flash sectors with their RAM mirror (writes reach the
// sector on sync). The load path mirrors esp32/, esp8266/ and rp2/preferences.cpp. Offsets are in bytes.

static constexpr size_t STORAGE_WORDS = 64;
// ESP8266 RTC layout: preference offsets 0-77 map to RTC words 32-109, offsets 78-109 to RTC words 0-31
static constexpr size_t EBOOT_WORDS = 32;
static constexpr size_t NORMAL_WORDS = 78;

// RP2: records packed at byte offsets before the last word, which marks the format; older firmware stored
// records with an 8-bit check
static constexpr size_t FORMAT_WORD = STORAGE_WORDS - 1;
static constexpr uint32_t FORMAT_MAGIC = 0x57503252;

enum class Kind { RTC, FLASH, ESP8266_RTC, RP2 };

struct Slot {
  uint32_t type;
  size_t offset;
  size_t size;           // the value's bytes in its record, padded to whole words except on RP2
  size_t old_offset{0};  // RP2: the offset older firmware gave the value
};

static uint8_t byte_check(const uint8_t *data, size_t len, uint32_t type) {
  std::array<uint8_t, 4> type_array = decode_value(type);
  return xor_bytes(data, len, xor_bytes(type_array.data(), type_array.size()));
}

class Storage {
 public:
  explicit Storage(Kind kind) : kind_(kind) {}

  size_t size() const { return this->kind_ == Kind::ESP8266_RTC ? EBOOT_WORDS + NORMAL_WORDS : STORAGE_WORDS; }

  Slot make(size_t len, uint32_t type) {
    if (this->kind_ == Kind::RP2) {
      const size_t old_start = this->old_next_;
      if (old_start + len + 1 <= sizeof(this->sector_))
        this->old_next_ = old_start + len + 1;
      const size_t start = this->next_;
      this->next_ += len + RTC_PREF_CHECK_SIZE;
      return {type, start, len, old_start};
    }
    const size_t words = rtc_pref_bytes_to_words(len);
    const size_t total = words + 1;
    size_t start = this->next_;
    if (this->kind_ != Kind::ESP8266_RTC) {
      this->next_ += total;
      return {type, start * 4, words * 4};
    }
    bool in_normal = start < NORMAL_WORDS;
    if (in_normal && start + total > NORMAL_WORDS) {
      start = NORMAL_WORDS;
      in_normal = false;
    }
    this->next_ = start + total;
    return {type, (in_normal ? start + EBOOT_WORDS : start - NORMAL_WORDS) * 4, words * 4};
  }

  template<typename T> void save(const Slot &slot, const T &value) {
    rtc_pref_encode_record(this->live_bytes_() + slot.offset, this->seed_(slot), slot.size,
                           reinterpret_cast<const uint8_t *>(&value), sizeof(T));
  }

  template<typename T> bool load(const Slot &slot, T *value) {
    auto *data = reinterpret_cast<uint8_t *>(value);
    uint8_t *live = this->live_bytes_();
    if (rtc_pref_decode_record(live + slot.offset, this->seed_(slot), slot.size, data, sizeof(T)))
      return true;
    // A copy of RTC memory or the flash sector, taken at the first miss of the boot
    const uint32_t *old;
    size_t words = this->kind_ == Kind::RP2 ? FORMAT_WORD : STORAGE_WORDS;
    if (this->kind_ == Kind::RTC || this->kind_ == Kind::ESP8266_RTC) {
      old = this->snapshot_.get(this->live_.data(), this->size(), this->rtc_kept_ && !this->setup_complete_);
      words = this->size();
    } else {
      old = this->snapshot_.get(this->sector_.data(), STORAGE_WORDS, !this->setup_complete_);
    }
    // Every access is whole words, except on RP2
    const size_t step = this->kind_ == Kind::RP2 ? 1 : 4;
    auto aligned = [step](size_t at, size_t n) { EXPECT_TRUE(at % step == 0 && n % step == 0); };
    auto read = [live, aligned](size_t at, uint8_t *dest, size_t n) {
      aligned(at, n);
      memcpy(dest, live + at, n);
      return true;
    };
    auto write = [live, aligned](size_t at, const uint8_t *src, size_t n) {
      aligned(at, n);
      memcpy(live + at, src, n);
      return true;
    };
    if (rtc_pref_find_and_move(reinterpret_cast<const uint8_t *>(old), words * 4, step, slot.offset, this->seed_(slot),
                               slot.size, data, sizeof(T), read, write))
      return true;
    return this->kind_ == Kind::RP2 && this->load_byte_record_(slot, value);
  }

  // The first sync after setup frees the snapshot and, on RP2 outside safe mode, marks the sector as the new
  // format; on flash every sync writes the mirror to the sector
  void sync() {
    if (this->setup_complete_) {
      this->snapshot_.release();
      if (this->kind_ == Kind::RP2 && !rtc_pref_safe_mode)
        this->mirror_[FORMAT_WORD] = FORMAT_MAGIC;
    }
    this->sector_ = this->mirror_;
  }
  void finish_setup() {
    this->setup_complete_ = true;
    this->sync();
  }
  // RTC memory and the flash sector survive a soft reset; allocation and the RAM mirror start over. After a power-on
  // RTC memory holds garbage, so the platforms do not search it.
  void reboot(bool soft_reset = true) {
    this->rtc_kept_ = soft_reset;
    this->snapshot_.release();
    this->setup_complete_ = false;
    this->next_ = 0;
    this->old_next_ = 0;
    this->mirror_ = this->sector_;
  }

  // RP2: writes the sector as older firmware did, each value's bytes and an 8-bit check
  void set_byte_records(std::initializer_list<std::pair<uint32_t, uint32_t>> records) {
    std::array<uint8_t, sizeof(this->sector_)> bytes;
    bytes.fill(0xFF);
    size_t pos = 0;
    for (const auto &[type, state] : records) {
      memcpy(&bytes[pos], &state, sizeof(state));
      bytes[pos + sizeof(state)] = byte_check(&bytes[pos], sizeof(state), type);
      pos += sizeof(state) + 1;
    }
    memcpy(this->sector_.data(), bytes.data(), bytes.size());
  }

  bool snapshot_taken() const { return this->snapshot_.taken(); }
  bool new_format() const { return this->sector_[FORMAT_WORD] == FORMAT_MAGIC; }
  const std::array<uint32_t, STORAGE_WORDS> &sector() const { return this->sector_; }

  std::array<uint32_t, EBOOT_WORDS + NORMAL_WORDS> live_{};

 protected:
  // RP2 seeds the check with the length too
  uint32_t seed_(const Slot &slot) const {
    return this->kind_ == Kind::RP2 ? slot.type ^ static_cast<uint32_t>(slot.size) : slot.type;
  }

  uint8_t *live_bytes_() {
    const bool in_flash = this->kind_ == Kind::FLASH || this->kind_ == Kind::RP2;
    return reinterpret_cast<uint8_t *>(in_flash ? this->mirror_.data() : this->live_.data());
  }

  // RP2: the record of older firmware, read only in the value's own slot, then moved to its new slot
  template<typename T> bool load_byte_record_(const Slot &slot, T *value) {
    const uint32_t *copy = this->snapshot_.get(nullptr, 0, false);
    if (copy == nullptr || copy[FORMAT_WORD] == FORMAT_MAGIC)
      return false;
    const auto *old = reinterpret_cast<const uint8_t *>(copy);
    const size_t end = slot.old_offset + sizeof(T);
    if (end >= sizeof(this->sector_) || old[end] != byte_check(old + slot.old_offset, sizeof(T), slot.type))
      return false;
    memcpy(value, old + slot.old_offset, sizeof(T));
    if (!rtc_pref_safe_mode)
      this->save(slot, *value);
    return true;
  }

  Kind kind_;
  size_t next_{0};
  size_t old_next_{0};
  bool setup_complete_{false};
  bool rtc_kept_{true};
  std::array<uint32_t, STORAGE_WORDS> sector_{};
  std::array<uint32_t, STORAGE_WORDS> mirror_{};
  struct Snapshot : RtcPrefSnapshot {
    bool taken() const { return this->words_ != nullptr; }
  } snapshot_;
};

// Keys whose bytes XOR to different values, so the RP2 8-bit check tells them apart
static constexpr uint32_t LAMP = 0x1101;
static constexpr uint32_t PUMP = 0x2202;
static constexpr uint32_t RELAY = 0x3303;
static constexpr uint32_t LEVEL = 0x4404;
static constexpr uint32_t COUNTER = 0x5505;

// A switch restores its state and saves it straight away during setup, a number saves only when it changes, and
// the safe mode boot counter saves and syncs before any other value loads
struct Value {
  uint32_t type;
  bool saves_in_setup;
  bool syncs_in_setup{false};
};
static constexpr Value SAFE_MODE_COUNTER{COUNTER, true, true};
static constexpr Value SWITCH_LAMP{LAMP, true};
static constexpr Value SWITCH_PUMP{PUMP, true};
static constexpr Value SWITCH_RELAY{RELAY, true};
static constexpr Value SWITCH_RELAY_THEN_SYNC{RELAY, true, true};
static constexpr Value NUMBER_LEVEL{LEVEL, false};

// Boots a firmware with these values in creation order; returns what each loaded, 0 for the default
static std::vector<uint32_t> boot(Storage &storage, std::initializer_list<Value> values, bool soft_reset = true) {
  storage.reboot(soft_reset);
  std::vector<uint32_t> loaded;
  for (const Value &value : values) {
    Slot slot = storage.make(sizeof(uint32_t), value.type);
    uint32_t state = 0;
    if (!storage.load(slot, &state))
      state = 0;
    if (value.saves_in_setup)
      storage.save(slot, state);
    if (value.syncs_in_setup)
      storage.sync();
    loaded.push_back(state);
  }
  storage.finish_setup();
  return loaded;
}

// Boots a firmware and sets each value, as a user changing them after setup
static void set_values(Storage &storage, std::initializer_list<Value> values, std::initializer_list<uint32_t> states) {
  storage.reboot();
  const auto *state = states.begin();
  for (const Value &value : values)
    storage.save(storage.make(sizeof(uint32_t), value.type), *state++);
  storage.finish_setup();
}

class PreferenceSlotSearch : public ::testing::TestWithParam<Kind> {
 protected:
  void TearDown() override { rtc_pref_safe_mode = false; }
};

TEST_P(PreferenceSlotSearch, ValueAddedAboveKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // The pump takes the relay's old slot and saves there before the relay loads
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
  // The moved records are found in their new slots, including the number that never saved
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
  // Going back to the old firmware moves them back
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, SyncDuringSetupKeepsTheValuesStillToLoad) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // The relay moves over the level's old record, and a sync (as factory_reset does) writes that to the sector
  // before the level loads
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY_THEN_SYNC, NUMBER_LEVEL}),
            (std::vector<uint32_t>{1, 0, 1, 42}));
}

TEST_P(PreferenceSlotSearch, ValueRemovedAboveKeepsTheShiftedValues) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 1, 42});

  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, ValueWithAnotherLengthStartsFromDefault) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_PUMP, SWITCH_RELAY}, {1, 7});

  storage.reboot();
  Slot slot = storage.make(sizeof(uint64_t), RELAY);
  uint64_t wide = 0;
  EXPECT_FALSE(storage.load(slot, &wide));
}

TEST_P(PreferenceSlotSearch, LengthChangeWithALeadingZeroWord) {
  // A two-word record [0, 42, check] also checks out as the one-word record [42, check], because a zero word does
  // not change the word backends' check. Their format is fixed, so a value of the same key that shrank loads 42;
  // RP2 seeds its check with the length and starts from the default.
  Storage storage(GetParam());
  storage.reboot();
  storage.save(storage.make(sizeof(uint32_t), LAMP), uint32_t{1});
  storage.save(storage.make(sizeof(uint64_t), LEVEL), uint64_t{42} << 32);
  storage.finish_setup();

  storage.reboot();
  Slot level = storage.make(sizeof(uint32_t), LEVEL);
  uint32_t state = 0;
  const bool loaded = storage.load(level, &state);
  if (GetParam() == Kind::RP2) {
    EXPECT_FALSE(loaded);
  } else {
    EXPECT_TRUE(loaded);
    EXPECT_EQ(state, 42u);
  }
}

TEST_P(PreferenceSlotSearch, SafeModeLoadsMovedRecordsWithoutMovingThem) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // Safe mode creates only the level, which lands in the lamp's slot
  rtc_pref_safe_mode = true;
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}), (std::vector<uint32_t>{42}));
  rtc_pref_safe_mode = false;
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
}

TEST_P(PreferenceSlotSearch, MovedRecordLeavesNoStaleCopy) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY}, {1, 1});

  // The level is added above and never saves, so the lamp's old record would stay in what is the lamp's slot again
  // once the level is removed
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL, SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{0, 1, 1}));
  storage.reboot();
  storage.make(sizeof(uint32_t), LEVEL);
  storage.save(storage.make(sizeof(uint32_t), LAMP), uint32_t{5});
  storage.make(sizeof(uint32_t), RELAY);
  storage.finish_setup();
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

  // The pump saves in the relay's old slot before the relay loads and moves, so that slot is not cleared
  storage.reboot();
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(storage.make(sizeof(uint32_t), LAMP), &state));
  Slot pump = storage.make(sizeof(uint32_t), PUMP);
  EXPECT_FALSE(storage.load(pump, &state));
  storage.save(pump, uint32_t{7});
  EXPECT_TRUE(storage.load(storage.make(sizeof(uint32_t), RELAY), &state));
  EXPECT_EQ(state, 1u);
  storage.finish_setup();
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 7, 1}));
}

INSTANTIATE_TEST_SUITE_P(Storage, PreferenceSlotSearch,
                         ::testing::Values(Kind::RTC, Kind::FLASH, Kind::ESP8266_RTC, Kind::RP2));

class RtcSlotSearch : public ::testing::TestWithParam<Kind> {};

TEST_P(RtcSlotSearch, SearchesTheLayoutFromBeforeTheBoot) {
  // Without the snapshot, the pump's save would destroy the relay's record before the relay loads
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY}, {1});
  storage.reboot();
  Slot pump = storage.make(sizeof(uint32_t), PUMP);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(pump, &state));
  storage.save(pump, uint32_t{1});
  EXPECT_EQ(storage.live_[pump.offset / 4], 1u);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
}

TEST_P(RtcSlotSearch, IsNotSearchedAfterAPowerOn) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
  EXPECT_EQ(boot(storage, {SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}, false), (std::vector<uint32_t>{0, 0, 0}));
  EXPECT_FALSE(storage.snapshot_taken());
}

TEST_P(RtcSlotSearch, CopyIsTakenOnlyWhenARecordMisses) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
  storage.reboot();
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_FALSE(storage.snapshot_taken());
  storage.make(sizeof(uint32_t), PUMP);
  Slot level = storage.make(sizeof(uint32_t), LEVEL);
  EXPECT_TRUE(storage.load(level, &state));
  EXPECT_EQ(state, 42u);
  EXPECT_TRUE(storage.snapshot_taken());
  storage.finish_setup();
  EXPECT_FALSE(storage.snapshot_taken());
}

TEST_P(RtcSlotSearch, DoesNotSearchAfterSetup) {
  // After setup the snapshot is gone, and the storage holds this firmware's layout
  Storage storage(GetParam());
  set_values(storage, {SWITCH_RELAY}, {1});
  storage.reboot();
  storage.finish_setup();
  storage.make(sizeof(uint32_t), PUMP);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(relay, &state));
}

INSTANTIATE_TEST_SUITE_P(Storage, RtcSlotSearch, ::testing::Values(Kind::RTC, Kind::ESP8266_RTC));

class Rp2ByteRecords : public ::testing::Test {
 protected:
  void TearDown() override { rtc_pref_safe_mode = false; }
};

TEST_F(Rp2ByteRecords, AreMovedToCheckedRecords) {
  Storage storage(Kind::RP2);
  storage.set_byte_records({{COUNTER, 2}, {LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});

  // The boot counter syncs before the others load and overwrites the start of the old sector, so they load from
  // the copy taken at boot
  const std::vector<uint32_t> all{2, 1, 1, 42};
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  EXPECT_TRUE(storage.new_format());
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  EXPECT_FALSE(storage.snapshot_taken());
}

TEST_F(Rp2ByteRecords, ValueAddedInTheSameUpdateShiftsTheOnesAfterIt) {
  // Byte records are read only in the slot the value had in the old layout; the 8-bit check is too weak to search
  // for them. The shifted values start from their defaults, as before, and are searched for from then on.
  Storage storage(Kind::RP2);
  storage.set_byte_records({{LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 0, 0, 0}));
  EXPECT_TRUE(storage.new_format());
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 0}));
}

TEST_F(Rp2ByteRecords, SafeModeKeepsTheOldSector) {
  Storage storage(Kind::RP2);
  storage.set_byte_records({{LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});
  const auto old = storage.sector();

  // Safe mode creates only the level, which is not in its old slot, and must not mark the sector as the new format
  rtc_pref_safe_mode = true;
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}), (std::vector<uint32_t>{0}));
  EXPECT_EQ(storage.sector(), old);
  rtc_pref_safe_mode = false;
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
  EXPECT_TRUE(storage.new_format());
}

TEST_F(Rp2ByteRecords, SafeModeLoadsWithoutMoving) {
  Storage storage(Kind::RP2);
  storage.set_byte_records({{LAMP, 1}, {RELAY, 1}});
  const auto old = storage.sector();
  // A value in its old slot loads, but stays a byte record
  rtc_pref_safe_mode = true;
  storage.reboot();
  Slot lamp = storage.make(sizeof(uint32_t), LAMP);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(lamp, &state));
  EXPECT_EQ(state, 1u);
  storage.finish_setup();
  EXPECT_EQ(storage.sector(), old);
}

TEST(PreferenceSlotSearch, Esp8266RtcFindsRecordsAcrossTheEbootRegion) {
  // A 76-word value fills the normal region, so the relay goes to the eboot region at RTC word 0
  static constexpr uint32_t BIG = 0x5555;
  Storage storage(Kind::ESP8266_RTC);
  storage.reboot();
  std::array<uint32_t, 76> big{};
  big[0] = 9;
  Slot big_slot = storage.make(sizeof(big), BIG);
  EXPECT_EQ(big_slot.offset, EBOOT_WORDS * 4);
  storage.save(big_slot, big);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_EQ(relay.offset, 0u);
  storage.save(relay, uint32_t{1});
  storage.finish_setup();

  // Without the big value the relay moves to the start of the normal region, RTC word 32
  storage.reboot();
  relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_EQ(relay.offset, EBOOT_WORDS * 4);
  uint32_t state = 0;
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
}

TEST(PreferenceSlotSearch, FindSkipsOwnSlotAndPrefersTheLowestOffset) {
  // Two records with the same key and length cannot be told apart, so the first one wins
  std::array<uint32_t, 8> words{};
  uint32_t first = 5, second = 6, out = 0;
  rtc_pref_encode(&words[2], RELAY, 1, reinterpret_cast<const uint8_t *>(&first), sizeof(first));
  rtc_pref_encode(&words[5], RELAY, 1, reinterpret_cast<const uint8_t *>(&second), sizeof(second));
  const auto *bytes = reinterpret_cast<const uint8_t *>(words.data());
  auto find = [&out](const uint8_t *buf, size_t size_words, size_t own_word, uint32_t type = RELAY) {
    return rtc_pref_find(buf, size_words * 4, 4, own_word * 4, type, 4, reinterpret_cast<uint8_t *>(&out), sizeof(out));
  };

  EXPECT_EQ(find(bytes, words.size(), 0), bytes + 8);
  EXPECT_EQ(out, 5u);
  EXPECT_EQ(find(bytes, words.size(), 2), bytes + 20);
  EXPECT_EQ(out, 6u);
  EXPECT_EQ(find(bytes, words.size(), 2, LAMP), nullptr);
  EXPECT_EQ(find(nullptr, words.size(), 0), nullptr);
  // A record that ends at the last word is found; none runs past it
  EXPECT_EQ(find(bytes, 7, 0), bytes + 8);
  EXPECT_EQ(find(bytes + 12, 4, 7), bytes + 20);
  EXPECT_EQ(find(bytes + 12, 3, 7), nullptr);
}

TEST(PreferenceSlotSearch, FindsPackedRecordsAtAnyByteOffset) {
  std::array<uint8_t, 16> bytes{};
  const uint8_t on = 1;
  rtc_pref_encode_record(&bytes[3], LAMP, 1, &on, 1);
  uint8_t out = 0;
  EXPECT_EQ(rtc_pref_find(bytes.data(), bytes.size(), 1, 0, LAMP, 1, &out, 1), &bytes[3]);
  EXPECT_EQ(out, 1);
  // Whole-word steps do not look at it
  EXPECT_EQ(rtc_pref_find(bytes.data(), bytes.size(), 4, 0, LAMP, 1, &out, 1), nullptr);
}

}  // namespace esphome::preferences::testing
