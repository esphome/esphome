#include "genisim.h"

#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_bt.h>
#include <esp_bt_device.h>
#include <esp_bt_main.h>
#include <esp_heap_caps.h>

namespace esphome::genisim {

static const char *const TAG = "sim";

static GeniSim *g_sim = nullptr;

// Frames from the PR's unit tests (tests/components/grundfos_alpha/common.h): ALPHA3 reply headers, test values
static const uint8_t REPLY_IDENTITY_ALPHA3[] = {0x24, 0x07, 0xF8, 0xE7, 0x02, 0x03, 0x34, 0x01, 0x00, 0x03, 0x9E};
static const uint8_t REPLY_PROCESS[] = {0x24, 0x23, 0xF8, 0xE7, 0x0A, 0x1F, 0x00, 0x01, 0x30, 0x01, 0x00, 0x00, 0x18,
                                        0x39, 0x80, 0x00, 0x00, 0x47, 0x19, 0x30, 0x00, 0x7F, 0xFF, 0xFF, 0xFF, 0x7F,
                                        0xFF, 0xFF, 0xFF, 0x41, 0xCC, 0x00, 0x00, 0x7F, 0xFF, 0xFF, 0xFF, 0xDD, 0x18};
static const uint8_t REPLY_MOTOR[] = {0x24, 0x30, 0xF8, 0xE7, 0x0A, 0x2C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x25,
                                      0x43, 0x66, 0x00, 0x00, 0x43, 0xA2, 0x80, 0x00, 0x3E, 0x00, 0x00, 0x00, 0x41,
                                      0xA0, 0x00, 0x00, 0x41, 0x9C, 0x00, 0x00, 0x45, 0x3B, 0x80, 0x00, 0x7F, 0xFF,
                                      0xFF, 0xFF, 0x42, 0x20, 0x00, 0x00, 0x42, 0x0C, 0x00, 0x00, 0x01, 0x36, 0x93};

static const uint16_t UUID_PRIMARY = ESP_GATT_UUID_PRI_SERVICE;
static const uint16_t UUID_CHAR_DECL = ESP_GATT_UUID_CHAR_DECLARE;
static const uint16_t UUID_CCCD = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static uint8_t SERVICE_UUID[2] = {0x5D, 0xFE};
static uint8_t CHAR_UUID[16] = {0xA9, 0x7B, 0xB8, 0x85, 0x00, 0x1A, 0x28, 0xAA,
                                0x2A, 0x43, 0x6E, 0x03, 0xD1, 0xFF, 0x9C, 0x85};
static uint8_t CHAR_PROPS =
    ESP_GATT_CHAR_PROP_BIT_WRITE_NR | ESP_GATT_CHAR_PROP_BIT_WRITE | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static uint8_t CHAR_VAL[1] = {0};
static uint8_t CCCD_VAL[2] = {0, 0};

static const esp_gatts_attr_db_t GATT_DB[4] = {
    {{ESP_GATT_AUTO_RSP},
     {ESP_UUID_LEN_16, (uint8_t *) &UUID_PRIMARY, ESP_GATT_PERM_READ, sizeof(SERVICE_UUID), sizeof(SERVICE_UUID),
      SERVICE_UUID}},
    {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *) &UUID_CHAR_DECL, ESP_GATT_PERM_READ, 1, 1, &CHAR_PROPS}},
    {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_128, CHAR_UUID, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, 260, 1, CHAR_VAL}},
    {{ESP_GATT_RSP_BY_APP},
     {ESP_UUID_LEN_16, (uint8_t *) &UUID_CCCD, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, 2, 2, CCCD_VAL}},
};

// flags, complete 16-bit UUID list FE5D, name GENISIM
static uint8_t ADV_RAW[] = {0x02, 0x01, 0x06, 0x03, 0x03, 0x5D, 0xFE, 0x08, 0x09, 'G', 'E', 'N', 'I', 'S', 'I', 'M'};

static uint16_t crc_genibus(const uint8_t *d, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= uint16_t(d[i]) << 8;
    for (int b = 0; b < 8; b++)
      c = (c & 0x8000) ? uint16_t((c << 1) ^ 0x1021) : uint16_t(c << 1);
  }
  return c ^ 0xFFFF;
}

static void hex(const uint8_t *d, size_t n, char *out, size_t cap) {
  size_t o = 0;
  for (size_t i = 0; i < n && o + 4 < cap; i++)
    o += snprintf(out + o, cap - o, "%02X ", d[i]);
  out[o] = 0;
}

static void gap_cb(esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
  if (g_sim)
    g_sim->on_gap(e, p);
}
static void gatts_cb(esp_gatts_cb_event_t e, esp_gatt_if_t i, esp_ble_gatts_cb_param_t *p) {
  if (g_sim)
    g_sim->on_gatts(e, i, p);
}

void GeniSim::setup() {
  g_sim = this;
  esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  esp_err_t err = esp_bt_controller_init(&cfg);
  if (err == ESP_OK)
    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
  if (err == ESP_OK)
    err = esp_bluedroid_init();
  if (err == ESP_OK)
    err = esp_bluedroid_enable();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "BT init failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  esp_ble_gap_register_callback(gap_cb);
  esp_ble_gatts_register_callback(gatts_cb);
  esp_ble_auth_req_t auth = ESP_LE_AUTH_REQ_SC_BOND;
  esp_ble_io_cap_t iocap = ESP_IO_CAP_NONE;
  uint8_t key_size = 16;
  uint8_t keys = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
  esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, sizeof(auth));
  esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &iocap, sizeof(iocap));
  esp_ble_gap_set_security_param(ESP_BLE_SM_MAX_KEY_SIZE, &key_size, sizeof(key_size));
  esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &keys, sizeof(keys));
  esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &keys, sizeof(keys));
  esp_ble_gatts_app_register(0x55);
  ESP_LOGI(TAG, "BT up, bonds stored: %d", esp_ble_get_bond_device_num());
}

void GeniSim::start_adv_() {
  esp_ble_adv_params_t params{};
  params.adv_int_min = 0x20;
  params.adv_int_max = 0x40;
  params.adv_type = ADV_TYPE_IND;
  params.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
  params.channel_map = ADV_CHNL_ALL;
  params.adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY;
  if (esp_ble_gap_start_advertising(&params) == ESP_OK)
    this->advertising_ = true;
}

bool GeniSim::take_fault_(int mode) {
  if (this->mode_ != mode)
    return false;
  if (this->mode_count_ > 0 && --this->mode_count_ == 0) {
    this->mode_ = MODE_NORMAL;
    ESP_LOGI(TAG, "MODE back to 0 after this fault");
  }
  this->n_fault_++;
  return true;
}

void GeniSim::set_mode(int mode, int count) {
  LockGuard g(this->lock_);
  this->mode_ = mode;
  this->mode_count_ = count;
  ESP_LOGI(TAG, "MODE %d count %d", mode, count);
}

void GeniSim::set_chunk(int size, int gap_ms) {
  LockGuard g(this->lock_);
  this->chunk_size_ = size < 1 ? 1 : (size > 20 ? 20 : size);
  this->chunk_gap_ms_ = gap_ms;
  ESP_LOGI(TAG, "CHUNK %d bytes, gap %d ms", this->chunk_size_, gap_ms);
}

void GeniSim::cycle(int hold_ms) {
  LockGuard g(this->lock_);
  this->adv_hold_until_ = millis() + hold_ms;
  ESP_LOGI(TAG, "CYCLE hold %d ms (connected %d)", hold_ms, this->connected_);
  if (this->connected_) {
    esp_ble_gap_disconnect(this->remote_);
  } else if (this->advertising_) {
    esp_ble_gap_stop_advertising();
    this->advertising_ = false;
  }
}

void GeniSim::wipe_bonds() {
  int n = esp_ble_get_bond_device_num();
  if (n > 0) {
    esp_ble_bond_dev_t list[8];
    if (n > 8)
      n = 8;
    esp_ble_get_bond_device_list(&n, list);
    for (int i = 0; i < n; i++)
      esp_ble_remove_bond_device(list[i].bd_addr);
  }
  ESP_LOGI(TAG, "BONDS wiped: %d", n);
}

void GeniSim::stats() {
  ESP_LOGI(TAG,
           "STATS req=%" PRIu32 " reply=%" PRIu32 " conn=%" PRIu32 " pair_ok=%" PRIu32 " pair_fail=%" PRIu32
           " fault=%" PRIu32 " unenc=%" PRIu32 " mode=%d heap=%u",
           this->n_req_, this->n_reply_, this->n_conn_, this->n_pair_ok_, this->n_pair_fail_, this->n_fault_,
           this->n_unenc_, this->mode_, (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void GeniSim::loop() {
  const uint32_t now = millis();
  if (now - this->last_stats_ > 60000) {
    this->last_stats_ = now;
    this->stats();
  }
  LockGuard g(this->lock_);
  if (this->cccd_pending_ && (int32_t) (now - this->cccd_due_) >= 0) {
    this->cccd_pending_ = false;
    if (this->connected_ && this->conn_id_ == this->cccd_conn_) {
      esp_ble_gatts_send_response(this->gatts_if_, this->cccd_conn_, this->cccd_trans_, ESP_GATT_OK, nullptr);
      ESP_LOGI(TAG, "CCCD write confirmed late");
    }
  }
  if (this->reply_pending_ && (int32_t) (now - this->reply_due_) >= 0) {
    if (!this->connected_) {
      this->reply_pending_ = false;
    } else {
      uint16_t n = this->reply_len_ - this->reply_off_;
      if (n > this->chunk_size_)
        n = this->chunk_size_;
      esp_err_t err = esp_ble_gatts_send_indicate(this->gatts_if_, this->conn_id_, this->handles_[2], n,
                                                  &this->reply_[this->reply_off_], false);
      if (err != ESP_OK) {
        ESP_LOGW(TAG, "notify failed: %s", esp_err_to_name(err));
      }
      this->reply_off_ += n;
      this->reply_notifies_++;
      this->reply_due_ = now + this->chunk_gap_ms_;
      if (this->drop_mid_) {
        this->drop_mid_ = false;
        this->reply_pending_ = false;
        ESP_LOGI(TAG, "FAULT drop mid-reply: sent %u of %u bytes, disconnecting", this->reply_off_, this->reply_len_);
        esp_ble_gap_disconnect(this->remote_);
      } else if (this->reply_off_ >= this->reply_len_) {
        this->reply_pending_ = false;
        this->n_reply_++;
        char buf[200];
        hex(this->reply_, this->reply_len_, buf, sizeof(buf));
        ESP_LOGI(TAG, "REPLY #%" PRIu32 " t=%" PRIu32 " %u bytes in %u notifies: %s", this->n_reply_, now,
                 this->reply_len_, this->reply_notifies_, buf);
        if (this->queued_pending_) {
          this->queued_pending_ = false;
          memcpy(this->reply_, this->queued_, this->queued_len_);
          this->reply_len_ = this->queued_len_;
          this->reply_off_ = 0;
          this->reply_notifies_ = 0;
          this->reply_due_ = now + 20;
          this->reply_pending_ = true;
        }
      }
    }
  }
  if (!this->connected_ && !this->advertising_ && this->adv_ready_ && (int32_t) (now - this->adv_hold_until_) >= 0) {
    this->start_adv_();
  }
}

void GeniSim::handle_request_() {
  // called with lock held; rx_ holds a whole frame
  char buf[200];
  hex(this->rx_, this->rx_len_, buf, sizeof(buf));
  this->n_req_++;
  char sz[64];
  size_t so = 0;
  for (uint16_t i = 0; i < this->rx_writes_ && i < 16 && so + 6 < sizeof(sz); i++)
    so += snprintf(sz + so, sizeof(sz) - so, i ? "+%u" : "%u", this->wsz_[i]);
  sz[so] = 0;
  ESP_LOGI(TAG, "REQ #%" PRIu32 " t=%" PRIu32 " %u bytes in %u writes (%s): %s", this->n_req_, millis(), this->rx_len_,
           this->rx_writes_, sz, buf);
  if (!this->encrypted_) {
    this->n_unenc_++;
    ESP_LOGW(TAG, "REQ ignored: link not encrypted");
    return;
  }
  const uint16_t crc = crc_genibus(&this->rx_[1], this->rx_len_ - 3);
  if (crc != ((this->rx_[this->rx_len_ - 2] << 8) | this->rx_[this->rx_len_ - 1])) {
    ESP_LOGW(TAG, "REQ bad CRC, ignored");
    return;
  }
  const uint8_t *apdu = &this->rx_[4];
  const size_t alen = this->rx_len_ - 6;
  static const uint8_t ID_REQ[] = {0x02, 0x03, 0x94, 0x95, 0x96};
  static const uint8_t PROC_REQ[] = {0x0A, 0x03, 0x5D, 0x01, 0x21};
  static const uint8_t MOTOR_REQ[] = {0x0A, 0x03, 0x57, 0x00, 0x45};
  const uint8_t *src = nullptr;
  size_t slen = 0;
  if (alen == 5 && memcmp(apdu, ID_REQ, 5) == 0) {
    src = REPLY_IDENTITY_ALPHA3;
    slen = sizeof(REPLY_IDENTITY_ALPHA3);
  } else if (alen == 5 && memcmp(apdu, PROC_REQ, 5) == 0) {
    src = REPLY_PROCESS;
    slen = sizeof(REPLY_PROCESS);
  } else if (alen == 5 && memcmp(apdu, MOTOR_REQ, 5) == 0) {
    src = REPLY_MOTOR;
    slen = sizeof(REPLY_MOTOR);
  }
  this->staged_ = this->reply_pending_;
  if (this->staged_) {
    memcpy(this->held_, this->reply_, this->reply_len_);
    this->held_len_ = this->reply_len_;
  }
  if (src != nullptr) {
    memcpy(this->reply_, src, slen);
    this->reply_len_ = slen;
  } else {
    // Generic: echo each APDU's class with ACK 0; class 2 GETs get one data byte per ID (the ID itself)
    uint8_t *o = &this->reply_[4];
    size_t i = 0;
    while (i + 2 <= alen) {
      const uint8_t cls = apdu[i];
      const uint8_t len = apdu[i + 1] & 0x3F;
      if (i + 2 + len > alen)
        break;
      *o++ = cls;
      if (cls == 2) {
        *o++ = len;
        memcpy(o, &apdu[i + 2], len);
        o += len;
      } else {
        *o++ = 0;
      }
      i += 2 + len;
    }
    const size_t data = o - &this->reply_[4];
    this->reply_[0] = 0x24;
    this->reply_[1] = data + 2;
    this->reply_[2] = this->rx_[3];
    this->reply_[3] = this->rx_[2];
    this->reply_len_ = data + 6;
    const uint16_t c = crc_genibus(&this->reply_[1], data + 3);
    this->reply_[data + 4] = c >> 8;
    this->reply_[data + 5] = c & 0xFF;
  }
  uint32_t delay = 20;
  if (this->take_fault_(MODE_NO_REPLY)) {
    ESP_LOGI(TAG, "FAULT no reply t=%" PRIu32, millis());
    return;
  }
  if (this->take_fault_(MODE_BAD_CRC)) {
    this->reply_[this->reply_len_ - 1] ^= 0x5A;
    ESP_LOGI(TAG, "FAULT bad CRC t=%" PRIu32, millis());
  } else if (this->take_fault_(MODE_MALFORMED)) {
    // APDU says 5 data bytes, carries 1; CRC is valid
    const uint8_t m[] = {0x24, 0x05, this->rx_[3], this->rx_[2], 0x0A, 0x05, 0x04};
    memcpy(this->reply_, m, sizeof(m));
    const uint16_t c = crc_genibus(&this->reply_[1], sizeof(m) - 1);
    this->reply_[7] = c >> 8;
    this->reply_[8] = c & 0xFF;
    this->reply_len_ = 9;
    ESP_LOGI(TAG, "FAULT malformed APDU t=%" PRIu32, millis());
  } else if (this->take_fault_(MODE_DROP_MID)) {
    this->drop_mid_ = true;
  } else if (src == REPLY_PROCESS && this->take_fault_(MODE_LATE)) {
    delay = 1100;
    ESP_LOGI(TAG, "FAULT late reply in 1100 ms t=%" PRIu32, millis());
  } else if (src == REPLY_PROCESS && this->take_fault_(MODE_LATE2)) {
    delay = 1350;
    ESP_LOGI(TAG, "FAULT late reply in 1350 ms t=%" PRIu32, millis());
  }
  if (this->reply_pending_ && this->staged_) {
    // A reply is still waiting (a late one): send this one after it, as a device sends one message at a time
    memcpy(this->queued_, this->reply_, this->reply_len_);
    this->queued_len_ = this->reply_len_;
    memcpy(this->reply_, this->held_, this->held_len_);
    this->reply_len_ = this->held_len_;
    this->queued_pending_ = true;
    ESP_LOGI(TAG, "QUEUED behind a pending reply");
    return;
  }
  this->reply_off_ = 0;
  this->reply_notifies_ = 0;
  this->reply_due_ = millis() + delay;
  this->reply_pending_ = true;
}

void GeniSim::on_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param) {
  LockGuard g(this->lock_);
  switch (event) {
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
      this->adv_ready_ = true;
      break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
      if (param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
        this->advertising_ = false;
        ESP_LOGW(TAG, "ADV start failed %d", param->adv_start_cmpl.status);
      } else {
        ESP_LOGI(TAG, "ADV on");
      }
      break;
    case ESP_GAP_BLE_ADV_STOP_COMPLETE_EVT:
      ESP_LOGI(TAG, "ADV off");
      break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
      if (this->take_fault_(MODE_REJECT_PAIR)) {
        this->n_pair_fail_++;
        ESP_LOGI(TAG, "FAULT pairing request rejected");
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, false);
      } else {
        ESP_LOGI(TAG, "PAIR request accepted");
        esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true);
      }
      break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
      if (param->ble_security.auth_cmpl.success) {
        this->encrypted_ = true;
        this->n_pair_ok_++;
        ESP_LOGI(TAG, "PAIR ok, auth mode %d", param->ble_security.auth_cmpl.auth_mode);
      } else {
        ESP_LOGI(TAG, "PAIR failed, reason 0x%x", param->ble_security.auth_cmpl.fail_reason);
      }
      break;
    case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT:
      ESP_LOGD(TAG, "conn params int %u lat %u to %u", param->update_conn_params.conn_int,
               param->update_conn_params.latency, param->update_conn_params.timeout);
      break;
    default:
      break;
  }
}

void GeniSim::on_gatts(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param) {
  LockGuard g(this->lock_);
  switch (event) {
    case ESP_GATTS_REG_EVT: {
      this->gatts_if_ = gatts_if;
      esp_ble_gap_set_device_name("GENISIM");
      esp_ble_gap_config_adv_data_raw(ADV_RAW, sizeof(ADV_RAW));
      esp_ble_gatts_create_attr_tab(GATT_DB, gatts_if, 4, 0);
      const uint8_t *a = esp_bt_dev_get_address();
      ESP_LOGI(TAG, "BT address %02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
      break;
    }
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
      if (param->add_attr_tab.status == ESP_GATT_OK && param->add_attr_tab.num_handle == 4) {
        memcpy(this->handles_, param->add_attr_tab.handles, sizeof(this->handles_));
        esp_ble_gatts_start_service(this->handles_[0]);
        ESP_LOGI(TAG, "GATT table: service %u char %u cccd %u", this->handles_[0], this->handles_[2],
                 this->handles_[3]);
      } else {
        ESP_LOGE(TAG, "attr table failed %d", param->add_attr_tab.status);
      }
      break;
    case ESP_GATTS_CONNECT_EVT:
      this->connected_ = true;
      this->advertising_ = false;
      this->encrypted_ = false;
      this->notify_on_ = false;
      this->rx_len_ = 0;
      this->rx_writes_ = 0;
      this->conn_id_ = param->connect.conn_id;
      memcpy(this->remote_, param->connect.remote_bda, sizeof(esp_bd_addr_t));
      this->n_conn_++;
      ESP_LOGI(TAG, "CONN #%" PRIu32, this->n_conn_);
      break;
    case ESP_GATTS_DISCONNECT_EVT:
      this->connected_ = false;
      this->encrypted_ = false;
      this->notify_on_ = false;
      this->reply_pending_ = false;
      this->queued_pending_ = false;
      this->cccd_pending_ = false;
      ESP_LOGI(TAG, "DISC reason 0x%x", param->disconnect.reason);
      break;
    case ESP_GATTS_MTU_EVT:
      ESP_LOGI(TAG, "MTU %u", param->mtu.mtu);
      break;
    case ESP_GATTS_READ_EVT:
      if (param->read.handle == this->handles_[3] && param->read.need_rsp) {
        esp_gatt_rsp_t rsp{};
        rsp.attr_value.handle = param->read.handle;
        rsp.attr_value.len = 2;
        rsp.attr_value.value[0] = this->notify_on_ ? 1 : 0;
        esp_ble_gatts_send_response(gatts_if, param->read.conn_id, param->read.trans_id, ESP_GATT_OK, &rsp);
      }
      break;
    case ESP_GATTS_WRITE_EVT: {
      const auto &w = param->write;
      if (w.handle == this->handles_[3]) {
        this->notify_on_ = w.len >= 1 && (w.value[0] & 1);
        ESP_LOGI(TAG, "CCCD write %u (need_rsp %d)", w.len >= 1 ? w.value[0] : 0, w.need_rsp);
        if (!w.need_rsp)
          break;
        if (this->take_fault_(MODE_CCCD_NEVER)) {
          ESP_LOGI(TAG, "FAULT CCCD write never confirmed");
        } else if (this->take_fault_(MODE_CCCD_DELAY)) {
          this->cccd_pending_ = true;
          this->cccd_due_ = millis() + 12000;
          this->cccd_trans_ = w.trans_id;
          this->cccd_conn_ = w.conn_id;
          ESP_LOGI(TAG, "FAULT CCCD write confirmed in 12 s");
        } else {
          esp_ble_gatts_send_response(gatts_if, w.conn_id, w.trans_id, ESP_GATT_OK, nullptr);
        }
        break;
      }
      if (w.handle != this->handles_[2])
        break;
      if (w.is_prep) {
        ESP_LOGW(TAG, "prepared write ignored");
        break;
      }
      if (this->rx_len_ == 0 && w.len > 0 && w.value[0] != 0x27) {
        ESP_LOGW(TAG, "write without start byte (%u bytes) dropped", w.len);
        break;
      }
      if (this->rx_len_ + w.len > sizeof(this->rx_)) {
        this->rx_len_ = 0;
        break;
      }
      if (this->rx_writes_ < 16)
        this->wsz_[this->rx_writes_] = w.len;
      memcpy(&this->rx_[this->rx_len_], w.value, w.len);
      this->rx_len_ += w.len;
      this->rx_writes_++;
      if (this->rx_len_ >= 2) {
        const uint16_t want = this->rx_[1] + 4;
        if (this->rx_len_ == want) {
          this->handle_request_();
          this->rx_len_ = 0;
          this->rx_writes_ = 0;
        } else if (this->rx_len_ > want) {
          ESP_LOGW(TAG, "write overran frame (%u > %u), dropped", this->rx_len_, want);
          this->rx_len_ = 0;
          this->rx_writes_ = 0;
        }
      }
      break;
    }
    default:
      break;
  }
}

}  // namespace esphome::genisim
