#include "esphome/core/defines.h"
#ifdef USE_OPENTHREAD
#include "openthread.h"

#include <openthread/child_supervision.h>
#include <openthread/cli.h>
#include <openthread/instance.h>
#include <openthread/ip6.h>
#include <openthread/link.h>
#include <openthread/logging.h>
#include <openthread/netdata.h>
#include <openthread/tasklet.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

ESPHOME_LOG_TAG(TAG, "openthread");

namespace esphome::openthread {

OpenThreadComponent *global_openthread_component =  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
    nullptr;                                        // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

OpenThreadComponent::OpenThreadComponent() { global_openthread_component = this; }

#ifdef USE_OPENTHREAD_RCP_UART
OpenThreadComponent::OpenThreadComponent(uint32_t rcp_baud_rate, uint8_t rcp_rx_pin, uint8_t rcp_tx_pin,
                                         GPIOPin *rcp_reset_pin)
    : rcp_baud_rate_(rcp_baud_rate), rcp_rx_pin_(rcp_rx_pin), rcp_tx_pin_(rcp_tx_pin), rcp_reset_pin_(rcp_reset_pin) {
  global_openthread_component = this;
}
#endif

void OpenThreadComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Open Thread:");
#if CONFIG_OPENTHREAD_FTD
  ESP_LOGCONFIG(TAG, "  Device Type: FTD");
#elif CONFIG_OPENTHREAD_MTD
  ESP_LOGCONFIG(TAG, "  Device Type: MTD");
  // TBD: Synchronized Sleepy End Device
  if (this->poll_period_ > 0) {
    ESP_LOGCONFIG(TAG, "  Device is configured as Sleepy End Device (SED)");
    uint32_t duration = this->poll_period_ / 1000;
    ESP_LOGCONFIG(TAG, "  Poll Period: %" PRIu32 "s", duration);
  } else {
    ESP_LOGCONFIG(TAG, "  Device is configured as Minimal End Device (MED)");
  }
#endif
  if (this->output_power_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Output power: %" PRId8 "dBm", *this->output_power_);
  }
#ifdef USE_OPENTHREAD_RCP_UART
  ESP_LOGCONFIG(TAG,
                "  Radio: External RCP\n"
                "  Transport: UART1 at %" PRIu32 " baud\n"
                "  RX Pin: GPIO%u\n"
                "  TX Pin: GPIO%u",
                this->rcp_baud_rate_, this->rcp_rx_pin_, this->rcp_tx_pin_);
  if (this->rcp_reset_pin_ != nullptr) {
    LOG_PIN("  RCP Reset Pin: ", this->rcp_reset_pin_);
  }
#else
  ESP_LOGCONFIG(TAG, "  Radio: Native 802.15.4");
#endif
#ifdef USE_OPENTHREAD_BORDER_ROUTER
  ESP_LOGCONFIG(TAG,
                "  Border Router: ENABLED\n"
                "  Backbone: %s\n"
                "  Experimental: YES",
                BACKBONE_NAME);
#endif
}

void OpenThreadComponent::on_state_changed(otChangedFlags flags, void *context) {
  if (flags & OT_CHANGED_THREAD_ROLE) {
    auto *self = static_cast<OpenThreadComponent *>(context);
    // This runs on the OpenThread task thread with the OT lock held,
    // so we can safely call otThreadGetDeviceRole directly.
    otInstance *instance = self->get_openthread_instance_();
    otDeviceRole role = otThreadGetDeviceRole(instance);
    self->connected_ = role >= OT_DEVICE_ROLE_CHILD;
#ifdef USE_OPENTHREAD_CONNECT_STATE_LISTENERS
    // The listeners are called from loop(), on the main loop
    self->enable_loop_soon_any_context();
#endif
  }
}

#ifdef USE_OPENTHREAD_CONNECT_STATE_LISTENERS
void OpenThreadComponent::deliver_connect_state_() {
  const bool connected = this->connected_;
  if (connected != this->delivered_connected_) {
    this->delivered_connected_ = connected;
    this->connect_state_callbacks_.call(connected);
  }
}

#ifndef USE_OPENTHREAD_BORDER_ROUTER
void OpenThreadComponent::loop() {
  this->deliver_connect_state_();
  this->disable_loop();
}
#endif
#endif

// Gets the off-mesh routable address
std::optional<otIp6Address> OpenThreadComponent::get_omr_address() {
  if (this->is_failed())
    return {};
  // Not acquire(): a caller on the main loop can run while a failed task cleans up, before the deferred
  // mark_failed(), and acquire() aborts once the task has exited
  InstanceLock lock = InstanceLock::try_acquire(100);
  if (!lock)
    return {};
  return this->get_omr_address_(lock);
}

std::optional<otIp6Address> OpenThreadComponent::get_omr_address_(InstanceLock &lock) {
  otNetworkDataIterator iterator = OT_NETWORK_DATA_ITERATOR_INIT;
  otInstance *instance = nullptr;

  instance = lock.get_instance();

  otBorderRouterConfig config;
  if (otNetDataGetNextOnMeshPrefix(instance, &iterator, &config) != OT_ERROR_NONE) {
    return std::nullopt;
  }

  const otIp6Prefix *omr_prefix = &config.mPrefix;
  const otNetifAddress *unicast_addresses = otIp6GetUnicastAddresses(instance);
  for (const otNetifAddress *addr = unicast_addresses; addr; addr = addr->mNext) {
    const otIp6Address *local_ip = &addr->mAddress;
    if (otIp6PrefixMatch(&omr_prefix->mPrefix, local_ip)) {
      return *local_ip;
    }
  }
  return {};
}

#ifdef USE_OPENTHREAD_SRP
void OpenThreadComponent::defer_factory_reset_external_callback() {
  ESP_LOGD(TAG, "Defer factory_reset_external_callback_");
  this->defer([this]() { this->factory_reset_external_callback_(); });
}

void OpenThreadSrpComponent::srp_callback(otError err, const otSrpClientHostInfo *host_info,
                                          const otSrpClientService *services,
                                          const otSrpClientService *removed_services, void *context) {
  if (err != 0) {
    ESP_LOGW(TAG, "SRP client reported an error: %s", otThreadErrorToString(err));
    for (const otSrpClientHostInfo *host = host_info; host; host = nullptr) {
      ESP_LOGW(TAG, "  Host: %s", host->mName);
    }
    for (const otSrpClientService *service = services; service; service = service->mNext) {
      ESP_LOGW(TAG, "  Service: %s", service->mName);
    }
  }
}

void OpenThreadSrpComponent::srp_start_callback(const otSockAddr *server_socket_address, void *context) {
  ESP_LOGI(TAG, "SRP client has started");
}

void OpenThreadSrpComponent::srp_factory_reset_callback(otError err, const otSrpClientHostInfo *host_info,
                                                        const otSrpClientService *services,
                                                        const otSrpClientService *removed_services, void *context) {
  OpenThreadComponent *obj = (OpenThreadComponent *) context;
  if (err == OT_ERROR_NONE && removed_services != NULL && host_info != NULL &&
      host_info->mState == OT_SRP_CLIENT_ITEM_STATE_REMOVED) {
    ESP_LOGD(TAG, "Successful Removal SRP Host and Services");
  } else if (err != OT_ERROR_NONE) {
    // Handle other SRP client events or errors
    ESP_LOGW(TAG, "SRP client event/error: %s", otThreadErrorToString(err));
  }
  obj->defer_factory_reset_external_callback();
}

void OpenThreadSrpComponent::setup() {
  // A start-up failure on the OpenThread task reaches the component as a deferred mark_failed();
  // the task itself may already be gone, and acquire() would abort instead of waiting
  if (global_openthread_component->is_failed()
#ifdef USE_ESP32
      || global_openthread_component->is_task_exited()
#endif
  ) {
    this->mark_failed();
    return;
  }
  otError error;
  InstanceLock lock = InstanceLock::acquire();
  otInstance *instance = lock.get_instance();

  otSrpClientSetCallback(instance, OpenThreadSrpComponent::srp_callback, nullptr);

  // set the host name
  uint16_t size;
  char *existing_host_name = otSrpClientBuffersGetHostNameString(instance, &size);
  const auto &host_name = App.get_name();
  uint16_t host_name_len = host_name.size();
  if (host_name_len >= size) {
    ESP_LOGW(TAG, "Hostname is too long, choose a shorter project name");
    return;
  }
  memset(existing_host_name, 0, size);
  memcpy(existing_host_name, host_name.c_str(), host_name_len);

  error = otSrpClientSetHostName(instance, existing_host_name);
  if (error != 0) {
    ESP_LOGW(TAG, "Could not set host name");
    return;
  }

  error = otSrpClientEnableAutoHostAddress(instance);
  if (error != 0) {
    ESP_LOGW(TAG, "Could not enable auto host address");
    return;
  }

  // Get mdns services and copy their data (strdup on ESP32, pool_alloc_ on Zephyr)
  const auto &mdns_services = this->mdns_->get_services();
  ESP_LOGD(TAG, "Setting up SRP services. count = %d\n", mdns_services.size());
  for (const auto &service : mdns_services) {
    otSrpClientBuffersServiceEntry *entry = otSrpClientBuffersAllocateService(instance);
    if (!entry) {
      ESP_LOGW(TAG, "Failed to allocate service entry");
      continue;
    }

    // Set service name
    char *string = otSrpClientBuffersGetServiceEntryServiceNameString(entry, &size);
    std::string full_service = std::string(MDNS_STR_ARG(service.service_type)) + "." + MDNS_STR_ARG(service.proto);
    if (full_service.size() >= size) {
      ESP_LOGW(TAG, "Service name too long: %s", full_service.c_str());
      continue;
    }
    memcpy(string, full_service.c_str(), full_service.size() + 1);

    // Set instance name (using host_name)
    string = otSrpClientBuffersGetServiceEntryInstanceNameString(entry, &size);
    if (host_name_len >= size) {
      ESP_LOGW(TAG, "Instance name too long: %s", host_name.c_str());
      continue;
    }
    memset(string, 0, size);
    memcpy(string, host_name.c_str(), host_name_len);

    // Set port
    entry->mService.mPort = service.port.value();

    otDnsTxtEntry *txt_entries =
        reinterpret_cast<otDnsTxtEntry *>(this->pool_alloc_(sizeof(otDnsTxtEntry) * service.txt_records.size()));
    // Set TXT records
    entry->mService.mNumTxtEntries = service.txt_records.size();
    for (size_t i = 0; i < service.txt_records.size(); i++) {
      const auto &txt = service.txt_records[i];
      // Value is either a compile-time string literal in flash or a pointer to dynamic_txt_values_
      // OpenThread SRP client expects the data to persist, so we copy it
      const char *value_str = MDNS_STR_ARG(txt.value);
      txt_entries[i].mKey = MDNS_STR_ARG(txt.key);
#ifndef USE_ZEPHYR
      txt_entries[i].mValue = reinterpret_cast<const uint8_t *>(strdup(value_str));
      txt_entries[i].mValueLength = strlen(value_str);
#else
      // strdup is not available on zephyr
      // https:// github.com/zephyrproject-rtos/zephyr/issues/22464
      size_t value_len = strlen(value_str);
      char *value_copy = reinterpret_cast<char *>(this->pool_alloc_(value_len + 1));
      memcpy(value_copy, value_str, value_len + 1);
      txt_entries[i].mValue = reinterpret_cast<const uint8_t *>(value_copy);
      txt_entries[i].mValueLength = value_len;
#endif
    }
    entry->mService.mTxtEntries = txt_entries;
    entry->mService.mNumTxtEntries = service.txt_records.size();

    // Add service
    error = otSrpClientAddService(instance, &entry->mService);
    if (error != OT_ERROR_NONE) {
      ESP_LOGW(TAG, "Failed to add service: %s", otThreadErrorToString(error));
    }
    ESP_LOGD(TAG, "Added service: %s", full_service.c_str());
  }

  otSrpClientEnableAutoStartMode(instance, OpenThreadSrpComponent::srp_start_callback, nullptr);
  ESP_LOGD(TAG, "Finished SRP setup");
}

void *OpenThreadSrpComponent::pool_alloc_(size_t size) {
  uint8_t *ptr = new uint8_t[size];
  this->memory_pool_.emplace_back(std::unique_ptr<uint8_t[]>(ptr));
  return ptr;
}

#endif

bool OpenThreadComponent::teardown() {
  // A setup() failure marks the stage complete itself; a failure with the task running, such as a
  // border router that did not come up or an RCP that stays silent, still needs the stop below
  switch (this->teardown_stage_) {
    case TeardownStage::TEARDOWN_STAGE_NOT_STARTED: {
      {
        auto lock = InstanceLock::try_acquire(100);
        // The OT task may still be starting up; stay pending and retry on
        // the next call rather than giving up after a single failed attempt.
        if (!lock) {
          ESP_LOGV(TAG, "Failed to acquire OpenThread lock during teardown");
          return false;
        }
        // The OpenThread task may have completed on its own in the meantime; never move back from there
        TeardownStage expected = TeardownStage::TEARDOWN_STAGE_NOT_STARTED;
        if (!this->teardown_stage_.compare_exchange_strong(expected, TeardownStage::TEARDOWN_STAGE_STOP_IN_PROCESS)) {
          break;
        }
        otInstance *instance = lock.get_instance();
        // Stop mirroring address changes onto the netif. Every multicast group and address the
        // stack drops from here on would otherwise become an MLD message that is sent, through
        // the event loop, after the clean-up has deleted the glue's packet queue, which aborts.
        otIp6SetAddressCallback(instance, nullptr, nullptr);
        // The OpenThread task's clean-up deinitializes the border router
#ifdef USE_OPENTHREAD_SRP
        ESP_LOGV(TAG, "Clear SRP");
        otSrpClientClearHostAndServices(instance);
        otSrpClientBuffersFreeAllServices(instance);
#endif
        if (otThreadSetEnabled(instance, false) != OT_ERROR_NONE) {
          ESP_LOGW(TAG, "Failed to disable Thread during teardown");
        }
        if (otIp6SetEnabled(instance, false) != OT_ERROR_NONE) {
          ESP_LOGW(TAG, "Failed to disable IPv6 during teardown");
        }
        // Under the lock, so the task's clean-up cannot delete the queue before the exit post
        // Atomic, because try_acquire() reads it on other tasks without the lock
        std::atomic_ref(global_openthread_component).store(nullptr);
        ESP_LOGV(TAG, "Stop OpenThread");
        if (int error = this->openthread_stop_(); error != 0) {
          // Nothing will mark the stage complete for us; do not wait out the teardown timeout
          ESP_LOGW(TAG, "Failed attempt to stop OpenThread %d", error);
          this->teardown_stage_ = TeardownStage::TEARDOWN_STAGE_COMPLETED;
        }
      }
    } break;
    case TeardownStage::TEARDOWN_STAGE_STOP_IN_PROCESS:
      // On ESP32 the OpenThread task is leaving its main loop and cleaning up; it marks the
      // stage complete when done. Zephyr completes synchronously in openthread_stop_().
      break;
    case TeardownStage::TEARDOWN_STAGE_COMPLETED:
      ESP_LOGV(TAG, "OpenThreadComponent Teardown Complete");
      break;
  }
  return this->teardown_stage_ == TeardownStage::TEARDOWN_STAGE_COMPLETED;
}

void OpenThreadComponent::on_factory_reset(void (*callback)()) {
#ifndef USE_OPENTHREAD_SRP
  // Nothing registered with an SRP server to remove first
  callback();
#else
  if (this->is_failed()) {
    // No SRP registration to remove; reset right away
    callback();
    return;
  }
  this->factory_reset_external_callback_ = callback;
  ESP_LOGD(TAG, "Start Removal SRP Host and Services");
  otError error;
  InstanceLock lock = InstanceLock::acquire();
  otInstance *instance = lock.get_instance();
  otSrpClientSetCallback(instance, OpenThreadSrpComponent::srp_factory_reset_callback, this);
  error = otSrpClientRemoveHostAndServices(instance, true, true);
  if (error != OT_ERROR_NONE) {
    ESP_LOGW(TAG, "Failed to Remove SRP Host and Services");
    return;
  }
  ESP_LOGD(TAG, "Waiting on Confirmation Removal SRP Host and Services");
#endif
}

#if CONFIG_OPENTHREAD_MTD
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
static constexpr uint32_t RESPONSE_POLL_ID = 0;
// OpenThread's own period when it expects a response (DataPollSender::kFastPollPeriod)
static constexpr uint32_t RESPONSE_POLL_PERIOD_MS = 188;
// OpenThread's default number of fast polls (DataPollSender::kDefaultFastPolls)
static constexpr uint8_t RESPONSE_POLL_COUNT = 8;
static constexpr uint8_t RESPONSE_QUICK_FETCH_NONE = 0xFF;

uint8_t OpenThreadComponent::register_response_quick_fetch(InstanceCallback<bool()> response_fetched) {
  if (this->response_quick_fetches_.size() >= ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT) {
    ESP_LOGE(TAG, "More response quick fetches registered than reserved");
    return RESPONSE_QUICK_FETCH_NONE;
  }
  this->response_quick_fetches_.push_back(response_fetched);
  return static_cast<uint8_t>(this->response_quick_fetches_.size() - 1);
}

// Like OpenThread's RequestFastPolls(): polls go on while any slot waits
void OpenThreadComponent::start_response_quick_fetch(uint8_t slot) {
  // A sleepy child hears what waits at its parent only when it polls; a short poll period needs no extra polls
  if (slot >= this->response_quick_fetches_.size() || this->poll_period_ <= RESPONSE_POLL_PERIOD_MS)
    return;
  const bool polling = this->response_polls_waiting_ != 0;
  this->response_polls_waiting_ |= 1u << slot;
  // A request while polling only refills the count
  this->remaining_response_polls_ = RESPONSE_POLL_COUNT;
  if (!polling) {
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
    this->response_polls_sent_ = 0;
#endif
    this->schedule_response_poll_();
  }
}

void OpenThreadComponent::stop_response_quick_fetch(uint8_t slot) {
  if (slot >= this->response_quick_fetches_.size() || (this->response_polls_waiting_ & (1u << slot)) == 0)
    return;
  this->response_polls_waiting_ &= ~(1u << slot);
  if (this->response_polls_waiting_ == 0)
    this->stop_response_polls_();
}

void OpenThreadComponent::stop_response_polls_() {
  this->cancel_timeout(RESPONSE_POLL_ID);
  this->response_polls_waiting_ = 0;
  this->remaining_response_polls_ = 0;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
  ESP_LOGVV(TAG, "%u response polls sent", this->response_polls_sent_);
#endif
}

// A timeout, since an interval starts at a random offset; like OpenThread, each poll is a full period after
// the previous one
void OpenThreadComponent::schedule_response_poll_() {
  this->set_timeout(RESPONSE_POLL_ID, RESPONSE_POLL_PERIOD_MS, [this]() { this->send_response_poll_(); });
}

void OpenThreadComponent::send_response_poll_() {
  for (size_t slot = 0; slot < this->response_quick_fetches_.size(); slot++) {
    const auto &fetched = this->response_quick_fetches_[slot];
    if ((this->response_polls_waiting_ & (1u << slot)) != 0 && fetched.is_set() && fetched.invoke())
      this->response_polls_waiting_ &= ~(1u << slot);
  }
  if (this->response_polls_waiting_ == 0) {
    this->stop_response_polls_();
    return;
  }
  // A failure is logged by OpenThread, and the next poll or the poll period covers it. A busy lock skips this
  // poll, but it still counts, so polling always ends.
  if (auto lock = InstanceLock::try_acquire(0))
    (void) otLinkSendDataRequest(lock.get_instance());
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERY_VERBOSE
  this->response_polls_sent_++;
#endif
  if (--this->remaining_response_polls_ != 0) {
    this->schedule_response_poll_();
  } else {
    this->stop_response_polls_();
  }
}
#endif
#endif

void OpenThreadComponent::apply_poll_period(uint32_t poll_period) {
#if CONFIG_OPENTHREAD_MTD
  // MAX_POLL_PERIOD in __init__.py; the schema cannot check lambda values
  static constexpr uint32_t MAX_POLL_PERIOD_MS = 7200 * 1000;
  if (poll_period > MAX_POLL_PERIOD_MS) {
    ESP_LOGW(TAG, "poll_period %" PRIu32 " ms exceeds the maximum, using %" PRIu32 " ms", poll_period,
             MAX_POLL_PERIOD_MS);
    poll_period = MAX_POLL_PERIOD_MS;
  }
  this->set_poll_period(poll_period);
#ifdef ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT
  // A short poll period or rx-on needs no response polls, and OpenThread refuses a poll while rx-on
  if (poll_period <= RESPONSE_POLL_PERIOD_MS && this->response_polls_waiting_ != 0)
    this->stop_response_polls_();
#endif
  if (!this->is_lock_initialized()) {
    // The action may run before the stack is up, e.g. from a restore mode; setup() applies the stored value.
    ESP_LOGD(TAG, "Not (yet) ready to apply");
    return;
  }
  auto lock = InstanceLock::try_acquire(100);
  if (!lock) {
    ESP_LOGW(TAG, "Failed to acquire lock in action");
    return;
  }
  this->apply_linkmode_(lock.get_instance());
#else
  ESP_LOGW(TAG, "OpenThread action has no effect on FTD devices (MTD only)");
#endif
}

void OpenThreadComponent::apply_linkmode_(otInstance *instance) {
  otLinkModeConfig link_mode_config{};
#if CONFIG_OPENTHREAD_FTD
  link_mode_config.mRxOnWhenIdle = true;
  link_mode_config.mDeviceType = true;
  link_mode_config.mNetworkData = true;
#elif CONFIG_OPENTHREAD_MTD
  // The core_options values, or the OpenThread defaults (src/core/config/mle.h, child_supervision.h)
  static constexpr uint32_t CHILD_TIMEOUT_MIN_SEC = ESPHOME_OPENTHREAD_CHILD_TIMEOUT_MIN;
  static constexpr uint32_t CHILD_SUPERVISION_CHECK_TIMEOUT_MIN_SEC =
      ESPHOME_OPENTHREAD_CHILD_SUPERVISION_CHECK_TIMEOUT_MIN;
  static constexpr uint32_t CHILD_SUPERVISION_INTERVAL_MIN_SEC = ESPHOME_OPENTHREAD_CHILD_SUPERVISION_INTERVAL_MIN;
  const bool polling = this->poll_period_ > 0;
  if (polling && otLinkSetPollPeriod(instance, this->poll_period_) != OT_ERROR_NONE) {
    ESP_LOGE(TAG, "Failed to set pollperiod");
  }
  // When polling stops the minimums are restored exactly: 0 turns a supervision check off
  if (polling || this->timeouts_derived_) {
    this->timeouts_derived_ = polling;
    // Round up so the derived timeouts are never below their multiples of poll_period.
    const uint32_t poll_period_sec = (this->poll_period_ + 999) / 1000;
    otThreadSetChildTimeout(
        instance, polling ? std::max<uint32_t>(poll_period_sec * 4, CHILD_TIMEOUT_MIN_SEC) : CHILD_TIMEOUT_MIN_SEC);
    // At most 3 * 7200 + 10, so both fit the uint16_t setters; a 0 core_option keeps that setting off
    otChildSupervisionSetCheckTimeout(
        instance, static_cast<uint16_t>(
                      polling && CHILD_SUPERVISION_CHECK_TIMEOUT_MIN_SEC != 0
                          ? std::max<uint32_t>(poll_period_sec * 3 + 10, CHILD_SUPERVISION_CHECK_TIMEOUT_MIN_SEC)
                          : CHILD_SUPERVISION_CHECK_TIMEOUT_MIN_SEC));
    // Ends just before a poll so the parent holds the frame briefly
    otChildSupervisionSetInterval(
        instance, static_cast<uint16_t>(
                      polling && CHILD_SUPERVISION_INTERVAL_MIN_SEC != 0
                          ? std::max<uint32_t>(poll_period_sec * 2, CHILD_SUPERVISION_INTERVAL_MIN_SEC + 10) - 10
                          : CHILD_SUPERVISION_INTERVAL_MIN_SEC));
    // Read after the child timeout is set: OpenThread caps the effective period by one derived from it.
    ESP_LOGD(TAG,
             "Child Timeout: %" PRIu32 " sec, Child Supervision Check Timeout: %u sec, "
             "Child Supervision Interval: %u sec, Link Polling Period: %" PRIu32,
             otThreadGetChildTimeout(instance), otChildSupervisionGetCheckTimeout(instance),
             otChildSupervisionGetInterval(instance), otLinkGetPollPeriod(instance));
  }

  link_mode_config.mRxOnWhenIdle = !polling;
  link_mode_config.mDeviceType = false;
  link_mode_config.mNetworkData = false;
#endif

  if (otThreadSetLinkMode(instance, link_mode_config) != OT_ERROR_NONE) {
    ESP_LOGE(TAG, "Failed to set linkmode");
  }
#ifdef ESPHOME_LOG_HAS_DEBUG  // Fetch link mode from OT only when DEBUG
  link_mode_config = otThreadGetLinkMode(instance);
  ESP_LOGD(TAG, "Link Mode Device Type: %s, Network Data: %s, RX On When Idle: %s",
           TRUEFALSE(link_mode_config.mDeviceType), TRUEFALSE(link_mode_config.mNetworkData),
           TRUEFALSE(link_mode_config.mRxOnWhenIdle));
#endif
}

}  // namespace esphome::openthread
#endif
