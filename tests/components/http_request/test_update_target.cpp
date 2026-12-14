#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/http_request/ota/ota_http_request.h"
#include "esphome/components/http_request/update/http_request_update.h"
#include "esphome/components/json/json_util.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "fake_http.h"

namespace esphome::http_request::testing {

namespace {

struct Report {
  UpdateTargetState state;
  float progress;
  const LogString *message;
};

struct RecordingListener {
  UpdateTargetListener slot() {
    return {this, [](void *self, UpdateTargetState state, float progress, const LogString *message) {
              static_cast<RecordingListener *>(self)->reports.push_back({state, progress, message});
            }};
  }

  std::vector<Report> reports;
};

// Exposes the report helpers a real target would call from its own install path. Installs
// asynchronously: it stays busy, and refuses another install, until it reports the end.
class FakeTarget : public UpdateTarget {
 public:
  bool matches_build(JsonObjectConst build) const override { return build[ESPHOME_F("mcu")].is<const char *>(); }
  const char *get_manifest_key() const override { return this->manifest_key; }
  const char *get_current_version() const override { return this->current_version; }

  void finish(bool ok) {
    this->busy = false;
    if (ok) {
      this->report_complete_();
    } else {
      this->report_failed_(LOG_STR("went wrong"));
    }
  }

  std::string installed_url;
  std::string installed_md5;
  const char *manifest_key{"ota"};
  const char *current_version{"1.0.0"};
  bool accept_install{true};
  bool busy{false};

  using UpdateTarget::report_complete_;
  using UpdateTarget::report_failed_;
  using UpdateTarget::report_progress_;

 protected:
  bool start_install_(const std::string &url, const std::string &md5) override {
    if (!this->accept_install || this->busy)
      return false;
    this->busy = true;
    this->installed_url = url;
    this->installed_md5 = md5;
    return true;
  }
};

// Asks @p target about a build entry, parsed the same way the update platform parses a
// manifest. json_util owns the document, so nothing here outlives the call.
bool matches_build(const UpdateTarget &target, const std::string &json) {
  bool matched = false;
  const bool parsed =
      json::parse_json(reinterpret_cast<const uint8_t *>(json.data()), json.size(), [&](JsonObject root) {
        matched = target.matches_build(root);
        return true;
      });
  EXPECT_TRUE(parsed);
  return matched;
}

}  // namespace

// Friend of OtaHttpRequestComponent, so OTA state can be reported without a flash.
class OtaHttpRequestTest : public ::testing::Test {
 protected:
  static void report_state(OtaHttpRequestComponent &ota, ota::OTAState state, uint8_t error) {
    ota.report_state_(state, 50.0f, error);
  }
};

// Friend of HttpRequestUpdate, so a finished check can be applied without an HTTP fetch.
class HttpRequestUpdateCheckTest : public ::testing::Test {
 protected:
  static void finish_check(HttpRequestUpdate &update, TaskResult *result) { update.finish_check_(result); }
  static void target_state(HttpRequestUpdate &update, UpdateTargetState state, float progress,
                           const LogString *message) {
    update.on_target_state_(state, progress, message);
  }
  static void make_available(HttpRequestUpdate &update) {
    auto *result = new TaskResult();
    result->info.latest_version = "2.0.0";
    result->info.current_version = "1.0.0";
    result->info.firmware_url = "http://example.invalid/firmware.bin";
    result->info.md5 = "0123456789abcdef0123456789abcdef";
    finish_check(update, result);
  }
  // What update() does before handing the check to the task.
  static void start_check(HttpRequestUpdate &update, TaskResult *result) { update.pending_check_ = result; }
  // perform() defers the install and a check defers its result; run them here, while the entity
  // and the target are both alive.
  static void run_deferred() {
    App.scheduler.process_to_add();
    App.scheduler.call(millis());
  }
};

TEST(UpdateTargetReports, ReachTheListenerWithTheirPayload) {
  FakeTarget target;
  RecordingListener listener;
  target.set_update_listener(listener.slot());

  target.report_progress_(42.0f);
  target.report_complete_();
  target.report_failed_(LOG_STR("went wrong"));

  ASSERT_EQ(listener.reports.size(), 3u);
  EXPECT_EQ(listener.reports[0].state, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS);
  EXPECT_FLOAT_EQ(listener.reports[0].progress, 42.0f);
  EXPECT_EQ(listener.reports[1].state, UpdateTargetState::UPDATE_TARGET_STATE_COMPLETE);
  EXPECT_EQ(listener.reports[2].state, UpdateTargetState::UPDATE_TARGET_STATE_FAILED);
  EXPECT_STREQ(LOG_STR_ARG(listener.reports[2].message), "went wrong");
}

// A target may be installed from an automation while no update entity points at it.
TEST(UpdateTargetReports, AreDroppedWithoutAListener) {
  FakeTarget target;
  target.report_progress_(42.0f);
  target.report_complete_();
  target.report_failed_(LOG_STR("went wrong"));
}

// The OTA component updates this device, so it keeps the default.
TEST(UpdateTargetManifest, CurrentVersionDefaultsToThisFirmware) {
  OtaHttpRequestComponent ota;
#ifdef ESPHOME_PROJECT_VERSION
  EXPECT_STREQ(ota.get_current_version(), ESPHOME_PROJECT_VERSION);
#else
  EXPECT_STREQ(ota.get_current_version(), ESPHOME_VERSION);
#endif
}

TEST_F(OtaHttpRequestTest, MatchesOnlyBuildsForThisChipFamily) {
  OtaHttpRequestComponent ota;
  EXPECT_STREQ(ota.get_manifest_key(), "ota");

  EXPECT_TRUE(matches_build(ota, std::string(R"({"chipFamily": ")") + ESPHOME_VARIANT + R"("})"));
  EXPECT_FALSE(matches_build(ota, R"({"chipFamily": "NOT-A-CHIP"})"));
  EXPECT_FALSE(matches_build(ota, R"({"chipFamily": 42})"));
  EXPECT_FALSE(matches_build(ota, R"({"ota": {}})"));
}

TEST_F(OtaHttpRequestTest, TranslatesOtaStateForTheUpdateEntity) {
  OtaHttpRequestComponent ota;
  RecordingListener listener;
  ota.set_update_listener(listener.slot());

  report_state(ota, ota::OTA_STARTED, 0);
  EXPECT_TRUE(listener.reports.empty());

  report_state(ota, ota::OTA_IN_PROGRESS, 0);
  report_state(ota, ota::OTA_COMPLETED, 0);
  report_state(ota, ota::OTA_ERROR, OTA_CONNECTION_ERROR);
  report_state(ota, ota::OTA_ERROR, ota::OTA_RESPONSE_ERROR_MD5_MISMATCH);
  report_state(ota, ota::OTA_ERROR, ota::OTA_RESPONSE_ERROR_WRITING_FLASH);

  ASSERT_EQ(listener.reports.size(), 5u);
  EXPECT_EQ(listener.reports[0].state, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS);
  EXPECT_FLOAT_EQ(listener.reports[0].progress, 50.0f);
  EXPECT_EQ(listener.reports[1].state, UpdateTargetState::UPDATE_TARGET_STATE_COMPLETE);
  for (size_t i = 2; i < 5; i++)
    EXPECT_EQ(listener.reports[i].state, UpdateTargetState::UPDATE_TARGET_STATE_FAILED);
  EXPECT_STREQ(LOG_STR_ARG(listener.reports[2].message), "Failed to download firmware");
  EXPECT_STREQ(LOG_STR_ARG(listener.reports[3].message), "Firmware MD5 mismatch");
  EXPECT_STREQ(LOG_STR_ARG(listener.reports[4].message), "Failed to install firmware");
}

// A URL the OTA component rejects never starts a flash, so install() says so instead of reporting.
TEST_F(OtaHttpRequestTest, InstallRefusesAUrlItCannotFetch) {
  OtaHttpRequestComponent ota;
  RecordingListener listener;
  ota.set_update_listener(listener.slot());

  EXPECT_FALSE(ota.install(listener.slot(), "not-a-url", "0123456789abcdef0123456789abcdef"));
  EXPECT_EQ(ota.md5_expected(), "0123456789abcdef0123456789abcdef");
  EXPECT_TRUE(listener.reports.empty());
}

TEST_F(HttpRequestUpdateCheckTest, ProgressMovesTheEntityToInstalling) {
  HttpRequestUpdate update;
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, 25.0f, nullptr);

  EXPECT_EQ(update.state, update::UPDATE_STATE_INSTALLING);
  EXPECT_TRUE(update.update_info.has_progress);
  EXPECT_FLOAT_EQ(update.update_info.progress, 25.0f);
}

TEST_F(HttpRequestUpdateCheckTest, CompleteAdoptsTheInstalledVersion) {
  HttpRequestUpdate update;
  make_available(update);
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, 25.0f, nullptr);
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_COMPLETE, 0.0f, nullptr);

  EXPECT_EQ(update.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_FALSE(update.update_info.has_progress);
  EXPECT_EQ(update.update_info.current_version, "2.0.0");
}

TEST_F(HttpRequestUpdateCheckTest, FailureLeavesTheUpdateAvailable) {
  HttpRequestUpdate update;
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, 25.0f, nullptr);
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_FAILED, 0.0f, LOG_STR("went wrong"));

  EXPECT_EQ(update.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_FALSE(update.update_info.has_progress);
}

TEST_F(HttpRequestUpdateCheckTest, ResultOfAFinishedCheckBecomesTheEntityState) {
  HttpRequestUpdate update;
  auto *result = new TaskResult();
  result->info.latest_version = "2.0.0";
  result->info.current_version = "1.0.0";
  finish_check(update, result);

  EXPECT_EQ(update.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(update.update_info.latest_version, "2.0.0");
}

namespace {
constexpr const char *MANIFEST_URL = "http://example.invalid/dir/manifest.json";
}  // namespace

// Runs real checks: update() fetches the manifest from a fake server and parses it, and the
// result is applied when the deferred work runs.
class HttpRequestUpdateManifestTest : public HttpRequestUpdateCheckTest {
 protected:
  void SetUp() override {
    this->update_.set_request_parent(&this->http_);
    this->update_.set_target(&this->target_);
    this->update_.set_source_url_static(MANIFEST_URL);
    this->target_.manifest_key = "image";
  }
  void check(const std::string &manifest) {
    this->http_.response_body = manifest;
    this->update_.update();
    run_deferred();
  }

  FakeHttpRequest http_;
  FakeTarget target_;
  HttpRequestUpdate update_;
};

// The image comes from the target's own key, and the version it reports is what the manifest is
// compared with.
TEST_F(HttpRequestUpdateManifestTest, ImageAndVersionComeFromTheTarget) {
  this->target_.current_version = "1.5.0";
  this->check(R"({"name": "MCU", "version": "2.0.0", "builds": [
    {"mcu": "x", "ota": {"path": "wrong.bin", "md5": "wrong"},
                 "image": {"path": "mcu.bin", "md5": "0123456789abcdef0123456789abcdef"}}]})");

  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/dir/mcu.bin");
  EXPECT_EQ(this->update_.update_info.md5, "0123456789abcdef0123456789abcdef");
  EXPECT_EQ(this->update_.update_info.current_version, "1.5.0");
  EXPECT_EQ(this->update_.update_info.latest_version, "2.0.0");
}

// A matching build without an image is skipped, and a later matching build is used.
TEST_F(HttpRequestUpdateManifestTest, MatchingBuildWithoutAnImageIsSkipped) {
  this->check(R"({"name": "MCU", "version": "2.0.0", "builds": [
    {"other": "x", "image": {"path": "not-mine.bin", "md5": "0"}},
    {"mcu": "x", "image": {"path": "no-md5.bin"}},
    {"mcu": "x", "image": {"path": "/fw/mcu.bin", "md5": "0123456789abcdef0123456789abcdef"}}]})");

  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/fw/mcu.bin");
}

TEST_F(HttpRequestUpdateManifestTest, ManifestWithoutAnImageForTheTargetIsAnError) {
  this->check(R"({"name": "MCU", "version": "2.0.0", "builds": [{"mcu": "x", "image": {"path": "no-md5.bin"}}]})");

  EXPECT_TRUE(this->update_.status_has_error());
  EXPECT_NE(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// A check that was running when an install started describes the old image. On ESP32 its result
// can reach the main loop after the install ended; applying it then would offer the installed
// image again.
TEST_F(HttpRequestUpdateCheckTest, CheckRunningWhenAnInstallStartsIsDiscarded) {
  HttpRequestUpdate update;
  FakeTarget target;
  update.set_target(&target);
  make_available(update);

  auto *running = new TaskResult();
  running->info.latest_version = "2.0.0";
  running->info.current_version = "1.0.0";
  start_check(update, running);

  update.perform(false);
  run_deferred();
  target.finish(true);
  ASSERT_EQ(update.state, update::UPDATE_STATE_NO_UPDATE);

  finish_check(update, running);

  EXPECT_EQ(update.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(update.update_info.current_version, "2.0.0");
}

// Without the guard this dereferences the unset request parent and crashes.
TEST_F(HttpRequestUpdateCheckTest, NoCheckIsStartedWhileATargetIsInstalling) {
  HttpRequestUpdate update;
  FakeTarget target;
  update.set_target(&target);
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, 10.0f, nullptr);

  update.update();

  EXPECT_EQ(update.state, update::UPDATE_STATE_INSTALLING);
}

TEST_F(HttpRequestUpdateCheckTest, PerformHandsTheResolvedImageToTheTarget) {
  HttpRequestUpdate update;
  FakeTarget target;
  update.set_target(&target);
  make_available(update);

  update.perform(false);
  EXPECT_EQ(update.state, update::UPDATE_STATE_INSTALLING);
  run_deferred();

  EXPECT_EQ(target.installed_url, "http://example.invalid/firmware.bin");
  EXPECT_EQ(target.installed_md5, "0123456789abcdef0123456789abcdef");

  // The target's reports reach the entity that asked it to install.
  target.finish(true);
  EXPECT_EQ(update.state, update::UPDATE_STATE_NO_UPDATE);
}

// Without the result check the entity stays INSTALLING, which blocks every later check.
TEST_F(HttpRequestUpdateCheckTest, AnInstallThatCannotStartLeavesTheUpdateAvailable) {
  HttpRequestUpdate update;
  FakeTarget target;
  target.accept_install = false;
  update.set_target(&target);
  make_available(update);

  update.perform(false);
  run_deferred();

  EXPECT_EQ(update.state, update::UPDATE_STATE_AVAILABLE);
}

// Two entities may share a target; the reports go to the one that installed last.
TEST_F(HttpRequestUpdateCheckTest, ReportsGoToTheEntityThatInstalled) {
  FakeTarget target;
  HttpRequestUpdate first;
  HttpRequestUpdate second;
  first.set_target(&target);
  second.set_target(&target);
  make_available(first);
  make_available(second);
  first.setup();
  second.setup();

  first.perform(false);
  run_deferred();
  target.report_progress_(30.0f);

  EXPECT_FLOAT_EQ(first.update_info.progress, 30.0f);
  EXPECT_FALSE(second.update_info.has_progress);
}

// A target that is busy refuses a second install; the entity already installing keeps the
// reports, and the one refused is told at once.
TEST_F(HttpRequestUpdateCheckTest, InstallRefusedByABusyTargetKeepsTheReportsWithTheFirst) {
  FakeTarget target;
  HttpRequestUpdate first;
  HttpRequestUpdate second;
  first.set_target(&target);
  second.set_target(&target);
  make_available(first);
  make_available(second);

  first.perform(false);
  run_deferred();
  second.perform(false);
  run_deferred();

  EXPECT_EQ(second.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_TRUE(second.status_has_error());
  EXPECT_EQ(first.state, update::UPDATE_STATE_INSTALLING);

  target.finish(true);
  EXPECT_EQ(first.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(first.update_info.current_version, "2.0.0");
  EXPECT_EQ(second.state, update::UPDATE_STATE_AVAILABLE);
}

}  // namespace esphome::http_request::testing
