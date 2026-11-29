// Store / restore of the PDO parameters (0x1010 / 0x1011) in the preferences: canopen.request_pdos(..., storage=True).
#include "canopen.h"

#ifdef USE_CANOPEN_PDO_STORAGE

#include <array>
#include <span>
#include <type_traits>

#include "esphome/core/log.h"

namespace esphome::canopen {

ESPHOME_LOG_TAG(TAG, "canopen");

// sub 0 of 0x1010 / 0x1011, and subs 1 (all) and 2 (communication), bit 0: saves on command / restores. CO_storage
// never writes them (it reads with OD_readOriginal), so all hubs share them.
static constexpr uint8_t STORAGE_HIGHEST_SUB = 2;
static constexpr std::array<uint32_t, 2> STORAGE_CAPS{1, 1};

void CANopenComponent::add_pdo_storage_od_() {
  if (!this->has_pdos_())
    return;
  // stored parameters replace the defaults before the records point into them
  this->load_pdos_();
  auto *highest = const_cast<uint8_t *>(&STORAGE_HIGHEST_SUB);
  auto *caps = const_cast<uint32_t *>(STORAGE_CAPS.data());
  this->od_.add_array(0x1010, ODA_SDO_RW, highest, caps, sizeof(uint32_t), STORAGE_CAPS.size());
  this->od_.add_array(0x1011, ODA_SDO_RW, highest, caps, sizeof(uint32_t), STORAGE_CAPS.size());
}

bool CANopenComponent::init_pdo_storage_() {
  if (!this->has_pdos_())
    return true;
  // one entry: the PDO parameters, 0x1010:2 / 0x1011:2 (and sub 1, "all"); the callbacks don't use addr / len
  this->storage_entry_.addr = this;
  this->storage_entry_.len = 0;
  this->storage_entry_.subIndexOD = 2;
  this->storage_entry_.attr = CO_storage_cmd | CO_storage_restore;
  CO_ReturnError_t err =
      CO_storage_init(&this->storage_, this->co_->CANmodule, this->od_.find(0x1010), this->od_.find(0x1011),
                      storage_store, storage_restore, &this->storage_entry_, 1);
  if (err != CO_ERROR_NO) {
    ESP_LOGE(TAG, "CO_storage_init failed: %d", err);
    return false;
  }
  this->storage_.enabled = true;
  return true;
}

// "load" (0x1011) sets the marker to this
static constexpr uint32_t PDO_STORE_INVALID = 0;

// The preference keys are a hash of the defaults, the node id and the hub (set_pdo_storage_key()), so parameters
// stored from other defaults (another firmware, another PDO layout) are ignored instead of being applied to mappings
// they weren't made for. The marker holds the whole hash too: some backends (ESP8266, RP2) find a preference by its
// position and check the key only through a short checksum.
void CANopenComponent::load_pdos_() {
  static_assert(std::is_trivially_copyable_v<PdoParams>, "PdoParams are stored as bytes");
  // 42 bytes of fields and 2 of tail padding
  static_assert(sizeof(PdoParams) == 44, "PdoParams stored layout");
  uint32_t key = fnv1a_hash("canopen_pdo");
  key = fnv1a_hash_extend(key, this->node_id_);
  key = fnv1a_hash_extend(key, this->pdo_fingerprint_);
  key = fnv1a_hash_extend(key, uint32_t(this->rpdo_count_));
  key = fnv1a_hash_extend(key, uint32_t(this->pdo_count_()));
  for (const PdoParams &p : std::span(this->pdos_, this->pdo_count_())) {
    key = fnv1a_hash_extend(key, p.cob_id);
    key = fnv1a_hash_extend(key, p.transmission_type);
    key = fnv1a_hash_extend(key, p.inhibit_time);
    key = fnv1a_hash_extend(key, p.event_timer);
    key = fnv1a_hash_extend(key, p.map_count);
    for (uint32_t m : p.map)
      key = fnv1a_hash_extend(key, m);
  }
  this->pdo_fingerprint_ = key != PDO_STORE_INVALID ? key : 1;
  this->pdo_valid_pref_ = global_preferences->make_preference<uint32_t>(key, true);
  this->pdo_pref_ = global_preferences->make_preference(this->pdo_count_() * sizeof(PdoParams), key + 1, true);

  uint32_t marker = PDO_STORE_INVALID;
  if (!this->pdo_valid_pref_.load(&marker) || marker == PDO_STORE_INVALID)
    return;
  // ESP8266 / RP2 find a preference by position and check its key only by checksum
  if (marker != this->pdo_fingerprint_) {
    ESP_LOGI(TAG, "Stored PDO parameters are for other defaults, ignored");
    return;
  }
  // straight into the table: the key covers its size, and a failed load leaves it as it was
  if (!this->pdo_pref_.load(reinterpret_cast<uint8_t *>(this->pdos_), this->pdo_count_() * sizeof(PdoParams))) {
    ESP_LOGW(TAG, "Stored PDO parameters unreadable, using the defaults");
    return;
  }
  ESP_LOGI(TAG, "PDO parameters loaded from storage (0x1011 \"load\" restores the defaults)");
}

bool CANopenComponent::store_pdos_() {
  // The table is committed before the marker (sync() goes on after a failed write): a failed table write leaves the
  // previous save in place; once the table is synced, the save has taken effect
  bool ok =
      this->pdo_pref_.save(reinterpret_cast<const uint8_t *>(this->pdos_), this->pdo_count_() * sizeof(PdoParams)) &&
      global_preferences->sync() && this->pdo_valid_pref_.save(&this->pdo_fingerprint_) && global_preferences->sync();
  if (ok) {
    ESP_LOGI(TAG, "PDO parameters stored");
  } else {
    ESP_LOGE(TAG, "Storing the PDO parameters failed");
  }
  return ok;
}

bool CANopenComponent::restore_pdo_defaults_() {
  bool ok = this->pdo_valid_pref_.save(&PDO_STORE_INVALID) && global_preferences->sync();
  if (ok) {
    ESP_LOGI(TAG, "PDO parameters: the defaults apply from the next boot");
  } else {
    ESP_LOGE(TAG, "Restoring the default PDO parameters failed");
  }
  return ok;
}

ODR_t CANopenComponent::storage_store(CO_storage_entry_t * /*entry*/, CO_CANmodule_t *module) {
  return static_cast<CANopenComponent *>(module->CANptr)->store_pdos_() ? ODR_OK : ODR_HW;
}

ODR_t CANopenComponent::storage_restore(CO_storage_entry_t * /*entry*/, CO_CANmodule_t *module) {
  return static_cast<CANopenComponent *>(module->CANptr)->restore_pdo_defaults_() ? ODR_OK : ODR_HW;
}

}  // namespace esphome::canopen

#endif  // USE_CANOPEN_PDO_STORAGE
