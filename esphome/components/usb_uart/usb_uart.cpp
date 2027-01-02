// Should not be needed, but it's required to pass CI clang-tidy checks
#if defined(USE_ESP32_VARIANT_ESP32P4) || defined(USE_ESP32_VARIANT_ESP32S2) || defined(USE_ESP32_VARIANT_ESP32S3) || \
    defined(USE_ESP32_VARIANT_ESP32S31) || defined(USE_ESP32_VARIANT_ESP32H4)
#include "usb_uart.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <cinttypes>
#include <cstring>

namespace esphome::usb_uart {

static constexpr uint32_t INPUT_RETRY_DELAY_MS = 100;

/**
 *
 * Given a configuration, look for the required interfaces defining a CDC-ACM device
 * @param config_desc The configuration descriptor
 * @param intf_idx The index of the interface to be examined
 * @return
 */
static optional<CdcEps> get_cdc(const usb_config_desc_t *config_desc, uint8_t intf_idx) {
  int conf_offset, ep_offset;
  // look for an interface with an interrupt endpoint (notify), and one with two bulk endpoints (data in/out)
  CdcEps eps{};
  for (;;) {
    const auto *intf_desc = usb_parse_interface_descriptor(config_desc, intf_idx++, 0, &conf_offset);
    if (!intf_desc) {
      ESP_LOGE(TAG, "usb_parse_interface_descriptor failed");
      return nullopt;
    }
    ESP_LOGD(TAG, "intf_desc: bInterfaceClass=%02X, bInterfaceSubClass=%02X, bInterfaceProtocol=%02X, bNumEndpoints=%d",
             intf_desc->bInterfaceClass, intf_desc->bInterfaceSubClass, intf_desc->bInterfaceProtocol,
             intf_desc->bNumEndpoints);
    for (uint8_t i = 0; i != intf_desc->bNumEndpoints; i++) {
      ep_offset = conf_offset;
      const auto *ep = usb_parse_endpoint_descriptor_by_index(intf_desc, i, config_desc->wTotalLength, &ep_offset);
      if (!ep) {
        ESP_LOGE(TAG, "Ran out of interfaces at %d before finding all endpoints", i);
        return nullopt;
      }
      ESP_LOGD(TAG, "ep: bEndpointAddress=%02X, bmAttributes=%02X", ep->bEndpointAddress, ep->bmAttributes);
      if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_INT) {
        eps.notify_ep = ep;
        eps.interrupt_interface_number = intf_desc->bInterfaceNumber;
        eps.interrupt_interface_class = intf_desc->bInterfaceClass;
      } else if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK && ep->bEndpointAddress & usb_host::USB_DIR_IN &&
                 (eps.bulk_interface_number == usb_host::NO_INTERFACE ||
                  eps.bulk_interface_number == intf_desc->bInterfaceNumber)) {
        eps.in_ep = ep;
        eps.bulk_interface_number = intf_desc->bInterfaceNumber;
        eps.bulk_interface_class = intf_desc->bInterfaceClass;
      } else if (ep->bmAttributes == USB_BM_ATTRIBUTES_XFER_BULK && !(ep->bEndpointAddress & usb_host::USB_DIR_IN) &&
                 (eps.bulk_interface_number == usb_host::NO_INTERFACE ||
                  eps.bulk_interface_number == intf_desc->bInterfaceNumber)) {
        eps.out_ep = ep;
        eps.bulk_interface_number = intf_desc->bInterfaceNumber;
        eps.bulk_interface_class = intf_desc->bInterfaceClass;
      } else {
        ESP_LOGE(TAG, "Unexpected endpoint attributes: %02X", ep->bmAttributes);
        continue;
      }
    }
    if (eps.in_ep != nullptr && eps.out_ep != nullptr && eps.notify_ep != nullptr)
      return eps;
  }
}

std::vector<CdcEps> USBUartTypeCdcAcm::parse_descriptors(usb_device_handle_t dev_hdl) {
  const usb_config_desc_t *config_desc;
  const usb_device_desc_t *device_desc;
  int desc_offset = 0;
  std::vector<CdcEps> cdc_devs{};

  // Get required descriptors
  if (usb_host_get_device_descriptor(dev_hdl, &device_desc) != ESP_OK) {
    ESP_LOGE(TAG, "get_device_descriptor failed");
    return {};
  }
  if (usb_host_get_active_config_descriptor(dev_hdl, &config_desc) != ESP_OK) {
    ESP_LOGE(TAG, "get_active_config_descriptor failed");
    return {};
  }
  if (device_desc->bDeviceClass == USB_CLASS_COMM || device_desc->bDeviceClass == USB_CLASS_VENDOR_SPEC) {
    // single CDC-ACM device
    if (auto eps = get_cdc(config_desc, 0)) {
      ESP_LOGV(TAG, "Found CDC-ACM device");
      cdc_devs.push_back(*eps);
    }
    return cdc_devs;
  }
  if (((device_desc->bDeviceClass == USB_CLASS_MISC) && (device_desc->bDeviceSubClass == USB_SUBCLASS_COMMON) &&
       (device_desc->bDeviceProtocol == USB_DEVICE_PROTOCOL_IAD)) ||
      ((device_desc->bDeviceClass == USB_CLASS_PER_INTERFACE) && (device_desc->bDeviceSubClass == USB_SUBCLASS_NULL) &&
       (device_desc->bDeviceProtocol == USB_PROTOCOL_NULL))) {
    // This is a composite device, that uses Interface Association Descriptor
    const auto *this_desc = reinterpret_cast<const usb_standard_desc_t *>(config_desc);
    for (;;) {
      this_desc = usb_parse_next_descriptor_of_type(this_desc, config_desc->wTotalLength,
                                                    USB_B_DESCRIPTOR_TYPE_INTERFACE_ASSOCIATION, &desc_offset);
      if (!this_desc)
        break;
      const auto *iad_desc = reinterpret_cast<const usb_iad_desc_t *>(this_desc);

      if (iad_desc->bFunctionClass == USB_CLASS_COMM && iad_desc->bFunctionSubClass == USB_CDC_SUBCLASS_ACM) {
        ESP_LOGV(TAG, "Found CDC-ACM device in composite device");
        if (auto eps = get_cdc(config_desc, iad_desc->bFirstInterface))
          cdc_devs.push_back(*eps);
      }
    }
  }
  return cdc_devs;
}

void USBUartChannelBase::write_array(const uint8_t *data, size_t len) {
  if (!this->initialised_.load()) {
    ESP_LOGD(TAG, "Channel not initialised - write ignored");
    return;
  }
#ifdef USE_UART_DEBUGGER
  if (this->debug_) {
    constexpr size_t batch = 16;
    char buf[format_hex_pretty_size(batch)];  // "XX,XX,...,XX\0"
    for (size_t off = 0; off < len; off += batch) {
      size_t n = std::min(len - off, batch);
      format_hex_pretty_to(buf, data + off, n, ',');
      ESP_LOGD(TAG, "%s>>> %s", this->debug_prefix_.c_str(), buf);
    }
  }
#endif
  while (len > 0) {
    UsbOutputChunk *chunk = this->output_pool_.allocate();
    if (chunk == nullptr) {
      ESP_LOGE(TAG, "Output pool full - lost %zu bytes", len);
      break;
    }
    uint16_t chunk_len = std::min(len, UsbOutputChunk::MAX_CHUNK_SIZE);
    memcpy(chunk->data, data, chunk_len);
    chunk->length = chunk_len;
    // Push always succeeds: pool is sized to queue capacity (SIZE-1), so if
    // allocate() returned non-null, the queue cannot be full.
    this->output_queue_.push(chunk);
    data += chunk_len;
    len -= chunk_len;
  }
  this->parent_->start_output(this);
}

bool USBUartChannelBase::is_connected() { return this->initialised_.load() && this->parent_->is_connected(); }

uart::UARTFlushResult USBUartChannelBase::flush() {
  // Spin until the output queue is drained and the last USB transfer completes.
  // Safe to call from the main loop only.
  // The flush_timeout_ms_ timeout guards against a device that stops responding mid-flush;
  // in that case the main loop is blocked for the full duration.
  uint32_t start = millis();
  while ((!this->output_queue_.empty() || this->output_started_.load()) && millis() - start < this->flush_timeout_ms_) {
    // Kick start_output() in case data arrived but no transfer is in flight yet.
    this->parent_->start_output(this);
    yield();
  }
  if (!this->output_queue_.empty() || this->output_started_.load())
    return uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT;
  return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS;
}

bool USBUartChannelBase::peek_byte(uint8_t *data) {
  if (this->input_buffer_.empty()) {
    return false;
  }
  *data = this->input_buffer_.front();
  return true;
}
bool USBUartChannelBase::read_array(uint8_t *data, size_t len) {
  if (!this->initialised_.load()) {
    ESP_LOGV(TAG, "Channel not initialised - read ignored");
    return false;
  }
  const size_t got = this->input_buffer_.pop(data, len);
  if (got < len) {
    ESP_LOGV(TAG, "underflow: requested %zu but returned %zu bytes", len, got);
  }
  this->parent_->start_input(this);
  return got == len;
}
void USBUartComponent::setup() { USBClient::setup(); }
void USBUartComponent::loop() {
  bool had_work = this->process_usb_events_();
  had_work |= this->run_config_machine_();

  // Process USB data from the lock-free queue. At most one queue's worth per pass, so a channel that
  // keeps the queue busy does not hold back the restart of the paused channels below.
  UsbDataChunk *chunk;
  for (int drained = 0; drained < USB_DATA_QUEUE_SIZE - 1 && (chunk = this->usb_data_queue_.pop()) != nullptr;
       drained++) {
    had_work = true;
    auto *channel = chunk->channel;

#ifdef USE_UART_DEBUGGER
    if (channel->debug_) {
      char buf[format_hex_pretty_size(usb_host::USB_MAX_PACKET_SIZE)];  // "XX,XX,...,XX\0"
      format_hex_pretty_to(buf, chunk->data, chunk->length, ',');
      ESP_LOGD(TAG, "%s<<< %s", channel->debug_prefix_.c_str(), buf);
    }
#endif

    // If there is not enough space for the full chunk, let the device subclass
    // handle it (e.g. FTDI clears the buffer to prevent mid-telegram corruption).
    if (channel->input_buffer_.free_space() < chunk->length) {
      this->on_rx_overflow(channel);
    }
    // Push data to ring buffer (now safe in main loop)
    channel->input_buffer_.push(chunk->data, chunk->length);

    // Return chunk to pool for reuse
    this->chunk_pool_.release(chunk);

    // Invoke the RX callback (if registered) immediately after data lands in the
    // ring buffer.  This lets consumers such as ZigbeeProxy process incoming bytes
    // in the same loop iteration they are delivered, avoiding an extra wakeup cycle.
    if (channel->rx_callback_.fn_ != nullptr) {
      channel->rx_callback_.call();
    }
  }

  // Restart the channels that were paused because the queue was full. The queue is shared, so that
  // may be a channel other than the ones just read. Channels stopped by a transfer error are left alone.
  const uint32_t now = App.get_loop_component_start_time();
  for (auto *channel : this->channels_) {
    // A load first: pauses are rare, and a one-byte exchange is a compare-and-swap loop on Xtensa
    if (channel->input_paused_.load()) {
      channel->input_paused_.store(0);
      this->start_input(channel);
    }
    // Keep the loop running until a pending retry is due
    const uint32_t retry_at = channel->input_retry_at_.load();
    if (retry_at != 0) {
      if (static_cast<int32_t>(now - retry_at) >= 0) {
        channel->input_retry_at_.store(0);
        this->start_input(channel);
      } else {
        had_work = true;
      }
    }
  }

  // Only a failed chunk allocation drops data; a full queue pauses the input instead
  uint16_t dropped = this->usb_data_queue_.get_and_reset_dropped_count();
  if (dropped > 0) {
    ESP_LOGW(TAG, "Dropped %u USB data chunks: out of memory", dropped);
  }

  // Disable loop when idle. Callbacks re-enable via enable_loop_soon_any_context().
  if (!had_work) {
    this->disable_loop();
  }
}
void USBUartComponent::dump_config() {
  USBClient::dump_config();
  for (auto &channel : this->channels_) {
    ESP_LOGCONFIG(TAG,
                  "  UART Channel %d\n"
                  "    Baud Rate: %" PRIu32 " baud\n"
                  "    Data Bits: %u\n"
                  "    Parity: %s\n"
                  "    Stop bits: %s\n"
                  "    Flush Timeout: %" PRIu32 " ms\n"
                  "    Debug: %s\n"
                  "    Dummy receiver: %s",
                  channel->index_, channel->baud_rate_, channel->data_bits_,
                  PARITY_NAMES[static_cast<uint8_t>(channel->line_parity_())],
                  STOP_BITS_NAMES[static_cast<uint8_t>(channel->line_stop_bits_())], channel->flush_timeout_ms_,
                  YESNO(channel->debug_), YESNO(channel->dummy_receiver_));
  }
}
bool USBUartComponent::has_input_room_(USBUartChannelBase *channel) {
  // Chunks that may be in use on top of the queued ones: one per channel for a transfer in flight
  // (including the one about to be submitted), and one that loop() has popped but not yet released.
  if (this->usb_data_queue_.size() + this->channels_.size() + 1 <= USB_DATA_QUEUE_SIZE - 1)
    return true;
  if (channel->input_paused_.load())
    return false;
  // Wake the loop after setting the flag: it may have drained the queue since the check above
  channel->input_paused_.store(1);
  this->enable_loop_soon_any_context();
  App.wake_loop_threadsafe();
  return false;
}

void USBUartComponent::retry_input_later_(USBUartChannelBase *channel) {
  // Not set_timeout(): with no free scheduler item it allocates, which aborts when the heap is exhausted
  const uint32_t retry_at = millis() + INPUT_RETRY_DELAY_MS;
  channel->input_retry_at_.store(retry_at != 0 ? retry_at : 1);
  // Only now, so that another thread cannot claim the input before the retry is pending
  channel->input_started_.store(0);
  this->enable_loop_soon_any_context();
}

bool USBUartComponent::claim_input_(USBUartChannelBase *channel) {
  // Without room for the data the transfer stays unsubmitted, so the device holds its data (NAK)
  // instead of it being dropped here. A channel with a transfer pending is not marked paused.
  if (!channel->initialised_.load() || channel->input_started_.load() || channel->input_retry_at_.load() != 0 ||
      !this->has_input_room_(channel))
    return false;
  // A strong compare-exchange: the USB task and the main loop may both get here, and a spurious
  // failure would leave the input stopped with no data arriving to restart it
  uint8_t started = 0;
  return channel->input_started_.compare_exchange_strong(started, 1);
}

void USBUartComponent::start_input(USBUartChannelBase *channel) {
  if (!this->claim_input_(channel))
    return;
  // THREAD CONTEXT: Called from both USB task and main loop threads
  // - USB task: Immediate restart after successful transfer for continuous data flow
  // - Main loop: Controlled restart after consuming data (backpressure mechanism)
  //
  // This dual-thread access is intentional for performance:
  // - USB task restarts avoid context switch delays for high-speed data
  // - Main loop restarts provide flow control when buffers are full
  //
  // The underlying transfer_in() uses lock-free atomic allocation from the
  // TransferRequest pool, making this multi-threaded access safe

  const auto *ep = channel->cdc_dev_.in_ep;
  // CALLBACK CONTEXT: This lambda is executed in USB task via transfer_callback
  auto callback = [channel](const usb_host::TransferStatus &status) {
    auto *self = channel->get_parent();
    ESP_LOGV(TAG, "Transfer result: length: %u; status %X", status.data_len, status.error_code);
    if (!status.success) {
      ESP_LOGE(TAG, "Input transfer failed, status=%s", esp_err_to_name(status.error_code));
      // On failure, don't restart - let next read_array() trigger it
      channel->input_started_.store(0);
      return;
    }

    if (!channel->dummy_receiver_ && status.data_len > 0) {
      // Allocate a chunk from the pool
      UsbDataChunk *chunk = self->chunk_pool_.allocate();
      if (chunk == nullptr) {
        // Out of memory, as has_input_room_() reserved a chunk for this transfer
        self->usb_data_queue_.increment_dropped_count();
        self->retry_input_later_(channel);
        return;
      }

      // Copy data to chunk (this is fast, happens in USB task)
      memcpy(chunk->data, status.data, status.data_len);
      chunk->length = status.data_len;
      chunk->channel = channel;

      // Push to lock-free queue for main loop processing
      // Push always succeeds: pool is sized to queue capacity (SIZE-1), so if
      // allocate() returned non-null, the queue cannot be full.
      self->usb_data_queue_.push(chunk);

      // Re-enable component loop to process the queued data
      self->enable_loop_soon_any_context();

      // Wake main loop immediately to process USB data
      App.wake_loop_threadsafe();
    }

    // On success, restart input immediately from USB task for performance
    // start_input() handles backpressure: it does not submit a transfer while the queue is full
    channel->input_started_.store(0);
    self->start_input(channel);
  };
  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  // transfer_in() logs why it failed
  if (!this->transfer_in(ep->bEndpointAddress, callback, ep->wMaxPacketSize))
    this->retry_input_later_(channel);
}

void USBUartComponent::start_output(USBUartChannelBase *channel) {
  // THREAD CONTEXT: Called from both main loop and USB task threads.
  // The output_queue_ is a lock-free SPSC queue, so pop() is safe from either thread.
  // The output_started_ atomic flag is claimed via compare_exchange to guarantee that
  // only one thread starts a transfer at a time.

  // Atomically claim the "output in progress" flag. If already set, another thread
  // is handling the transfer; return immediately.
  uint8_t expected = 0;
  if (!channel->output_started_.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
    return;
  }

  UsbOutputChunk *chunk = channel->output_queue_.pop();
  if (chunk == nullptr) {
    // Nothing to send — release the flag and return.
    channel->output_started_.store(0, std::memory_order_release);
    return;
  }

  const auto *ep = channel->cdc_dev_.out_ep;
  // CALLBACK CONTEXT: This lambda is executed in the USB task via transfer_callback.
  // It releases the chunk, clears the flag, and directly restarts output without
  // going through defer() — eliminating one full main-loop-wakeup cycle of latency.
  // Only the callback releases a sent chunk, so the pool's free list keeps one producer.
  auto callback = [chunk](const usb_host::TransferStatus &status) {
    auto *owner = chunk->channel;
    if (!status.success) {
      ESP_LOGW(TAG, "Output transfer failed: status %X", status.error_code);
    } else {
      ESP_LOGV(TAG, "Output Transfer result: length: %u; status %X", status.data_len, status.error_code);
    }
    owner->output_pool_.release(chunk);
    if (status.success && owner->get_parent()->holds_output_after_transfer())
      return;
    owner->output_started_.store(0, std::memory_order_release);
    // Restart directly from USB task — safe because output_queue_ is lock-free
    // and transfer_out() uses thread-safe atomic slot allocation.
    owner->get_parent()->start_output(owner);
  };

  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  chunk->channel = channel;
  const auto len = chunk->length;
  if (!this->transfer_out(ep->bEndpointAddress, callback, chunk->data, len)) {
    // Transfer submission failed — return chunk and release flag so callers can retry.
    channel->output_pool_.release(chunk);
    channel->output_started_.store(0, std::memory_order_release);
    return;
  }
  ESP_LOGV(TAG, "Output %u bytes started", len);
}

/**
 * Hacky fix for some devices that report incorrect MPS values
 * @param ep The endpoint descriptor
 */
static void fix_mps(const usb_ep_desc_t *ep) {
  if (ep != nullptr) {
    auto *ep_mutable = const_cast<usb_ep_desc_t *>(ep);
    if (ep->wMaxPacketSize > usb_host::USB_MAX_PACKET_SIZE) {
      ESP_LOGW(TAG, "Corrected MPS of EP 0x%02X from %u to %u", static_cast<uint8_t>(ep->bEndpointAddress & 0xFF),
               ep->wMaxPacketSize, usb_host::USB_MAX_PACKET_SIZE);
      ep_mutable->wMaxPacketSize = usb_host::USB_MAX_PACKET_SIZE;
    }
  }
}
void USBUartTypeCdcAcm::on_connected() {
  auto cdc_devs = this->parse_descriptors(this->device_handle_);
  if (cdc_devs.empty()) {
    this->status_set_error(LOG_STR("No CDC-ACM device found"));
    this->disconnect();
    return;
  }
  ESP_LOGD(TAG, "Found %zu CDC-ACM devices", cdc_devs.size());
  // Numbered before the filter drops any: a driver may address a port by its place on the chip
  for (size_t port = 0; port != cdc_devs.size(); port++)
    cdc_devs[port].device_port = port;
  if (this->interface_filter_ != nullptr) {
    // Bind only the port whose interface carries the filter's string
    std::erase_if(cdc_devs, [this](const CdcEps &eps) {
      return eps.bulk_interface_number != this->matched_interface_ &&
             eps.interrupt_interface_number != this->matched_interface_;
    });
    if (cdc_devs.empty()) {
      ESP_LOGE(TAG, "Interface %u matches the filter but is not a serial port", this->matched_interface_);
      this->status_set_error(LOG_STR("Filtered interface is not a serial port"));
      this->disconnect();
      return;
    }
  }
  size_t i = 0;
  for (auto *channel : this->channels_) {
    if (i == cdc_devs.size()) {
      ESP_LOGE(TAG, "No configuration found for channel %d", channel->index_);
      this->status_set_warning(LOG_STR("No configuration found for channel"));
      break;
    }
    channel->cdc_dev_ = cdc_devs[i++];
    fix_mps(channel->cdc_dev_.in_ep);
    fix_mps(channel->cdc_dev_.out_ep);
    // Claim the communication (interrupt) interface so CDC class requests are accepted
    // by the device. Some CDC ACM implementations (e.g. EFR32 NCP) require this before
    // they enable data flow on the bulk endpoints.
    if (channel->cdc_dev_.interrupt_interface_number != usb_host::NO_INTERFACE &&
        channel->cdc_dev_.interrupt_interface_number != channel->cdc_dev_.bulk_interface_number) {
      if (!this->claim_comm_interface_) {
        ESP_LOGD(TAG, "Comm interface %d left unclaimed", channel->cdc_dev_.interrupt_interface_number);
      } else {
        auto err_comm = usb_host_interface_claim(this->handle_, this->device_handle_,
                                                 channel->cdc_dev_.interrupt_interface_number, 0);
        if (err_comm != ESP_OK) {
          // Continue anyway: the interface number stays valid for CDC request addressing
          ESP_LOGW(TAG, "Could not claim comm interface %d: %s", channel->cdc_dev_.interrupt_interface_number,
                   esp_err_to_name(err_comm));
        } else {
          ESP_LOGD(TAG, "Claimed comm interface %d", channel->cdc_dev_.interrupt_interface_number);
          channel->cdc_dev_.interrupt_interface_claimed = true;
        }
      }
    }
    auto err =
        usb_host_interface_claim(this->handle_, this->device_handle_, channel->cdc_dev_.bulk_interface_number, 0);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "usb_host_interface_claim failed: %s, channel=%d, intf=%d", esp_err_to_name(err), channel->index_,
               channel->cdc_dev_.bulk_interface_number);
      this->status_set_error(LOG_STR("usb_host_interface_claim failed"));
      this->disconnect();
      return;
    }
  }
  this->status_clear_error();
  this->read_interface_descriptions_();
}

void USBUartTypeCdcAcm::on_disconnected() {
  this->string_channel_ = 0;
  for (auto *channel : this->channels_) {
    channel->interface_description_[0] = '\0';
    channel->settings_applied_ = false;
    // Not set up for this device: it was rejected before on_connected() ran, or it has
    // fewer ports than there are channels. Nothing was claimed for it.
    if (channel->cdc_dev_.in_ep == nullptr)
      continue;
    usb_host_endpoint_halt(this->device_handle_, channel->cdc_dev_.in_ep->bEndpointAddress);
    usb_host_endpoint_flush(this->device_handle_, channel->cdc_dev_.in_ep->bEndpointAddress);
    if (channel->cdc_dev_.out_ep != nullptr) {
      usb_host_endpoint_halt(this->device_handle_, channel->cdc_dev_.out_ep->bEndpointAddress);
      usb_host_endpoint_flush(this->device_handle_, channel->cdc_dev_.out_ep->bEndpointAddress);
    }
    // Only tear down the notify pipe when we claimed its interface ourselves;
    // no transfer is ever submitted on it, so there is nothing else to cancel.
    if (channel->cdc_dev_.notify_ep != nullptr && channel->cdc_dev_.interrupt_interface_claimed) {
      usb_host_endpoint_halt(this->device_handle_, channel->cdc_dev_.notify_ep->bEndpointAddress);
      usb_host_endpoint_flush(this->device_handle_, channel->cdc_dev_.notify_ep->bEndpointAddress);
    }
    if (channel->cdc_dev_.interrupt_interface_claimed) {
      usb_host_interface_release(this->handle_, this->device_handle_, channel->cdc_dev_.interrupt_interface_number);
      channel->cdc_dev_.interrupt_interface_claimed = false;
    }
    usb_host_interface_release(this->handle_, this->device_handle_, channel->cdc_dev_.bulk_interface_number);
    // Reset the input and output started flags to their initial state to avoid the possibility of spurious restarts
    channel->input_started_.store(1);
    channel->output_started_.store(1);
    channel->input_retry_at_.store(0);
    channel->input_buffer_.clear();
    // Drain any pending output chunks and return them to the pool
    {
      UsbOutputChunk *chunk;
      while ((chunk = channel->output_queue_.pop()) != nullptr) {
        channel->output_pool_.release(chunk);
      }
    }
    channel->initialised_.store(0);
    // The descriptors these point into are freed with the device
    channel->cdc_dev_ = {};
    channel->dtr_ = true;
    channel->rts_ = true;
  }
  USBClient::on_disconnected();
}

static constexpr uint8_t CDC_REQUEST_TYPE = usb_host::USB_TYPE_CLASS | usb_host::USB_RECIP_INTERFACE;

bool USBUartTypeCdcAcm::config_step(USBUartChannelBase *channel, uint8_t step, bool reload, bool ok,
                                    const uint8_t *response) {
  static constexpr uint8_t CDC_SET_LINE_CODING = 0x20;

  switch (step) {
    case 0: {
      // Configure the bridge's UART parameters. A USB-UART bridge will not forward data
      // at the correct speed until SET_LINE_CODING is sent; without it the UART may run
      // at an indeterminate default rate so the NCP receives garbled bytes and never
      // sends RSTACK.
      uint32_t baud = channel->baud_rate_;
      std::vector<uint8_t> line_coding = {
          static_cast<uint8_t>(baud & 0xFF),
          static_cast<uint8_t>((baud >> 8) & 0xFF),
          static_cast<uint8_t>((baud >> 16) & 0xFF),
          static_cast<uint8_t>((baud >> 24) & 0xFF),
          static_cast<uint8_t>(channel->line_stop_bits_()),  // bCharFormat
          static_cast<uint8_t>(channel->line_parity_()),     // bParityType
          static_cast<uint8_t>(channel->data_bits_),         // bDataBits
      };
      ESP_LOGD(TAG, "SET_LINE_CODING: baud=%u stop=%s parity=%s data=%u", (unsigned) baud,
               STOP_BITS_NAMES[static_cast<uint8_t>(channel->line_stop_bits_())],
               PARITY_NAMES[static_cast<uint8_t>(channel->line_parity_())], channel->data_bits_);
      this->config_transfer_(CDC_REQUEST_TYPE, CDC_SET_LINE_CODING, 0, channel->cdc_dev_.interrupt_interface_number,
                             line_coding);
      return true;
    }
    case 1:
      // Assert DTR+RTS to signal DTE is present (init only).
      if (reload)
        return false;
      this->modem_control_transfer(channel);
      return true;
    default:
      return false;
  }
}

void USBUartTypeCdcAcm::modem_control_transfer(USBUartChannelBase *channel) {
  static constexpr uint8_t CDC_SET_CONTROL_LINE_STATE = 0x22;
  static constexpr uint16_t CDC_CONTROL_LINE_DTR = 1 << 0;
  static constexpr uint16_t CDC_CONTROL_LINE_RTS = 1 << 1;
  const uint16_t value = (channel->dtr_ ? CDC_CONTROL_LINE_DTR : 0) | (channel->rts_ ? CDC_CONTROL_LINE_RTS : 0);
  ESP_LOGD(TAG, "SET_CONTROL_LINE_STATE: DTR=%s RTS=%s", ONOFF(channel->dtr_), ONOFF(channel->rts_));
  this->config_transfer_(CDC_REQUEST_TYPE, CDC_SET_CONTROL_LINE_STATE, value,
                         channel->cdc_dev_.interrupt_interface_number);
}

void USBUartComponent::read_interface_descriptions_() {
  while (this->string_channel_ < this->channels_.size()) {
    auto *channel = this->channels_[this->string_channel_];
    if (channel->cdc_dev_.in_ep != nullptr && this->read_interface_string_(channel->get_interface_number()))
      return;
    this->string_channel_++;
  }
  this->string_channel_ = 0;
  // Mark the channels initialised after the string reads, not in on_connected(): a settings or
  // modem transfer started during the reads would be cut off by the init config
  for (auto *channel : this->channels_) {
    if (channel->cdc_dev_.in_ep != nullptr)
      channel->initialised_.store(1);
  }
  this->enable_channels();
}

void USBUartComponent::on_interface_string(uint8_t interface_number, const usb_str_desc_t *desc) {
  auto *channel = this->channels_[this->string_channel_++];
  if (!usb_host::copy_descriptor_string(desc, channel->interface_description_)) {
    ESP_LOGW(TAG, "Interface %u string descriptor is not ASCII", interface_number);
  }
  this->read_interface_descriptions_();
}

void USBUartComponent::enable_channels() {
  this->cfg_single_ = nullptr;
  // Init sends every channel's current line settings and DTR/RTS
  for (auto *channel : this->channels_) {
    channel->reload_pending_ = false;
    channel->modem_pending_ = false;
  }
  this->cfg_channel_idx_ = 0;
  this->start_config_(ConfigMode::CONFIG_MODE_INIT);
}

void USBUartComponent::apply_channel_settings(USBUartChannelBase *channel) {
  channel->settings_applied_ = false;
  if (this->cfg_active_) {
    // A config sequence is already running. Defer this reload until it finishes to preserve
    // the one-control-transfer-at-a-time guarantee (restarting mid-flight would let an
    // in-flight callback complete against fresh state). The per-channel flag coalesces multiple
    // requests; the channel's live settings are read when the reload eventually runs.
    channel->reload_pending_ = true;
    return;
  }
  this->cfg_single_ = channel;
  this->start_config_(ConfigMode::CONFIG_MODE_RELOAD);
}

void USBUartComponent::apply_modem_control(USBUartChannelBase *channel) {
  if (this->cfg_active_) {
    // Deferred like a reload. The transfer sends whatever dtr_/rts_ hold when it runs, so a
    // channel that is set several times before then only sends its latest state.
    channel->modem_pending_ = true;
    return;
  }
  this->cfg_single_ = channel;
  this->start_config_(ConfigMode::CONFIG_MODE_MODEM);
}

void USBUartComponent::start_config_(ConfigMode mode) {
  this->cfg_mode_ = mode;
  this->cfg_device_phase_ = mode == ConfigMode::CONFIG_MODE_INIT;
  this->cfg_step_ = 0;
  this->cfg_ok_ = true;
  this->cfg_in_flight_ = false;
  this->cfg_done_.store(0);
  this->cfg_active_ = true;
  this->enable_loop();
}

void USBUartComponent::config_transfer_(uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                                        const std::vector<uint8_t> &data, uint8_t *dest) {
  this->cfg_done_.store(0);
  // Members, not captures: a transfer callback holding more than one pointer allocates
  this->cfg_read_dest_ = dest;
  this->cfg_read_len_ = data.size();
  // The completion callback runs in the USB-task context: it only records the result and
  // wakes the loop. The next transfer is issued from run_config_machine_() on the loop thread.
  auto callback = [this](const usb_host::TransferStatus &status) {
    this->cfg_ok_ = status.success;
    if (!status.success) {
      ESP_LOGW(TAG, "Config control transfer failed: %s", esp_err_to_name(status.error_code));
    } else {
      // The buffer and its length both start with the setup packet
      const uint8_t *payload = status.data + usb_host::SETUP_PACKET_SIZE;
      const size_t received =
          status.data_len > usb_host::SETUP_PACKET_SIZE ? status.data_len - usb_host::SETUP_PACKET_SIZE : 0;
      if (this->cfg_read_dest_ == nullptr) {
        memcpy(this->cfg_response_, payload, std::min(received, sizeof(this->cfg_response_)));
      } else if (received == this->cfg_read_len_) {
        memcpy(this->cfg_read_dest_, payload, received);
      } else {
        ESP_LOGW(TAG, "Config read returned %zu of %zu bytes", received, this->cfg_read_len_);
        this->cfg_ok_ = false;
      }
    }
    // Release: publishes cfg_ok_ and the reply before the loop observes cfg_done_.
    this->cfg_done_.store(1, std::memory_order_release);
    this->enable_loop_soon_any_context();
    App.wake_loop_threadsafe();
  };
  static_assert(usb_host::TransferCallback::fits_inline<decltype(callback)>());
  bool submitted = this->control_transfer(type, request, value, index, callback, data);
  if (!submitted) {
    // Submission failed (e.g. no free transfer request). No callback will fire, so synthesize
    // a failed completion here so the state machine advances/aborts instead of hanging.
    ESP_LOGW(TAG, "Config control transfer submit failed");
    this->cfg_ok_ = false;
    this->cfg_done_.store(1, std::memory_order_release);
  }
}

bool USBUartComponent::run_config_machine_() {
  if (!this->cfg_active_)
    return false;

  if (this->cfg_in_flight_) {
    // Acquire: pairs with the release in config_transfer_'s callback.
    if (!this->cfg_done_.load(std::memory_order_acquire))
      return false;  // still waiting; the callback will re-wake the loop (no busy spin)
    this->cfg_in_flight_ = false;
    this->cfg_done_.store(0);
    this->cfg_step_++;
  }

  // cfg_ok_ is now synchronized (we only get here on the initial entry or after observing
  // cfg_done_ with acquire ordering), so it is safe to read.
  const bool init = this->cfg_mode_ == ConfigMode::CONFIG_MODE_INIT;
  ESP_LOGV(TAG, "Config machine: device_phase=%d channel_idx=%d step=%d mode=%d ok=%d", this->cfg_device_phase_,
           this->cfg_channel_idx_, this->cfg_step_, static_cast<int>(this->cfg_mode_), this->cfg_ok_);

  // One-time device-level phase (init only). config_device_step() inspects cfg_ok_ itself.
  if (this->cfg_device_phase_) {
    if (this->config_device_step(this->cfg_step_, this->cfg_ok_, this->cfg_response_)) {
      this->cfg_in_flight_ = true;
      return true;
    }
    this->cfg_device_phase_ = false;
    this->cfg_step_ = 0;
    this->cfg_ok_ = true;
  }

  USBUartChannelBase *channel =
      this->cfg_single_ != nullptr
          ? this->cfg_single_
          : (this->cfg_channel_idx_ < this->channels_.size() ? this->channels_[this->cfg_channel_idx_] : nullptr);

  if (channel != nullptr && channel->initialised_.load()) {
    if (!this->cfg_ok_) {
      // A previous step in this channel's sequence failed. Abort the rest. On a full init,
      // mark the channel uninitialised so data flow isn't started on a misconfigured channel;
      // otherwise, leave the already-working channel as it was.
      if (init)
        channel->initialised_.store(0);
    } else if (this->cfg_mode_ == ConfigMode::CONFIG_MODE_MODEM) {
      // A single transfer, so only the first step issues one
      if (this->cfg_step_ == 0) {
        this->modem_control_transfer(channel);
        this->cfg_in_flight_ = true;
        return true;
      }
    } else if (this->config_step(channel, this->cfg_step_, !init, this->cfg_ok_, this->cfg_response_)) {
      this->cfg_in_flight_ = true;
      return true;
    }
  }

  // Channel finished (or aborted). On full init, kick off data flow if still initialised.
  if (channel != nullptr && init && channel->initialised_.load()) {
    channel->input_started_.store(0);
    channel->output_started_.store(0);
    this->start_input(channel);
    // Send what was written while the channel was being set up
    this->start_output(channel);
  }
  // A pending reload sends the line settings again, so it reports instead
  if (channel != nullptr && this->cfg_mode_ != ConfigMode::CONFIG_MODE_MODEM && !channel->reload_pending_) {
    channel->settings_applied_ = channel->initialised_.load() && this->cfg_ok_;
    channel->settings_applied_callback_.call(channel->settings_applied_);
  }

  // Advance to the next channel (or finish).
  this->cfg_step_ = 0;
  this->cfg_ok_ = true;
  if (this->cfg_single_ != nullptr) {
    this->cfg_active_ = false;
    this->cfg_single_ = nullptr;
  } else if (++this->cfg_channel_idx_ >= this->channels_.size()) {
    this->cfg_active_ = false;
    // Init is done and the line settings are on the wire: now the device is ready to use
    this->report_connected_();
  }

  // If the machine just went idle and a run was requested while it was busy, start it now.
  // A channel's pending modem change waits for its pending reload: the reload's init-only
  // steps are skipped, so it cannot undo the modem lines.
  if (!this->cfg_active_) {
    for (auto *pending : this->channels_) {
      if (pending->reload_pending_) {
        pending->reload_pending_ = false;
        this->cfg_single_ = pending;
        this->start_config_(ConfigMode::CONFIG_MODE_RELOAD);
        break;
      }
      if (pending->modem_pending_) {
        pending->modem_pending_ = false;
        this->cfg_single_ = pending;
        this->start_config_(ConfigMode::CONFIG_MODE_MODEM);
        break;
      }
    }
  }
  return true;
}

LineStopBits USBUartChannelBase::line_stop_bits_() const {
  switch (this->stop_bits_) {
    case UART_CONFIG_STOP_BITS_1_5:
      return LineStopBits::LINE_STOP_BITS_1_5;
    case UART_CONFIG_STOP_BITS_2:
      return LineStopBits::LINE_STOP_BITS_2;
    default:
      return LineStopBits::LINE_STOP_BITS_1;
  }
}

LineParity USBUartChannelBase::line_parity_() const {
  switch (this->parity_) {
    case uart::UART_CONFIG_PARITY_ODD:
      return LineParity::LINE_PARITY_ODD;
    case uart::UART_CONFIG_PARITY_EVEN:
      return LineParity::LINE_PARITY_EVEN;
    case uart::UART_CONFIG_PARITY_MARK:
      return LineParity::LINE_PARITY_MARK;
    case uart::UART_CONFIG_PARITY_SPACE:
      return LineParity::LINE_PARITY_SPACE;
    default:
      return LineParity::LINE_PARITY_NONE;
  }
}

void USBUartChannelBase::load_settings(bool /*dump_config*/) {
  // The per-channel control transfers already log their values at debug level.
  this->parent_->apply_channel_settings(this);
}

bool USBUartChannelBase::set_modem_control(bool dtr, bool rts) {
  if (!this->initialised_.load())
    return false;
  const bool changed = dtr != this->dtr_ || rts != this->rts_;
  this->dtr_ = dtr;
  this->rts_ = rts;
  // Nothing to send when the request matches the previous one
  if (changed)
    this->parent_->apply_modem_control(this);
  return true;
}

}  // namespace esphome::usb_uart

#endif  // USE_ESP32_VARIANT_ESP32P4 || USE_ESP32_VARIANT_ESP32S2 || USE_ESP32_VARIANT_ESP32S3 ||
        // USE_ESP32_VARIANT_ESP32S31 || USE_ESP32_VARIANT_ESP32H4
