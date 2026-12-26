#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#include "usb/usb_host.h"

#include <array>

namespace esphome::usb_devices {

/// Devices tracked at the same time, hubs included; also the largest number of device slots. Every connected device
/// holds a host channel of the USB controller (8 on the ESP32-S2 and S3, 16 on the ESP32-P4), so no more can be
/// connected at once.
static constexpr size_t USB_DEVICES_MAX_DEVICES = 16;
static constexpr size_t USB_DEVICES_NAME_SIZE = 64;

struct USBDeviceEntry {
  // Kept open, without claiming an interface, so the library reports DEV_GONE when the device disappears. Null for
  // a hub: the library never reports a hub's arrival or removal to clients, so hubs are found by rescans and their
  // handle is closed at once, or the library could not free a hub that has gone.
  usb_device_handle_t handle;
  uint16_t vid;
  uint16_t pid;
  uint16_t class_bits;  // one bit per entry of the class label table
  uint8_t address;
  uint8_t speed;        // usb_speed_t
  uint8_t other_class;  // first interface class without a label, 0 when there is none
  char name[USB_DEVICES_NAME_SIZE];

  bool is_hub() const;
};

/// Lists the USB devices on the bus, also those behind hubs. Uses its own USB Host client, so it works next to
/// the class clients (usb_uart, usb_bluetooth, ...), and never claims an interface.
class USBDevices final : public PollingComponent {
 public:
  void setup() override;
  void loop() override;
  void update() override;  // fallback rescan, in case an event was missed
  void dump_config() override;

#ifdef USE_SENSOR
  SUB_SENSOR(count)
#endif
#ifdef USE_TEXT_SENSOR
  SUB_TEXT_SENSOR(host_channels)
  // Device slots, in the order they were configured: devices first, hubs last, each by address
  SLOT_LIST(text_sensor::TextSensor, device_text_sensors_, register_device_text_sensor, USB_DEVICES_SLOT_COUNT)
#endif

 protected:
  static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg);

  void rescan_();
  void add_device_(uint8_t address);
  void remove_at_(uint8_t index);
  void close_(usb_device_handle_t handle, uint8_t address);
  void insert_sorted_(const USBDeviceEntry &entry);
  int find_address_(uint8_t address) const;
  int find_handle_(usb_device_handle_t handle) const;
  void publish_();
#ifdef USE_TEXT_SENSOR
  void publish_host_channels_();
#endif

  usb_host_client_handle_t client_{nullptr};
  // Sorted: devices first, hubs last, each group by address
  std::array<USBDeviceEntry, USB_DEVICES_MAX_DEVICES> devices_;
  // Filled by the event callback, handled at the end of the same loop() call
  StaticVector<usb_device_handle_t, USB_DEVICES_MAX_DEVICES> pending_gone_;
  StaticVector<uint8_t, USB_DEVICES_MAX_DEVICES> pending_new_;
  uint8_t device_count_{0};
  bool rescan_pending_{false};
  bool changed_{false};
};

}  // namespace esphome::usb_devices

#endif
