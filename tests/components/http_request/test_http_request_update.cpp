#include <gtest/gtest.h>

#include <string>

#include "esphome/components/http_request/update/http_request_update.h"
#include "esphome/core/application.h"

#if defined(__SANITIZE_ADDRESS__)
#define HAS_ASAN
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HAS_ASAN
#endif
#endif
#ifdef HAS_ASAN
#include <sanitizer/asan_interface.h>
#endif

namespace esphome::http_request::testing {

namespace {

constexpr char LITERAL[] = "http://example.invalid/manifest.json";

// Freed heap memory is poisoned under AddressSanitizer, which CI builds with; without it the
// freed-exactly-once checks cannot be observed and are skipped.
void expect_freed(const char *buffer) {
#ifdef HAS_ASAN
  EXPECT_TRUE(__asan_address_is_poisoned(buffer));
#endif
}

void expect_live(const char *buffer, const char *content) {
#ifdef HAS_ASAN
  EXPECT_FALSE(__asan_address_is_poisoned(buffer));
#endif
  EXPECT_STREQ(buffer, content);
}

}  // namespace

// Friend of HttpRequestUpdate, so a check can be begun and ended without an HTTP fetch.
class HttpRequestUpdateTest : public ::testing::Test {
 protected:
  static void begin_check(HttpRequestUpdate &update, TaskResult &result) { update.begin_check_(&result); }
  static void end_check(HttpRequestUpdate &update, TaskResult &result) { update.end_check_(&result); }
  static std::string merge_url(std::string path, const char *source) {
    HttpRequestUpdate::merge_url(path, source);
    return path;
  }
  // How long after `from` the first poll is armed for
  static uint32_t first_poll_in(HttpRequestUpdate &update, uint32_t from) {
    EXPECT_TRUE(update.is_poller_armed_());
    return update.next_update_ - from;
  }
  static void arm_boot_check(HttpRequestUpdate &update) { update.arm_boot_check_(); }
  // The boot retry would outlive the test in the shared scheduler
  static void cancel_boot_retry(HttpRequestUpdate &update) { EXPECT_TRUE(update.cancel_interval(uint32_t{0})); }
};

// setup() registers on the global OTA list, which keeps the pointer, so these live for the whole run
static OtaHttpRequestComponent ota_parent;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static ota::OTAComponent other_ota;          // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
static HttpRequestUpdate registered_update;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Every OTA component's events reach the global listener; only the configured parent may move the entity
TEST(HttpRequestUpdateOta, OnlyTheParentOtaChangesTheEntity) {
  registered_update.set_ota_parent(&ota_parent);
  registered_update.setup();
  auto *global = ota::get_global_ota_callback();

  global->notify_ota_state(ota::OTA_IN_PROGRESS, 30.0f, 0, &other_ota);
  EXPECT_EQ(registered_update.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_FALSE(registered_update.update_info.has_progress);

  global->notify_ota_state(ota::OTA_IN_PROGRESS, 40.0f, 0, &ota_parent);
  EXPECT_EQ(registered_update.state, update::UPDATE_STATE_INSTALLING);
  EXPECT_FLOAT_EQ(registered_update.update_info.progress, 40.0f);

  global->notify_ota_state(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UPDATE_END, &other_ota);
  EXPECT_EQ(registered_update.state, update::UPDATE_STATE_INSTALLING);

  global->notify_ota_state(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UPDATE_END, &ota_parent);
  EXPECT_EQ(registered_update.state, update::UPDATE_STATE_AVAILABLE);
}

TEST(HttpRequestUpdateSourceUrl, ConfigLiteralIsKeptByPointer) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  EXPECT_EQ(update.get_source_url(), LITERAL);
}

TEST(HttpRequestUpdateSourceUrl, RuntimeStringIsCopied) {
  HttpRequestUpdate update;
  std::string url = "http://example.invalid/from-string-manifest.json";
  update.set_source_url(url);
  EXPECT_NE(update.get_source_url(), url.c_str());
  EXPECT_STREQ(update.get_source_url(), url.c_str());
}

// Device firmware passes base_url.c_str() of a local and runs the update after the lambda returned.
TEST(HttpRequestUpdateSourceUrl, PointerIntoDeadLocalStaysReadable) {
  HttpRequestUpdate update;
  {
    std::string local = "http://example.invalid/from-local-manifest.json";
    update.set_source_url(local.c_str());
  }
  EXPECT_STREQ(update.get_source_url(), "http://example.invalid/from-local-manifest.json");
}

TEST(HttpRequestUpdateSourceUrl, PassingTheCurrentUrlBackIsSafe) {
  HttpRequestUpdate update;
  update.set_source_url("http://example.invalid/current-manifest.json");
  const char *previous = update.get_source_url();
  update.set_source_url(update.get_source_url());
  EXPECT_STREQ(update.get_source_url(), "http://example.invalid/current-manifest.json");
  expect_freed(previous);
}

TEST(HttpRequestUpdateSourceUrl, ConfigLiteralAfterRuntimeUrlDropsTheCopy) {
  HttpRequestUpdate update;
  update.set_source_url("http://example.invalid/runtime-manifest.json");
  const char *copy = update.get_source_url();
  update.set_source_url_static(LITERAL);
  EXPECT_EQ(update.get_source_url(), LITERAL);
  expect_freed(copy);
}

// The URL a check started with stays readable until the check ends, however often it is replaced in
// the meantime; the replacements it never saw are freed at once and the original exactly once.
TEST_F(HttpRequestUpdateTest, UrlReplacedDuringACheckOutlivesIt) {
  HttpRequestUpdate update;
  update.set_source_url("http://example.invalid/first-manifest.json");
  const char *first = update.get_source_url();
  TaskResult result;
  begin_check(update, result);
  EXPECT_EQ(result.source_url, first);

  update.set_source_url("http://example.invalid/second-manifest.json");
  const char *second = update.get_source_url();
  expect_live(first, "http://example.invalid/first-manifest.json");

  update.set_source_url("http://example.invalid/third-manifest.json");
  const char *third = update.get_source_url();
  expect_live(first, "http://example.invalid/first-manifest.json");
  expect_freed(second);

  end_check(update, result);
  expect_freed(first);
  expect_live(third, "http://example.invalid/third-manifest.json");
  // The entity owns the URL set during the check: switching away frees it.
  update.set_source_url_static(LITERAL);
  expect_freed(third);
}

TEST_F(HttpRequestUpdateTest, UrlUnchangedDuringACheckReturnsToTheEntity) {
  HttpRequestUpdate update;
  update.set_source_url("http://example.invalid/kept-manifest.json");
  const char *kept = update.get_source_url();
  TaskResult result;
  begin_check(update, result);
  end_check(update, result);
  expect_live(kept, "http://example.invalid/kept-manifest.json");
  // Ownership came back, so the next change frees it instead of leaking it.
  update.set_source_url_static(LITERAL);
  expect_freed(kept);
}

TEST_F(HttpRequestUpdateTest, ConfigLiteralDuringACheckIsNeverFreed) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  TaskResult result;
  begin_check(update, result);
  update.set_source_url("http://example.invalid/runtime-manifest.json");
  end_check(update, result);
  EXPECT_STREQ(LITERAL, "http://example.invalid/manifest.json");
  EXPECT_STREQ(update.get_source_url(), "http://example.invalid/runtime-manifest.json");
}

TEST_F(HttpRequestUpdateTest, MergeUrlKeepsAbsoluteUrls) {
  EXPECT_EQ(merge_url("https://cdn.example.com/fw.bin", "https://example.com/dir/manifest.json"),
            "https://cdn.example.com/fw.bin");
  // validate_url_() accepts only a lower-case scheme
  EXPECT_EQ(merge_url("HTTP://cdn.example.com/fw.bin", "https://example.com/dir/manifest.json"),
            "http://cdn.example.com/fw.bin");
  EXPECT_EQ(merge_url("HTTPS://cdn.example.com/Fw.bin", "https://example.com/dir/manifest.json"),
            "https://cdn.example.com/Fw.bin");
  EXPECT_EQ(merge_url("fw.bin", "HTTPS://Example.com/dir/manifest.json"), "https://Example.com/dir/fw.bin");
}

// A patch fetched with the full image's credentials must come from the same scheme, host and port
TEST(HttpRequestOtaSameOrigin, ComparesSchemeHostAndPort) {
  EXPECT_TRUE(same_origin("https://example.com/p.bin", "https://example.com/dir/fw.bin"));
  EXPECT_TRUE(same_origin("HTTPS://Example.com:8443/p.bin", "https://example.com:8443/fw.bin"));
  EXPECT_TRUE(same_origin("https://example.com?x=1", "https://example.com/fw.bin"));
  EXPECT_FALSE(same_origin("http://example.com/p.bin", "https://example.com/fw.bin"));
  EXPECT_FALSE(same_origin("https://cdn.example.com/p.bin", "https://example.com/fw.bin"));
  EXPECT_FALSE(same_origin("https://example.com:8443/p.bin", "https://example.com/fw.bin"));
  EXPECT_FALSE(same_origin("https://example.com.evil.net/p.bin", "https://example.com/fw.bin"));
}

TEST_F(HttpRequestUpdateTest, MergeUrlIgnoresTheManifestQueryAndFragment) {
  EXPECT_EQ(merge_url("fw.bin", "https://example.com/dir/manifest.json?token=a/b"), "https://example.com/dir/fw.bin");
  EXPECT_EQ(merge_url("fw.bin", "https://example.com/dir/manifest.json#x/y"), "https://example.com/dir/fw.bin");
  EXPECT_EQ(merge_url("/fw.bin", "https://example.com?token=a/b"), "https://example.com/fw.bin");
  EXPECT_EQ(merge_url("fw.bin", "https://example.com?token=a/b"), "https://example.com/fw.bin");
}

TEST_F(HttpRequestUpdateTest, MergeUrlHostRelativePath) {
  EXPECT_EQ(merge_url("/fw.bin", "https://example.com/dir/manifest.json"), "https://example.com/fw.bin");
  EXPECT_EQ(merge_url("/fw.bin", "https://example.com"), "https://example.com/fw.bin");
}

TEST_F(HttpRequestUpdateTest, MergeUrlManifestRelativePath) {
  EXPECT_EQ(merge_url("fw.bin", "https://example.com/dir/manifest.json"), "https://example.com/dir/fw.bin");
  EXPECT_EQ(merge_url("patches/http-update.delta.bin", "http://example.com/dir/manifest.json"),
            "http://example.com/dir/patches/http-update.delta.bin");
  EXPECT_EQ(merge_url("updates/patch.bin", "https://example.com"), "https://example.com/updates/patch.bin");
}

TEST_F(HttpRequestUpdateTest, MergeUrlLeavesEmptyPath) { EXPECT_EQ(merge_url("", "https://example.com/m.json"), ""); }

// The boot check is armed the way call_setup() does, without setup()'s OTA registration, which would take
// slots of the fixed-size global listener list from the OTA test above
static void arm_like_call_setup(HttpRequestUpdate &update, uint32_t interval) {
  update.set_update_interval(interval);
  update.start_poller();
}

// With the boot retry armed, the first poll waits a full interval, so the two never check back to back
TEST_F(HttpRequestUpdateTest, BootRetryPushesTheFirstPollAFullIntervalOut) {
  constexpr uint32_t interval = 6 * 60 * 60 * 1000;
  HttpRequestUpdate update;
  arm_like_call_setup(update, interval);
  arm_boot_check(update);
  EXPECT_EQ(first_poll_in(update, App.get_loop_component_start_time()), interval);
  cancel_boot_retry(update);
}

// An interval inside the retry window arms no retry, so the first poll keeps its usual staggered start
TEST_F(HttpRequestUpdateTest, NoBootRetryKeepsTheStaggeredFirstPoll) {
  constexpr uint32_t interval = 30 * 1000;
  HttpRequestUpdate update;
  // Read before arming: the staggered offset may be 0, so a later read could pass the deadline
  const uint32_t before = millis();
  arm_like_call_setup(update, interval);
  arm_boot_check(update);
  EXPECT_LT(first_poll_in(update, before), interval / 2);
}

}  // namespace esphome::http_request::testing
