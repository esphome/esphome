#pragma once

#include <span>
#include <vector>

#include "esphome/components/packet_interface/listen_before_talk.h"
#include "esphome/components/packet_interface/packet_interface.h"
#include "esphome/core/hal.h"

namespace esphome::packet_interface {

/// The parts of RadioLink that do not depend on the radio.
class RadioLinkBase : public PacketInterface {
 public:
  void set_max_busy(uint32_t max_busy_ms) { this->listen_before_talk_.set_max_busy(max_busy_ms); }
  void set_turnaround(uint32_t turnaround_ms) { this->listen_before_talk_.set_turnaround(turnaround_ms); }

 protected:
  explicit RadioLinkBase(size_t max_packet_size) : PacketInterface(max_packet_size) {}
  /// The time now, not the loop's start: earlier sends in the same loop pass may have waited seconds for the radio.
  virtual uint32_t current_time_ms() const { return millis(); }
  /// False if a packet of this size is too large.
  bool check_size_(size_t size) const;
  /// False if sending must wait, as the radio is busy or the peer may be about to reply; starts loop() to watch a
  /// busy radio.
  bool may_send_(bool busy);
  /**
   * Returns \p sent, after ending the busy period and warning if the packet was sent over a radio that seemed busy.
   * Called only once the radio has the packet, as a log line can run an automation that sends again and overwrites
   * the buffer it came from.
   */
  bool sent_(bool sent, bool busy);
  /// Returns true for an empty packet, which the radios cannot send, so there is nothing to retry.
  bool skip_empty_() const;
  /// Warns once when a send finds the radio failed; until its setup has run, sends are refused quietly.
  void radio_not_ready_(bool failed);
  /// Ends the busy period when loop() finds the radio free.
  void radio_free_();
  void receive_(std::span<const uint8_t> packet, float rssi, float snr);

  // First, so it fills the spare byte at the end of PacketInterface
  bool failed_warned_{false};
  ListenBeforeTalk listen_before_talk_;
};

/**
 * A packet interface link over a packet radio: each packet is one radio packet, with the RSSI and SNR of received
 * packets in the metadata. Sending waits for the radio to finish transmitting. A radio cannot hear while it sends, so
 * sending is refused while the radio is receiving a packet. A reliability layer sends the packet again shortly, and
 * entity_transport after a delay; other callers drop it, logging at debug level at most. While a busy period lasts,
 * loop() watches the radio and ends the period as soon as the radio is free, so a later reception starts a new one.
 *
 * Radio provides is_receiving(), register_listener(Listener *) and transmit_packet(const uint8_t *, size_t), which
 * returns an Error whose value 0 means success. Listener declares on_packet(std::span<const uint8_t> packet, rssi,
 * snr). MaxPacketSize is the radio's limit.
 */
// While a radio's listener still has the deprecated vector on_packet, a link subclass overriding it would build but
// never be called: make that a build error. Goes away with the vector form in 2027.6.0.
template<typename Listener> class RadioLinkListener : public Listener {};
template<typename Listener>
  requires requires {
    static_cast<void (Listener::*)(const std::vector<uint8_t> &, float, float)>(&Listener::on_packet);
  }
class RadioLinkListener<Listener> : public Listener {
 public:
  // The radios call the span form; a direct vector call still reaches the link through it
  void on_packet(const std::vector<uint8_t> &packet, float rssi, float snr) final {
    static_cast<Listener *>(this)->on_packet(std::span<const uint8_t>(packet), rssi, snr);
  }
};

template<typename Radio, typename Listener, typename Error, size_t MaxPacketSize>
class RadioLink : public RadioLinkBase, public RadioLinkListener<Listener> {
 public:
  RadioLink(Radio *radio, size_t max_packet_size) : RadioLinkBase(max_packet_size), radio_(radio) {}
  using RadioLinkListener<Listener>::on_packet;

  void setup() override {
    this->radio_->register_listener(this);
    this->disable_loop();
  }
  // Runs only during a busy period; a busy flag that never clears keeps it running. A radio that failed meanwhile
  // is not read again, as reading it may wait on the radio every time
  void loop() override {
    if (!this->radio_->is_ready() || !this->radio_->is_receiving())
      this->radio_free_();
  }

  bool send_to_interface(const PacketBuffer &data, const PacketMetaData &meta_data) override {
    // The radio is set up after the layers above, which may send from their own setup
    if (!this->radio_->is_ready()) {
      this->radio_not_ready_(this->radio_->is_failed());
      return false;
    }
    size_t size = data.size();
    if (size == 0)
      return this->skip_empty_();
    bool busy = this->radio_->is_receiving();
    if (!this->check_size_(size) || !this->may_send_(busy))
      return false;
    if (data.is_contiguous()) {
      auto span = data.as_span();
      return this->sent_(this->radio_->transmit_packet(span.data(), span.size()) == Error{}, busy);
    }
    uint8_t buf[MaxPacketSize];
    data.copy_to(buf, size);
    return this->sent_(this->radio_->transmit_packet(buf, size) == Error{}, busy);
  }

  void on_packet(std::span<const uint8_t> packet, float rssi, float snr) override { this->receive_(packet, rssi, snr); }

 protected:
  Radio *radio_;
};

}  // namespace esphome::packet_interface
