#include "openthread_rest.h"
#if defined(USE_ESP32) && defined(USE_OPENTHREAD_BORDER_ROUTER)

#include "esphome/components/openthread/openthread.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <openthread/border_agent.h>
#include <openthread/dataset.h>
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/thread.h>

#include <cinttypes>
#include <cstring>

namespace esphome::openthread_rest {

ESPHOME_LOG_TAG(TAG, "openthread_rest");

static constexpr const char *JSON_TYPE = "application/json";
static constexpr const char *TEXT_TYPE = "text/plain";
static constexpr int LOCK_TIMEOUT_MS = 1000;
// OpenThread's version strings are at most 128 characters
static constexpr size_t MAX_VERSION_SIZE = 129;
// Room for the longest version string with every character escaped, plus the quotes
static constexpr size_t MAX_JSON_STRING_SIZE = (MAX_VERSION_SIZE - 1) * JSON_ESCAPE_MAX_EXPANSION + 3;
// The longest dataset JSON is 703 characters: every field, the largest numbers, a name of 16 control characters
// and a mesh local prefix of OT_IP6_PREFIX_STRING_SIZE - 1 characters
static constexpr size_t MAX_DATASET_JSON_SIZE = 704;

// Runs fn(instance) under the OpenThread lock, or answers 503. Copy the data out in fn and send it afterwards:
// a slow client must not hold up the Thread stack.
template<typename F> static bool read_instance(AsyncWebServerRequest *request, F &&fn) {
  auto lock = openthread::InstanceLock::try_acquire(LOCK_TIMEOUT_MS);
  if (!lock) {
    request->send(503);
    return false;
  }
  fn(lock.get_instance());
  return true;
}

// Writes JSON into a fixed buffer. Text that does not fit is dropped, and the buffer stays null terminated.
class JsonWriter {
 public:
  template<size_t N> explicit JsonWriter(char (&buf)[N]) : buf_(buf), size_(N) { buf[0] = '\0'; }

  // A string value, escaped
  void str(const char *value) {
    this->raw_("\"");
    if (this->pos_ < this->size_) {
      const char *escaped =
          json_escape_into_buffer({this->buf_ + this->pos_, this->size_ - this->pos_}, StringRef(value));
      this->pos_ += strlen(escaped);
    }
    this->raw_("\"");
  }
  void key(const char *name) {
    this->raw_(this->first_ ? "\"" : ",\"");
    this->first_ = false;
    this->raw_(name);
    this->raw_("\":");
  }
  // A string value that needs no escaping
  void text(const char *name, const char *value) {
    this->key(name);
    this->raw_("\"");
    this->raw_(value);
    this->raw_("\"");
  }
  void hex(const char *name, const uint8_t *data, size_t length) {
    char hex[format_hex_size(OT_NETWORK_KEY_SIZE)];
    this->text(name, format_hex_to(hex, data, length));
  }
  void num(const char *name, uint32_t value) {
    this->key(name);
    char digits[UINT32_MAX_STR_SIZE];
    uint32_to_str(digits, value);
    this->raw_(digits);
  }
  void num64(const char *name, uint64_t value) {
    this->key(name);
    this->pos_ = buf_append_printf(this->buf_, this->size_, this->pos_, "%" PRIu64, value);
  }
  void flag(const char *name, bool value) {
    this->key(name);
    this->raw_(value ? "true" : "false");
  }
  void begin_object() {
    this->raw_("{");
    this->first_ = true;
  }
  void begin_object(const char *name) {
    this->key(name);
    this->begin_object();
  }
  void end_object() {
    this->raw_("}");
    this->first_ = false;
  }

 protected:
  void raw_(const char *value) { this->pos_ = buf_append_str(this->buf_, this->size_, this->pos_, value); }

  char *buf_;
  size_t size_;
  size_t pos_{0};
  bool first_{true};
};

static void send_json_string(AsyncWebServerRequest *request, const char *value) {
  char body[MAX_JSON_STRING_SIZE];
  JsonWriter out(body);
  out.str(value);
  request->send(200, JSON_TYPE, body);
}

template<size_t N> static void send_json_hex(AsyncWebServerRequest *request, const uint8_t (&data)[N]) {
  char hex[format_hex_size(N)];
  send_json_string(request, format_hex_to(hex, data, N));
}

static void get_border_agent_id(AsyncWebServerRequest *request) {
  otBorderAgentId id;
  otError err;
  if (!read_instance(request, [&](otInstance *instance) { err = otBorderAgentGetId(instance, &id); }))
    return;
  if (err != OT_ERROR_NONE) {
    request->send(500);
    return;
  }
  send_json_hex(request, id.mId);
}

static void get_ext_address(AsyncWebServerRequest *request) {
  otExtAddress address;
  if (read_instance(request, [&](otInstance *instance) { address = *otLinkGetExtendedAddress(instance); }))
    send_json_hex(request, address.m8);
}

static void get_state(AsyncWebServerRequest *request) {
  otDeviceRole role;
  if (read_instance(request, [&](otInstance *instance) { role = otThreadGetDeviceRole(instance); }))
    send_json_string(request, otThreadDeviceRoleToString(role));
}

static void get_coprocessor_version(AsyncWebServerRequest *request) {
  char version[MAX_VERSION_SIZE];
  if (read_instance(
          request, [&](otInstance *instance) { strlcpy(version, otGetRadioVersionString(instance), sizeof(version)); }))
    send_json_string(request, version);
}

static void write_dataset(JsonWriter &out, const otOperationalDataset &dataset) {
  const otOperationalDatasetComponents &has = dataset.mComponents;
  out.begin_object();
  if (has.mIsActiveTimestampPresent) {
    out.begin_object("activeTimestamp");
    out.num64("seconds", dataset.mActiveTimestamp.mSeconds);
    out.num("ticks", dataset.mActiveTimestamp.mTicks);
    out.flag("authoritative", dataset.mActiveTimestamp.mAuthoritative);
    out.end_object();
  }
  if (has.mIsNetworkKeyPresent)
    out.hex("networkKey", dataset.mNetworkKey.m8, sizeof(dataset.mNetworkKey.m8));
  if (has.mIsNetworkNamePresent) {
    out.key("networkName");
    out.str(dataset.mNetworkName.m8);
  }
  if (has.mIsExtendedPanIdPresent)
    out.hex("extPanId", dataset.mExtendedPanId.m8, sizeof(dataset.mExtendedPanId.m8));
  if (has.mIsMeshLocalPrefixPresent) {
    otIp6Prefix prefix{};
    memcpy(prefix.mPrefix.mFields.m8, dataset.mMeshLocalPrefix.m8, sizeof(dataset.mMeshLocalPrefix.m8));
    prefix.mLength = OT_IP6_PREFIX_BITSIZE;
    char text[OT_IP6_PREFIX_STRING_SIZE];
    otIp6PrefixToString(&prefix, text, sizeof(text));
    out.text("meshLocalPrefix", text);
  }
  if (has.mIsPanIdPresent)
    out.num("panId", dataset.mPanId);
  if (has.mIsChannelPresent)
    out.num("channel", dataset.mChannel);
  if (has.mIsPskcPresent)
    out.hex("pskc", dataset.mPskc.m8, sizeof(dataset.mPskc.m8));
  if (has.mIsSecurityPolicyPresent) {
    const otSecurityPolicy &from = dataset.mSecurityPolicy;
    out.begin_object("securityPolicy");
    out.num("rotationTime", from.mRotationTime);
    out.flag("obtainNetworkKey", from.mObtainNetworkKeyEnabled);
    out.flag("nativeCommissioning", from.mNativeCommissioningEnabled);
    out.flag("routers", from.mRoutersEnabled);
    out.flag("externalCommissioning", from.mExternalCommissioningEnabled);
    out.flag("commercialCommissioning", from.mCommercialCommissioningEnabled);
    out.flag("autonomousEnrollment", from.mAutonomousEnrollmentEnabled);
    out.flag("networkKeyProvisioning", from.mNetworkKeyProvisioningEnabled);
    out.flag("tobleLink", from.mTobleLinkEnabled);
    out.flag("nonCcmRouters", from.mNonCcmRoutersEnabled);
    out.end_object();
  }
  if (has.mIsChannelMaskPresent)
    out.num("channelMask", dataset.mChannelMask);
  out.end_object();
}

// Reads the active dataset with get(), or answers 204 when there is none
template<typename T>
static bool read_active_dataset(AsyncWebServerRequest *request, otError (*get)(otInstance *, T *), T &out) {
  otError err;
  if (!read_instance(request, [&](otInstance *instance) { err = get(instance, &out); }))
    return false;
  if (err != OT_ERROR_NONE) {
    request->send(204);
    return false;
  }
  return true;
}

// The helpers below are kept apart so their buffers do not add up on the HTTP server's small stack
__attribute__((noinline)) static bool accepts_text(AsyncWebServerRequest *request) {
  char accept[128]{};  // a longer header gets JSON, the default
  return request->get_header_to("Accept", accept) != SIZE_MAX && StringRef(accept).starts_with(TEXT_TYPE);
}

__attribute__((noinline)) static void send_dataset_hex(AsyncWebServerRequest *request) {
  otOperationalDatasetTlvs tlvs;
  if (!read_active_dataset(request, otDatasetGetActiveTlvs, tlvs))
    return;
  char hex[format_hex_size(sizeof(tlvs.mTlvs))];
  format_hex_to(hex, tlvs.mTlvs, tlvs.mLength);
  request->send(200, TEXT_TYPE, hex);
}

__attribute__((noinline)) static void send_dataset_json(AsyncWebServerRequest *request) {
  otOperationalDataset dataset;
  if (!read_active_dataset(request, otDatasetGetActive, dataset))
    return;
  char body[MAX_DATASET_JSON_SIZE];
  JsonWriter out(body);
  write_dataset(out, dataset);
  request->send(200, JSON_TYPE, body);
}

static void get_active_dataset(AsyncWebServerRequest *request) {
  if (accepts_text(request)) {
    send_dataset_hex(request);
  } else {
    send_dataset_json(request);
  }
}

// Always empty, as no action can be queued. Clients also probe this path: a 404 means the older API with
// PascalCase JSON keys.
static void get_actions(AsyncWebServerRequest *request) {
  request->send(200, "application/vnd.api+json",
                R"({"data":[],"meta":{"collection":{"offset":0,"limit":0,"total":0,"pending":0}}})");
}

using get_handler_t = void (*)(AsyncWebServerRequest *request);
struct Route {
  const char *path;
  get_handler_t get;
};

static constexpr Route ROUTES[] = {
    {"/node/ba-id", get_border_agent_id},
    {"/node/ext-address", get_ext_address},
    {"/node/state", get_state},
    {"/node/coprocessor/version", get_coprocessor_version},
    {"/node/dataset/active", get_active_dataset},
    {"/api/actions", get_actions},
};

static const Route *find_route(AsyncWebServerRequest *request) {
  const StringRef url = request->encoded_url();
  for (const Route &route : ROUTES) {
    if (url == route.path)
      return &route;
  }
  return nullptr;
}

void OpenThreadRest::setup() {
  this->base_->init();
  this->base_->add_handler(this);
}

void OpenThreadRest::dump_config() {
  ESP_LOGCONFIG(TAG, "OpenThread REST API: port %u", this->base_->get_port());
#ifndef USE_WEBSERVER_AUTH
  ESP_LOGW(TAG, "Anyone on the network can read the Thread network key; set a login with 'auth:' under 'web_server:'");
#endif
}

bool OpenThreadRest::canHandle(AsyncWebServerRequest *request) const { return find_route(request) != nullptr; }

void OpenThreadRest::handleRequest(AsyncWebServerRequest *request) {
  const auto method = request->method();
  if (method != HTTP_GET) {
    httpd_resp_set_hdr(*request, "Allow", "GET, OPTIONS");
    request->send(method == HTTP_OPTIONS ? 204 : 405);
    return;
  }
  find_route(request)->get(request);
}

}  // namespace esphome::openthread_rest
#endif
