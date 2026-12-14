#include <gtest/gtest.h>

#include <memory>
#include <string>

#include "esphome/components/http_request/update/http_request_update.h"
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif
#ifdef USE_UPDATE_CLIENT_CHECK
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <vector>

#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_pb2.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/application.h"
#include "esphome/core/version.h"

namespace esphome::api::testing {

// Friend of APIServer and APIConnection: connects clients to a server without the hello exchange
class UpdateClientCheckPeer {
 public:
  // A client over loopback TCP whose far end is peer_fd. A client that was not started cannot send.
  static APIConnection *connect(APIServer &server, int &peer_fd, bool started, bool checker, uint8_t minor = 22) {
    peer_fd = -1;
    int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(addr);
    if (listen_fd < 0 || ::bind(listen_fd, reinterpret_cast<sockaddr *>(&addr), len) != 0 ||
        ::listen(listen_fd, 1) != 0 || ::getsockname(listen_fd, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
      ADD_FAILURE() << "listen failed";
      return nullptr;
    }
    peer_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (peer_fd < 0 || ::connect(peer_fd, reinterpret_cast<sockaddr *>(&addr), len) != 0) {
      ADD_FAILURE() << "connect failed";
      ::close(listen_fd);
      return nullptr;
    }
    int fd = ::accept(listen_fd, nullptr, nullptr);
    ::close(listen_fd);
    auto conn = std::make_unique<APIConnection>(std::make_unique<socket::Socket>(fd), &server);
    if (started)
      conn->start();
    conn->client_api_version_major_ = 1;
    conn->client_api_version_minor_ = minor;
    if (checker)
      conn->on_subscribe_update_checks_request();
    auto *raw = conn.get();
    server.clients_[server.api_connection_count_++] = std::move(conn);
    return raw;
  }
};

}  // namespace esphome::api::testing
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
#ifdef USE_API
  // begin_check_ asks the API server whether a client still needs the summary; this one has no clients
  void SetUp() override { this->server_ = std::make_unique<api::APIServer>(); }
  void TearDown() override {
    this->server_.reset();
    api::global_api_server = nullptr;
  }
  std::unique_ptr<api::APIServer> server_;
#endif
  static void begin_check(HttpRequestUpdate &update, TaskResult &result) { update.begin_check_(&result); }
  static void end_check(HttpRequestUpdate &update, TaskResult &result) { update.end_check_(&result); }
  // Applies a finished check offering latest_version with the given release notes
  static void apply_check(HttpRequestUpdate &update, const char *latest_version, const std::string &summary,
                          bool summary_dropped = false) {
    auto *result = new TaskResult();
    result->info.current_version = "1.0.0";
    result->info.latest_version = latest_version;
    result->info.summary = summary;
    result->summary_dropped = summary_dropped;
    update.apply_check_(result);
  }
#ifdef USE_UPDATE_CLIENT_CHECK
  static api::APIConnection *client_checker(HttpRequestUpdate &update) { return update.client_checker_; }
  // True if a client check was waiting for its timeout, which this cancels
  static bool cancel_client_check(HttpRequestUpdate &update) {
    return update.cancel_timeout(HttpRequestUpdate::CLIENT_CHECK_ID);
  }
  // What the timeout runs
  static void client_check_timed_out(HttpRequestUpdate &update) { update.fetch_without_client_(); }
#endif
};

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

// The API sends this URL so the client reads the release notes from the manifest the device checks.
TEST(HttpRequestUpdateSourceUrl, ManifestUrlFollowsTheSourceUrl) {
  HttpRequestUpdate update;
  const update::UpdateEntity &entity = update;
  update.set_source_url_static(LITERAL);
  EXPECT_EQ(entity.get_manifest_url(), LITERAL);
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

// A check keeps the release notes only when something on the device reads them
TEST_F(HttpRequestUpdateTest, SummaryKeptOnlyWhenSomethingReadsIt) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  TaskResult result;
  begin_check(update, result);
#ifdef USE_UPDATE_SUMMARY
  EXPECT_TRUE(result.keep_summary);  // MQTT or on_update_available reads it
#else
  EXPECT_FALSE(result.keep_summary);  // no API client older than 1.21 is connected
#endif
  end_check(update, result);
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

// A check that drops the notes frees the buffer an earlier check kept them in
TEST_F(HttpRequestUpdateTest, DroppedNotesFreeTheEarlierBuffer) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  apply_check(update, "1.1.0", std::string(679, 'n'));
  const char *kept = update.update_info.summary.data();
  apply_check(update, "1.1.0", "", true);
  EXPECT_TRUE(update.update_info.summary.empty());
  EXPECT_LT(update.update_info.summary.capacity(), 679u);
  expect_freed(kept);
}

// A client older than 1.21 brings the notes back with a new check only when one dropped them, not when the
// manifest has none
TEST_F(HttpRequestUpdateTest, SummaryDroppedOnlyWhenACheckDroppedNotes) {
  HttpRequestUpdate update;
  update.set_source_url_static(LITERAL);
  const update::UpdateEntity &entity = update;
  apply_check(update, "1.1.0", "notes");
  EXPECT_FALSE(entity.summary_dropped());
  apply_check(update, "1.1.0", "", true);
  EXPECT_TRUE(entity.summary_dropped());
  apply_check(update, "1.1.0", "");  // the manifest has no notes
  EXPECT_FALSE(entity.summary_dropped());
  apply_check(update, "1.0.0", "", true);  // up to date
  EXPECT_FALSE(entity.summary_dropped());
}

#ifdef USE_UPDATE_CLIENT_CHECK
// Counts the device's own manifest downloads, each of which fails
class ManifestFetchCounter : public HttpRequestComponent {
 public:
  int fetches{0};

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override {
    this->fetches++;
    return nullptr;
  }
};

constexpr uint16_t UPDATE_CHECK_REQUEST_TYPE = 166;

class HttpRequestUpdateClientCheckTest : public HttpRequestUpdateTest {
 protected:
  void SetUp() override {
    HttpRequestUpdateTest::SetUp();
    this->update_.set_source_url_static("http://example.invalid/firmware/manifest.json");
    this->update_.set_request_parent(&this->http_);
  }
  void TearDown() override {
    cancel_client_check(this->update_);
    run_scheduler();
    for (int fd : this->peer_fds_)
      ::close(fd);
    HttpRequestUpdateTest::TearDown();
  }

  // A connected client; one that is not started fails every send
  api::APIConnection *connect(bool checker, bool started = true, uint8_t minor = 22) {
    int fd;
    auto *conn = api::testing::UpdateClientCheckPeer::connect(*this->server_, fd, started, checker, minor);
    if (fd >= 0)
      this->peer_fds_.push_back(fd);
    return conn;
  }

  // Runs the deferred fallback and the deferred end of a download
  static void run_scheduler() {
    for (int i = 0; i < 3; i++)
      App.scheduler.call(millis());
  }

  // Type and payload of the first frame the client at peer_fds_[index] received, or type 0 when none came
  std::pair<uint16_t, std::string> received(size_t index) {
    uint8_t buf[512];
    ssize_t got = 0;
    pollfd pfd{this->peer_fds_[index], POLLIN, 0};
    if (::poll(&pfd, 1, 200) > 0)
      got = ::recv(this->peer_fds_[index], buf, sizeof(buf), MSG_DONTWAIT);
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
    return {static_cast<uint16_t>(type), std::string(reinterpret_cast<char *>(buf + pos), size)};
  }

  void answer(api::APIConnection *client, const char *latest_version, const char *summary = "") {
    const update::ClientCheckResult result{StringRef(latest_version),
                                           StringRef("Firmware"),
                                           StringRef("firmware.ota.bin"),
                                           StringRef("0123456789abcdef"),
                                           StringRef("https://example.invalid/release"),
                                           StringRef(summary)};
    this->update_.on_client_check(client, &result);
  }

  ManifestFetchCounter http_;
  HttpRequestUpdate update_;
  std::vector<int> peer_fds_;
};

// A client that checks manifests is sent the request, and the device downloads nothing
TEST_F(HttpRequestUpdateClientCheckTest, RequestSentInsteadOfDownload) {
  auto *client = this->connect(true);
  this->update_.update();
  EXPECT_EQ(client_checker(this->update_), client);
  auto [type, payload] = this->received(0);
  EXPECT_EQ(type, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_NE(payload.find("http://example.invalid/firmware/manifest.json"), std::string::npos);
  EXPECT_NE(payload.find(ESPHOME_VARIANT), std::string::npos);
  // A check while one waits for the client neither asks again nor downloads
  this->update_.update();
  run_scheduler();
  EXPECT_EQ(this->received(0).first, 0);
  EXPECT_EQ(this->http_.fetches, 0);
  EXPECT_TRUE(cancel_client_check(this->update_));  // the timeout waits
}

// Without a client that checks manifests the device downloads the manifest as before
TEST_F(HttpRequestUpdateClientCheckTest, NoCheckerDownloads) {
  this->connect(false);
  this->update_.update();
  EXPECT_EQ(client_checker(this->update_), nullptr);
  EXPECT_EQ(this->http_.fetches, 1);
  EXPECT_EQ(this->received(0).first, 0);
}

// The request goes to the next client when one cannot take it, and to the device when none can
TEST_F(HttpRequestUpdateClientCheckTest, NextCheckerWhenASendFails) {
  this->connect(true, false);
  auto *second = this->connect(true);
  this->update_.update();
  EXPECT_EQ(client_checker(this->update_), second);
  EXPECT_EQ(this->received(1).first, UPDATE_CHECK_REQUEST_TYPE);
  EXPECT_EQ(this->http_.fetches, 0);
}

TEST_F(HttpRequestUpdateClientCheckTest, DownloadsWhenNoCheckerTakesIt) {
  this->connect(true, false);
  this->update_.update();
  EXPECT_EQ(client_checker(this->update_), nullptr);
  EXPECT_EQ(this->http_.fetches, 1);
}

// The client's answer is applied as the device's own download would be
TEST_F(HttpRequestUpdateClientCheckTest, AnswerApplied) {
  auto *client = this->connect(true);
  this->update_.update();
  this->answer(client, "2099.1.0", "notes");
  EXPECT_FALSE(cancel_client_check(this->update_));
  EXPECT_EQ(client_checker(this->update_), nullptr);
  EXPECT_EQ(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  const auto &info = this->update_.update_info;
  EXPECT_EQ(info.latest_version, "2099.1.0");
  EXPECT_EQ(info.title, "Firmware");
  EXPECT_EQ(info.firmware_url, "http://example.invalid/firmware/firmware.ota.bin");
  EXPECT_EQ(info.md5, "0123456789abcdef");
  EXPECT_EQ(info.release_url, "https://example.invalid/release");
#ifdef ESPHOME_PROJECT_VERSION
  EXPECT_EQ(info.current_version, ESPHOME_PROJECT_VERSION);
#else
  EXPECT_EQ(info.current_version, ESPHOME_VERSION);
#endif
#ifdef USE_UPDATE_SUMMARY
  EXPECT_EQ(info.summary, "notes");
#else
  // Only 1.22 clients are connected, which read the notes from the manifest
  EXPECT_TRUE(info.summary.empty());
  EXPECT_TRUE(this->update_.summary_dropped());
#endif
  run_scheduler();
  EXPECT_EQ(this->http_.fetches, 0);
}

// An older client reads the notes from the device, so the answer keeps them
TEST_F(HttpRequestUpdateClientCheckTest, AnswerKeepsNotesForAnOlderClient) {
  auto *client = this->connect(true);
  this->connect(false, true, 20);
  this->update_.update();
  this->answer(client, "2099.1.0", "notes");
  EXPECT_EQ(this->update_.update_info.summary, "notes");
  EXPECT_FALSE(this->update_.summary_dropped());
}

// A failed check, or a client that closes, leaves the check to the device
TEST_F(HttpRequestUpdateClientCheckTest, FailureDownloads) {
  auto *client = this->connect(true);
  this->update_.update();
  this->update_.on_client_check(client, nullptr);
  EXPECT_EQ(client_checker(this->update_), nullptr);
  EXPECT_EQ(this->http_.fetches, 0);  // deferred out of the API connection
  run_scheduler();
  EXPECT_EQ(this->http_.fetches, 1);
}

// The timeout leaves the check to the device and the late answer is ignored
TEST_F(HttpRequestUpdateClientCheckTest, TimeoutDownloadsAndIgnoresTheLateAnswer) {
  auto *client = this->connect(true);
  this->update_.update();
  EXPECT_TRUE(cancel_client_check(this->update_));
  client_check_timed_out(this->update_);
  EXPECT_EQ(this->http_.fetches, 1);
  run_scheduler();
  this->answer(client, "2099.1.0");
  EXPECT_NE(this->update_.state, update::UPDATE_STATE_AVAILABLE);
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
}

// An answer from a client that was not asked, or with no check waiting, changes nothing
TEST_F(HttpRequestUpdateClientCheckTest, UnknownAnswerIgnored) {
  auto *asked = this->connect(true);
  auto *other = this->connect(true);
  this->answer(asked, "2099.1.0");  // nothing waits
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  this->update_.update();
  EXPECT_EQ(client_checker(this->update_), asked);
  this->answer(other, "2099.1.0");
  this->update_.on_client_check(other, nullptr);
  EXPECT_EQ(client_checker(this->update_), asked);
  EXPECT_TRUE(this->update_.update_info.latest_version.empty());
  run_scheduler();
  EXPECT_EQ(this->http_.fetches, 0);
}
#endif

}  // namespace esphome::http_request::testing
