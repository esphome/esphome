#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "esphome/core/preferences_rtc.h"

namespace esphome::preferences::testing {

// Replays the make_preference() order of a firmware, as the word-storage backends do: RTC memory on ESP32 and
// ESP8266 (writes are immediate), and the ESP8266 flash sector with its RAM mirror (writes reach the sector on
// sync). The load path mirrors esp32/preferences.cpp and esp8266/preferences.cpp.

static constexpr size_t STORAGE_WORDS = 64;
// ESP8266 RTC layout: preference offsets 0-77 map to RTC words 32-109, offsets 78-109 to RTC words 0-31
static constexpr size_t EBOOT_WORDS = 32;
static constexpr size_t NORMAL_WORDS = 78;

enum class Kind { RTC, FLASH, ESP8266_RTC };

struct Slot {
  uint32_t type;
  size_t offset;
  uint8_t length_words;
};

class Storage {
 public:
  explicit Storage(Kind kind) : kind_(kind) {}

  size_t size() const { return this->kind_ == Kind::ESP8266_RTC ? EBOOT_WORDS + NORMAL_WORDS : STORAGE_WORDS; }

  Slot make(size_t len, uint32_t type) {
    const auto length_words = static_cast<uint8_t>(rtc_pref_bytes_to_words(len));
    const size_t total = length_words + 1u;
    size_t start = this->next_;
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
    uint32_t *dest = this->kind_ == Kind::FLASH ? &this->mirror_[slot.offset] : &this->live_[slot.offset];
    rtc_pref_encode(dest, slot.type, slot.length_words, reinterpret_cast<const uint8_t *>(&value), sizeof(T));
  }

  template<typename T> bool load(const Slot &slot, T *value) {
    auto *data = reinterpret_cast<uint8_t *>(value);
    const size_t words = slot.length_words + 1u;
    const uint32_t *own = this->kind_ == Kind::FLASH ? &this->mirror_[slot.offset] : &this->live_[slot.offset];
    if (rtc_pref_decode(own, slot.type, slot.length_words, data, sizeof(T)))
      return true;
    const uint32_t *found;
    if (this->kind_ == Kind::FLASH) {
      std::array<uint32_t, STORAGE_WORDS> buffer = this->sector_;
      found = rtc_pref_find(buffer.data(), STORAGE_WORDS, slot.offset, slot.type, slot.length_words, data, sizeof(T));
      if (found != nullptr && !rtc_pref_safe_mode)
        memcpy(&this->mirror_[slot.offset], found, words * sizeof(uint32_t));
      return found != nullptr;
    }
    const uint32_t *old =
        this->snapshot_.get(this->live_.data(), this->size(), this->rtc_kept_ && !this->setup_complete_);
    found = rtc_pref_find(old, this->size(), slot.offset, slot.type, slot.length_words, data, sizeof(T));
    if (found != nullptr && !rtc_pref_safe_mode)
      memcpy(&this->live_[slot.offset], found, words * sizeof(uint32_t));
    return found != nullptr;
  }

  // The first sync after setup frees the snapshot; on flash every sync writes the mirror to the sector
  void sync() {
    if (this->setup_complete_)
      this->snapshot_.release();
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
    this->mirror_ = this->sector_;
  }

  bool snapshot_taken() const { return this->snapshot_.taken(); }

  std::array<uint32_t, EBOOT_WORDS + NORMAL_WORDS> live_{};

 protected:
  Kind kind_;
  size_t next_{0};
  bool setup_complete_{false};
  bool rtc_kept_{true};
  std::array<uint32_t, STORAGE_WORDS> sector_{};
  std::array<uint32_t, STORAGE_WORDS> mirror_{};
  struct Snapshot : RtcPrefSnapshot {
    bool taken() const { return this->words_ != nullptr; }
  } snapshot_;
};

static constexpr uint32_t LAMP = 0x1111;
static constexpr uint32_t PUMP = 0x2222;
static constexpr uint32_t RELAY = 0x3333;
static constexpr uint32_t LEVEL = 0x4444;

// A switch restores its state and saves it straight away during setup, a number saves only when it changes
struct Value {
  uint32_t type;
  bool saves_in_setup;
};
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

INSTANTIATE_TEST_SUITE_P(Storage, PreferenceSlotSearch, ::testing::Values(Kind::RTC, Kind::FLASH, Kind::ESP8266_RTC));

TEST(PreferenceSlotSearch, RtcSearchesTheLayoutFromBeforeTheBoot) {
  // Without the snapshot, the pump's save would destroy the relay's record before the relay loads
  Storage storage(Kind::RTC);
  set_values(storage, {SWITCH_RELAY}, {1});
  storage.reboot();
  Slot pump = storage.make(sizeof(uint32_t), PUMP);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(pump, &state));
  storage.save(pump, uint32_t{1});
  EXPECT_EQ(storage.live_[0], 1u);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  EXPECT_TRUE(storage.load(relay, &state));
  EXPECT_EQ(state, 1u);
}

TEST(PreferenceSlotSearch, RtcIsNotSearchedAfterAPowerOn) {
  for (Kind kind : {Kind::RTC, Kind::ESP8266_RTC}) {
    Storage storage(kind);
    set_values(storage, {SWITCH_RELAY, NUMBER_LEVEL}, {1, 42});
    EXPECT_EQ(boot(storage, {SWITCH_PUMP, SWITCH_RELAY, NUMBER_LEVEL}, false), (std::vector<uint32_t>{0, 0, 0}));
    EXPECT_FALSE(storage.snapshot_taken());
  }
}

TEST(PreferenceSlotSearch, RtcCopyIsTakenOnlyWhenARecordMisses) {
  Storage storage(Kind::RTC);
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

TEST(PreferenceSlotSearch, RtcDoesNotSearchAfterSetup) {
  // After setup the snapshot is gone, and the storage holds this firmware's layout
  Storage storage(Kind::RTC);
  set_values(storage, {SWITCH_RELAY}, {1});
  storage.reboot();
  storage.finish_setup();
  storage.make(sizeof(uint32_t), PUMP);
  Slot relay = storage.make(sizeof(uint32_t), RELAY);
  uint32_t state = 0;
  EXPECT_FALSE(storage.load(relay, &state));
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

  EXPECT_EQ(rtc_pref_find(words.data(), words.size(), 0, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)),
            &words[2]);
  EXPECT_EQ(out, 5u);
  EXPECT_EQ(rtc_pref_find(words.data(), words.size(), 2, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)),
            &words[5]);
  EXPECT_EQ(out, 6u);
  EXPECT_EQ(rtc_pref_find(words.data(), words.size(), 2, LAMP, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)),
            nullptr);
  EXPECT_EQ(rtc_pref_find(nullptr, words.size(), 0, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)), nullptr);
  // A record that ends at the last word is found; none runs past it
  EXPECT_EQ(rtc_pref_find(words.data(), 7, 0, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)), &words[2]);
  EXPECT_EQ(rtc_pref_find(words.data() + 3, 4, 7, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)), &words[5]);
  EXPECT_EQ(rtc_pref_find(words.data() + 3, 3, 7, RELAY, 1, reinterpret_cast<uint8_t *>(&out), sizeof(out)), nullptr);
}

}  // namespace esphome::preferences::testing
