#include <cstddef>
#include <cstring>
#include "e131.h"
#ifdef USE_NETWORK
#include "esphome/components/network/ip_address.h"
#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#include "esphome/core/helpers.h"

#include <lwip/igmp.h>
#include <lwip/init.h>
#include <lwip/ip4_addr.h>
#include <lwip/ip_addr.h>

namespace esphome::e131 {

ESPHOME_LOG_TAG(TAG, "e131");

static constexpr uint8_t ACN_ID[12] PROGMEM = {0x41, 0x53, 0x43, 0x2d, 0x45, 0x31, 0x2e, 0x31, 0x37, 0x00, 0x00, 0x00};
static const uint32_t VECTOR_ROOT = 4;
static const uint32_t VECTOR_FRAME = 2;
static const uint8_t VECTOR_DMP = 2;

// E1.31 Packet Structure
union E131RawPacket {
  struct {
    // Root Layer
    uint16_t preamble_size;
    uint16_t postamble_size;
    uint8_t acn_id[12];
    uint16_t root_flength;
    uint32_t root_vector;
    uint8_t cid[16];

    // Frame Layer
    uint16_t frame_flength;
    uint32_t frame_vector;
    uint8_t source_name[64];
    uint8_t priority;
    uint16_t reserved;
    uint8_t sequence_number;
    uint8_t options;
    uint16_t universe;

    // DMP Layer
    uint16_t dmp_flength;
    uint8_t dmp_vector;
    uint8_t type;
    uint16_t first_address;
    uint16_t address_increment;
    uint16_t property_value_count;
    uint8_t property_values[E131_MAX_PROPERTY_VALUES_COUNT];
  } __attribute__((packed));

  uint8_t raw[638];
};

// We need to have at least one `1` value
// Get the offset of `property_values[1]`
const size_t E131_MIN_PACKET_SIZE = offsetof(E131RawPacket, property_values) + sizeof(uint8_t);

void E131Component::join_igmp_groups_() {
  if (this->listen_method_ != E131_MULTICAST || this->socket_ == nullptr)
    return;
  // Joined from loop() once the network is up; RP2040 has no interface to join before then
  if (!network::is_connected()) {
    this->igmp_join_pending_ = true;
    return;
  }
  this->igmp_join_pending_ = false;
  for (auto &entry : this->universe_consumers_) {
    if (entry.consumers)
      this->join_universe_(entry.universe);
  }
}

void E131Component::join_universe_(uint16_t universe) {
  ip4_addr_t multicast_addr = network::IPAddress(239, 255, ((universe >> 8) & 0xff), ((universe >> 0) & 0xff));

  err_t err;
  {
    LwIPLock lock;
    err = igmp_joingroup(IP4_ADDR_ANY4, &multicast_addr);
  }

  if (err) {
    ESP_LOGW(TAG, "IGMP join for %d universe of E1.31 failed. Multicast might not work.", universe);
  } else {
    ESP_LOGD(TAG, "Joined %d universe for E1.31.", universe);
  }
}

UniverseConsumer *E131Component::find_universe_(int universe) {
  for (auto &entry : this->universe_consumers_) {
    if (entry.universe == universe)
      return &entry;
  }
  return nullptr;
}

void E131Component::join_(int universe) {
  // store only latest received packet for the given universe
  auto *consumer = this->find_universe_(universe);
  if (consumer != nullptr) {
    if (consumer->consumers++ > 0) {
      return;  // we already joined before
    }
  } else {
    this->universe_consumers_.push_back({static_cast<uint16_t>(universe), 1});
  }

  if (this->listen_method_ != E131_MULTICAST || this->socket_ == nullptr)
    return;
  // A pending batch join covers this universe too; joining it here as well would break leave_()
  if (this->igmp_join_pending_ || !network::is_connected()) {
    ESP_LOGD(TAG, "IGMP join for %d universe of E1.31 deferred until the network is up.", universe);
    this->igmp_join_pending_ = true;
    return;
  }
  this->join_universe_(universe);
}

void E131Component::leave_(int universe) {
  auto *consumer = this->find_universe_(universe);
  if (consumer == nullptr)
    return;

  if (--consumer->consumers > 0) {
    return;  // we have other consumers of the given universe
  }
#ifdef USE_E131_ARBITRATION
  consumer->source = E131Source{};  // a later effect on this universe starts without a stale winner
#endif

  if (this->listen_method_ == E131_MULTICAST) {
    ip4_addr_t multicast_addr = network::IPAddress(239, 255, ((universe >> 8) & 0xff), ((universe >> 0) & 0xff));

    LwIPLock lock;
    igmp_leavegroup(IP4_ADDR_ANY4, &multicast_addr);
  }

  ESP_LOGD(TAG, "Left %d universe for E1.31.", universe);
}

bool E131Component::packet_(const uint8_t *data, size_t len, int &universe, E131Packet &packet) {
  if (len < E131_MIN_PACKET_SIZE)
    return false;

  auto *sbuff = reinterpret_cast<const E131RawPacket *>(data);

  uint8_t acn_id[sizeof(ACN_ID)];
  progmem_memcpy(acn_id, ACN_ID, sizeof(acn_id));
  if (memcmp(sbuff->acn_id, acn_id, sizeof(acn_id)) != 0)
    return false;
  if (htonl(sbuff->root_vector) != VECTOR_ROOT)
    return false;
  if (htonl(sbuff->frame_vector) != VECTOR_FRAME)
    return false;
  if (sbuff->dmp_vector != VECTOR_DMP)
    return false;
  if (sbuff->property_values[0] != 0)
    return false;

  universe = htons(sbuff->universe);
  packet.count = htons(sbuff->property_value_count);
  if (packet.count == 0 || packet.count > E131_MAX_PROPERTY_VALUES_COUNT)
    return false;
  if (offsetof(E131RawPacket, property_values) + packet.count > len)
    return false;  // the datagram is shorter than the property values it announces

  memcpy(packet.values, sbuff->property_values, packet.count);
  return true;
}

#ifdef USE_E131_ARBITRATION
// Only called on a packet that packet_() accepted, so the framing layer is complete.
void E131Component::source_info_(const uint8_t *data, E131SourceInfo &info) {
  auto *sbuff = reinterpret_cast<const E131RawPacket *>(data);
  info.cid = sbuff->cid;
  info.source_name = sbuff->source_name;
  info.priority = sbuff->priority;
  info.sequence = sbuff->sequence_number;
  info.options = sbuff->options;
}
#endif

}  // namespace esphome::e131

#endif
