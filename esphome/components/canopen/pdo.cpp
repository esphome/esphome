// Our own PDOs: configuration (configure_tpdo/rpdo()), the communication and mapping records, processing.
#include "canopen.h"

#ifdef USE_CANOPEN_PDO

#include "esphome/core/log.h"

namespace esphome::canopen {

ESPHOME_LOG_TAG(TAG, "canopen");

// sub 0 of the communication records (0x1400 / 0x1800 + n), read only
static constexpr uint8_t PDO_COMM_HIGHEST_SUB = 5;

static const LogString *pdo_kind(bool tpdo) { return tpdo ? LOG_STR("TPDO") : LOG_STR("RPDO"); }

bool CANopenComponent::configure_tpdo(uint8_t n, uint32_t cob_id, std::initializer_list<PdoMapping> mappings,
                                      uint16_t event_timer_ms, uint16_t inhibit_time_100us, uint8_t transmission_type) {
  return this->configure_pdo_(true, n, cob_id, mappings, event_timer_ms, inhibit_time_100us, transmission_type);
}

bool CANopenComponent::configure_rpdo(uint8_t n, uint32_t cob_id, std::initializer_list<PdoMapping> mappings,
                                      uint16_t event_timer_ms, uint8_t transmission_type) {
  return this->configure_pdo_(false, n, cob_id, mappings, event_timer_ms, 0, transmission_type);
}

bool CANopenComponent::configure_pdo_(bool tpdo, uint8_t n, uint32_t cob_id, std::initializer_list<PdoMapping> mappings,
                                      uint16_t event_timer_ms, uint16_t inhibit_time_100us, uint8_t transmission_type) {
  unsigned bits = 0;
  bool aligned = true;
  for (const auto &m : mappings) {
    bits += m.bits;
    // no CO_CONFIG_PDO_BITWISE_MAPPING: whole bytes
    aligned = aligned && m.bits > 0 && (m.bits % 8) == 0;
  }
  // a node's PDOs (a client-only hub has no PDO objects), 11-bit IDs CiA 301 doesn't reserve, event-driven
  // transmission (no SYNC)
  if (this->od_.finalized() || this->is_client_only() || mappings.size() > 8 || bits > 64 || !aligned ||
      cob_id > 0x7FF || CO_IS_RESTRICTED_CAN_ID(cob_id) || transmission_type < CO_PDO_TRANSM_TYPE_SYNC_EVENT_LO) {
    ESP_LOGE(TAG, "%s %u: invalid configuration (or after setup), ignored", LOG_STR_ARG(pdo_kind(tpdo)), n);
    return false;
  }
  // not reserved with request_pdos(): fails the hub's setup()
  if (n >= (tpdo ? this->tpdo_count_ : this->rpdo_count_)) {
    ESP_LOGE(TAG, "%s %u: not reserved (canopen.request_pdos() declares it)", LOG_STR_ARG(pdo_kind(tpdo)), n);
    this->pdo_not_reserved_ = true;
    return false;
  }
  PdoParams &p = this->pdos_[tpdo ? this->rpdo_count_ + n : n];
  // configured again: no mapping entries left from before (CANopenNode checks all 8, also those past map_count)
  p = PDO_DISABLED;
  // without mappings the PDO would be invalid (CANopenNode sends an EMCY): disabled, for the host to map later
  p.cob_id = cob_id | (mappings.size() == 0 ? PDO_DISABLED.cob_id : 0);
  p.transmission_type = transmission_type;
  p.inhibit_time = inhibit_time_100us;
  p.event_timer = event_timer_ms;
  p.map_count = mappings.size();
  size_t i = 0;
  for (const auto &m : mappings)
    p.map[i++] = (uint32_t(m.index) << 16) | (uint32_t(m.sub) << 8) | m.bits;
  return true;
}

void CANopenComponent::discard_pending_tpdos_() {
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
  for (size_t n = 0; n < this->tpdo_count_; n++)
    discard_pending_tx(this->co_->CANmodule, this->co_->TPDO[n].CANtxBuff);
#endif
}

// communication record subs: RPDO 0, 1, 2, 5; TPDO also 3 (_RPDO/_TPDO_OD_RECORD_SUBS in __init__.py)
static constexpr uint8_t RPDO_COMM_SUBS = 4;
static constexpr uint8_t TPDO_COMM_SUBS = 5;

void CANopenComponent::add_pdo_od_() {
  auto &od = this->od_;
  auto *highest = const_cast<uint8_t *>(&PDO_COMM_HIGHEST_SUB);
  for (size_t i = 0; i < this->pdo_count_(); i++) {
    PdoParams &p = this->pdos_[i];
    const bool tpdo = i >= this->rpdo_count_;
    const uint16_t n = tpdo ? i - this->rpdo_count_ : i;
    // OD_getSub() finds record subs by subindex, so the TPDO's inhibit time (sub 3) can come last
    const ObjectDictionary::RecordSub comm[TPDO_COMM_SUBS] = {{0, ODA_SDO_R, highest, 1},
                                                              {1, ODA_SDO_RW, &p.cob_id, 4},
                                                              {2, ODA_SDO_RW, &p.transmission_type, 1},
                                                              {5, ODA_SDO_RW, &p.event_timer, 2},
                                                              {3, ODA_SDO_RW, &p.inhibit_time, 2}};
    od.add_record((tpdo ? 0x1800 : 0x1400) + n, comm, tpdo ? TPDO_COMM_SUBS : RPDO_COMM_SUBS);
    // the mapping count is writable: CiA 301 remapping sets it to 0 and back
    od.add_array((tpdo ? 0x1A00 : 0x1600) + n, ODA_SDO_RW, &p.map_count, p.map.data(), sizeof(uint32_t), p.map.size(),
                 ODA_SDO_RW);
  }
}

void CANopenComponent::config_pdo_(CO_config_t &cfg) {
  // CO_CANopenInitPDO() steps from the first record: 0x1400.. / 0x1600.. / 0x1800.. / 0x1A00.. are contiguous
  cfg.CNT_RPDO = this->rpdo_count_;
  cfg.ENTRY_H1400 = this->od_.find(0x1400);
  cfg.ENTRY_H1600 = this->od_.find(0x1600);
  cfg.CNT_TPDO = this->tpdo_count_;
  cfg.ENTRY_H1800 = this->od_.find(0x1800);
  cfg.ENTRY_H1A00 = this->od_.find(0x1A00);
}

bool CANopenComponent::init_pdo_() {
  uint32_t err_info = 0;
  CO_ReturnError_t err = CO_CANopenInitPDO(this->co_, this->co_->em, this->od_.od(), this->node_id_, &err_info);
  if (err != CO_ERROR_NO) {
    ESP_LOGE(TAG, "CO_CANopenInitPDO failed: %d (OD 0x%04" PRIx32 ")", err, err_info);
    return false;
  }
  // a mapping that doesn't match the OD isn't an init error: CANopenNode disables the PDO and only sends an EMCY
  this->log_invalid_pdos_();
  return true;
}

#if ((CO_CONFIG_PDO) & (CO_CONFIG_RPDO_ENABLE | CO_CONFIG_TPDO_ENABLE)) != 0
static void log_if_invalid(bool tpdo, unsigned n, const PdoParams &p, const CO_PDO_common_t &common) {
  if ((p.cob_id & PDO_DISABLED.cob_id) != 0 || common.valid)
    return;  // disabled as configured, or running
  ESP_LOGE(TAG, "%s %u disabled: its mapping (0x%04X) doesn't match the OD", LOG_STR_ARG(pdo_kind(tpdo)), n,
           (tpdo ? 0x1A00u : 0x1600u) + n);
}
#endif

void CANopenComponent::log_invalid_pdos_() {
#if ((CO_CONFIG_PDO) & CO_CONFIG_RPDO_ENABLE) != 0
  for (unsigned n = 0; n < this->rpdo_count_; n++)
    log_if_invalid(false, n, this->pdos_[n], this->co_->RPDO[n].PDO_common);
#endif
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
  for (unsigned n = 0; n < this->tpdo_count_; n++)
    log_if_invalid(true, n, this->pdos_[this->rpdo_count_ + n], this->co_->TPDO[n].PDO_common);
#endif
}

void CANopenComponent::process_pdo_(uint32_t dt_us) {
  // no SYNC: event-driven PDOs only
#if ((CO_CONFIG_PDO) & CO_CONFIG_RPDO_ENABLE) != 0
  if (this->rpdo_count_ > 0)
    CO_process_RPDO(this->co_, false, dt_us, nullptr);
#endif
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
  if (this->tpdo_count_ > 0)
    CO_process_TPDO(this->co_, false, dt_us, nullptr);
#endif
}

bool CANopenComponent::request_tpdo(uint8_t n) {
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
  // before setup(), after a failed one, or past the reserved TPDOs
  if (this->co_ == nullptr || this->is_failed() || n >= this->tpdo_count_)
    return false;
  CO_TPDOsendRequest(&this->co_->TPDO[n]);
  return true;
#else
  return false;
#endif
}

bool CANopenComponent::request_tpdo(uint16_t index, uint8_t sub) {
#if ((CO_CONFIG_PDO) & CO_CONFIG_TPDO_ENABLE) != 0
  // no TPDOs reserved, or a failed setup()
  if (this->tpdo_count_ == 0 || this->is_failed())
    return false;
  OD_entry_t *entry = this->od_.find(index);
  // the request flags live in the entry's extension (its handler)
  if (entry == nullptr || entry->extension == nullptr || sub >= OD_FLAGS_PDO_SIZE * 8)
    return false;
  OD_requestTPDO(entry, sub);
  return true;
#else
  return false;
#endif
}

}  // namespace esphome::canopen

#endif  // USE_CANOPEN_PDO
