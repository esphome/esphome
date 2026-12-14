#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "esphome/components/http_request/ota/ota_http_request.h"
#include "esphome/components/http_request/update/http_request_update.h"
#include "esphome/components/json/json_util.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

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

// Exposes the report helpers a real target would call from its own install path.
class FakeTarget : public UpdateTarget {
 public:
  bool matches_build(JsonObjectConst build) const override { return build[ESPHOME_F("mcu")].is<const char *>(); }

  bool install(const std::string &url, const std::string &md5) override {
    this->installed_url = url;
    this->installed_md5 = md5;
    return this->accept_install;
  }

  std::string installed_url;
  std::string installed_md5;
  bool accept_install{true};

  using UpdateTarget::report_complete_;
  using UpdateTarget::report_failed_;
  using UpdateTarget::report_progress_;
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
  // perform() defers the install; run it here, while the entity and the target are both alive.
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

TEST(UpdateTargetManifest, CurrentVersionDefaultsToThisFirmware) {
  FakeTarget target;
#ifdef ESPHOME_PROJECT_VERSION
  EXPECT_STREQ(target.get_current_version(), ESPHOME_PROJECT_VERSION);
#else
  EXPECT_STREQ(target.get_current_version(), ESPHOME_VERSION);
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

  EXPECT_FALSE(ota.install("not-a-url", "0123456789abcdef0123456789abcdef"));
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

// A target that installs asynchronously is still working when the next check lands; its state
// and the metadata of the image it is installing have to survive.
TEST_F(HttpRequestUpdateCheckTest, ResultIsDiscardedWhileATargetIsInstalling) {
  HttpRequestUpdate update;
  make_available(update);
  target_state(update, UpdateTargetState::UPDATE_TARGET_STATE_PROGRESS, 10.0f, nullptr);
  ASSERT_EQ(update.state, update::UPDATE_STATE_INSTALLING);

  auto *late = new TaskResult();
  late->info.latest_version = "3.0.0";
  late->info.current_version = "1.0.0";
  finish_check(update, late);

  EXPECT_EQ(update.state, update::UPDATE_STATE_INSTALLING);
  EXPECT_EQ(update.update_info.latest_version, "2.0.0");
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
  target.report_complete_();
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

}  // namespace esphome::http_request::testing
