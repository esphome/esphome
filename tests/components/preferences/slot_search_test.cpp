#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

#include "esphome/core/preferences_rtc.h"

namespace esphome::preferences::testing {

// Replays the make_preference() order of a firmware, as the word-storage backends do: RTC memory on ESP32 and
// ESP8266 (writes are immediate), and the ESP8266 and RP2 flash sectors with their RAM mirror (writes reach the
// sector on sync). The load path mirrors esp32/, esp8266/ and rp2/preferences.cpp.

static constexpr size_t STORAGE_WORDS = 64;
// ESP8266 RTC layout: preference offsets 0-77 map to RTC words 32-109, offsets 78-109 to RTC words 0-31
static constexpr size_t EBOOT_WORDS = 32;
static constexpr size_t NORMAL_WORDS = 78;

// RP2: the last word marks a sector of word records; older firmware stored byte records with an 8-bit check
static constexpr size_t FORMAT_WORD = STORAGE_WORDS - 1;
static constexpr uint32_t FORMAT_MAGIC = 0x57503252;

enum class Kind { RTC, FLASH, ESP8266_RTC, RP2 };

struct Slot {
  uint32_t type;
  size_t offset;
  uint8_t length_words;
  size_t old_offset{0};  // RP2: the byte offset older firmware gave the value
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
    const auto length_words = static_cast<uint8_t>(rtc_pref_bytes_to_words(len));
    const size_t total = length_words + 1u;
    size_t start = this->next_;
    if (this->kind_ == Kind::RP2) {
      const size_t old_start = this->old_next_;
      if (old_start + len + 1 <= sizeof(this->sector_))
        this->old_next_ = old_start + len + 1;
      this->next_ += total;
      return {type, start, length_words, old_start};
    }
    if (this->kind_ != Kind::ESP8266_RTC) {
      this->next_ += total;
      return {type, start, length_words};
    }
    bool in_normal = start < NORMAL_WORDS;
    if (in_normal && start + total > NORMAL_WORDS) {
      start = NORMAL_WORDS;
      in_normal = false;
    }
    this->next_ = start + total;
    return {type, in_normal ? start + EBOOT_WORDS : start - NORMAL_WORDS, length_words};
  }

  template<typename T> void save(const Slot &slot, const T &value) {
    rtc_pref_encode(this->slot_words_(slot), slot.type, slot.length_words, reinterpret_cast<const uint8_t *>(&value),
                    sizeof(T));
  }

  template<typename T> bool load(const Slot &slot, T *value) {
    auto *data = reinterpret_cast<uint8_t *>(value);
    uint32_t *own = this->slot_words_(slot);
    if (rtc_pref_decode(own, slot.type, slot.length_words, data, sizeof(T)))
      return true;
    std::array<uint32_t, STORAGE_WORDS> sector = this->sector_;
    const uint32_t *old = sector.data();
    size_t size = this->kind_ == Kind::RP2 ? FORMAT_WORD : STORAGE_WORDS;
    if (this->kind_ == Kind::RTC || this->kind_ == Kind::ESP8266_RTC) {
      old = this->snapshot_.get(this->live_.data(), this->size(), this->rtc_kept_ && !this->setup_complete_);
      size = this->size();
    }
    if (rtc_pref_find_and_move(old, size, slot.offset, slot.type, slot.length_words, data, sizeof(T),
                               [own, &slot](const uint32_t *found) {
                                 memcpy(own, found, (slot.length_words + 1u) * sizeof(uint32_t));
                                 return true;
                               }))
      return true;
    return this->kind_ == Kind::RP2 && this->load_byte_record_(slot, value);
  }

  // The first sync after setup frees the snapshot and, on RP2 outside safe mode, marks the sector as word
  // records; on flash every sync writes the mirror to the sector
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
    // RP2 keeps a sector of older firmware, as safe mode syncs before the other values load
    if (this->kind_ == Kind::RP2 && this->sector_[FORMAT_WORD] != FORMAT_MAGIC)
      this->snapshot_.get(this->sector_.data(), STORAGE_WORDS, true);
  }

  // RP2: writes the sector as firmware before the word format did, each value's bytes and an 8-bit check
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
  bool word_format() const { return this->sector_[FORMAT_WORD] == FORMAT_MAGIC; }
  const std::array<uint32_t, STORAGE_WORDS> &sector() const { return this->sector_; }

  std::array<uint32_t, EBOOT_WORDS + NORMAL_WORDS> live_{};

 protected:
  uint32_t *slot_words_(const Slot &slot) {
    const bool in_flash = this->kind_ == Kind::FLASH || this->kind_ == Kind::RP2;
    return in_flash ? &this->mirror_[slot.offset] : &this->live_[slot.offset];
  }

  // RP2: the byte record of older firmware, read only in the value's own slot, then moved to its word slot
  template<typename T> bool load_byte_record_(const Slot &slot, T *value) {
    const auto *old = reinterpret_cast<const uint8_t *>(this->snapshot_.get(nullptr, 0, false));
    const size_t end = slot.old_offset + sizeof(T);
    if (old == nullptr || end >= sizeof(this->sector_) ||
        old[end] != byte_check(old + slot.old_offset, sizeof(T), slot.type))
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
  auto state = states.begin();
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

TEST_P(PreferenceSlotSearch, SafeModeLoadsMovedRecordsWithoutMovingThem) {
  Storage storage(GetParam());
  set_values(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}, {1, 1, 42});

  // Safe mode creates only the level, which lands in the lamp's slot
  rtc_pref_safe_mode = true;
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}), (std::vector<uint32_t>{42}));
  rtc_pref_safe_mode = false;
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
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
  EXPECT_EQ(storage.live_[pump.offset], 1u);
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

TEST_F(Rp2ByteRecords, AreMovedToWordRecords) {
  Storage storage(Kind::RP2);
  storage.set_byte_records({{COUNTER, 2}, {LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});

  // The boot counter syncs before the others load and overwrites the start of the old sector, so they load from
  // the copy taken at boot
  const std::vector<uint32_t> all{2, 1, 1, 42};
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  EXPECT_TRUE(storage.word_format());
  EXPECT_EQ(boot(storage, {SAFE_MODE_COUNTER, SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), all);
  EXPECT_FALSE(storage.snapshot_taken());
}

TEST_F(Rp2ByteRecords, ValueAddedInTheSameUpdateShiftsTheOnesAfterIt) {
  // Byte records are read only in the slot the value had in the old layout; the 8-bit check is too weak to search
  // for them. The shifted values start from their defaults, as before, and are searched for from then on.
  Storage storage(Kind::RP2);
  storage.set_byte_records({{LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 0, 0, 0}));
  EXPECT_TRUE(storage.word_format());
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY}), (std::vector<uint32_t>{1, 0}));
}

TEST_F(Rp2ByteRecords, SafeModeKeepsTheOldSector) {
  Storage storage(Kind::RP2);
  storage.set_byte_records({{LAMP, 1}, {RELAY, 1}, {LEVEL, 42}});
  const auto old = storage.sector();

  // Safe mode creates only the level, which is not in its old slot, and must not mark the sector as word records
  rtc_pref_safe_mode = true;
  EXPECT_EQ(boot(storage, {NUMBER_LEVEL}), (std::vector<uint32_t>{0}));
  EXPECT_EQ(storage.sector(), old);
  rtc_pref_safe_mode = false;
  EXPECT_EQ(boot(storage, {SWITCH_LAMP, SWITCH_RELAY, NUMBER_LEVEL}), (std::vector<uint32_t>{1, 1, 42}));
  EXPECT_TRUE(storage.word_format());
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
  EXPECT_EQ(big_slot.offset, EBOOT_WORDS);
  storage.save(big_slot, big);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_EQ(relay.offset, 0u);
  storage.save(relay, uint32_t{1});
  storage.finish_setup();

  // Without the big value the relay moves to the start of the normal region, RTC word 32
  storage.reboot();
  relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_EQ(relay.offset, EBOOT_WORDS);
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
  auto find = [&out](const uint32_t *buf, size_t size, size_t own, uint32_t type = RELAY) {
    return rtc_pref_find(buf, size, own, type, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out));
  };

  EXPECT_EQ(find(words.data(), words.size(), 0), &words[2]);
  EXPECT_EQ(out, 5u);
  EXPECT_EQ(find(words.data(), words.size(), 2), &words[5]);
  EXPECT_EQ(out, 6u);
  EXPECT_EQ(find(words.data(), words.size(), 2, LAMP), nullptr);
  EXPECT_EQ(find(nullptr, words.size(), 0), nullptr);
  // A record that ends at the last word is found; none runs past it
  EXPECT_EQ(find(words.data(), 7, 0), &words[2]);
  EXPECT_EQ(find(words.data() + 3, 4, 7), &words[5]);
  EXPECT_EQ(find(words.data() + 3, 3, 7), nullptr);
}

}  // namespace esphome::preferences::testing
