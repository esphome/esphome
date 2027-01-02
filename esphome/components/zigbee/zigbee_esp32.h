#pragma once

#include "esphome/core/defines.h"
#ifdef USE_ESP32
#ifdef USE_ZIGBEE

#include <map>
#include <tuple>
#include <atomic>

#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/event_pool.h"
#include "esphome/core/helpers.h"
#include "zigbee_helpers_esp32.h"
#include "zigbee_event_esp32.h"
#include "zigbee_event_order.h"

namespace esphome::zigbee {

/* Zigbee configuration */
static const uint8_t MAX_CHILDREN = 10;
static const uint32_t EZB_PRIMARY_CHANNEL_MASK = 0x07FFF800U; /* channels 11-26 */
static constexpr uint8_t MAX_ZB_QUEUE_SIZE = 32;

#define EZB_DEFAULT_RADIO_CONFIG() \
  { \
      .radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE, \
  }

uint8_t *get_zcl_string(const char *str, uint8_t max_size, bool use_max_size = false);

#ifdef USE_LIGHT_CALLER_ID
class ZigbeeLight;
#endif

class ZigbeeAttributeInterface {
 public:
  virtual void on_value(ezb_zcl_attribute_t attribute) = 0;
};

class ZigbeeEntityBase;

#ifdef USE_ZIGBEE_OTA
/// The OTA platform's hooks into the stack.
class ZigbeeOTAListener {
 public:
  /// The endpoints are registered and the stack is not started yet: the place for
  /// settings that look up the OTA client by its endpoint.
  virtual void on_device_registered() = 0;
  /// A ZCL OTA Upgrade client callback of the stack, called on the Zigbee task.
  virtual void on_ota_action(ezb_zcl_core_action_callback_id_t callback_id, void *message) = 0;
};
#endif

class ZigbeeComponent final : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  // After entities that build the data model (AFTER_BLUETOOTH+); dependents use BEFORE_CONNECTION.
  float get_setup_priority() const override { return setup_priority::WIFI; }

  void set_manufacturer_code(uint16_t code) { this->manufacturer_code_ = code; }
  void set_sleepy(bool sleepy) { this->sleepy_ = sleepy; }
  void set_keep_alive(uint32_t keep_alive) { this->keep_alive_ = keep_alive; }
  void set_basic_cluster(const char *model, const char *manufacturer, const char *location, const char *sw_build_id,
                         uint8_t power_source, uint8_t app_version);
  void add_cluster(uint8_t endpoint_id, uint16_t cluster_id, uint8_t role);
  void create_default_cluster(uint8_t endpoint_id, uint16_t device_id);

  void update_device_id(uint8_t endpoint_id, uint16_t device_id);
  /// Copy a server attribute's value into value; false when the attribute does not exist. Needs the Zigbee lock.
  template<typename T> static bool read_attr(uint8_t endpoint_id, uint16_t cluster_id, uint16_t attr_id, T &value) {
    ezb_zcl_attr_desc_t desc =
        ezb_zcl_get_attr_desc(endpoint_id, cluster_id, EZB_ZCL_CLUSTER_SERVER, attr_id, EZB_ZCL_STD_MANUF_CODE);
    return desc != nullptr && ezb_zcl_attr_desc_get_value(desc, &value) == EZB_ERR_NONE;
  }
  /// Set a server attribute's value without the access check. Needs the Zigbee lock.
  template<typename T> static void write_attr(uint8_t endpoint_id, uint16_t cluster_id, uint16_t attr_id, T value) {
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(endpoint_id, cluster_id, EZB_ZCL_CLUSTER_SERVER, attr_id,
                                                     EZB_ZCL_STD_MANUF_CODE, &value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS)
      warn_write_failed(endpoint_id, cluster_id, attr_id, status);
  }
  /// Out of line, so each write_attr() instance adds only the check.
  static void warn_write_failed(uint8_t endpoint_id, uint16_t cluster_id, uint16_t attr_id, ezb_zcl_status_t status);

#ifdef ZIGBEE_MAX_REPORTS
  void add_report_entity(ZigbeeEntityBase *e) { this->report_list_.push_back(e); }
#endif

#ifdef ZIGBEE_MAX_SETUPS
  // Runs once from ZigbeeComponent::setup after ezb_af_device_desc_register and before esp_zigbee_start.
  // No zigbee lock needed. If the component's setup_priority is not above setup_priority::WIFI, its
  // own setup may not have run yet.
  template<typename F> void add_setup_callback(F &&cb) { this->setup_callbacks_.add(std::forward<F>(cb)); }
#endif

  template<typename T>
  void add_attr(ZigbeeAttributeInterface *attr, uint8_t endpoint_id, uint16_t cluster_id, uint8_t role,
                uint16_t attr_id, uint8_t max_size, uint8_t attr_type, uint8_t attr_access, T value);

  template<typename T>
  void add_attr(uint8_t endpoint_id, uint16_t cluster_id, uint8_t role, uint16_t attr_id, uint8_t max_size,
                uint8_t attr_type, uint8_t attr_access, T value);

#if defined(USE_LIGHT_CALLER_ID) && defined(USE_LIGHT_BRIGHTNESS)
  ZigbeeLight *find_light(uint8_t endpoint_id);
#endif
  static bool app_signal_handler(const ezb_app_signal_t *app_signal);
  static void esp_zigbee_alarm_bdb_commissioning(ezb_bdb_comm_mode_mask_t mode);

  void factory_reset();
  void report();

#ifdef USE_ZIGBEE_OTA
  void set_ota_listener(ZigbeeOTAListener *listener) { this->ota_listener_ = listener; }
  ZigbeeOTAListener *get_ota_listener() const { return this->ota_listener_; }
#endif

  template<typename F> void add_on_join_callback(F &&cb) { this->join_cb_.add(std::forward<F>(cb)); }
  template<typename F> void add_on_start_callback(F &&cb) { this->start_cb_.add(std::forward<F>(cb)); }

  bool is_battery_powered() { return this->basic_cluster_data_.power_source == EZB_ZCL_BASIC_POWER_SOURCE_BATTERY; }

  // True after the Zigbee stack has been initialized and the device has started up. Is set before the stack started
  // network commissioning or has joined a network and won't be reset until the device is rebooted.
  bool is_started() { return this->started_; }

  // True if the device has joined a network and is ready to send and receive messages.
  bool is_joined() { return this->joined_; }

  /// Order of the queued Zigbee events, to tell a value queued before a local write from a newer one.
#ifdef USE_LIGHT_CALLER_ID
  const ZigbeeEventOrder &event_order() const { return this->event_order_; }
#endif

 protected:
  bool sleepy_{false};
#ifdef USE_ZIGBEE_OTA
  ZigbeeOTAListener *ota_listener_{nullptr};
#endif
  uint32_t keep_alive_{3000};
  struct {
    uint8_t *model;
    uint8_t *manufacturer;
    uint8_t *date;
    uint8_t *location;
    uint8_t *sw_build_id;
    uint8_t power_source;
    uint8_t app_version;
  } basic_cluster_data_;
#ifdef CONFIG_ZB_ZED
  ezb_nwk_device_type_t device_role_ = EZB_NWK_DEVICE_TYPE_END_DEVICE;
#else
  ezb_nwk_device_type_t device_role_ = EZB_NWK_DEVICE_TYPE_ROUTER;
#endif
  void update_basic_cluster_(ezb_af_ep_desc_t ep_desc);
  void on_parent_link_failure_();
  void end_parent_link_failures_(uint8_t seq);
  void reset_parent_link_failures_();
  template<typename T>
  void add_attr_(ZigbeeAttributeInterface *attr, uint8_t endpoint_id, uint16_t cluster_id, uint8_t role,
                 uint16_t attr_id, uint8_t attr_type, uint8_t attr_access, T *value_p);
  void handle_attribute_(ezb_zcl_message_info_t info, ezb_zcl_attribute_t attribute);
  // attributes_ will be used during operation in zigbee callbacks to update the attribute values and trigger
  // automations
  // key tuple could be replaced by single 64 (48) bit int with bit fields for endpoint, cluster, role and attr_id
  std::map<std::tuple<uint8_t, uint16_t, uint8_t, uint16_t>, ZigbeeAttributeInterface *> attributes_;
#ifdef ZIGBEE_MAX_SETUPS
  StaticCallbackManager<ZIGBEE_MAX_SETUPS, void()> setup_callbacks_;
#endif
#ifdef ZIGBEE_MAX_REPORTS
  StaticVector<ZigbeeEntityBase *, ZIGBEE_MAX_REPORTS> report_list_;
#endif
  ezb_af_device_desc_t dev_desc_ = ezb_af_create_device_desc();
  CallbackManager<void(bool)> join_cb_{};
  template<typename... Args> friend void enqueue_zb_event(Args... args);
  esphome::LockFreeQueue<ZBEvent, MAX_ZB_QUEUE_SIZE> zb_events_;
  // Pool sized to queue capacity (SIZE-1) because LockFreeQueue<T,N> is a ring
  // buffer that holds N-1 elements (one slot distinguishes full from empty).
  // This guarantees allocate() returns nullptr before push() can fail, which:
  //  1. Prevents leaking a pool slot (the Nth allocate succeeds but push fails)
  //  2. Avoids needing release() on the producer path after a failed push(),
  //     preserving the SPSC contract on the pool's internal free list
  esphome::EventPool<ZBEvent, MAX_ZB_QUEUE_SIZE - 1> zb_event_pool_;
#ifdef USE_LIGHT_CALLER_ID
  // only lights compare the order of their writes and the stack's events
  ZigbeeEventOrder event_order_;
#endif
  LazyCallbackManager<void()> start_cb_{};
  bool start_reported_{false};
  std::atomic<bool> started_ = false;
  std::atomic<bool> joined_ = false;
  std::atomic<bool> join_pending_ = false;
  std::atomic<bool> factory_new_ = false;
  // Current series of parent link failures, only used with the Zigbee stack lock held
  uint32_t first_link_failure_ms_{0};
  uint32_t last_link_failure_ms_{0};
  uint32_t saved_keep_alive_{0};
  uint8_t link_failures_{0};
  uint8_t link_failure_seq_{0};
  uint16_t manufacturer_code_{0x134B};
};

template<typename T>
void ZigbeeComponent::add_attr(uint8_t endpoint_id, uint16_t cluster_id, uint8_t role, uint16_t attr_id,
                               uint8_t max_size, uint8_t attr_type, uint8_t attr_access, T value) {
  this->add_attr<T>(nullptr, endpoint_id, cluster_id, role, attr_id, max_size, attr_type, attr_access, value);
}

template<typename T>
void ZigbeeComponent::add_attr(ZigbeeAttributeInterface *attr, uint8_t endpoint_id, uint16_t cluster_id, uint8_t role,
                               uint16_t attr_id, uint8_t max_size, uint8_t attr_type, uint8_t attr_access, T value) {
  // The size byte of the zcl_str must be set to the maximum value,
  // even though the initial string may be shorter.
  if constexpr (std::is_same<T, std::string>::value) {
    auto zcl_str = get_zcl_string(value.c_str(), max_size, true);
    add_attr_(attr, endpoint_id, cluster_id, role, attr_id, attr_type, attr_access, zcl_str);
    delete[] zcl_str;
  } else if constexpr (std::is_convertible<T, const char *>::value) {
    auto zcl_str = get_zcl_string(value, max_size, true);
    add_attr_(attr, endpoint_id, cluster_id, role, attr_id, attr_type, attr_access, zcl_str);
    delete[] zcl_str;
  } else {
    add_attr_(attr, endpoint_id, cluster_id, role, attr_id, attr_type, attr_access, &value);
  }
}

template<typename T>
void ZigbeeComponent::add_attr_(ZigbeeAttributeInterface *attr, uint8_t endpoint_id, uint16_t cluster_id, uint8_t role,
                                uint16_t attr_id, uint8_t attr_type, uint8_t attr_access, T *value_p) {
  ezb_af_ep_desc_t ep_desc = ezb_af_device_get_endpoint_desc(this->dev_desc_, endpoint_id);
  if (ep_desc == NULL) {
    return;
  }
  ezb_zcl_cluster_desc_t cluster_desc = ezb_af_endpoint_get_cluster_desc(ep_desc, cluster_id, role);
  if (cluster_desc == NULL) {
    return;
  }
  esphome_zb_cluster_add_or_update_attr(cluster_id, cluster_desc, attr_id, attr_type, attr_access, value_p);

  if (attr != nullptr) {
    this->attributes_[{endpoint_id, cluster_id, role, attr_id}] = attr;
  }
}

}  // namespace esphome::zigbee

#endif
#endif
