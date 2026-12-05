// Pins the preferences contract concepts so the surface they enforce cannot
// drift unnoticed: a minimal conforming type must satisfy each concept, and a
// type missing a method or returning the wrong type must not.

#include <gtest/gtest.h>

#include "esphome/core/preference_backend.h"

namespace esphome::core::testing {

struct MinimalBackend {
  bool save(const uint8_t *, size_t) { return true; }
  bool load(uint8_t *, size_t) { return true; }
  bool sync() { return true; }
  bool is_valid() const { return true; }
};
static_assert(PreferenceBackendContract<MinimalBackend>);

struct BackendMissingIsValid {
  bool save(const uint8_t *, size_t) { return true; }
  bool load(uint8_t *, size_t) { return true; }
  bool sync() { return true; }
};
static_assert(!PreferenceBackendContract<BackendMissingIsValid>);

// ESPPreferenceObject holds the backend by value, so it must be copyable and default constructible
struct BackendNotCopyable {
  BackendNotCopyable() = default;
  BackendNotCopyable(const BackendNotCopyable &) = delete;
  bool save(const uint8_t *, size_t) { return true; }
  bool load(uint8_t *, size_t) { return true; }
  bool sync() { return true; }
  bool is_valid() const { return true; }
};
static_assert(!PreferenceBackendContract<BackendNotCopyable>);

struct BackendNoDefault {
  explicit BackendNoDefault(int) {}
  bool save(const uint8_t *, size_t) { return true; }
  bool load(uint8_t *, size_t) { return true; }
  bool sync() { return true; }
  bool is_valid() const { return true; }
};
static_assert(!PreferenceBackendContract<BackendNoDefault>);

struct BackendMissingLoad {
  bool save(const uint8_t *, size_t) { return true; }
  bool sync() { return true; }
};
static_assert(!PreferenceBackendContract<BackendMissingLoad>);

struct BackendMissingSync {
  bool save(const uint8_t *, size_t) { return true; }
  bool load(uint8_t *, size_t) { return true; }
};
static_assert(!PreferenceBackendContract<BackendMissingSync>);

struct BackendWrongReturn {
  void save(const uint8_t *, size_t) {}
  bool load(uint8_t *, size_t) { return true; }
  bool sync() { return true; }
};
static_assert(!PreferenceBackendContract<BackendWrongReturn>);

struct MinimalPreferences : public PreferencesMixin<MinimalPreferences> {
  using PreferencesMixin<MinimalPreferences>::make_preference;
  ESPPreferenceObject make_preference(size_t, uint32_t, bool) { return {}; }
  ESPPreferenceObject make_preference(size_t, uint32_t) { return {}; }
  bool sync() { return true; }
  bool reset() { return true; }
};
static_assert(PreferencesContract<MinimalPreferences>);

struct PreferencesMissingTwoArgForm : public PreferencesMixin<PreferencesMissingTwoArgForm> {
  using PreferencesMixin<PreferencesMissingTwoArgForm>::make_preference;
  ESPPreferenceObject make_preference(size_t, uint32_t, bool) { return {}; }
  bool sync() { return true; }
  bool reset() { return true; }
};
static_assert(!PreferencesContract<PreferencesMissingTwoArgForm>);

struct PreferencesMissingReset : public PreferencesMixin<PreferencesMissingReset> {
  using PreferencesMixin<PreferencesMissingReset>::make_preference;
  ESPPreferenceObject make_preference(size_t, uint32_t, bool) { return {}; }
  ESPPreferenceObject make_preference(size_t, uint32_t) { return {}; }
  bool sync() { return true; }
};
static_assert(!PreferencesContract<PreferencesMissingReset>);

struct PreferencesWrongSyncReturn : public PreferencesMixin<PreferencesWrongSyncReturn> {
  using PreferencesMixin<PreferencesWrongSyncReturn>::make_preference;
  ESPPreferenceObject make_preference(size_t, uint32_t, bool) { return {}; }
  ESPPreferenceObject make_preference(size_t, uint32_t) { return {}; }
  void sync() {}
  bool reset() { return true; }
};
static_assert(!PreferencesContract<PreferencesWrongSyncReturn>);

// Forgot `using PreferencesMixin<X>::make_preference;`, so the derived
// overloads hide the template forms (see the PreferencesContract note in
// preference_backend.h); the concept must reject the class.
struct PreferencesForgotUsingDeclaration : public PreferencesMixin<PreferencesForgotUsingDeclaration> {
  ESPPreferenceObject make_preference(size_t, uint32_t, bool) { return {}; }
  ESPPreferenceObject make_preference(size_t, uint32_t) { return {}; }
  bool sync() { return true; }
  bool reset() { return true; }
};
static_assert(!PreferencesContract<PreferencesForgotUsingDeclaration>);

struct MinimalKeyLookup {
  bool load_from_key(uint32_t, uint8_t *, size_t) { return true; }
};
static_assert(PreferencesKeyLookupContract<MinimalKeyLookup>);

struct KeyLookupMissingMethod {};
static_assert(!PreferencesKeyLookupContract<KeyLookupMissingMethod>);

TEST(PreferenceContract, NullBackendRefusesEveryOperation) {
  // ESPPreferenceObject forwards to whichever backend the platform binds; a
  // default-constructed object has no backend and must refuse every operation
  // instead of crashing.
  ESPPreferenceObject without_backend;
  uint32_t value = 42;
  EXPECT_FALSE(without_backend.save(&value));
  EXPECT_FALSE(without_backend.load(&value));
  EXPECT_FALSE(without_backend.sync());
}

TEST(PreferenceContract, DefaultBackendIsInvalid) {
  // The object's default state relies on the platform backend's default being invalid
  EXPECT_FALSE(PreferenceBackend{}.is_valid());
}

TEST(PreferenceContract, CopyOfInvalidObjectStaysInvalid) {
  ESPPreferenceObject without_backend;
  ESPPreferenceObject copy = without_backend;
  uint32_t value = 42;
  EXPECT_FALSE(copy.save(&value));
  EXPECT_FALSE(copy.load(&value));
  EXPECT_FALSE(copy.sync());
}

}  // namespace esphome::core::testing
