#ifdef USE_HOST
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "esphome/components/md5/md5.h"
#include "esphome/core/application.h"

namespace esphome::http_request::testing {
void record_reboot();
}  // namespace esphome::http_request::testing

// Compile flash() with allow_delta in this translation unit against a scripted OTA backend, under other names so
// neither clashes with the real ones, and with a reboot that returns to the test. The define stays local: the update
// platform's delta code reads ESP32 partitions.
#ifndef USE_OTA_DELTA
#define OTA_DELTA_TEST_DEFINE
#define USE_OTA_DELTA
#endif
#define OtaHttpRequestComponent DeltaTestOtaHttpRequest
#define HostOTABackend DeltaTestOTABackend
#define make_ota_backend make_delta_test_ota_backend
#define safe_reboot() feed_wdt(), ::esphome::http_request::testing::record_reboot()
// NOLINTNEXTLINE(bugprone-suspicious-include): exercise the production flash() with the backend below.
#include "esphome/components/http_request/ota/ota_http_request.cpp"
#undef safe_reboot
#undef make_ota_backend
#undef HostOTABackend
#undef OtaHttpRequestComponent
#ifdef OTA_DELTA_TEST_DEFINE
#undef USE_OTA_DELTA
#endif

#include "body_container.h"

namespace esphome::http_request::testing {

// One begin() to end() of the backend
struct BackendSession {
  ota::OTAType type;
  std::string md5;  // what set_update_md5() was given
  bool ended{false};
};

// What the backend saw, and what its end() returns, one entry per session
struct BackendScript {
  std::vector<uint8_t> end_results;
  std::vector<BackendSession> sessions;
};
BackendScript backend_script;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
int reboots = 0;               // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void record_reboot() { reboots++; }

}  // namespace esphome::http_request::testing

namespace esphome::ota {

using http_request::testing::backend_script;

std::unique_ptr<DeltaTestOTABackend> make_delta_test_ota_backend() { return make_unique<DeltaTestOTABackend>(); }

OTAResponseTypes DeltaTestOTABackend::begin(size_t image_size, OTAType ota_type) {
  backend_script.sessions.push_back({ota_type});
  return OTA_RESPONSE_OK;
}
void DeltaTestOTABackend::set_update_md5(const char *md5) { backend_script.sessions.back().md5 = md5; }
OTAResponseTypes DeltaTestOTABackend::write(uint8_t *data, size_t len) { return OTA_RESPONSE_OK; }
OTAResponseTypes DeltaTestOTABackend::end() {
  backend_script.sessions.back().ended = true;
  // A session the case did not expect succeeds, so the test reports the extra download instead of stopping
  const size_t index = backend_script.sessions.size() - 1;
  return index < backend_script.end_results.size() ? static_cast<OTAResponseTypes>(backend_script.end_results[index])
                                                   : OTA_RESPONSE_OK;
}
void DeltaTestOTABackend::abort() {}

}  // namespace esphome::ota

namespace esphome::http_request::testing {

namespace {

constexpr char FULL_URL[] = "http://example.invalid/fw.bin";
constexpr char DELTA_URL[] = "http://example.invalid/fw.delta.bin";

std::string md5_hex(const std::string &body) {
  md5::MD5Digest digest;
  digest.init();
  digest.add(reinterpret_cast<const uint8_t *>(body.data()), body.size());
  digest.calculate();
  char hex[33];
  digest.get_hex(hex);
  return hex;
}

// Serves a body per URL and records the URLs asked for
class FirmwareServer : public HttpRequestComponent {
 public:
  std::map<std::string, std::string> bodies;
  std::vector<std::string> requested;

 protected:
  std::shared_ptr<HttpContainer> perform(const char *url, const char *method, const std::string &request_body,
                                         const std::vector<Header> &request_headers,
                                         const std::vector<std::string> &lower_case_collect_headers,
                                         uint32_t timeout_ms) override {
    this->requested.emplace_back(url);
    auto container = std::make_shared<BodyContainer>();
    container->status_code = 200;
    container->body = this->bodies.at(url);
    container->content_length = container->body.size();
    return container;
  }
};

// The states the listeners hear from one OTA component, without the progress updates
struct FlashStates : ota::OTAGlobalStateListener {
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *component) override {
    if (component == this->watched && state != ota::OTA_IN_PROGRESS) {
      this->states.push_back(state);
      this->errors.push_back(error);
    }
  }
  const ota::OTAComponent *watched{nullptr};
  std::vector<ota::OTAState> states;
  std::vector<uint8_t> errors;
};
FlashStates &flash_states(const ota::OTAComponent *watched) {
  static FlashStates recorder;
  static const bool REGISTERED = (ota::get_global_ota_callback()->add_global_state_listener(&recorder), true);
  (void) REGISTERED;
  recorder.watched = watched;
  recorder.states.clear();
  recorder.errors.clear();
  return recorder;
}

}  // namespace

// flash() with a patch: a patch the backend could not apply falls back to the full image, a refusal of the rebuilt
// image does not, and the backend always checks the rebuilt image against the full image's MD5
TEST(HttpRequestOtaDelta, FullImageOnlyAfterAPatchFailure) {
  const std::string patch(300, 'p');
  const std::string full(600, 'f');
  const std::string full_md5 = md5_hex(full);
  const struct {
    std::vector<uint8_t> end_results;
    std::vector<std::string> requested;
    std::vector<ota::OTAType> types;
    std::vector<ota::OTAState> states;
    uint8_t error;
    int reboots;
    std::string md5_computed;
  } cases[] = {
      {{ota::OTA_RESPONSE_ERROR_DELTA_PATCH, ota::OTA_RESPONSE_OK},
       {DELTA_URL, FULL_URL},
       {ota::OTA_TYPE_UPDATE_APP_DELTA, ota::OTA_TYPE_UPDATE_APP},
       {ota::OTA_STARTED, ota::OTA_COMPLETED},
       ota::OTA_RESPONSE_OK,
       1,
       full_md5},
      {{ota::OTA_RESPONSE_ERROR_VERSION_DOWNGRADE},
       {DELTA_URL},
       {ota::OTA_TYPE_UPDATE_APP_DELTA},
       {ota::OTA_STARTED, ota::OTA_ERROR},
       ota::OTA_RESPONSE_ERROR_VERSION_DOWNGRADE,
       0,
       ""},
      {{ota::OTA_RESPONSE_ERROR_SIGNATURE_INVALID},
       {DELTA_URL},
       {ota::OTA_TYPE_UPDATE_APP_DELTA},
       {ota::OTA_STARTED, ota::OTA_ERROR},
       ota::OTA_RESPONSE_ERROR_SIGNATURE_INVALID,
       0,
       ""},
      {{ota::OTA_RESPONSE_OK},
       {DELTA_URL},
       {ota::OTA_TYPE_UPDATE_APP_DELTA},
       {ota::OTA_STARTED, ota::OTA_COMPLETED},
       ota::OTA_RESPONSE_OK,
       1,
       full_md5},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(static_cast<int>(c.end_results.front()));
    FirmwareServer server;
    server.bodies = {{DELTA_URL, patch}, {FULL_URL, full}};
    DeltaTestOtaHttpRequest ota;
    ota.set_parent(&server);
    ota.set_url(FULL_URL);
    ota.set_md5(full_md5);
    backend_script = {c.end_results, {}};
    reboots = 0;
    auto &heard = flash_states(&ota);

    ota.flash(DELTA_URL, md5_hex(patch));

    EXPECT_EQ(server.requested, c.requested);
    std::vector<ota::OTAType> types;
    for (const auto &session : backend_script.sessions) {
      types.push_back(session.type);
      EXPECT_TRUE(session.ended);        // the patch download passed its own MD5 check
      EXPECT_EQ(session.md5, full_md5);  // the rebuilt image is checked against the full image
    }
    EXPECT_EQ(types, c.types);
    EXPECT_EQ(heard.states, c.states);
    EXPECT_EQ(heard.errors.back(), c.error);
    EXPECT_EQ(reboots, c.reboots);
    EXPECT_EQ(ota.md5_computed(), c.md5_computed);
    heard.watched = nullptr;
  }
}

}  // namespace esphome::http_request::testing
#endif  // USE_HOST
