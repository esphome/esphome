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
  if (this->od_.finalized() || this->is_client_only() || n >= MAX_PDO || mappings.size() > 8 || bits > 64 || !aligned ||
      cob_id > 0x7FF || CO_IS_RESTRICTED_CAN_ID(cob_id) || transmission_type < CO_PDO_TRANSM_TYPE_SYNC_EVENT_LO) {
    ESP_LOGE(TAG, "%s %u: invalid configuration (or after setup), ignored", LOG_STR_ARG(pdo_kind(tpdo)), n);
    return false;
  }
  if (!this->pdo_pending_)
    this->pdo_pending_ = std::make_unique<std::vector<PdoParams>>();
  auto &pdos = *this->pdo_pending_;
  if (!tpdo && n >= this->rpdo_count_) {
    pdos.insert(pdos.begin() + this->rpdo_count_, n + 1 - this->rpdo_count_, PdoParams{});
    this->rpdo_count_ = n + 1;
  }
  const size_t pos = tpdo ? this->rpdo_count_ + n : n;
  if (pdos.size() <= pos)
    pdos.resize(pos + 1);
  PdoParams &p = pdos[pos];
  // configured again: no mapping entries left from before (CANopenNode checks all 8, also those past map_count)
  p = PdoParams{};
  // without mappings the PDO would be invalid (CANopenNode sends an EMCY): disabled, for the host to map later
  p.cob_id = cob_id | (mappings.size() == 0 ? 0x80000000 : 0);
  p.transmission_type = transmission_type;
  p.inhibit_time = inhibit_time_100us;
  p.event_timer = event_timer_ms;
  p.map_count = mappings.size();
  size_t i = 0;
  for (const auto &m : mappings)
    p.map[i++] = (uint32_t(m.index) << 16) | (uint32_t(m.sub) << 8) | m.bits;
  return true;
}

void CANopenComponent::finalize_pdos_() {
  if (!this->pdo_pending_)
    return;
  copy_exact(this->pdos_, *this->pdo_pending_);
  this->pdo_pending_.reset();
}

void CANopenComponent::discard_pending_tpdos_() {
  for (size_t n = 0; n < this->tpdo_count_(); n++)
    discard_pending_tx(this->co_->CANmodule, this->co_->TPDO[n].CANtxBuff);
}

void CANopenComponent::add_pdo_od_() {
  auto &od = this->od_;
  auto *highest = const_cast<uint8_t *>(&PDO_COMM_HIGHEST_SUB);
  for (size_t i = 0; i < this->pdos_.size(); i++) {
    PdoParams &p = this->pdos_[i];
    const bool tpdo = i >= this->rpdo_count_;
    const uint16_t n = tpdo ? i - this->rpdo_count_ : i;
    if (tpdo) {
      od.add_record(0x1800 + n, {{0, ODA_SDO_R, highest, 1},
                                 {1, ODA_SDO_RW, &p.cob_id, 4},
                                 {2, ODA_SDO_RW, &p.transmission_type, 1},
                                 {3, ODA_SDO_RW, &p.inhibit_time, 2},
                                 {5, ODA_SDO_RW, &p.event_timer, 2}});
    } else {
      od.add_record(0x1400 + n, {{0, ODA_SDO_R, highest, 1},
                                 {1, ODA_SDO_RW, &p.cob_id, 4},
                                 {2, ODA_SDO_RW, &p.transmission_type, 1},
                                 {5, ODA_SDO_RW, &p.event_timer, 2}});
    }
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
  cfg.CNT_TPDO = this->tpdo_count_();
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

void CANopenComponent::log_invalid_pdos_() {
  for (size_t i = 0; i < this->pdos_.size(); i++) {
    const bool tpdo = i >= this->rpdo_count_;
    const unsigned n = tpdo ? i - this->rpdo_count_ : i;
    const CO_PDO_common_t &common = tpdo ? this->co_->TPDO[n].PDO_common : this->co_->RPDO[n].PDO_common;
    if ((this->pdos_[i].cob_id & 0x80000000) != 0 || common.valid)
      continue;  // disabled as configured, or running
    ESP_LOGE(TAG, "%s %u disabled: its mapping (0x%04X) doesn't match the OD", LOG_STR_ARG(pdo_kind(tpdo)), n,
             (tpdo ? 0x1A00u : 0x1600u) + n);
  }
}

void CANopenComponent::process_pdo_(uint32_t dt_us) {
  // no SYNC: event-driven PDOs only
  if (this->rpdo_count_ > 0)
    CO_process_RPDO(this->co_, false, dt_us, nullptr);
  if (this->tpdo_count_() > 0)
    CO_process_TPDO(this->co_, false, dt_us, nullptr);
}

bool CANopenComponent::request_tpdo(uint8_t n) {
  // before setup(), or a TPDO number past the configured ones (none on a client-only hub)
  if (this->co_ == nullptr || n >= this->tpdo_count_())
    return false;
  CO_TPDOsendRequest(&this->co_->TPDO[n]);
  return true;
}

bool CANopenComponent::request_tpdo(uint16_t index, uint8_t sub) {
  // no TPDOs (none configured, or a client-only hub): nothing could send it
  if (this->tpdo_count_() == 0)
    return false;
  OD_entry_t *entry = this->od_.finalized() ? this->od_.find(index) : nullptr;
  // the request flags live in the entry's extension (its handler)
  if (entry == nullptr || entry->extension == nullptr || sub >= OD_FLAGS_PDO_SIZE * 8)
    return false;
  OD_requestTPDO(entry, sub);
  return true;
}

}  // namespace esphome::canopen

#endif  // USE_CANOPEN_PDO
