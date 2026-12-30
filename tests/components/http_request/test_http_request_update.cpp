#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "esphome/components/http_request/update/http_request_update.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#include <algorithm>
#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/version.h"

#include "body_container.h"
#if defined(USE_UPDATE_CLIENT_CHECK) && defined(USE_HOST)
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <vector>

#include "../api/api_test_peer.h"
#endif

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

}  // namespace

// Friend of HttpRequestUpdate, so a check can be applied without an HTTP fetch.
class HttpRequestUpdateTest : public ::testing::Test {
 protected:
#ifdef USE_API
  // A check asks the API server for clients; this one has none
  void SetUp() override { this->server_ = std::make_unique<api::APIServer>(); }
  void TearDown() override {
    this->server_.reset();
    api::global_api_server = nullptr;
  }
  std::unique_ptr<api::APIServer> server_;
#endif
  // The device's own manifest download, whatever decides whether a check needs one
  static void fetch(HttpRequestUpdate &update) {
    update.request_manifest_(HttpRequestUpdate::ManifestRequest::MANIFEST_REQUEST_CHECK);
  }
  static void clear_request(HttpRequestUpdate &update) {
    update.manifest_request_ = HttpRequestUpdate::ManifestRequest::MANIFEST_REQUEST_NONE;
  }
  // Applies a finished check offering latest_version with the given release notes
  static void apply_check(HttpRequestUpdate &update, const char *latest_version, const std::string &summary) {
    ManifestResult result;
    result.info.current_version = "1.0.0";
    result.info.latest_version = latest_version;
    result.info.summary = summary;
    update.apply_check_(result);
  }
#ifdef USE_UPDATE_CLIENT_CHECK
  static bool client_check_pending(HttpRequestUpdate &update) {
    return update.client_check_ != HttpRequestUpdate::ClientCheck::CLIENT_CHECK_IDLE;
  }
  static uint32_t latest_request(HttpRequestUpdate &update) { return update.client_requester_.latest_request_id(); }
  // True if the fallback of a client check was armed, which this cancels
  static bool cancel_client_check(HttpRequestUpdate &update) {
    return update.cancel_timeout(HttpRequestUpdate::CLIENT_CHECK_ID);
  }
  // What the 60 second timeout calls. The host scheduler reads the real clock, so the test cannot advance to it.
  static void client_check_timed_out(HttpRequestUpdate &update) {
    update.cancel_timeout(HttpRequestUpdate::CLIENT_CHECK_ID);
    update.client_check_timed_out_();
  }
  // One attempt of the initial check with this many attempts left, as setup()'s interval runs it
  static void initial_check(HttpRequestUpdate &update, uint8_t remaining) {
    update.initial_check_remaining_ = remaining;
    update.initial_check_();
  }
  // As setup() does when the initial check waits for the network or a client
  static void start_initial_check(HttpRequestUpdate &update) { update.initial_check_remaining_ = 6; }
#endif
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

// Records what the OTA listeners hear from ota_parent; registered once, as the global list keeps it
struct OtaParentStates : ota::OTAGlobalStateListener {
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *component) override {
    if (component == &ota_parent) {
      this->states.push_back(state);
      this->errors.push_back(error);
      if (state == ota::OTA_STARTED && this->perform_on_start != nullptr)
        this->perform_on_start->perform(true);  // as an on_begin automation could
    }
  }
  std::vector<ota::OTAState> states;
  std::vector<uint8_t> errors;
  HttpRequestUpdate *perform_on_start{nullptr};
};
OtaParentStates &ota_parent_states() {
  static OtaParentStates recorder;
  static const bool REGISTERED = (ota::get_global_ota_callback()->add_global_state_listener(&recorder), true);
  (void) REGISTERED;
  recorder.states.clear();
  recorder.errors.clear();
  recorder.perform_on_start = nullptr;
  return recorder;
}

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
  EXPECT_EQ(registered_update.state, update::UPDATE_STATE_UNKNOWN);  // the state before the flash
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

// A check without notes frees the buffer an earlier check kept them in
TEST_F(HttpRequestUpdateTest, EmptyNotesFreeTheEarlierBuffer) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  apply_check(update, "1.1.0", std::string(679, 'n'));
  const char *kept = update.update_info.summary.data();
  apply_check(update, "1.1.0", "");
  EXPECT_TRUE(update.update_info.summary.empty());
  EXPECT_LT(update.update_info.summary.capacity(), 679u);
  expect_freed(kept);
}

// A request that fails on the loop, as one to a server that cannot be reached does on ESP-IDF
class FailedContainer : public BodyContainer {
 public:
  HttpRequestProgress poll() override { return HttpRequestProgress::HTTP_REQUEST_PROGRESS_FAILED; }
};

// A request that waits for its server
class PendingContainer : public BodyContainer {
 public:
  HttpRequestProgress poll() override { return HttpRequestProgress::HTTP_REQUEST_PROGRESS_PENDING; }
};

// The device's own manifest downloads: counts them, and serves body, or fails without one
class ManifestServer : public HttpRequestComponent {
 public:
  std::shared_ptr<HttpContainer> begin(const char *url, const char *method, std::string &&request_body,
                                       const std::vector<Header> &request_headers,
                                       const std::vector<std::string> &lower_case_collect_headers,
                                       uint32_t timeout_ms) override {
    auto container = this->perform(url, method, request_body, request_headers, lower_case_collect_headers, timeout_ms);
    if (container == nullptr && !this->fail_at_once)
      container = std::make_shared<FailedContainer>();
    this->last_container = container;
    return container;
  }
  int fetches{0};
  bool fail_at_once{false};  // without a body: begin() returns nothing, as with an invalid URL
  std::shared_ptr<HttpContainer> last_container;
  int status_code{200};
  std::string body;
  std::string last_url;

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &request_body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override {
    this->fetches++;
    this->last_url = url;
    if (this->body.empty())
      return nullptr;
    auto container = std::make_shared<BodyContainer>();
    container->status_code = this->status_code;
    container->body = this->body;
    container->content_length = this->body.size();
    return container;
  }
};

// A manifest whose builds are the given JSON array members
std::string manifest(const std::string &builds, const char *version = "2099.1.0") {
  return std::string(R"({"name":"Firmware","version":")") + version + R"(","builds":[)" + builds + "]}";
}

std::string host_build(const char *path, const char *md5) {
  return std::string(R"({"chipFamily":")") + ESPHOME_VARIANT + R"(","ota":{"path":")" + path + R"(","md5":")" + md5 +
         R"("}})";
}

// The device reads a manifest as the API client does
class HttpRequestUpdateManifestTest : public HttpRequestUpdateTest {
 protected:
  void SetUp() override {
    HttpRequestUpdateTest::SetUp();
    this->update_.set_source_url_static("http://example.invalid/firmware/manifest.json");
    this->update_.set_request_parent(&this->http_);
    this->update_.set_update_interval(6 * 60 * 60 * 1000);
  }
  void TearDown() override {
    this->run_scheduler_();
    HttpRequestUpdateTest::TearDown();
  }
  // Runs the downloads and what the scheduler has due
  void run_scheduler_() {
    for (int i = 0; i < 3; i++) {
      this->http_.loop();
      App.scheduler.call(millis());
    }
  }
  // Downloads the manifest and applies it
  void download_(const std::string &body) {
    this->http_.body = body;
    fetch(this->update_);
    this->run_scheduler_();
  }

  ManifestServer http_;
  HttpRequestUpdate update_;
};

TEST_F(HttpRequestUpdateManifestTest, BuildsWithoutChipFamilySkipped) {
  this->download_(manifest(R"({"ota":{"path":"a.bin","md5":"aa"}},{"chipFamily":5},)" + host_build("fw.bin", "ff")));
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/firmware/fw.bin");
  EXPECT_EQ(this->update_.update_info.md5, "ff");
}

TEST_F(HttpRequestUpdateManifestTest, EmptyPathOrMd5Rejected) {
  this->download_(manifest(host_build("fw.bin", "")));
  this->download_(manifest(host_build("", "ff")));
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  EXPECT_TRUE(this->update_.status_has_error());
}

TEST_F(HttpRequestUpdateManifestTest, MissingBuildsRejected) {
  this->download_(R"({"name":"Firmware","version":"2099.1.0"})");
  this->download_(R"({"name":"Firmware","version":"2099.1.0","builds":{}})");
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  EXPECT_TRUE(this->update_.status_has_error());
}

// A server's error page is not read as a manifest
TEST_F(HttpRequestUpdateManifestTest, ErrorStatusRejected) {
  this->http_.status_code = 404;
  this->download_(manifest(host_build("fw.bin", "ff")));
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_TRUE(this->update_.status_has_error());
  EXPECT_EQ(this->http_.last_container->get_bytes_read(), 0u);
}

// A request that cannot start fails within the call, and the next check runs again
TEST_F(HttpRequestUpdateManifestTest, RequestThatCannotStartFailsAtOnce) {
  this->http_.fail_at_once = true;
  fetch(this->update_);
  EXPECT_TRUE(this->update_.status_has_error());
  this->download_(manifest(host_build("fw.bin", "ff")));
  EXPECT_EQ(this->http_.fetches, 2);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// A full queue refuses the download; the next check runs once there is room
TEST_F(HttpRequestUpdateManifestTest, FullQueueFailsTheCheck) {
  int other_owner{0};
  auto ignore = [](PendingRequest *request, RequestEvent event) {
    if (event == RequestEvent::REQUEST_EVENT_START)
      request->container = std::make_shared<PendingContainer>();
    if (event == RequestEvent::REQUEST_EVENT_DESTROY)
      delete request;  // NOLINT(cppcoreguidelines-owning-memory)
  };
  while (!this->update_.status_has_error()) {
    fetch(this->update_);
    if (this->update_.status_has_error())
      break;
    this->http_.cancel(&this->update_);
    clear_request(this->update_);
    this->http_.submit(new PendingRequest(ignore, &other_owner));  // NOLINT(cppcoreguidelines-owning-memory)
  }
  EXPECT_EQ(this->http_.fetches, 1);  // the first, while nothing else was there
  this->http_.cancel(&other_owner);
  this->download_(manifest(host_build("fw.bin", "ff")));
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// A safe shutdown drops the check; on_shutdown may ask for another
TEST_F(HttpRequestUpdateManifestTest, ShutdownDropsTheCheck) {
  this->http_.body = manifest(host_build("fw.bin", "ff"));
  fetch(this->update_);
  this->http_.on_safe_shutdown();
  this->run_scheduler_();
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_FALSE(this->update_.status_has_error());
  fetch(this->update_);
  EXPECT_EQ(this->http_.fetches, 2);
}

// The largest manifest is read whole; one byte more is an error, not a manifest cut short
TEST_F(HttpRequestUpdateManifestTest, ManifestSizeLimit) {
  std::string body = manifest(host_build("fw.bin", "ff"));
  body.append(32768 - body.size(), ' ');
  this->download_(body);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_FALSE(this->update_.status_has_error());
  this->download_(body + ' ');
  EXPECT_TRUE(this->update_.status_has_error());
}

// The API and MQTT clients and automations read the release notes; without any of them nothing does
TEST_F(HttpRequestUpdateManifestTest, NotesKeptOnlyWhenSomethingReadsThem) {
  this->download_(manifest(std::string(R"({"chipFamily":")") + ESPHOME_VARIANT +
                           R"(","ota":{"path":"fw.bin","md5":"ff","summary":"notes"}})"));
#if defined(USE_API) || defined(USE_UPDATE_SUMMARY)
  EXPECT_EQ(this->update_.update_info.summary, "notes");
#else
  EXPECT_TRUE(this->update_.update_info.summary.empty());
#endif
}

// A URL set while the old manifest downloads stops that download and starts one of the new manifest
TEST_F(HttpRequestUpdateManifestTest, UrlReplacedDuringADownloadStartsAgain) {
  this->http_.body = manifest(host_build("old.bin", "aa"), "2098.1.0");
  fetch(this->update_);
  this->http_.body = manifest(host_build("new.bin", "ff"));
  this->update_.set_source_url("http://example.invalid/beta/manifest.json");
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 2);
  EXPECT_EQ(this->http_.last_url, "http://example.invalid/beta/manifest.json");
  EXPECT_EQ(this->update_.update_info.latest_version, "2099.1.0");
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/beta/new.bin");
}

// An install that waits for the old manifest installs from the new one
TEST_F(HttpRequestUpdateManifestTest, UrlReplacedDuringAnInstallInstallsTheNewManifest) {
  this->update_.set_ota_parent(&ota_parent);
  ota_parent.set_parent(&this->http_);
  auto &ota = ota_parent_states();
  this->http_.body = manifest(host_build("old.bin", "aa"));
  this->update_.perform(true);
  this->http_.body = manifest(host_build("new.bin", "ff"));
  this->update_.set_source_url("http://example.invalid/beta/manifest.json");
  this->http_.loop();
  this->http_.body.clear();  // the firmware download fails
  this->run_scheduler_();
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/beta/new.bin");
  EXPECT_EQ(this->http_.last_url, "http://example.invalid/beta/new.bin");
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  ota_parent.set_parent(nullptr);
}

// A second check while the first downloads starts no second download
TEST_F(HttpRequestUpdateManifestTest, CheckDuringADownloadIsNotRepeated) {
  this->http_.body = manifest(host_build("fw.bin", "ff"));
  fetch(this->update_);
  this->update_.check();
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// A check that ends during an install started elsewhere leaves the entity installing, but still reports its error
TEST_F(HttpRequestUpdateManifestTest, FailedCheckDuringAnotherInstallSetsTheError) {
  this->update_.set_ota_parent(&ota_parent);
  fetch(this->update_);  // no body: the fetch fails
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  this->run_scheduler_();
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_INSTALLING);
  EXPECT_TRUE(this->update_.status_has_error());
}

// Only http:// and https:// make a firmware URL absolute
TEST_F(HttpRequestUpdateManifestTest, FirmwareUrlAbsoluteOnlyWithAScheme) {
  static constexpr struct {
    const char *path;
    const char *url;
  } CASES[] = {
      {"httpdocs/fw.bin", "http://example.invalid/firmware/httpdocs/fw.bin"},
      {"https://cdn.invalid/fw.bin", "https://cdn.invalid/fw.bin"},
      {"http://cdn.invalid/fw.bin", "http://cdn.invalid/fw.bin"},
      {"/root/fw.bin", "http://example.invalid/root/fw.bin"},
      {"patches/fw.delta.bin", "http://example.invalid/firmware/patches/fw.delta.bin"},
  };
  for (const auto &c : CASES) {
    this->download_(manifest(host_build(c.path, "ff")));
    EXPECT_EQ(this->update_.update_info.firmware_url, c.url) << c.path;
  }
}

#if defined(USE_UPDATE_CLIENT_CHECK) && defined(USE_HOST)  // loopback sockets
constexpr uint16_t UPDATE_CHECK_REQUEST_TYPE = 165;
constexpr char WANT_SUMMARY[] = "\x20\x01";         // field 4, varint 1
constexpr char MAX_VERSION[] = "\x3a\x05\x32.3.4";  // field 7, "2.3.4"

class HttpRequestUpdateClientCheckTest : public HttpRequestUpdateManifestTest {
 protected:
  void TearDown() override {
    cancel_client_check(this->update_);
    for (int fd : this->peer_fds_)
      ::close(fd);
    HttpRequestUpdateManifestTest::TearDown();
  }

  // A connected client, by default a checker. One not started fails every send.
  api::APIConnection *connect_(bool checker = true, bool started = true) {
    int fd = -1;
    auto *conn = api::testing::APITestPeer::connect(*this->server_, started, checker, &fd);
    this->peer_fds_.push_back(fd);
    return conn;
  }

  // Type and payload of the next frame the client at peer_fds_[index] received, or type 0 when none came
  std::pair<uint16_t, std::string> received_(size_t index) {
    uint8_t buf[512];
    ssize_t got = 0;
    pollfd pfd{this->peer_fds_[index], POLLIN, 0};
    if (::poll(&pfd, 1, 200) > 0)
      got = ::recv(this->peer_fds_[index], buf, sizeof(buf), MSG_PEEK | MSG_DONTWAIT);
    // A zero byte, then the payload size and the type as varints
    size_t pos = 1;
    auto varint = [&]() {
      uint32_t value = 0;
      for (int shift = 0; pos < static_cast<size_t>(got); shift += 7) {
        uint8_t byte = buf[pos++];
        value |= static_cast<uint32_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0)
          break;
      }
      return value;
    };
    if (got < 3 || buf[0] != 0)
      return {0, ""};
    uint32_t size = varint();
    uint32_t type = varint();
    if (pos + size > static_cast<size_t>(got)) {
      ADD_FAILURE() << "partial frame";
      return {0, ""};
    }
    // Takes this frame only, so a later call sees the next one
    EXPECT_EQ(::recv(this->peer_fds_[index], buf, pos + size, MSG_DONTWAIT), static_cast<ssize_t>(pos + size));
    return {static_cast<uint16_t>(type), std::string(reinterpret_cast<char *>(buf + pos), size)};
  }

  // An answer to the latest request, or to the given one
  void answer_(const char *latest_version, const char *summary = "", int request_id = -1) {
    const update::ClientCheckResult result{
        StringRef(latest_version),
        StringRef("Firmware"),
        StringRef("https://example.invalid/release"),
        StringRef(summary),
        StringRef("fw.bin"),
        request_id < 0 ? latest_request(this->update_) : static_cast<uint32_t>(request_id)};
    this->update_.on_client_check(result);
  }

  std::vector<int> peer_fds_;
};

// A checker is sent the request, and the device downloads nothing
TEST_F(HttpRequestUpdateClientCheckTest, RequestSentInsteadOfDownload) {
  this->connect_();
  this->update_.update();
  EXPECT_TRUE(client_check_pending(this->update_));
  auto [type, payload] = this->received_(0);
  EXPECT_EQ(type, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_NE(payload.find("http://example.invalid/firmware/manifest.json"), std::string::npos);
  EXPECT_NE(payload.find(ESPHOME_VARIANT), std::string::npos);
  EXPECT_EQ(payload.rfind('\x3a'), payload.find("://"));  // no field 7 after the URL
#ifndef USE_UPDATE_SUMMARY
  EXPECT_EQ(payload.find(WANT_SUMMARY), std::string::npos);  // nothing on the device reads the notes
#endif
  // A check while one waits for the client neither asks again nor downloads
  this->update_.update();
  this->run_scheduler_();
  EXPECT_EQ(this->received_(0).first, 0);
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_TRUE(cancel_client_check(this->update_));  // the fallback waits
}

// As esp32_hosted asks: every checker gets the newest version this device can use, then none is left
TEST_F(HttpRequestUpdateClientCheckTest, EveryCheckerGetsTheNewestUsableVersion) {
  this->connect_();
  this->connect_();
  api::UpdateCheckRequester requester;
  EXPECT_NE(requester.ask(&this->update_, LITERAL, 0, false, "2.3.4"), 0);
  EXPECT_NE(requester.ask_next(&this->update_, LITERAL, false, false, "2.3.4"), 0);
  EXPECT_NE(this->received_(0).second.find(MAX_VERSION), std::string::npos);
  EXPECT_NE(this->received_(1).second.find(MAX_VERSION), std::string::npos);
  EXPECT_EQ(requester.ask_next(&this->update_, LITERAL, false, false, "2.3.4"), 0);
  EXPECT_TRUE(requester.is_pending());
  requester.end();
  EXPECT_FALSE(requester.is_pending());
}

// A client that does not check reads the notes from the device, so the request asks for them
TEST_F(HttpRequestUpdateClientCheckTest, RequestWantsTheNotesForAClientThatDoesNotCheck) {
  this->connect_();
  this->connect_(false);
  this->update_.update();
  EXPECT_NE(this->received_(0).second.find(WANT_SUMMARY), std::string::npos);
}

// Only a client whose hello set the update check feature checks, whatever its version; otherwise the device
// downloads as before
TEST_F(HttpRequestUpdateClientCheckTest, NoCheckerDownloads) {
  this->connect_(false);
  this->connect_(false);
  this->update_.update();
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_EQ(this->received_(0).first, 0);
  EXPECT_EQ(this->received_(1).first, 0);
}

// A checker whose send buffer is full is tried again, not skipped, and the device downloads nothing
TEST_F(HttpRequestUpdateClientCheckTest, BusyCheckerIsRetried) {
  auto *busy = this->connect_(true, false);
  this->connect_();
  this->update_.update();
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->received_(1).first, 0);
  client_check_timed_out(this->update_);  // still full
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(1).first, 0);
  api::testing::APITestPeer::start(*busy);  // the buffer drained
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_TRUE(cancel_client_check(this->update_));  // now waits for the answer
  EXPECT_EQ(this->http_.fetches, 0);
}

// A checker still busy when the check's time is up counts as asked: with none left the device downloads
TEST_F(HttpRequestUpdateClientCheckTest, DownloadsWhenTheBusyCheckerNeverTakesIt) {
  this->connect_(true, false);
  this->update_.update();
  for (int i = 0; i < 29; i++)
    client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 0);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
}

// set_source_url cancels a check without leaving its retries to the next one, which gets the whole window
TEST_F(HttpRequestUpdateClientCheckTest, UrlChangeResetsTheRetries) {
  this->connect_(true, false);
  this->update_.update();
  for (int i = 0; i < 10; i++)
    client_check_timed_out(this->update_);
  this->update_.set_source_url("http://example.invalid/beta/manifest.json");
  this->update_.update();
  for (int i = 0; i < 29; i++)
    client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 0);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
}

// A busy checker that leaves counts as asked at once
TEST_F(HttpRequestUpdateClientCheckTest, BusyCheckerThatLeftCountsAsAsked) {
  this->connect_(true, false);
  this->connect_(false);  // reads the result from the device
  this->update_.update();
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
}

#ifndef USE_UPDATE_SUMMARY
// Only API clients show the result, so once the last one left a poll downloads nothing; a requested check, such as
// an update.check automation, still does
TEST_F(HttpRequestUpdateClientCheckTest, NoDownloadAfterTheLastClientLeft) {
  this->connect_();
  this->update_.update();
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
  this->update_.update();
  EXPECT_EQ(this->http_.fetches, 0);
  this->update_.check();
  EXPECT_EQ(this->http_.fetches, 1);
}

// A requested check handed to a checker that leaves still downloads, unlike a poll
TEST_F(HttpRequestUpdateClientCheckTest, RequestedCheckDownloadsAfterTheCheckerLeft) {
  this->connect_();
  this->update_.check();
  EXPECT_TRUE(client_check_pending(this->update_));
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
}

// A request while a poll's check waits for the checker makes that check requested
TEST_F(HttpRequestUpdateClientCheckTest, RequestDuringAPollDownloadsAfterTheCheckerLeft) {
  this->connect_();
  this->update_.update();
  this->update_.check();
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
}

// A requested check that no checker took leaves nothing behind for a later poll's check
TEST_F(HttpRequestUpdateClientCheckTest, RequestNoCheckerTookDoesNotMarkALaterPoll) {
  this->update_.check();
  EXPECT_EQ(this->http_.fetches, 1);
  this->run_scheduler_();  // no body: the state stays unknown
  this->connect_();
  this->update_.update();
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
}

// After the source URL changed, a checker that connects checks the new manifest, not only the notes
TEST_F(HttpRequestUpdateClientCheckTest, CheckerConnectAfterAUrlChangeChecksAgain) {
#ifdef ESPHOME_PROJECT_VERSION
  static constexpr const char *RUNNING = ESPHOME_PROJECT_VERSION;
#else
  static constexpr const char *RUNNING = ESPHOME_VERSION;
#endif
  this->connect_();
  this->update_.update();
  this->answer_(RUNNING);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  this->update_.begin_client_check(1);  // no update: nothing to ask
  EXPECT_FALSE(client_check_pending(this->update_));
  this->update_.set_source_url("http://example.invalid/beta/manifest.json");
  this->update_.begin_client_check(1);
  EXPECT_TRUE(client_check_pending(this->update_));
  this->answer_("2099.1.0");
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// A client that cannot check is the first to show the result: its connect starts the device's own check, unless the
// boot wait is still running, which downloads at its last attempt
TEST_F(HttpRequestUpdateClientCheckTest, PlainClientConnectStartsTheCheck) {
  this->connect_(false);
  start_initial_check(this->update_);
  this->update_.begin_client_check(0);
  EXPECT_EQ(this->http_.fetches, 0);
  initial_check(this->update_, 1);
  EXPECT_EQ(this->http_.fetches, 1);
  this->run_scheduler_();  // no body: the state stays unknown
  this->update_.begin_client_check(0);
  EXPECT_EQ(this->http_.fetches, 2);
}
#endif

// An answer can hold back an update, so on this build's plaintext connections the hello's feature bit counts only
// when an esphome OTA without a password or key already accepts any firmware
TEST_F(HttpRequestUpdateClientCheckTest, HelloFeatureOnAPlaintextConnection) {
  auto *client = this->connect_(false);
  api::testing::APITestPeer::hello(*client, api::CLIENT_FEATURE_UPDATE_CHECKS);
  this->update_.update();
#ifdef USE_UPDATE_CLIENT_CHECK_PLAINTEXT
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
#else
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
#endif
}

// A checker that leaves while a check waits moves the ones behind it up, so the timeout asks from the first again
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutAfterACheckerLeftAsksTheRest) {
  this->connect_();
  this->connect_();
  this->update_.update();
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  api::testing::APITestPeer::remove(*this->server_, 0);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
}

// A client ahead of the asked checker that becomes one moves it back, so the timeout asks from the first again
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutAfterAnEarlierClientBecameACheckerAsksIt) {
  auto *first = this->connect_(false);
  this->connect_();
  this->update_.update();
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  this->server_->set_update_checker(first, true);  // its hello came after the other's
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->received_(1).first, 0);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
}

// The client's answer is applied as the device's own download would be
TEST_F(HttpRequestUpdateClientCheckTest, AnswerApplied) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0", "notes");
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  const auto &info = this->update_.update_info;
  EXPECT_EQ(info.latest_version, "2099.1.0");
  EXPECT_EQ(info.title, "Firmware");
  EXPECT_EQ(info.firmware_url, "http://example.invalid/firmware/fw.bin");
  EXPECT_TRUE(info.md5.empty());
  EXPECT_EQ(info.release_url, "https://example.invalid/release");
  EXPECT_FALSE(info.has_progress);
#ifdef ESPHOME_PROJECT_VERSION
  EXPECT_EQ(info.current_version, ESPHOME_PROJECT_VERSION);
#else
  EXPECT_EQ(info.current_version, ESPHOME_VERSION);
#endif
#ifdef USE_UPDATE_SUMMARY
  EXPECT_EQ(info.summary, "notes");
#else
  EXPECT_TRUE(info.summary.empty());  // nothing on the device reads them
#endif
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
}

// A client that does not check reads the notes from the device, so the answer keeps them
TEST_F(HttpRequestUpdateClientCheckTest, AnswerKeepsNotesForAClientThatDoesNotCheck) {
  this->connect_();
  this->connect_(false);
  this->update_.update();
  this->answer_("2099.1.0", "notes");
  EXPECT_EQ(this->update_.update_info.summary, "notes");
}

// An empty answer is a check the client could not do: the device downloads on the next loop
TEST_F(HttpRequestUpdateClientCheckTest, EmptyAnswerDownloads) {
  this->connect_();
  this->update_.update();
  this->answer_("");
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_EQ(this->http_.fetches, 0);
  this->run_scheduler_();  // runs the scheduled fallback itself
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// An install that starts before the download an empty answer scheduled stops it; the install fetches the manifest
TEST_F(HttpRequestUpdateClientCheckTest, EmptyAnswerThenInstallDoesNotDownload) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->answer_("");
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// Without an answer the next checker not asked yet is asked; once all were asked, the device downloads
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutAsksTheNextChecker) {
  this->connect_();
  this->connect_();
  this->update_.update();
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->received_(0).first, 0);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
}

// With one checker the timeout downloads, and the late answer is ignored
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutDownloads) {
  this->connect_();
  this->update_.update();
  EXPECT_TRUE(cancel_client_check(this->update_));
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
  this->run_scheduler_();
  this->answer_("2099.1.0");
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
}

// A checker that closes leaves the check to the timeout; the device downloads nothing at once
TEST_F(HttpRequestUpdateClientCheckTest, DisconnectAloneDoesNotDownload) {
  this->connect_();
  this->update_.update();
  api::testing::APITestPeer::remove(*this->server_, 0);
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_TRUE(client_check_pending(this->update_));
}

// An answer with no check waiting, or a second answer, changes nothing
TEST_F(HttpRequestUpdateClientCheckTest, UnaskedAnswerIgnored) {
  this->connect_();
  this->answer_("2099.1.0");
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  this->update_.update();
  this->answer_("2099.1.0");
  this->answer_("2099.2.0");
  EXPECT_EQ(this->update_.update_info.latest_version, "2099.1.0");
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
}

// An answer is for the manifest the client was asked about; after set_source_url it is ignored
TEST_F(HttpRequestUpdateClientCheckTest, AnswerIgnoredAfterTheUrlChanged) {
  this->connect_();
  this->update_.update();
  this->update_.set_source_url("http://example.invalid/beta/manifest.json");
  this->answer_("2099.1.0");
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  EXPECT_FALSE(client_check_pending(this->update_));
}

// An internal entity's answer could not reach it, so it downloads itself
TEST_F(HttpRequestUpdateClientCheckTest, InternalEntityDownloads) {
  this->connect_();
  this->update_.set_internal(true);
  this->update_.update();
  EXPECT_EQ(this->http_.fetches, 1);
  this->run_scheduler_();
  this->update_.begin_client_check(1);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// At boot the device waits for a checker until the last initial attempt, then downloads for a client that reads the
// result from the device; with no client connected nothing reads it
TEST_F(HttpRequestUpdateClientCheckTest, BootWaitsForAChecker) {
#ifndef USE_UPDATE_SUMMARY
  initial_check(this->update_, 1);
  EXPECT_EQ(this->http_.fetches, 0);
#endif
  this->connect_(false);
  initial_check(this->update_, 6);
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_FALSE(client_check_pending(this->update_));
  initial_check(this->update_, 1);
  EXPECT_EQ(this->http_.fetches, 1);
}

TEST_F(HttpRequestUpdateClientCheckTest, BootAsksAChecker) {
  this->connect_();
  initial_check(this->update_, 6);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->http_.fetches, 0);
}

// A check that only asks for the notes again, the state being known, downloads nothing without an answer
TEST_F(HttpRequestUpdateClientCheckTest, NotesOnlyTimeoutDoesNotDownload) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0");
  this->connect_();
  this->update_.begin_client_check(2);
  EXPECT_TRUE(client_check_pending(this->update_));
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);  // only the first request
  EXPECT_EQ(this->received_(0).first, 0);
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
}

// Nor does an empty answer to it: the state stays as it was
TEST_F(HttpRequestUpdateClientCheckTest, NotesOnlyEmptyAnswerDoesNotDownload) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0");
  this->update_.begin_client_check(1);
  EXPECT_TRUE(client_check_pending(this->update_));
  this->answer_("");
  EXPECT_FALSE(client_check_pending(this->update_));
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_EQ(this->update_.update_info.latest_version, "2099.1.0");
}

// A client that reads the notes from the device connects after a check dropped them: a checker brings them back
TEST_F(HttpRequestUpdateClientCheckTest, NotesBroughtBackForAClientThatDoesNotCheck) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0", "notes");
#ifndef USE_UPDATE_SUMMARY
  EXPECT_TRUE(this->update_.update_info.summary.empty());
#endif
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  this->connect_(false);
  this->update_.begin_client_check(0);  // the entity asks the checker
  auto [type, payload] = this->received_(0);
  EXPECT_EQ(type, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_NE(payload.find(WANT_SUMMARY), std::string::npos);
  this->answer_("2099.1.0", "notes");
  EXPECT_EQ(this->update_.update_info.summary, "notes");
  // With the notes kept, another such client asks nothing
  this->update_.begin_client_check(0);
  EXPECT_FALSE(client_check_pending(this->update_));
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
}

// An explicit check while a notes-only refresh waits makes it a full check, which downloads without an answer
TEST_F(HttpRequestUpdateClientCheckTest, CheckMakesANotesRefreshAFullCheck) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0");
  this->connect_(false);
  this->update_.begin_client_check(0);
  EXPECT_TRUE(client_check_pending(this->update_));
  this->update_.check();
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
}

// During the initial check's wait, the poller's first run or component.update asks a connected checker
TEST_F(HttpRequestUpdateClientCheckTest, UpdateDuringTheBootWaitAsksAChecker) {
  start_initial_check(this->update_);
  this->connect_();
  this->update_.update();
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
}

// Removing any client can swap a checker into its slot, so the timeout asks from the first checker again
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutAfterAPlainClientLeftAsksTheRest) {
  this->connect_(false);
  this->connect_();  // A
  this->connect_();  // B
  this->update_.update();
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  api::testing::APITestPeer::remove(*this->server_, 0);  // B takes the plain client's slot, before A
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(2).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->http_.fetches, 0);
}

// That refresh only asks for the notes: without an answer the device downloads nothing
TEST_F(HttpRequestUpdateClientCheckTest, NotesRefreshTimeoutDoesNotDownload) {
  this->connect_();
  this->update_.update();
  this->answer_("2099.1.0");
  this->connect_(false);
  this->update_.begin_client_check(0);
  EXPECT_TRUE(client_check_pending(this->update_));
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
}

// An answer that arrives once an install started is dropped, so it cannot undo the install
TEST_F(HttpRequestUpdateClientCheckTest, AnswerDuringInstallDiscarded) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  this->answer_("2099.1.0");
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_INSTALLING);
  EXPECT_TRUE(this->update_.update_info.has_progress);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// The poller's first run, seconds after boot, leaves the first check to the initial check; check() does not wait
TEST_F(HttpRequestUpdateClientCheckTest, PollerWaitsForTheInitialCheck) {
  this->connect_(false);
  start_initial_check(this->update_);
  this->update_.update();
  EXPECT_EQ(this->http_.fetches, 0);
  this->update_.check();
  EXPECT_EQ(this->http_.fetches, 1);
  this->run_scheduler_();
  this->update_.update();  // the explicit check ended the wait
  EXPECT_EQ(this->http_.fetches, 2);
}

// A plain client leaving the last slot moves no checker, so the timeout asks the next one
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutAfterTheLastPlainClientLeftAsksTheNext) {
  this->connect_();  // A
  this->connect_();  // B
  this->connect_(false);
  this->update_.update();
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  api::testing::APITestPeer::remove(*this->server_, 2);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->received_(0).first, 0);
}

// The device's own download after a failed check keeps the notes: the client dropped its copy with that check
TEST_F(HttpRequestUpdateClientCheckTest, DownloadAfterAFailedCheckKeepsTheNotes) {
  this->connect_();
  this->update_.update();
  this->http_.body = manifest(std::string(R"({"chipFamily":")") + ESPHOME_VARIANT +
                              R"(","ota":{"path":"fw.bin","md5":"ff","summary":"notes"}})");
  this->answer_("");
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_EQ(this->update_.update_info.summary, "notes");
}

// Without automatic checks a reconnected client could not get the notes back, so a check asks for and keeps them
TEST_F(HttpRequestUpdateClientCheckTest, NeverUpdatedEntityKeepsTheNotes) {
  this->update_.set_update_interval(SCHEDULER_DONT_RUN);
  this->connect_();
  this->update_.check();
  EXPECT_NE(this->received_(0).second.find(WANT_SUMMARY), std::string::npos);
  this->answer_("2099.1.0", "notes");
  EXPECT_EQ(this->update_.update_info.summary, "notes");
}

// The order of checkers restarts once per check, so checkers that keep moving cannot hold a check open
TEST_F(HttpRequestUpdateClientCheckTest, OrderRestartsOncePerCheck) {
  this->connect_();  // A
  this->connect_();  // B
  this->update_.update();
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  api::testing::APITestPeer::move_update_checkers(*this->server_);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);  // restarted: A again
  api::testing::APITestPeer::move_update_checkers(*this->server_);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);  // no second restart: B
  api::testing::APITestPeer::move_update_checkers(*this->server_);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 1);
}

// A timeout once an install started neither asks on nor downloads
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutDuringInstallDoesNothing) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  client_check_timed_out(this->update_);
  EXPECT_FALSE(client_check_pending(this->update_));
  EXPECT_EQ(this->http_.fetches, 0);
}

// An install from a client's answer tells the listeners first, then fetches the manifest on the device, then flashes
// from that manifest, telling the listeners it started only once
TEST_F(HttpRequestUpdateClientCheckTest, InstallFetchesTheManifestFirst) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  ota_parent.set_parent(&this->http_);
  this->update_.update();
  this->answer_("2099.1.0");
  auto &ota = ota_parent_states();
  this->http_.body = manifest(host_build("fw.bin", "ff"));
  this->update_.perform(false);
  EXPECT_EQ(ota.states, std::vector<ota::OTAState>{ota::OTA_STARTED});
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_INSTALLING);
  this->http_.body.clear();  // the firmware download fails, which ends the flash
  this->http_.loop();
  EXPECT_EQ(this->http_.fetches, 1);  // the flash waits until the request queue is done
  this->run_scheduler_();
  EXPECT_EQ(this->update_.update_info.firmware_url, "http://example.invalid/firmware/fw.bin");
  EXPECT_EQ(this->http_.fetches, 2);
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  ota_parent.set_parent(nullptr);
}

// A failed manifest fetch ends the install: the listeners resume and nothing is flashed
TEST_F(HttpRequestUpdateClientCheckTest, InstallFetchFailureAborts) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->answer_("2099.1.0");
  auto &ota = ota_parent_states();
  this->update_.perform(false);
  this->run_scheduler_();
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  EXPECT_EQ(ota.errors.back(), ota::OTA_RESPONSE_ERROR_UNKNOWN);  // a failure code for on_error
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_TRUE(this->update_.status_has_error());
}

// A manifest without a newer version ends the install with OTA_ERROR and shows the device's real state
TEST_F(HttpRequestUpdateClientCheckTest, InstallWithNothingNewerShowsTheRealState) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->answer_("2099.1.0");
  auto &ota = ota_parent_states();
#ifdef ESPHOME_PROJECT_VERSION
  this->http_.body = manifest(host_build("fw.bin", "ff"), ESPHOME_PROJECT_VERSION);
#else
  this->http_.body = manifest(host_build("fw.bin", "ff"), ESPHOME_VERSION);
#endif
  this->update_.perform(false);
  this->run_scheduler_();
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));  // every listener resumes
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_EQ(this->http_.fetches, 1);
}

// A forced install from a known state whose fetch fails goes back to that state, not to an available update
TEST_F(HttpRequestUpdateClientCheckTest, FailedForcedInstallKeepsTheStateItStartedFrom) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
#ifdef ESPHOME_PROJECT_VERSION
  this->answer_(ESPHOME_PROJECT_VERSION);
#else
  this->answer_(ESPHOME_VERSION);
#endif
  ASSERT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  this->update_.perform(true);
  this->run_scheduler_();
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_TRUE(this->update_.status_has_error());
}

// Once the install's own manifest fetch succeeded, a failed flash shows what that manifest offers
TEST_F(HttpRequestUpdateClientCheckTest, FailedFlashShowsTheFetchedManifestsState) {
#ifdef ESPHOME_PROJECT_VERSION
  const char *current = ESPHOME_PROJECT_VERSION;
#else
  const char *current = ESPHOME_VERSION;
#endif
  const struct {
    const char *checked;
    const char *fetched;
    update::UpdateState state;
  } cases[] = {
      {current, "2099.1.0", update::UPDATE_STATE_AVAILABLE},
      {"2099.1.0", current, update::UPDATE_STATE_NO_UPDATE},
  };
  this->update_.set_ota_parent(&ota_parent);
  ota_parent.set_parent(&this->http_);
  this->connect_();
  for (const auto &c : cases) {
    this->update_.update();
    this->answer_(c.checked);
    this->http_.body = manifest(host_build("fw.bin", "ff"), c.fetched);
    this->update_.perform(true);
    this->http_.body.clear();  // the firmware download fails
    this->run_scheduler_();
    this->update_.on_ota_global_state(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UPDATE_END, &ota_parent);
    EXPECT_EQ(this->update_.update_info.latest_version, c.fetched);
    EXPECT_EQ(this->update_.state, c.state) << c.fetched;
  }
  ota_parent.set_parent(nullptr);
}

// A forced install from no update whose flash fails shows no update again, not an update that is not there
TEST_F(HttpRequestUpdateClientCheckTest, FailedFlashKeepsTheStateItStartedFrom) {
  this->update_.set_ota_parent(&ota_parent);
  this->connect_();
  this->update_.update();
#ifdef ESPHOME_PROJECT_VERSION
  this->answer_(ESPHOME_PROJECT_VERSION);
#else
  this->answer_(ESPHOME_VERSION);
#endif
  ASSERT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  this->update_.perform(true);
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  this->update_.on_ota_global_state(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UPDATE_END, &ota_parent);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  EXPECT_TRUE(this->update_.status_has_error());
}

// An OTA error ends only an install of this entity; one sharing the OTA component that is not installing keeps its
// state
TEST_F(HttpRequestUpdateClientCheckTest, OtaErrorIgnoredWhenNotInstalling) {
  this->update_.set_ota_parent(&ota_parent);
  this->update_.on_ota_global_state(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UNKNOWN, &ota_parent);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_FALSE(this->update_.status_has_error());
}

// A check that ends while an install runs does not overwrite the install's state
TEST_F(HttpRequestUpdateClientCheckTest, CheckResultDuringInstallIgnored) {
  this->update_.set_ota_parent(&ota_parent);
  this->update_.on_ota_global_state(ota::OTA_IN_PROGRESS, 10.0f, 0, &ota_parent);
  apply_check(this->update_, "2099.1.0", "");
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_INSTALLING);
}

// A flash begun by begin_flash() whose URL was rejected still ends the update for the listeners
TEST_F(HttpRequestUpdateClientCheckTest, RejectedUrlEndsABegunFlash) {
  auto &ota = ota_parent_states();
  ota_parent.set_url("http://");
  ota_parent.begin_flash();
  ota_parent.flash();
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
  EXPECT_EQ(ota.errors.back(), OTA_BAD_URL);
}

// Two entities on one OTA component: while the first install's fetch runs, a second install does not start, so the
// listeners hear OTA_STARTED once
TEST_F(HttpRequestUpdateClientCheckTest, SecondInstallOnTheSameOtaRefused) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->answer_("2099.1.0");
  HttpRequestUpdate other;
  other.set_ota_parent(&ota_parent);
  auto &ota = ota_parent_states();
  this->update_.perform(false);  // its fetch fails, but ends on the next loop
  other.perform(true);
  EXPECT_EQ(ota.states, std::vector<ota::OTAState>{ota::OTA_STARTED});
  EXPECT_EQ(other.state, update::UPDATE_STATE_UNKNOWN);
  EXPECT_TRUE(other.status_has_error());
  this->run_scheduler_();
  EXPECT_EQ(ota.states, (std::vector<ota::OTAState>{ota::OTA_STARTED, ota::OTA_ERROR}));
}

// An install that an OTA_STARTED listener begins is refused, not begun inside the first one
TEST_F(HttpRequestUpdateClientCheckTest, InstallFromAnOtaStartedListenerRefused) {
  this->connect_();
  this->update_.set_ota_parent(&ota_parent);
  this->update_.update();
  this->answer_("2099.1.0");
  HttpRequestUpdate other;
  other.set_ota_parent(&ota_parent);
  auto &ota = ota_parent_states();
  ota.perform_on_start = &other;
  this->update_.perform(false);
  ota.perform_on_start = nullptr;
  EXPECT_EQ(ota.states, std::vector<ota::OTAState>{ota::OTA_STARTED});
  EXPECT_TRUE(other.status_has_error());
  this->run_scheduler_();
}

// With update_interval: never a new checker triggers no check
TEST_F(HttpRequestUpdateClientCheckTest, NoCheckForANewCheckerWhenNeverUpdated) {
  this->update_.set_update_interval(SCHEDULER_DONT_RUN);
  this->connect_();
  this->update_.begin_client_check(1);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// A new checker is asked about an entity not checked since boot or with an update available
TEST_F(HttpRequestUpdateClientCheckTest, NewCheckerAskedUntilChecked) {
  this->connect_();
  this->update_.begin_client_check(1);
  EXPECT_TRUE(client_check_pending(this->update_));
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  this->update_.begin_client_check(1);  // already waiting
  EXPECT_EQ(this->received_(0).first, 0);
  this->answer_("2099.1.0");
  this->update_.begin_client_check(1);  // an update is available: the checker gets its notes back
  EXPECT_TRUE(client_check_pending(this->update_));
#ifdef ESPHOME_PROJECT_VERSION
  this->answer_(ESPHOME_PROJECT_VERSION);
#else
  this->answer_(ESPHOME_VERSION);
#endif
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_NO_UPDATE);
  this->update_.begin_client_check(1);
  EXPECT_FALSE(client_check_pending(this->update_));
}

// The request to a new checker is retried like any other when its send buffer is full
TEST_F(HttpRequestUpdateClientCheckTest, NewBusyCheckerIsRetried) {
  auto *busy = this->connect_(true, false);
  this->update_.begin_client_check(1);
  EXPECT_TRUE(client_check_pending(this->update_));
  api::testing::APITestPeer::start(*busy);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(0).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->http_.fetches, 0);
}

// An answer to an earlier request, such as a late one from a checker that timed out, is ignored
TEST_F(HttpRequestUpdateClientCheckTest, AnswerToAnEarlierRequestIgnored) {
  this->connect_();
  this->connect_();
  this->update_.update();
  const uint32_t first = latest_request(this->update_);
  client_check_timed_out(this->update_);  // the second checker is asked
  this->answer_("", "", static_cast<int>(first));
  EXPECT_TRUE(client_check_pending(this->update_));
  this->answer_("2099.1.0");
  EXPECT_EQ(this->update_.update_info.latest_version, "2099.1.0");
  this->run_scheduler_();
  EXPECT_EQ(this->http_.fetches, 0);
}

// A busy checker is not retried once the order of checkers changed: the order starts again from the first
TEST_F(HttpRequestUpdateClientCheckTest, BusyCheckerMovedIsAskedFromTheStart) {
  this->connect_(false);
  this->connect_();                       // A
  auto *b = this->connect_(true, false);  // B, busy
  this->update_.update();
  EXPECT_EQ(this->received_(1).first, UPDATE_CHECK_REQUEST_TYPE);
  client_check_timed_out(this->update_);                 // B's send fails
  api::testing::APITestPeer::remove(*this->server_, 0);  // B takes the plain client's slot, before A
  api::testing::APITestPeer::start(*b);
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->received_(2).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->received_(1).first, 0);
  EXPECT_EQ(this->http_.fetches, 0);
}
#endif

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

#ifdef USE_UPDATE_CLIENT_CHECK
// With client checks the retry waits for a client whatever the interval, so the first poll moves behind it too
TEST_F(HttpRequestUpdateTest, ShortIntervalFirstPollWaitsBehindTheBootRetry) {
  constexpr uint32_t interval = 30 * 1000;
  HttpRequestUpdate update;
  arm_like_call_setup(update, interval);
  arm_boot_check(update);
  EXPECT_EQ(first_poll_in(update, App.get_loop_component_start_time()), interval);
  cancel_boot_retry(update);
}
#else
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
#endif

}  // namespace esphome::http_request::testing
