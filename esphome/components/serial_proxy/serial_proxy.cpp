#include "serial_proxy.h"

#ifdef USE_SERIAL_PROXY

#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cinttypes>
#include "esphome/core/util.h"

#ifdef USE_API
#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/api_server.h"
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
#include "esphome/components/usb_uart/usb_uart.h"
#endif

#ifdef USE_SERIAL_PROXY_HOST_UART
#include "esphome/components/uart/uart_component_host.h"
#endif

namespace esphome::serial_proxy {

ESPHOME_LOG_TAG(TAG, "serial_proxy");

uint32_t SerialProxy::stall_loop_time = 0;
uint32_t SerialProxy::stall_spent_ms = 0;

void SerialProxy::setup() {
  // Set up modem control pins if configured
  setup_output_pin(this->rts_pin_, this->rts_state_);
  setup_output_pin(this->dtr_pin_, this->dtr_state_);
#ifdef USE_API
  // instance_index_ is fixed at registration time; pre-set it so loop() only needs to update data
  this->outgoing_msg_.instance = this->instance_index_;
#endif
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  if (this->usb_channel_ != nullptr) {
    this->usb_channel_->get_parent()->add_on_connection_callback(
        [this](bool connected) { this->on_usb_connection_changed_(connected); });
    this->usb_channel_->add_on_settings_applied_callback([this](bool ok) { this->on_usb_settings_applied_(ok); });
  }
#endif
#ifdef USE_SERIAL_PROXY_TAP
  // A tap sets itself up before this runs (its setup priority is higher), so it may
  // already be waiting on the port -- a boot-time handshake with the device, say. Leaving
  // the loop enabled is what lets that finish; without it the tap would stall until a
  // client happened to subscribe.
  if (this->tap_ != nullptr && this->tap_->tap_needs_port()) {
    return;
  }
#endif
  // No subscriber at startup; disable loop until a client subscribes
  this->disable_loop();
}

#ifdef USE_SERIAL_PROXY_TAP
void SerialProxy::reset_mode_() {
  // The mode belongs to a session, not to the port. Carrying a departed client's choice
  // over to the next one would inject protocol bytes into a stream that never asked for
  // them -- a firmware upload, or any client built before this request existed and so
  // unable to turn it off. Guessing RAW is the safe direction: a client that wanted
  // protocol handling and did not ask for it merely sends its own acknowledgements.
  if (this->mode_ == api::enums::SERIAL_PROXY_MODE_RAW) {
    return;
  }
  this->mode_ = api::enums::SERIAL_PROXY_MODE_RAW;
  ESP_LOGD(TAG, "Session ended, returned serial proxy [%" PRIu32 "] to RAW mode", this->instance_index_);
}
#endif

void SerialProxy::end_session_() {
  this->api_connection_ = nullptr;
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  // Answers owed to the departed client must not reach the next one
  this->configure_acks_pending_ = 0;
#endif
  // Last: it logs, and a log callback can start the next session
  this->reset_mode_();
}

bool SerialProxy::drop_dead_subscriber_() {
#ifdef USE_API
  if (this->api_connection_ == nullptr) {
    return true;
  }
  // A living subscriber keeps exclusive access. A request can come before loop() noticed
  // the connection died (e.g. the client crashed and reconnected quickly); the newcomer
  // then takes over instead of being locked out.
  if (!this->api_connection_->is_marked_for_removal() && this->api_connection_->is_authenticated() &&
      api_is_connected()) {
    return false;
  }
  // End the dead client's session before the warning: its callbacks may subscribe a new client
  // or take a hold, and that must survive
  this->end_session_();
  ESP_LOGW(TAG, "Subscriber of serial proxy [%" PRIu32 "] disconnected; ended its session", this->instance_index_);
  return this->api_connection_ == nullptr;
#else
  return true;
#endif
}

#ifdef USE_SERIAL_PROXY_HOLD
static constexpr uint32_t HOLD_WARNING_INTERVAL_MS = 5 * 60 * 1000;
static constexpr uint32_t HOLD_WARNING_INTERVAL_ID = 0;

void SerialProxyHold::release() {
  if (this->proxy_ != nullptr) {
    std::exchange(this->proxy_, nullptr)->release_hold_();
  }
}

SerialProxyHold SerialProxy::try_hold(const char *holder) {
  // Before setup() the modem lines are not set up yet, and setup() would change them under the holder.
  // The dead subscriber goes first: its warning can run callbacks, which could take a hold meanwhile.
  if (!this->is_ready() || !this->drop_dead_subscriber_() || this->is_held()) {
    return SerialProxyHold();
  }
  this->holder_ = holder;
  ESP_LOGD(TAG, "Serial proxy [%" PRIu32 "] held by %s", this->instance_index_, holder);
  // A hold that outlives its purpose locks every client out until reboot; say so
  const uint32_t since = millis();
  this->set_interval(HOLD_WARNING_INTERVAL_ID, HOLD_WARNING_INTERVAL_MS, [this, since]() {
    // The first run comes within a few seconds (the scheduler spreads intervals), not after one period
    if (millis() - since < HOLD_WARNING_INTERVAL_MS) {
      return;
    }
    ESP_LOGW(TAG, "Serial proxy [%" PRIu32 "] held by %s for %" PRIu32 " min", this->instance_index_, this->holder_,
             (millis() - since) / 60000);
  });
  // The holder reads the UART now. loop() stops itself while the port is held, which it must do
  // anyway: tap_request_port() can enable the loop again during a hold.
  return SerialProxyHold(this);
}

void SerialProxy::release_hold_() {
  ESP_LOGD(TAG, "Serial proxy [%" PRIu32 "] released by %s", this->instance_index_, this->holder_);
  this->cancel_interval(HOLD_WARNING_INTERVAL_ID);
  // Whatever the holder's exchange left behind must not reach the next client. Only what is
  // waiting now: chasing bytes that keep arriving could hold the main loop forever.
  // Still held while draining: a UART read can run automations, which could take a hold.
  if (!this->read_available_chunks<SERIAL_PROXY_MAX_READ_SIZE>([](const uint8_t *, size_t) {})) {
    ESP_LOGW(TAG, "Serial proxy [%" PRIu32 "] could not drain the port; the next client may see stale bytes",
             this->instance_index_);
  }
  this->holder_ = nullptr;
#ifdef USE_SERIAL_PROXY_TAP
  if (this->tap_ != nullptr && this->tap_->tap_needs_port()) {
    this->enable_loop();
  }
#endif
}
#endif

void SerialProxy::loop() {
#ifdef USE_API
  this->drop_dead_subscriber_();
  // With no subscriber there is normally nothing to do, but a tap may still need the port
  // read -- it does its protocol work precisely while nobody else is listening.
  // A hold implies no subscriber, so it is checked here, after the disconnect warning:
  // that can run callbacks, which could take a hold meanwhile.
  if (this->api_connection_ == nullptr) [[unlikely]] {
#ifdef USE_SERIAL_PROXY_TAP
    if (this->tap_ == nullptr || !this->tap_->tap_needs_port()
#ifdef USE_SERIAL_PROXY_HOLD
        || this->is_held()
#endif
    ) {
      this->disable_loop();
      return;
    }
#else
    this->disable_loop();
    return;
#endif
  }

  // Read available data from UART and forward to subscribed client
  size_t available = this->available();
  if (available == 0)
    return;

  this->read_and_send_(available);
#endif
}

#ifdef USE_API
void __attribute__((noinline)) SerialProxy::read_and_send_(size_t available) {
  // A message the subscriber's connection cannot take is lost, so the bytes stay in the
  // UART's buffer until it can. A tap is still served: its answers must not wait on the network.
  if (this->api_connection_ != nullptr &&
#ifdef USE_SERIAL_PROXY_TAP
      !this->tap_observing_() &&
#endif
      !this->api_connection_->try_to_clear_buffer(false)) {
    return;
  }

  // Read in chunks up to SERIAL_PROXY_MAX_READ_SIZE
  uint8_t buffer[SERIAL_PROXY_MAX_READ_SIZE];
  size_t to_read = std::min(available, sizeof(buffer));

  if (!this->read_array(buffer, to_read))
    return;

#ifdef USE_SERIAL_PROXY_TAP
  // Before forwarding, so a tap that answers the device (an acknowledgement, say) is not
  // waiting on the network round trip to a subscriber that may not even exist.
  if (this->tap_observing_()) {
    this->tap_->on_device_rx(buffer, to_read);
  }
#endif

  if (this->api_connection_ == nullptr) {
    return;
  }
  this->outgoing_msg_.set_data(buffer, to_read);
  this->api_connection_->send_serial_proxy_data(this->outgoing_msg_);
}
#endif

#ifdef USE_SERIAL_PROXY_TAP

bool SerialProxy::tap_observing_() const {
  if (this->tap_ == nullptr) {
    return false;
  }
#ifdef USE_SERIAL_PROXY_HOLD
  // A component on the device has the wire; the tap would eat its replies or inject into its exchange
  if (this->is_held()) {
    return false;
  }
#endif
  // With no subscriber, a tap doing its own protocol work (the boot-time handshake with
  // the device, say) is served regardless of mode -- nobody has chosen one yet. Once a
  // subscriber holds the port, the mode alone decides, so RAW stays inert.
  if (this->api_connection_ == nullptr && this->tap_->tap_needs_port()) {
    return true;
  }
  // Otherwise the mode decides. RAW must be inert: a client that flips to RAW before
  // flashing firmware is entitled to a byte pipe with nothing injecting protocol bytes
  // into it, and "the tap turned out not to recognise the stream" is not good enough.
  return this->mode_ == api::enums::SERIAL_PROXY_MODE_PROTOCOL;
}

void SerialProxy::tap_pump() {
#ifdef USE_API
  // Nothing would consume the bytes; leave them in the FIFO. This includes a hold: it
  // implies no subscriber, and the tap is not observing then.
  if (!this->tap_observing_() && this->api_connection_ == nullptr) {
    return;
  }
  const size_t available = this->available();
  if (available > 0) {
    this->read_and_send_(available);
  }
#endif
}
#endif

void SerialProxy::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Serial Proxy [%" PRIu32 "]:\n"
                "  Name: %s\n"
                "  Port Type: %s\n"
                "  RTS Pin: %s\n"
                "  DTR Pin: %s",
                this->instance_index_, this->name_ != nullptr ? this->name_ : "",
                this->port_type_ == api::enums::SERIAL_PROXY_PORT_TYPE_RS485        ? LOG_STR_LITERAL("RS485")
                : this->port_type_ == api::enums::SERIAL_PROXY_PORT_TYPE_RS232      ? LOG_STR_LITERAL("RS232")
                : this->port_type_ == api::enums::SERIAL_PROXY_PORT_TYPE_USB_SERIAL ? LOG_STR_LITERAL("USB_SERIAL")
                                                                                    : LOG_STR_LITERAL("TTL"),
                this->rts_pin_ != nullptr ? LOG_STR_LITERAL("configured") : LOG_STR_LITERAL("not configured"),
                this->dtr_pin_ != nullptr ? LOG_STR_LITERAL("configured") : LOG_STR_LITERAL("not configured"));
#ifdef USE_SERIAL_PROXY_HOLD
  if (this->is_held()) {
    ESP_LOGCONFIG(TAG, "  Held by: %s", this->holder_);
  }
#endif
}

void SerialProxy::configure(api::APIConnection *api_connection, uint32_t baudrate, bool flow_control, uint8_t parity,
                            uint8_t stop_bits, uint8_t data_size) {
#ifdef USE_API
  if (!this->is_subscriber_(api_connection)) {
    ESP_LOGW(TAG, "Ignoring configure request from client without port subscription [%" PRIu32 "]",
             this->instance_index_);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE);
    return;
  }
#endif
  ESP_LOGD(TAG,
           "Configuring serial proxy [%" PRIu32 "]: baud=%" PRIu32 ", flow_ctrl=%s, parity=%" PRIu8 ", stop=%" PRIu8
           ", data=%" PRIu8,
           this->instance_index_, baudrate, YESNO(flow_control), parity, stop_bits, data_size);

  auto *uart_comp = this->parent_;
  if (uart_comp == nullptr) {
    ESP_LOGE(TAG, "UART component not available");
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_ERROR);
    return;
  }

  // Validate all parameters before applying any (values come from a remote client)
  if (baudrate == 0) {
    ESP_LOGW(TAG, "Invalid baud rate: 0");
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_INVALID_ARGUMENT);
    return;
  }
  if (stop_bits < 1 || stop_bits > 2) {
    ESP_LOGW(TAG, "Invalid stop bits: %u (must be 1 or 2)", stop_bits);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_INVALID_ARGUMENT);
    return;
  }
  if (data_size < 5 || data_size > 8) {
    ESP_LOGW(TAG, "Invalid data bits: %u (must be 5-8)", data_size);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_INVALID_ARGUMENT);
    return;
  }
  if (parity > 2) {
    ESP_LOGW(TAG, "Invalid parity: %u (must be 0-2)", parity);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_INVALID_ARGUMENT);
    return;
  }
  // The API carries only RTS/CTS, as CRTSCTS does
  const uart::UARTFlowControl uart_flow_control =
      flow_control ? uart::UART_FLOW_CONTROL_RTS_CTS : uart::UART_FLOW_CONTROL_NONE;

  // Skip a no-op reconfigure. Clients routinely re-send identical settings on every
  // port open, and on a USB UART each apply is a CDC SET_LINE_CODING control transfer.
  // Some bridges watch line-coding changes as a signalling channel (a magic baud
  // sequence to enter a bootloader, say), so redundant applies are not harmless.
  static const uart::UARTParityOptions PARITY_MAP[] = {
      uart::UART_CONFIG_PARITY_NONE,
      uart::UART_CONFIG_PARITY_EVEN,
      uart::UART_CONFIG_PARITY_ODD,
  };
  bool unchanged = uart_comp->get_baud_rate() == baudrate && uart_comp->get_stop_bits() == stop_bits &&
                   uart_comp->get_data_bits() == data_size && uart_comp->get_parity() == PARITY_MAP[parity] &&
                   uart_comp->get_flow_control() == uart_flow_control;
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  // The same settings may still be on their way to the device
  if (unchanged && this->configure_acks_pending_ > 0) {
    this->configure_acks_pending_++;
    return;
  }
  // The stored settings may not have reached the device yet, or a run that sent them failed
  if (this->usb_channel_ != nullptr && !this->usb_channel_->settings_applied())
    unchanged = false;
#endif
  if (unchanged) {
    ESP_LOGV(TAG, "Settings unchanged, skipping reconfigure [%" PRIu32 "]", this->instance_index_);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_OK);
    return;
  }

#if defined(USE_UART_LOAD_SETTINGS) && defined(USE_LIBRETINY)
  // Put back if the core cannot use the requested framing, so a refused request changes nothing
  const uint32_t old_baudrate = uart_comp->get_baud_rate();
  const uint8_t old_stop_bits = uart_comp->get_stop_bits();
  const uint8_t old_data_size = uart_comp->get_data_bits();
  const uart::UARTParityOptions old_parity = uart_comp->get_parity();
  const uart::UARTFlowControl old_flow_control = uart_comp->get_flow_control();
#endif

  // Apply validated parameters
  uart_comp->set_baud_rate(baudrate);
  uart_comp->set_stop_bits(stop_bits);
  uart_comp->set_data_bits(data_size);

  uart_comp->set_parity(PARITY_MAP[parity]);
  uart_comp->set_flow_control(uart_flow_control);

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  // A USB UART sends the settings to the device later, from its loop. Answer once they
  // are there, so bytes the client writes after the answer use them
  if (this->usb_channel_ != nullptr) {
    this->configure_acks_pending_++;
    uart_comp->load_settings(true);
    return;
  }
#endif
#ifdef USE_UART_LOAD_SETTINGS
  uart_comp->load_settings(true);
#ifdef USE_LIBRETINY
  // A LibreTiny UART puts back the framing it cannot use (LN882x runs only 8N1)
  if (uart_comp->get_data_bits() != data_size || uart_comp->get_parity() != PARITY_MAP[parity] ||
      uart_comp->get_stop_bits() != stop_bits) {
    uart_comp->set_baud_rate(old_baudrate);
    uart_comp->set_stop_bits(old_stop_bits);
    uart_comp->set_data_bits(old_data_size);
    uart_comp->set_parity(old_parity);
    uart_comp->set_flow_control(old_flow_control);
    uart_comp->load_settings(false);
    this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_NOT_SUPPORTED);
    return;
  }
#endif
#endif
  this->send_configure_result_(api_connection, SerialProxyResult::SERIAL_PROXY_RESULT_OK);
}

void SerialProxy::send_configure_result_(api::APIConnection *api_connection, SerialProxyResult result) {
#ifdef USE_API
  api_connection->send_serial_proxy_configure_result(this->instance_index_, result);
#endif
}

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
void SerialProxy::on_usb_settings_applied_(bool ok) {
  const SerialProxyResult result =
      ok ? SerialProxyResult::SERIAL_PROXY_RESULT_OK : SerialProxyResult::SERIAL_PROXY_RESULT_ERROR;
  while (this->configure_acks_pending_ > 0) {
    this->configure_acks_pending_--;
    this->send_configure_result_(this->api_connection_, result);
  }
}
#endif

SerialProxyResult SerialProxy::set_mode_from_client(api::APIConnection *api_connection,
                                                    api::enums::SerialProxyMode mode) {
#ifdef USE_API
  // Only the live subscriber may change the mode, so the mode cannot outlive a session
  if (!this->is_subscriber_(api_connection)) {
    ESP_LOGW(TAG, "Ignoring mode request from client without port subscription [%" PRIu32 "]", this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE;
  }
#endif
  // Values come from a remote client
  if (mode != api::enums::SERIAL_PROXY_MODE_RAW && mode != api::enums::SERIAL_PROXY_MODE_PROTOCOL) {
    ESP_LOGW(TAG, "Invalid mode: %" PRIu32, static_cast<uint32_t>(mode));
    return SerialProxyResult::SERIAL_PROXY_RESULT_INVALID_ARGUMENT;
  }
  // PROTOCOL on a port with no tap would be a silent no-op; refuse so the client knows
#ifdef USE_SERIAL_PROXY_TAP
  const bool has_tap = this->tap_ != nullptr;
#else
  const bool has_tap = false;
#endif
  if (mode == api::enums::SERIAL_PROXY_MODE_PROTOCOL && !has_tap) {
    ESP_LOGW(TAG, "No tap on serial proxy [%" PRIu32 "]; PROTOCOL mode unavailable", this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_NOT_SUPPORTED;
  }
  ESP_LOGD(TAG, "Serial proxy [%" PRIu32 "] mode set to %s", this->instance_index_,
           mode == api::enums::SERIAL_PROXY_MODE_PROTOCOL ? LOG_STR_LITERAL("PROTOCOL") : LOG_STR_LITERAL("RAW"));
#ifdef USE_SERIAL_PROXY_TAP
  const bool entering_protocol_mode =
      this->mode_ != api::enums::SERIAL_PROXY_MODE_PROTOCOL && mode == api::enums::SERIAL_PROXY_MODE_PROTOCOL;
  const bool leaving_protocol_mode =
      this->mode_ != api::enums::SERIAL_PROXY_MODE_RAW && mode == api::enums::SERIAL_PROXY_MODE_RAW;
  this->mode_ = mode;

  if (entering_protocol_mode && this->tap_ != nullptr) {
    this->tap_->on_protocol_enabled();
  }

  // Only for an explicit client request, not for reset_mode_() at the end of a session:
  // an ordinary disconnect says nothing about the device, whereas a client deliberately
  // asking for raw bytes usually precedes changing what the device is.
  if (leaving_protocol_mode && this->tap_ != nullptr) {
    this->tap_->on_protocol_disabled();
  }
#endif
  return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
}

void SerialProxy::write_from_client(api::APIConnection *api_connection, const uint8_t *data, size_t len) {
#ifdef USE_API
  // Bytes from anyone but the live subscriber would interleave with the subscriber's
  // traffic -- or with an active tap's -- on the wire
  if (!this->is_subscriber_(api_connection)) {
    if (this->api_connection_ != nullptr) {
      ESP_LOGW(TAG, "Ignoring write from client that does not hold serial proxy [%" PRIu32 "]", this->instance_index_);
    } else {
      // A legacy client streaming writes without subscribing would flood WARN, one per
      // request; writes are the only high-rate, unacknowledged operation, so keep this
      // visible without drowning the log
      ESP_LOGV(TAG, "Ignoring write from client without port subscription [%" PRIu32 "]", this->instance_index_);
    }
    return;
  }
#endif
  if (data == nullptr || len == 0)
    return;
  // Whatever the driver cannot buffer stalls the main loop for its wire time. At high baud
  // rates that is brief and losing nothing is worth it; at low ones it would trip the
  // watchdog, so cap the stall and drop the rest. The cap covers the whole loop pass:
  // several writes can arrive in one, and each alone might stay under it.
  const size_t free = this->parent_->available_for_write();
  bool trimmed = false;
  if (len > free) {
    const uint32_t loop_time = App.get_loop_component_start_time();
    if (loop_time != stall_loop_time) {
      stall_loop_time = loop_time;
      stall_spent_ms = 0;
    }
    const uint32_t stall_ms = this->wire_time_ms_(len - free);
    trimmed = stall_spent_ms + stall_ms > SERIAL_PROXY_MAX_WRITE_STALL_MS;
    if (trimmed && !this->trim_warned_) {
      ESP_LOGW(TAG,
               "TX buffer full on serial proxy [%" PRIu32 "]: dropping %zu of %zu bytes (would stall %" PRIu32
               " ms at %" PRIu32 " baud); raise the UART tx_buffer_size or pace writes",
               this->instance_index_, len - free, len, stall_ms, this->parent_->get_baud_rate());
    }
    if (trimmed) {
      len = free;
    } else {
      stall_spent_ms += stall_ms;
    }
  }
  this->trim_warned_ = trimmed;
  if (len == 0)
    return;
  this->write_array(data, len);

#ifdef USE_SERIAL_PROXY_TAP
  // After the write, so the tap observes the same ordering the device does
  if (this->tap_observing_()) {
    this->tap_->on_client_tx(data, len);
  }
#endif
}

uint32_t SerialProxy::wire_time_ms_(size_t bytes) const {
  const uint32_t bits_per_byte = 1 + this->parent_->get_data_bits() + this->parent_->get_stop_bits() +
                                 (this->parent_->get_parity() != uart::UART_CONFIG_PARITY_NONE ? 1 : 0);
  return static_cast<uint64_t>(bytes) * bits_per_byte * 1000 / std::max<uint32_t>(this->parent_->get_baud_rate(), 1);
}

SerialProxyResult SerialProxy::set_modem_pins(api::APIConnection *api_connection, uint32_t line_states) {
#ifdef USE_API
  if (!this->is_subscriber_(api_connection)) {
    ESP_LOGW(TAG, "Ignoring modem pin request from client without port subscription [%" PRIu32 "]",
             this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE;
  }
#endif
  // Asserting a pin that is not configured must fail so the client learns the signal never
  // reached the wire; deasserting an absent pin is harmless and stays allowed. Clients can
  // avoid this by masking against SerialProxyInfo.configured_line_states.
  if ((line_states & ~this->get_configured_modem_pins()) != 0) {
    ESP_LOGW(TAG, "Requested modem pin not configured on serial proxy [%" PRIu32 "]", this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_NOT_SUPPORTED;
  }
  const bool rts = (line_states & SERIAL_PROXY_LINE_STATE_FLAG_RTS) != 0;
  const bool dtr = (line_states & SERIAL_PROXY_LINE_STATE_FLAG_DTR) != 0;
  ESP_LOGV(TAG, "Setting modem pins [%" PRIu32 "]: RTS=%s, DTR=%s", this->instance_index_, ONOFF(rts), ONOFF(dtr));

  // The UART goes first, so a failure leaves every line as it was. A line with a GPIO pin keeps
  // the UART's current state; with both on GPIO there is nothing to send
  bool applied = true;
  if (this->rts_pin_ == nullptr || this->dtr_pin_ == nullptr) {
    this->with_modem_uart_([this, dtr, rts, &applied](auto *uart) {
      applied = uart->set_modem_control(this->dtr_pin_ != nullptr ? uart->get_dtr() : dtr,
                                        this->rts_pin_ != nullptr ? uart->get_rts() : rts);
    });
  }
  if (!applied) {
    ESP_LOGW(TAG, "Modem pins did not reach the UART on serial proxy [%" PRIu32 "]", this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_ERROR;
  }
  if (this->rts_pin_ != nullptr) {
    this->rts_state_ = rts;
    this->rts_pin_->digital_write(rts);
  }
  if (this->dtr_pin_ != nullptr) {
    this->dtr_state_ = dtr;
    this->dtr_pin_->digital_write(dtr);
  }
  return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
}

#ifdef USE_API
void SerialProxy::send_identity(api::APIConnection *api_connection) {
  IdentityScratch scratch;
  api::SerialProxyIdentity msg{};
  this->fill_identity_(scratch, msg);
  api_connection->send_serial_proxy_identity(msg);
}

void SerialProxy::fill_identity_([[maybe_unused]] IdentityScratch &scratch, api::SerialProxyIdentity &msg) const {
  msg.instance = this->instance_index_;
#ifdef USE_SERIAL_PROXY_USB_IDENTITY
  // The define is global, so a hardware UART port in the same config also gets here
  if (this->usb_channel_ != nullptr) {
    msg.source = api::enums::SERIAL_PROXY_IDENTITY_SOURCE_USB;
    // Covers a removed device, a channel the device has no CDC function for and a failed channel setup
    auto *client = this->usb_channel_->get_parent();
    // A device still being set up is not connected yet: its removal would not be reported
    if (!this->usb_channel_->is_connected() || !client->is_connected()) {
      return;
    }
    const uint8_t interface_number = this->usb_channel_->get_interface_number();
    msg.flags = api::enums::SERIAL_PROXY_IDENTITY_FLAG_CONNECTED;
    if (!client->get_device_info(scratch)) {
      msg.flags |= api::enums::SERIAL_PROXY_IDENTITY_FLAG_ERROR;
      return;
    }
    msg.usb.vendor_id = scratch.vendor_id;
    msg.usb.product_id = scratch.product_id;
    msg.usb.bcd_device = scratch.bcd_device;
    msg.usb.interface_number = interface_number;
    msg.usb.interface_class = this->usb_channel_->get_interface_class();
    msg.usb.port_number = this->usb_channel_->get_port_number();
    msg.usb.interface_description = StringRef(this->usb_channel_->get_interface_description());
    msg.manufacturer = StringRef(scratch.manufacturer);
    msg.product = StringRef(scratch.product);
    msg.serial_number = StringRef(scratch.serial_number);
    return;
  }
#endif
#ifdef USE_SERIAL_PROXY_HOST_UART
  // The define is global, so a port on another kind of UART also gets here
  if (this->host_uart_ != nullptr) {
    if (!this->host_uart_->get_usb_info(scratch)) {
      // Checked after the lookup, so that a device removed during it is not taken for a port
      // that is not on USB. Whether a missing port is a USB port is unknown, but only USB has
      // a way to say that nothing is connected, which lets clients leave the port out.
      if (!this->host_uart_->is_connected()) {
        msg.source = api::enums::SERIAL_PROXY_IDENTITY_SOURCE_USB;
      }
      return;
    }
    msg.source = api::enums::SERIAL_PROXY_IDENTITY_SOURCE_USB;
    msg.flags = api::enums::SERIAL_PROXY_IDENTITY_FLAG_CONNECTED;
    msg.usb.vendor_id = scratch.vendor_id;
    msg.usb.product_id = scratch.product_id;
    msg.usb.bcd_device = scratch.bcd_device;
    msg.usb.interface_number = scratch.interface_number;
    msg.usb.interface_class = scratch.interface_class;
    msg.usb.port_number = scratch.port_number;
    msg.usb.interface_description = StringRef(scratch.interface_description);
    msg.manufacturer = StringRef(scratch.manufacturer);
    msg.product = StringRef(scratch.product);
    msg.serial_number = StringRef(scratch.serial_number);
    return;
  }
#endif
  // Zero-initialized message: source NONE, no flags
}
#endif

#ifdef USE_SERIAL_PROXY_USB_IDENTITY
void SerialProxy::on_usb_connection_changed_(bool connected) {
  ESP_LOGD(TAG, "USB device %s serial proxy [%" PRIu32 "]",
           connected ? LOG_STR_LITERAL("attached to") : LOG_STR_LITERAL("removed from"), this->instance_index_);
#ifdef USE_SERIAL_PROXY_TAP
  // Before telling clients, so a tap never acknowledges a frame from the old device after
  // a client has been told it is gone. The subscriber and the mode stay: both belong to
  // the client's session, and only the client knows whether that session is over.
  if (!connected && this->tap_ != nullptr) {
    this->tap_->on_device_disconnected();
  }
#endif
#ifdef USE_API
  if (api::global_api_server == nullptr) {
    return;
  }
  IdentityScratch scratch;
  api::SerialProxyIdentity msg{};
  this->fill_identity_(scratch, msg);
  api::global_api_server->send_serial_proxy_identity(msg);
#endif
}
#endif

uint32_t SerialProxy::get_modem_pins() const {
  bool rts = this->rts_state_;
  bool dtr = this->dtr_state_;
  this->with_modem_uart_([this, &rts, &dtr](auto *uart) {
    if (this->rts_pin_ == nullptr)
      rts = uart->get_rts();
    if (this->dtr_pin_ == nullptr)
      dtr = uart->get_dtr();
  });
  return (rts ? static_cast<uint32_t>(SERIAL_PROXY_LINE_STATE_FLAG_RTS) : 0u) |
         (dtr ? static_cast<uint32_t>(SERIAL_PROXY_LINE_STATE_FLAG_DTR) : 0u);
}

SerialProxyResult SerialProxy::flush_port(api::APIConnection *api_connection) {
#ifdef USE_API
  // Flushing stalls the port, so it gets the same ownership check as writes
  if (!this->is_subscriber_(api_connection)) {
    ESP_LOGW(TAG, "Ignoring flush from client without port subscription [%" PRIu32 "]", this->instance_index_);
    return SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE;
  }
#endif
  ESP_LOGV(TAG, "Flushing serial proxy [%" PRIu32 "]", this->instance_index_);
  switch (this->flush()) {
    case uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS:
      return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
    case uart::UARTFlushResult::UART_FLUSH_RESULT_ASSUMED_SUCCESS:
      return SerialProxyResult::SERIAL_PROXY_RESULT_ASSUMED_SUCCESS;
    case uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT:
      return SerialProxyResult::SERIAL_PROXY_RESULT_TIMEOUT;
    case uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED:
      return SerialProxyResult::SERIAL_PROXY_RESULT_ERROR;
  }
  return SerialProxyResult::SERIAL_PROXY_RESULT_ERROR;  // Unreachable; all enum values handled above
}

#ifdef USE_API
SerialProxyResult SerialProxy::serial_proxy_request(api::APIConnection *api_connection,
                                                    api::enums::SerialProxyRequestType type) {
  switch (type) {
    case api::enums::SERIAL_PROXY_REQUEST_TYPE_SUBSCRIBE:
      if (this->api_connection_ == api_connection) {
        ESP_LOGV(TAG, "API connection is already subscribed to serial proxy [%" PRIu32 "]", this->instance_index_);
        return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
      }
      if (!this->drop_dead_subscriber_()) {
        ESP_LOGE(TAG, "Only one API subscription is allowed at a time");
        return SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE;
      }
#ifdef USE_SERIAL_PROXY_HOLD
      // After dropping a dead subscriber: its warning can run callbacks, which could take a hold meanwhile
      if (this->is_held()) {
        ESP_LOGW(TAG, "Serial proxy [%" PRIu32 "] is held by %s; refusing subscription", this->instance_index_,
                 this->holder_);
        return SerialProxyResult::SERIAL_PROXY_RESULT_PORT_IN_USE;
      }
#endif
      this->api_connection_ = api_connection;
      this->enable_loop();
      ESP_LOGV(TAG, "API connection subscribed to serial proxy [%" PRIu32 "]", this->instance_index_);
      return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
    case api::enums::SERIAL_PROXY_REQUEST_TYPE_UNSUBSCRIBE:
      // Unsubscribe is idempotent: not being subscribed is not an error
      if (this->api_connection_ != api_connection) {
        ESP_LOGV(TAG, "API connection is not subscribed to serial proxy [%" PRIu32 "]", this->instance_index_);
        return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
      }
      this->end_session_();
      // Before setup(), disable_loop() would mark this component done and setup() would never run.
      // end_session_() logs, and a log callback may have subscribed the next client, which needs the loop.
      if (!this->is_ready() || this->api_connection_ != nullptr) {
        return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
      }
#ifdef USE_SERIAL_PROXY_TAP
      // Keep the loop alive for a tap that still needs the port (mirrors loop())
      if (this->tap_ == nullptr || !this->tap_->tap_needs_port()) {
        this->disable_loop();
      }
#else
      this->disable_loop();
#endif
      ESP_LOGV(TAG, "API connection unsubscribed from serial proxy [%" PRIu32 "]", this->instance_index_);
      return SerialProxyResult::SERIAL_PROXY_RESULT_OK;
    default:
      ESP_LOGW(TAG, "Unknown serial proxy request type: %" PRIu32, static_cast<uint32_t>(type));
      return SerialProxyResult::SERIAL_PROXY_RESULT_NOT_SUPPORTED;
  }
}
#endif

}  // namespace esphome::serial_proxy

#endif  // USE_SERIAL_PROXY
