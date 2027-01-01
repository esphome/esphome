#include "openthread_rest.h"
#if defined(USE_ESP32) && defined(USE_OPENTHREAD_BORDER_ROUTER)

#include "esphome/components/json/json_util.h"
#include "esphome/components/openthread/openthread.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <openthread/border_agent.h>
#include <openthread/dataset.h>
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/thread.h>

#include <cstring>

namespace esphome::openthread_rest {

ESPHOME_LOG_TAG(TAG, "openthread_rest");

static constexpr const char *JSON_TYPE = "application/json";
static constexpr const char *TEXT_TYPE = "text/plain";
static constexpr int LOCK_TIMEOUT_MS = 1000;
// OpenThread's version strings are at most 128 bytes; the rest is for quotes and escapes
static constexpr size_t MAX_VERSION_SIZE = 129;
static constexpr size_t MAX_JSON_STRING = 192;

// Runs fn(instance) under the OpenThread lock, or answers 503. Copy the data out in fn and send it afterwards:
// a slow client must not hold up the Thread stack.
template<typename F> static bool read_instance(AsyncWebServerRequest *request, F &&fn) {
  {
    auto lock = openthread::InstanceLock::try_acquire(LOCK_TIMEOUT_MS);
    if (lock) {
      fn(lock.get_instance());
      return true;
    }
  }
  request->send(503);
  return false;
}

static void send_json_string(AsyncWebServerRequest *request, const char *value) {
  JsonDocument doc;
  doc.set(json::linked(value));
  char body[MAX_JSON_STRING];
  serializeJson(doc, body);
  request->send(200, JSON_TYPE, body);
}

template<size_t N> static void send_json_hex(AsyncWebServerRequest *request, const uint8_t (&data)[N]) {
  char hex[N * 2 + 1];
  format_hex_to(hex, data, N);
  send_json_string(request, hex);
}

template<size_t N> static void add_hex(JsonObject root, const char *key, const uint8_t (&data)[N]) {
  char hex[N * 2 + 1];
  root[json::linked(key)] = format_hex_to(hex, data, N);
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

static void add_dataset(JsonObject root, const otOperationalDataset &dataset) {
  // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
  const otOperationalDatasetComponents &has = dataset.mComponents;
  if (has.mIsActiveTimestampPresent) {
    JsonObject timestamp = root["activeTimestamp"].to<JsonObject>();
    timestamp["seconds"] = dataset.mActiveTimestamp.mSeconds;
    timestamp["ticks"] = dataset.mActiveTimestamp.mTicks;
    timestamp["authoritative"] = dataset.mActiveTimestamp.mAuthoritative;
  }
  if (has.mIsNetworkKeyPresent)
    add_hex(root, "networkKey", dataset.mNetworkKey.m8);
  if (has.mIsNetworkNamePresent)
    root["networkName"] = dataset.mNetworkName.m8;
  if (has.mIsExtendedPanIdPresent)
    add_hex(root, "extPanId", dataset.mExtendedPanId.m8);
  if (has.mIsMeshLocalPrefixPresent) {
    otIp6Prefix prefix{};
    memcpy(prefix.mPrefix.mFields.m8, dataset.mMeshLocalPrefix.m8, sizeof(dataset.mMeshLocalPrefix.m8));
    prefix.mLength = OT_IP6_PREFIX_BITSIZE;
    char text[OT_IP6_PREFIX_STRING_SIZE];
    otIp6PrefixToString(&prefix, text, sizeof(text));
    root["meshLocalPrefix"] = text;
  }
  if (has.mIsPanIdPresent)
    root["panId"] = dataset.mPanId;
  if (has.mIsChannelPresent)
    root["channel"] = dataset.mChannel;
  if (has.mIsPskcPresent)
    add_hex(root, "pskc", dataset.mPskc.m8);
  if (has.mIsSecurityPolicyPresent) {
    const otSecurityPolicy &from = dataset.mSecurityPolicy;
    JsonObject policy = root["securityPolicy"].to<JsonObject>();
    // Bit fields cannot bind to ArduinoJson's references, hence the casts
    policy["rotationTime"] = from.mRotationTime;
    policy["obtainNetworkKey"] = static_cast<bool>(from.mObtainNetworkKeyEnabled);
    policy["nativeCommissioning"] = static_cast<bool>(from.mNativeCommissioningEnabled);
    policy["routers"] = static_cast<bool>(from.mRoutersEnabled);
    policy["externalCommissioning"] = static_cast<bool>(from.mExternalCommissioningEnabled);
    policy["commercialCommissioning"] = static_cast<bool>(from.mCommercialCommissioningEnabled);
    policy["autonomousEnrollment"] = static_cast<bool>(from.mAutonomousEnrollmentEnabled);
    policy["networkKeyProvisioning"] = static_cast<bool>(from.mNetworkKeyProvisioningEnabled);
    policy["tobleLink"] = static_cast<bool>(from.mTobleLinkEnabled);
    policy["nonCcmRouters"] = static_cast<bool>(from.mNonCcmRoutersEnabled);
  }
  if (has.mIsChannelMaskPresent)
    root["channelMask"] = dataset.mChannelMask;
  // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
}

static void send_dataset_tlvs(AsyncWebServerRequest *request) {
  otOperationalDatasetTlvs tlvs;
  otError err;
  if (!read_instance(request, [&](otInstance *instance) { err = otDatasetGetActiveTlvs(instance, &tlvs); }))
    return;
  if (err != OT_ERROR_NONE) {
    request->send(204);
    return;
  }
  char hex[sizeof(tlvs.mTlvs) * 2 + 1];
  format_hex_to(hex, tlvs.mTlvs, tlvs.mLength);
  request->send(200, TEXT_TYPE, hex);
}

static void get_active_dataset(AsyncWebServerRequest *request) {
  char accept[128];  // a longer header gets JSON, the default
  const size_t accept_len = request->get_header_to("Accept", accept);
  if (accept_len != 0 && accept_len != SIZE_MAX && strncmp(accept, TEXT_TYPE, strlen(TEXT_TYPE)) == 0) {
    send_dataset_tlvs(request);
    return;
  }
  otOperationalDataset dataset;
  otError err;
  if (!read_instance(request, [&](otInstance *instance) { err = otDatasetGetActive(instance, &dataset); }))
    return;
  if (err != OT_ERROR_NONE) {
    request->send(204);
    return;
  }
  // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks) false positive with ArduinoJson
  auto body = json::build_json([&dataset](JsonObject root) { add_dataset(root, dataset); });
  request->send(200, JSON_TYPE, body.c_str());
}

// Always empty, as no action can be queued. Clients also probe this path: a 404 means the older API with
// PascalCase JSON keys.
static void get_actions(AsyncWebServerRequest *request) {
  request->send(200, "application/vnd.api+json",
                R"({"data":[],"meta":{"collection":{"offset":0,"limit":0,"total":0,"pending":0}}})");
}

const OpenThreadRest::Route OpenThreadRest::ROUTES[] = {
    {"/node/ba-id", get_border_agent_id},
    {"/node/ext-address", get_ext_address},
    {"/node/state", get_state},
    {"/node/coprocessor/version", get_coprocessor_version},
    {"/node/dataset/active", get_active_dataset},
    {"/api/actions", get_actions},
};

const OpenThreadRest::Route *OpenThreadRest::find_route(AsyncWebServerRequest *request) {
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
    AsyncWebServerResponse *response = request->beginResponse(method == HTTP_OPTIONS ? 204 : 405, nullptr);
    response->addHeader("Allow", "GET, OPTIONS");
    request->send(response);
    return;
  }
  find_route(request)->get(request);
}

}  // namespace esphome::openthread_rest
#endif
