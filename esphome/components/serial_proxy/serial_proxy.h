#pragma once

// WARNING: This component is EXPERIMENTAL. The API may change at any time
// without following the normal breaking changes policy. Use at your own risk.
// Once the API is considered stable, this warning will be removed.

#include "esphome/core/defines.h"

#ifdef USE_SERIAL_PROXY

#include <utility>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/uart/uart.h"

// Include api_pb2.h only when the API is enabled. The full include is needed
// to hold SerialProxyDataReceived by value as a pre-allocated member.
// Guarding prevents pulling conflicting Zephyr logging macro names into
// translation units that include this header without USE_API defined.
#ifdef USE_API
#include "esphome/components/api/api_pb2.h"
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
namespace esphome::usb_uart {
class USBUartChannel;
}  // namespace esphome::usb_uart
namespace esphome::usb_host {
struct UsbDeviceInfo;
}  // namespace esphome::usb_host
#endif

#ifdef USE_SERIAL_PROXY_HOST_UART
namespace esphome::uart {
class HostUartComponent;
struct HostUsbInfo;
}  // namespace esphome::uart
#endif

// Forward-declare types needed outside the USE_API guard.
namespace esphome::api {
class APIConnection;
namespace enums {
enum SerialProxyPortType : uint32_t;
enum SerialProxyRequestType : uint32_t;
enum SerialProxyMode : uint32_t;
}  // namespace enums
}  // namespace esphome::api

namespace esphome::serial_proxy {

/// Bit flags for the line_states field exchanged with API clients.
/// Bit positions are stable API — new signals must use the next available bit.
enum SerialProxyLineStateFlag : uint32_t {
  SERIAL_PROXY_LINE_STATE_FLAG_RTS = 1 << 0,  ///< RTS (Request To Send)
  SERIAL_PROXY_LINE_STATE_FLAG_DTR = 1 << 1,  ///< DTR (Data Terminal Ready)
};

/// Result of a client-initiated operation; mapped to api::enums::SerialProxyStatus by the API layer
enum class SerialProxyResult : uint8_t {
  SERIAL_PROXY_RESULT_OK,                ///< Operation completed or request accepted
  SERIAL_PROXY_RESULT_ASSUMED_SUCCESS,   ///< Platform cannot confirm TX drain; success assumed
  SERIAL_PROXY_RESULT_PORT_IN_USE,       ///< Denied: a live client or a component on the device holds the port
  SERIAL_PROXY_RESULT_INVALID_ARGUMENT,  ///< A parameter value is out of range
  SERIAL_PROXY_RESULT_ERROR,             ///< Driver or hardware error
  SERIAL_PROXY_RESULT_TIMEOUT,           ///< Timed out before TX completed
  SERIAL_PROXY_RESULT_NOT_SUPPORTED,     ///< Requested feature is not available on this instance
};

/// Maximum bytes to read from UART in a single loop iteration
inline constexpr size_t SERIAL_PROXY_MAX_READ_SIZE = 256;

/// Longest main-loop stall client writes may cause per loop pass, shared by every instance;
/// bytes the UART cannot buffer within it are dropped. Well under the shortest watchdog
/// timeout, since the API hands the proxies up to ten writes in one pass.
inline constexpr uint32_t SERIAL_PROXY_MAX_WRITE_STALL_MS = 1000;

#ifdef USE_SERIAL_PROXY_TAP
/// Observes a port's traffic without owning it, and may inject bytes of its own.
///
/// This exists so protocol-aware behaviour can be layered onto a plain byte pipe without
/// the pipe knowing anything about the protocol: the tap is compiled in only when some
/// component asks for one, so a proxy carrying an RS485 meter pays nothing for it.
///
/// A tap is an observer, never a gatekeeper -- it cannot suppress or alter the bytes
/// flowing in either direction, so a misbehaving tap cannot corrupt the stream.
class SerialProxyTap {
 public:
  /// Bytes read from the device, before they are forwarded to any subscriber.
  virtual void on_device_rx(const uint8_t *data, size_t len) = 0;

  /// Bytes a subscriber sent towards the device, after they have been written.
  virtual void on_client_tx(const uint8_t *data, size_t len) = 0;

  /// True when the port must keep reading even with no subscriber attached, so a tap can
  /// do its own protocol work while nobody is listening. Honoured only while no
  /// subscriber holds the port; with one attached, the port mode alone decides.
  virtual bool tap_needs_port() const = 0;

  /// A client turned protocol handling on for this port. The tap has seen none of the
  /// traffic since it was last on, so anything it remembers from then is stale.
  virtual void on_protocol_enabled() = 0;

  /// A client explicitly turned protocol handling off for this port. Distinct from the
  /// automatic reset when a session ends: this one means a client intends to do something
  /// else with the device -- reflash it, most likely -- so anything the tap believes about
  /// it should be treated as suspect.
  virtual void on_protocol_disabled() = 0;

  /// The device behind the port went away -- unplugged, or its power was cut. Whatever
  /// session the tap had observed ended with it; the device that appears next starts from
  /// scratch and may not even be the same one. Only a USB UART can report this.
  virtual void on_device_disconnected() = 0;
};
#endif

#ifdef USE_SERIAL_PROXY_HOLD
class SerialProxy;

/// A component's exclusive hold on a serial proxy port, from SerialProxy::try_hold().
///
/// While it lasts, no API client can subscribe, the proxy does not read the UART and the
/// tap is not served, so the holder has the wire to itself. The hold ends when this object
/// is released or destroyed, so a holder that fails or returns early still frees the port.
/// Empty when the hold was refused. Main loop only, like everything about the port.
/// [[nodiscard]]: a hold nobody keeps ends at the end of the statement that made it.
class [[nodiscard]] SerialProxyHold {
 public:
  SerialProxyHold() = default;
  SerialProxyHold(const SerialProxyHold &) = delete;
  SerialProxyHold &operator=(const SerialProxyHold &) = delete;
  SerialProxyHold(SerialProxyHold &&other) noexcept : proxy_(std::exchange(other.proxy_, nullptr)) {}
  SerialProxyHold &operator=(SerialProxyHold &&other) noexcept {
    if (this != &other) {
      this->release();
      this->proxy_ = std::exchange(other.proxy_, nullptr);
    }
    return *this;
  }
  ~SerialProxyHold() { this->release(); }

  explicit operator bool() const { return this->proxy_ != nullptr; }

  /// End the hold now. Idempotent. Flush and restore any UART settings changed while holding first.
  void release();

 protected:
  friend class SerialProxy;
  explicit SerialProxyHold(SerialProxy *proxy) : proxy_(proxy) {}

  SerialProxy *proxy_{nullptr};
};
#endif

class SerialProxy final : public uart::UARTDevice, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  /// Get the instance index (position in App.get_serial_proxies())
  uint32_t get_instance_index() const { return this->instance_index_; }

  /// Set the instance index (from codegen, its position in App.get_serial_proxies())
  void set_instance_index(uint32_t index) { this->instance_index_ = index; }

  /// Set the human-readable port name (from YAML configuration)
  void set_name(const char *name) { this->name_ = name; }

  /// Get the human-readable port name
  const char *get_name() const { return this->name_; }

  /// Set the port type (from YAML configuration)
  void set_port_type(api::enums::SerialProxyPortType port_type) { this->port_type_ = port_type; }

  /// Get the port type
  api::enums::SerialProxyPortType get_port_type() const { return this->port_type_; }

  /// Handle a mode change requested by an API client
  SerialProxyResult set_mode_from_client(api::APIConnection *api_connection, api::enums::SerialProxyMode mode);

  /// Configure UART parameters and apply them. Answers once the device has them, possibly
  /// after this returns, so a client must wait for each answer before configuring again.
  /// A USB UART with no device plugged in answers ERROR: the settings are kept and sent when
  /// a device connects, but nothing has them yet.
  /// @param api_connection The API connection requesting the change
  /// @param baudrate Baud rate in bits per second
  /// @param flow_control True to enable hardware flow control
  /// @param parity Parity setting (0=none, 1=even, 2=odd)
  /// @param stop_bits Number of stop bits (1 or 2)
  /// @param data_size Number of data bits (5-8)
  void configure(api::APIConnection *api_connection, uint32_t baudrate, bool flow_control, uint8_t parity,
                 uint8_t stop_bits, uint8_t data_size);

  /// Get the currently subscribed API connection (nullptr if none)
  api::APIConnection *get_api_connection() { return this->api_connection_; }

  /// Handle a subscribe/unsubscribe request from an API client
  SerialProxyResult serial_proxy_request(api::APIConnection *api_connection, api::enums::SerialProxyRequestType type);

  /// Write data received from an API client to the serial device
  /// @param api_connection The API connection sending the data
  /// @param data Pointer to data buffer
  /// @param len Number of bytes to write
  void write_from_client(api::APIConnection *api_connection, const uint8_t *data, size_t len);

  /// Set modem pin states from a bitmask of SerialProxyLineStateFlag values
  SerialProxyResult set_modem_pins(api::APIConnection *api_connection, uint32_t line_states);

  /// Get current modem pin states as a bitmask of SerialProxyLineStateFlag values
  uint32_t get_modem_pins() const;

  /// Get the modem pins this instance can drive as a bitmask of SerialProxyLineStateFlag values.
  /// A line is driven by its GPIO pin when one is configured, otherwise by the UART if it can.
  uint32_t get_configured_modem_pins() const {
    const bool uart_lines = this->with_modem_uart_([](auto *) {});
    return (this->rts_pin_ != nullptr || uart_lines ? static_cast<uint32_t>(SERIAL_PROXY_LINE_STATE_FLAG_RTS) : 0u) |
           (this->dtr_pin_ != nullptr || uart_lines ? static_cast<uint32_t>(SERIAL_PROXY_LINE_STATE_FLAG_DTR) : 0u);
  }

  /// Flush the serial port (block until all TX data is sent)
  /// @param api_connection The API connection requesting the flush
  SerialProxyResult flush_port(api::APIConnection *api_connection);

  /// Set the RTS GPIO pin (from YAML configuration)
  void set_rts_pin(GPIOPin *pin) { this->rts_pin_ = pin; }

  /// Set the DTR GPIO pin (from YAML configuration)
  void set_dtr_pin(GPIOPin *pin) { this->dtr_pin_ = pin; }

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  /// Attach the USB UART channel behind this port (from code generation)
  void set_usb_channel(usb_uart::USBUartChannel *channel) { this->usb_channel_ = channel; }
#endif

#ifdef USE_SERIAL_PROXY_HOST_UART
  /// Attach the host UART behind this port (from code generation)
  void set_host_uart(uart::HostUartComponent *host_uart) { this->host_uart_ = host_uart; }
#endif

#ifdef USE_API
  /// Send this port's identity to one client
  void send_identity(api::APIConnection *api_connection);
#endif

#ifdef USE_SERIAL_PROXY_TAP
  /// Attach a traffic observer. At most one, set once at setup time: a later call replaces the
  /// tap. Code generation reserves the proxy's tap with serial_proxy.claim_tap(), which refuses a second one.
  void set_tap(SerialProxyTap *tap) { this->tap_ = tap; }

  /// Write bytes originating from the tap rather than from a client. Bypasses the
  /// subscriber ownership check, but only while the tap is being served bytes -- so a
  /// port in RAW mode with a subscriber attached stays inert. Returns false when the
  /// bytes were dropped for that reason.
  bool write_from_tap(const uint8_t *data, size_t len) {
    if (!this->tap_observing_()) {
      return false;
    }
    this->write_array(data, len);
    return true;
  }

  /// Whether the tap is currently being served bytes. Can flip false with no callback
  /// (a subscriber attaching in RAW mode, or a component on the device holding the port,
  /// say), so a tap should check before starting protocol work and when a reply seems overdue.
  bool tap_is_observed() const { return this->tap_observing_(); }

  /// Resume reading after a tap's needs change. loop() disables itself when there is
  /// neither a subscriber nor a tap that wants the port, so a tap starting fresh work
  /// must ask for it back. Must be called from the main loop.
  void tap_request_port() { this->enable_loop(); }

  /// Whether the underlying device is present. On a USB UART this tracks enumeration, so
  /// a tap can notice the device being unplugged and plugged back in.
  bool is_device_connected() const { return this->parent_->is_connected(); }

  /// Run one read-and-dispatch cycle immediately. Lets a tap make progress before the
  /// main loop is running -- during setup, for instance, while a component is still
  /// blocking on can_proceed(). Must not be called from on_device_rx() or
  /// on_client_tx(): each nested cycle costs a 256-byte stack frame.
  void tap_pump();
#endif

#ifdef USE_SERIAL_PROXY_HOLD
  /// Take the port for a component on the device, so no API client and no tap use it until
  /// the returned hold ends. Refused (empty hold) before this proxy's setup(), while another
  /// hold lasts or while a live client is subscribed; a client whose connection is already
  /// dead is dropped first.
  ///
  /// Main loop only. A holder that works on the port from a task takes the hold here before
  /// starting the task and drops it from the main loop after the task ends. Only a UART that may be
  /// used from a task allows that; usb_uart does not, so its holder stays on the main loop. The previous user's
  /// bytes may still be in the TX buffer: flush() before changing a UART setting. Its unread
  /// replies may still be waiting too: discard what is available before the first exchange. Before
  /// releasing, the holder flushes and restores any UART setting it changed (baud rate,
  /// framing, modem lines): the next client would inherit it. It also waits until the device has
  /// stopped answering: the release drops only the bytes available then, not those on their way.
  /// @param holder Names the holder in the log and in dump_config(). Not null; the pointer is
  ///        kept for the whole hold, so pass a string literal
  SerialProxyHold try_hold(const char *holder);

  /// Whether a component on the device holds the port
  bool is_held() const { return this->holder_ != nullptr; }

  /// Name of the component holding the port, nullptr when it is not held
  const char *holder() const { return this->holder_; }
#endif

 protected:
#ifdef USE_API
  /// Read from UART, hand the bytes to any tap, and forward them to a subscriber
  /// (slow path with a 256-byte stack buffer)
  void read_and_send_(size_t available);

  /// True when the given connection is the live subscriber. Every port operation
  /// (write, configure, modem pins, flush, mode) requires this, so an unsubscribed
  /// client can never share the wire with the subscriber or an active tap.
  bool is_subscriber_(api::APIConnection *api_connection) const { return this->api_connection_ == api_connection; }
#endif

  /// Call f with the UART behind this port if that UART drives the modem lines itself.
  /// Returns false when it cannot. Typed pointers, so the calls are direct.
  template<typename F> bool with_modem_uart_(F &&f) const {
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
    if (this->usb_channel_ != nullptr) {
      f(this->usb_channel_);
      return true;
    }
#endif
#ifdef USE_SERIAL_PROXY_HOST_UART
    if (this->host_uart_ != nullptr) {
      f(this->host_uart_);
      return true;
    }
#endif
    return false;
  }

  /// Send the answer to a configure request
  void send_configure_result_(api::APIConnection *api_connection, SerialProxyResult result);

  /// Forget the subscriber and everything that belongs to its session
  void end_session_();

  /// Ends the session of a subscriber whose connection is dead (closing, not authenticated,
  /// or the API down). False when a subscriber holds the port, also one that subscribed from a
  /// log callback meanwhile; true when the port has no subscriber (any more).
  bool drop_dead_subscriber_();

#ifdef USE_SERIAL_PROXY_HOLD
  friend class SerialProxyHold;
  void release_hold_();
#endif

  /// Time the wire needs for the given number of bytes at the current framing
  uint32_t wire_time_ms_(size_t bytes) const;

#ifdef USE_SERIAL_PROXY_TAP
  /// Return the port to RAW when a subscriber goes away, so the mode never outlives it
  void reset_mode_();
#else
  /// Without a tap, PROTOCOL is refused, so the mode is fixed at RAW and there is
  /// nothing to reset
  void reset_mode_() {}
#endif

#ifdef USE_SERIAL_PROXY_TAP
  /// True when the tap should be shown the traffic passing through this port
  bool tap_observing_() const;
#endif

#ifdef USE_API
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  using IdentityScratch = usb_host::UsbDeviceInfo;
#elif defined(USE_SERIAL_PROXY_HOST_UART)
  using IdentityScratch = uart::HostUsbInfo;
#else
  struct IdentityScratch {};
#endif
  /// Fill an identity message for this port. The message's strings are views into scratch,
  /// so it must outlive the send.
  void fill_identity_(IdentityScratch &scratch, api::SerialProxyIdentity &msg) const;
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  /// The USB device behind this port was attached or removed; report the port's new
  /// identity to every subscribed API client
  void on_usb_connection_changed_(bool connected);

  /// The USB UART finished sending line settings to the device; answer the configure
  /// requests waiting for it
  void on_usb_settings_applied_(bool ok);
#endif

  /// Instance index for identifying this proxy in API messages
  uint32_t instance_index_{0};

  /// Stall spent by writes in the current loop pass, keyed by the pass's cached start time.
  /// Static on purpose: there is one main loop, and writes to different ports that arrive in
  /// the same pass all stall it, so the budget is one per device rather than one per port
  static uint32_t stall_loop_time;
  static uint32_t stall_spent_ms;

  /// Subscribed API client (only one allowed at a time)
  api::APIConnection *api_connection_{nullptr};

#ifdef USE_SERIAL_PROXY_HOLD
  /// Name of the component holding the port, nullptr while it is not held
  const char *holder_{nullptr};
#endif

#ifdef USE_API
  /// Pre-allocated outgoing message; instance field is set once in setup()
  api::SerialProxyDataReceived outgoing_msg_;
#endif

  /// Human-readable port name (points to a string literal in flash)
  const char *name_{nullptr};

  /// Port type
  api::enums::SerialProxyPortType port_type_{};

#ifdef USE_SERIAL_PROXY_TAP
  /// How the bytes passing through are treated; zero is SERIAL_PROXY_MODE_RAW
  api::enums::SerialProxyMode mode_{};
#endif

  /// Optional GPIO pins for modem control
  GPIOPin *rts_pin_{nullptr};
  GPIOPin *dtr_pin_{nullptr};

  /// Current modem pin states
  bool rts_state_{false};
  bool dtr_state_{false};

  /// Set while writes are being trimmed, so a client streaming into a slow port warns once
  bool trim_warned_{false};

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  /// Configure requests from the subscriber still waiting for the USB UART to send the settings
  uint8_t configure_acks_pending_{0};
#endif

#ifdef USE_SERIAL_PROXY_TAP
  SerialProxyTap *tap_{nullptr};
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  /// The USB UART channel behind this port; nullptr on non-USB ports
  usb_uart::USBUartChannel *usb_channel_{nullptr};
#endif

#ifdef USE_SERIAL_PROXY_HOST_UART
  /// The host UART behind this port; nullptr on other ports
  uart::HostUartComponent *host_uart_{nullptr};
#endif
};

}  // namespace esphome::serial_proxy

#endif  // USE_SERIAL_PROXY
