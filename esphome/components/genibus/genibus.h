#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

#include "genibus_frame.h"

namespace esphome::genibus {

// The APDUs of one request; a class 10 SET of an 18 byte object needs 2 + 9 + 18 = 29 bytes
static constexpr size_t MAX_REQUEST_SIZE = 32;

enum class GenibusError : uint8_t {
  GENIBUS_ERROR_NONE,
  GENIBUS_ERROR_TIMEOUT,
  GENIBUS_ERROR_CRC,
  GENIBUS_ERROR_MALFORMED,  // the APDU lengths do not add up to the frame
  GENIBUS_ERROR_WRITE_FAILED,
  GENIBUS_ERROR_DISCONNECTED,
};

/// The answer to a request; apdus points into the receive buffer, is valid only during the callback and is empty on
/// error. GENIBUS_ERROR_NONE only means a valid reply frame arrived, so the device checks the ACK of each APDU.
/// GENIbus has no transaction id: a reply after the timeout and the quiet period is taken for the answer to the next
/// request, so a device checks class, type and version of every reply and reads every write back.
struct GenibusResponse {
  GenibusError error;
  std::span<const uint8_t> apdus;
};

class GenibusDevice;

/// The request of one device that waits for the wire; size is 0 while nothing waits.
struct GenibusPending {
  GenibusDevice *device;
  std::array<uint8_t, MAX_REQUEST_SIZE> apdus;
  uint8_t size;
};

/// The protocol side of a GENIbus master; a transport derives from it, writes frames and feeds received bytes.
/// One transaction is on the wire at a time, each device has at most one request open, and the last sets the warning.
class GenibusBus : public Component {
 public:
  void loop() override;
  void dump_config() override;

  void set_master_address(uint8_t address) { this->master_address_ = address; }

  SLOT_LIST_REQUIRES(GENIBUS_DEVICE_COUNT)
  void register_device(GenibusDevice *device) { this->pending_.push_back({device, {}, 0}); }

  /// Queue the request of device; false when not connected, the size is wrong, the device is unknown or has a request
  /// waiting or on the wire. Every accepted request gets exactly one on_response(), which may send the next one.
  /// is_busy() also stays true while on_response() runs.
  bool send(GenibusDevice *device, std::span<const uint8_t> apdus);
  /// Whether device has a request waiting or on the wire, or its on_response() is running (the innermost if they nest).
  bool is_busy(const GenibusDevice *device) const;

  /// Feed received bytes, in any chunks. Call from the main loop only.
  void receive_bytes(std::span<const uint8_t> data);

  virtual bool is_connected() const = 0;

 protected:
  /// Write a whole frame; a transport that needs smaller pieces splits it.
  virtual bool write_frame(std::span<const uint8_t> frame) = 0;
  /// Call when the connection is up, after is_connected() has started to return true: every device gets
  /// on_connected() and may send its first request from there.
  void connection_established_();
  /// Call when the connection drops, after is_connected() has started to return false: every open and waiting request
  /// ends with GENIBUS_ERROR_DISCONNECTED, then every device gets on_disconnected(); requests sent from those callbacks
  /// are refused. Calls after the first one until the next connection_established_() end requests only.
  void connection_lost_();

  bool handle_frame_(std::span<const uint8_t> frame);
  void transmit_next_();
  void finish_(GenibusError error, std::span<const uint8_t> apdus = {});
  /// Hand device its answer; the device counts as busy until on_response() returns.
  void deliver_(GenibusDevice *device, const GenibusResponse &response);
  /// Call when a write of the open request failed after write_frame() had accepted it.
  void write_failed_();
  void wake_after_(uint32_t ms);

  // A transport numbers its scheduler ids from TRANSPORT_TIMEOUT_ID
  static constexpr uint32_t WAKE_TIMEOUT_ID = 0;
  static constexpr uint32_t TRANSPORT_TIMEOUT_ID = 1;
  static constexpr uint32_t RESPONSE_TIMEOUT_MS = 1000;
  // After a failed transaction, a late reply must not be taken for the answer to the next request
  static constexpr uint32_t QUIET_MS = 250;

  [[no_unique_address]] SlotList<GenibusPending, GENIBUS_DEVICE_COUNT> pending_;
  GeniFrameReader rx_;
  GenibusDevice *active_{nullptr};      // the device whose request is on the wire
  GenibusDevice *delivering_{nullptr};  // the device whose answer is being handled
  uint32_t sent_at_{0};
  uint32_t quiet_since_{0};
  uint8_t next_slot_{0};  // where the round-robin search for the next request starts
  uint8_t master_address_{0};
  uint8_t active_address_{0};
  bool quiet_{false};
  // Whether the devices have heard of the current loss of the connection; at boot there was no connection to lose
  bool down_notified_{true};
};

/// A device on the bus; it gets the answer to its request in on_response().
class GenibusDevice : public PollingComponent, public Parented<GenibusBus> {
 public:
  virtual void on_response(const GenibusResponse &response) = 0;
  /// The connection is up; a device may read at once instead of waiting for its next update().
  virtual void on_connected() {}
  /// The connection is down and every request of this device has ended; a device may mark its values unknown.
  virtual void on_disconnected() {}

  void set_address(uint8_t address) { this->address_ = address; }
  uint8_t get_address() const { return this->address_; }

 protected:
  /// Send a class 10 GET of object/sub_id; false when send() refuses it.
  bool request_object_(uint8_t object, uint16_t sub_id);

  uint8_t address_{0};
};

}  // namespace esphome::genibus
