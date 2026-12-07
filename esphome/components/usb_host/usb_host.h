#pragma once

// Should not be needed, but it's required to pass CI clang-tidy checks
#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "esphome/core/defines.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include <vector>
#include "usb/usb_host.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "esphome/core/lock_free_queue.h"
#include "esphome/core/event_pool.h"
#include "esphome/core/log.h"
#include <atomic>
#include <span>

namespace esphome::usb_host {

// THREADING MODEL:
// This component uses a dedicated USB task for event processing to prevent data loss.
// - USB Task (high priority): Handles USB events, executes transfer callbacks, releases transfer slots
// - Main Loop Task: Initiates transfers, processes device connect/disconnect events
//
// Thread-safe communication:
// - Lock-free queues for USB task -> main loop events (SPSC pattern)
// - Lock-free TransferRequest pool using atomic bitmask (MCMP pattern - multi-consumer, multi-producer)
//
// TransferRequest pool access pattern:
// - get_trq_() [allocate]: Called from BOTH USB task and main loop threads
//   * USB task: via USB UART input callbacks that restart transfers immediately
//   * Main loop: for output transfers and flow-controlled input restarts
// - release_trq() [deallocate]: Called from BOTH USB task and main loop threads
//   * USB task: immediately after transfer callback completes (critical for preventing slot exhaustion)
//   * Main loop: when transfer submission fails
//
// The multi-threaded allocation/deallocation is intentional for performance:
// - USB task can immediately restart input transfers and release slots without context switching
// - Main loop controls backpressure by deciding when to restart after consuming data
// The atomic bitmask ensures thread-safe allocation/deallocation without mutex blocking.

ESPHOME_LOG_TAG(TAG, "usb_host");

// Forward declarations
struct TransferRequest;
class USBClient;

// constants for setup packet type
static constexpr uint8_t USB_RECIP_DEVICE = 0;
static constexpr uint8_t USB_RECIP_INTERFACE = 1;
static constexpr uint8_t USB_RECIP_ENDPOINT = 2;
static constexpr uint8_t USB_TYPE_STANDARD = 0 << 5;
static constexpr uint8_t USB_TYPE_CLASS = 1 << 5;
static constexpr uint8_t USB_TYPE_VENDOR = 2 << 5;
static constexpr uint8_t USB_DIR_MASK = 1 << 7;
static constexpr uint8_t USB_DIR_IN = 1 << 7;
static constexpr uint8_t USB_DIR_OUT = 0;
static constexpr size_t SETUP_PACKET_SIZE = 8;
// A string descriptor is at most 255 bytes, since bLength is one byte
static constexpr size_t STRING_DESC_MAX_SIZE = 255;
// Room for the setup packet and the largest string, read in whole packets of a 64-byte EP0
static constexpr size_t STRING_TRANSFER_SIZE = SETUP_PACKET_SIZE + 256;
// The host stack enumerates with this language only, so the strings it caches use it too
static constexpr uint16_t STRING_DESC_LANGID = 0x0409;
// Never a bInterfaceNumber: those run from 0 to bNumInterfaces - 1, so at most 254
static constexpr uint8_t NO_INTERFACE = 0xFF;

static constexpr size_t MAX_REQUESTS = USB_HOST_MAX_REQUESTS;  // maximum number of outstanding requests possible.
static_assert(MAX_REQUESTS >= 1 && MAX_REQUESTS <= 32, "MAX_REQUESTS must be between 1 and 32");

// Select appropriate bitmask type for tracking allocation of TransferRequest slots.
// The bitmask must have at least as many bits as MAX_REQUESTS, so:
// - Use uint16_t for up to 16 requests (MAX_REQUESTS <= 16)
// - Use uint32_t for 17-32 requests (MAX_REQUESTS > 16)
// This is tied to the static_assert above, which enforces MAX_REQUESTS is between 1 and 32.
// If MAX_REQUESTS is increased above 32, this logic and the static_assert must be updated.
using trq_bitmask_t = std::conditional<(MAX_REQUESTS <= 16), uint16_t, uint32_t>::type;
static constexpr trq_bitmask_t ALL_REQUESTS_IN_USE = MAX_REQUESTS == 32 ? ~0 : (1 << MAX_REQUESTS) - 1;

static constexpr size_t USB_MAX_PACKET_SIZE =
    USB_HOST_MAX_PACKET_SIZE;                        // Max USB packet size (64 for FS, 512 for P4 HS)
static constexpr size_t USB_EVENT_QUEUE_SIZE = 32;   // Size of event queue between USB task and main loop
static constexpr size_t USB_TASK_STACK_SIZE = 4096;  // Stack size for USB task (same as ESP-IDF USB examples)
static constexpr UBaseType_t USB_TASK_PRIORITY = 5;  // Higher priority than main loop (tskIDLE_PRIORITY + 5)

// used to report a transfer status
struct TransferStatus {
  uint8_t *data;
  size_t data_len;
  void *user_data;
  uint16_t error_code;
  uint8_t endpoint;
  bool success;
};

using transfer_cb_t = std::function<void(const TransferStatus &)>;
/// A plain function never allocates when stored; its context arrives in TransferStatus::user_data
using transfer_fn_t = void (*)(const TransferStatus &status);

class USBClient;

// struct used to capture all data needed for a transfer
struct TransferRequest {
  usb_transfer_t *transfer;
  transfer_cb_t callback;
  TransferStatus status;
  USBClient *client;
};

enum EventType : uint8_t {
  EVENT_DEVICE_NEW,
  EVENT_DEVICE_GONE,
};

struct UsbEvent {
  EventType type;
  union {
    struct {
      uint8_t address;
    } device_new;
    struct {
      usb_device_handle_t handle;
    } device_gone;
  } data;

  // Required for EventPool - no cleanup needed for POD types
  void release() {}
};

// callback function type.

// USB string descriptors hold at most 126 characters; one more for the terminator
static constexpr size_t DESC_STRING_BUF_SIZE = 128;

/// Identity of a connected USB device, copied out of the descriptors the USB host
/// stack caches for the lifetime of the connection
struct UsbDeviceInfo {
  uint16_t vendor_id;
  uint16_t product_id;
  uint16_t bcd_device;
  char manufacturer[DESC_STRING_BUF_SIZE];
  char product[DESC_STRING_BUF_SIZE];
  char serial_number[DESC_STRING_BUF_SIZE];
};

/// Copy a USB string descriptor into a NUL-terminated buffer. A missing descriptor copies as
/// an empty string. Returns false, leaving the buffer empty, when the string does not fit or
/// contains non-ASCII characters; UTF-16 to UTF-8 conversion is not currently implemented.
bool copy_descriptor_string(const usb_str_desc_t *desc, std::span<char> buffer);

enum ClientState {
  USB_CLIENT_INIT = 0,
  USB_CLIENT_OPEN,
  USB_CLIENT_CLOSE,
  USB_CLIENT_GET_DESC,
  USB_CLIENT_GET_INFO,
  USB_CLIENT_CONNECTED,
};
class USBClient : public Component {
  friend class USBHost;

 public:
  USBClient(uint16_t vid, uint16_t pid) : trq_in_use_(0), vid_(vid), pid_(pid) {}
  void setup() override;
  void loop() override;
  // setup must happen after the host bus has been setup
  float get_setup_priority() const override { return setup_priority::IO; }
  void on_opened(uint8_t addr);
  void on_removed(usb_device_handle_t handle);
  bool transfer_in(uint8_t ep_address, const transfer_cb_t &callback, uint16_t length) {
    return this->transfer_in_(ep_address, callback, nullptr, length);
  }
  bool transfer_out(uint8_t ep_address, const transfer_cb_t &callback, const uint8_t *data, uint16_t length) {
    return this->transfer_out_(ep_address, callback, nullptr, data, length);
  }
  bool control_transfer(uint8_t type, uint8_t request, uint16_t value, uint16_t index, const transfer_cb_t &callback,
                        const std::vector<uint8_t> &data = {}) {
    return this->control_transfer_(type, request, value, index, callback, nullptr, data);
  }
  /// Like the overloads above, but the callback is a plain function, so starting a transfer never
  /// allocates. It runs on the USB task with `user_data` in TransferStatus::user_data.
  bool transfer_in(uint8_t ep_address, transfer_fn_t callback, void *user_data, uint16_t length) {
    return this->transfer_in_(ep_address, callback, user_data, length);
  }
  bool transfer_out(uint8_t ep_address, transfer_fn_t callback, void *user_data, const uint8_t *data, uint16_t length) {
    return this->transfer_out_(ep_address, callback, user_data, data, length);
  }
  bool control_transfer(uint8_t type, uint8_t request, uint16_t value, uint16_t index, transfer_fn_t callback,
                        void *user_data, const std::vector<uint8_t> &data) {
    return this->control_transfer_(type, request, value, index, callback, user_data, data);
  }
  void dump_config() override;
  void release_trq(TransferRequest *trq);
  trq_bitmask_t get_trq_in_use() const { return trq_in_use_; }
  void set_manufacturer_filter(const char16_t *manufacturer) { this->manufacturer_filter_ = manufacturer; }
  void set_product_filter(const char16_t *product) { this->product_filter_ = product; }
  /// A device matches when any of its interfaces carries exactly this iInterface string.
  /// The first such interface is the one the subclass binds.
  void set_interface_filter(const char16_t *interface) { this->interface_filter_ = interface; }

  /// Whether a device has been opened and its setup by the subclass has finished
  bool is_connected() const { return this->connection_reported_; }

  /// Copy the connected device's identity out of the cached USB descriptors.
  /// Returns false when no device is connected or the host stack refused the query.
  bool get_device_info(UsbDeviceInfo &info) const;

  /// Register a callback for the device this client claims being connected (true) or
  /// removed (false). Fires only for a device that was fully opened, so a device another
  /// client claims is never reported. Called from the main loop: connected once the device
  /// has been enumerated and the subclass has finished its setup of it (whether or not that
  /// setup succeeded), removed after on_disconnected() has run. This tracks the device's
  /// presence, not whether a given channel is usable.
  template<typename F> void add_on_connection_callback(F &&callback) {
    this->connection_callback_.add(std::forward<F>(callback));
  }

  // Lock-free event queue and pool for USB task to main loop communication
  // Must be public for access from static callbacks
  LockFreeQueue<UsbEvent, USB_EVENT_QUEUE_SIZE> event_queue;
  // Pool sized to queue capacity (SIZE-1) because LockFreeQueue<T,N> is a ring
  // buffer that holds N-1 elements. This guarantees allocate() returns nullptr
  // before push() can fail, preventing a pool slot leak.
  EventPool<UsbEvent, USB_EVENT_QUEUE_SIZE - 1> event_pool;

 protected:
  bool transfer_in_(uint8_t ep_address, const transfer_cb_t &callback, void *user_data, uint16_t length);
  bool transfer_out_(uint8_t ep_address, const transfer_cb_t &callback, void *user_data, const uint8_t *data,
                     uint16_t length);
  bool control_transfer_(uint8_t type, uint8_t request, uint16_t value, uint16_t index, const transfer_cb_t &callback,
                         void *user_data, const std::vector<uint8_t> &data);
  // Process USB events from the queue. Returns true if any work was done.
  // Subclasses should call this instead of USBClient::loop() to combine
  // with their own work check for a single disable_loop() decision.
  bool process_usb_events_();
  void handle_open_state_();
  void handle_get_desc_state_();
  void finish_open_();
  /// Start reading the iInterface string of an interface; the host stack does not cache
  /// those. Completes on the main loop through on_interface_string(), one read at a time.
  /// Returns false, with no completion to follow, when the interface has no string or the
  /// read could not be started.
  bool read_interface_string_(uint8_t interface_number);
  /// The string read_interface_string_() asked for, or null when the read failed. It lives
  /// in the transfer buffer only until the next read, so copy what is needed.
  virtual void on_interface_string(uint8_t interface_number, const usb_str_desc_t *desc) {}
  const usb_str_desc_t *string_result_() const;
  static void string_transfer_callback(usb_transfer_t *xfer);
  TransferRequest *get_trq_();  // Lock-free allocation using atomic bitmask (multi-consumer safe)
  /// Must not be called while a control transfer is in flight: the host stack asserts on
  /// closing a device with one pending, and has no way to cancel it
  virtual void disconnect();
  virtual void on_connected() {}

  /// Whether the subclass reports the device as connected itself, once its own setup of
  /// the device has finished, rather than as soon as the device has been opened
  virtual bool reports_connection_itself() const { return false; }
  /// Report the claimed device to the connection callbacks. Idempotent; a subclass that
  /// reports itself calls this once the device is ready to use.
  void report_connected_();
  virtual void on_disconnected() {
    // Reset all requests to available (all bits to 0)
    this->trq_in_use_.store(0);
  }

  // USB task management
  static void usb_task_fn(void *arg);
  [[noreturn]] void usb_task_loop_() const;

  // Members ordered to minimize struct padding on 32-bit platforms
  TransferRequest requests_[MAX_REQUESTS]{};
  // Reads iInterface strings: a string can outgrow the packet-sized pool buffers
  usb_transfer_t *string_transfer_{nullptr};
  TaskHandle_t usb_task_handle_{nullptr};
  usb_host_client_handle_t handle_{};
  usb_device_handle_t device_handle_{};
  int device_addr_{-1};
  int state_{USB_CLIENT_INIT};
  LazyCallbackManager<void(bool)> connection_callback_;
  // Lock-free pool management using atomic bitmask (no dynamic allocation)
  // Bit i = 1: requests_[i] is in use, Bit i = 0: requests_[i] is available
  // Supports multiple concurrent consumers and producers (both threads can allocate/deallocate)
  std::atomic<trq_bitmask_t> trq_in_use_;
  const char16_t *manufacturer_filter_{nullptr};
  const char16_t *product_filter_{nullptr};
  const char16_t *interface_filter_{nullptr};
  uint16_t vid_{};
  uint16_t pid_{};
  // Set by the USB task when the string transfer completes, cleared by the main loop
  std::atomic<uint8_t> string_done_{0};
  // The interface whose string was last asked for
  uint8_t string_interface_{0};
  // The next interface the filter pass reads
  uint8_t filter_interface_{0};
  // The first interface whose string matched the filter, or NO_INTERFACE
  uint8_t matched_interface_{NO_INTERFACE};
  // Whether the connection callbacks were told about the current device, so a removal is
  // only ever reported for a device that was reported connected
  bool connection_reported_{false};
};
class USBHost final : public Component {
 public:
  float get_setup_priority() const override { return setup_priority::BUS; }
  void loop() override;
  void setup() override;
#ifdef USE_USB_HOST_FULL_SPEED_ONLY
  void dump_config() override;
#endif

 protected:
  std::vector<USBClient *> clients_{};
};

}  // namespace esphome::usb_host

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
