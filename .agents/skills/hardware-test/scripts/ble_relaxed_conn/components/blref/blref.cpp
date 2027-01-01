#include "blref.h"
#include "esphome/core/log.h"
// Zephyr only; no platform define in the guard, so the nRF52 clang-tidy grep leaves this kit alone
#if __has_include(<zephyr/bluetooth/bluetooth.h>)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>

// NOLINTBEGIN: bench-only test peripheral, the Zephyr callbacks share file-scope state

namespace esphome::blref {

static const char *const TAG = "blref";
static volatile bool refuse = false;
static volatile bool stopped = false;
static volatile uint8_t ident = 0;
static volatile uint32_t drop_ms = 0;
static bt_conn *cur = nullptr;
static volatile bool adv_pending = false;
static volatile bool had_conn = false;
static k_work_delayable drop_work;
static uint32_t conn_t0 = 0;

static void do_adv() {
  const int stop_rc = bt_le_adv_stop();
  if (stopped) {
    ESP_LOGI(TAG, "ADV stopped rc=%d", stop_rc);
    return;
  }
  bt_le_adv_param p{};
  p.id = ident;
  p.options = BT_LE_ADV_OPT_CONNECTABLE | BT_LE_ADV_OPT_ONE_TIME | (refuse ? BT_LE_ADV_OPT_FILTER_CONN : 0);
  p.interval_min = 0x30;
  p.interval_max = 0x30;
  static char name[16];
  snprintf(name, sizeof(name), "blref-%u", (unsigned) ident);
  static const uint8_t FLAGS[] = {BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR};
  const bt_data ad[] = {
      BT_DATA(BT_DATA_FLAGS, FLAGS, sizeof(FLAGS)),
      BT_DATA(BT_DATA_NAME_COMPLETE, name, static_cast<uint8_t>(strlen(name))),
  };
  int rc = bt_le_adv_start(&p, ad, ARRAY_SIZE(ad), nullptr, 0);
  if (rc != 0) {
    ESP_LOGE(TAG, "ADV start id=%u refuse=%d failed rc=%d", (unsigned) ident, refuse ? 1 : 0, rc);
  } else {
    ESP_LOGI(TAG, "ADV start id=%u refuse=%d", (unsigned) ident, refuse ? 1 : 0);
  }
}

static void drop_fn(k_work *) {
  if (cur != nullptr) {
    const uint32_t after = k_uptime_get_32() - conn_t0;
    const int rc = bt_conn_disconnect(cur, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
    ESP_LOGI(TAG, "DROP %u ms after connect rc=%d", (unsigned) after, rc);
  }
}

static void connected(bt_conn *c, uint8_t err) {
  if (err) {
    ESP_LOGW(TAG, "CONN failed err=0x%02x", err);
    adv_pending = true;
    return;
  }
  bt_conn_info info{};
  bt_conn_get_info(c, &info);
  char addr[BT_ADDR_LE_STR_LEN];
  bt_addr_le_to_str(info.le.dst, addr, sizeof(addr));
  conn_t0 = k_uptime_get_32();
  had_conn = true;
  ESP_LOGI(TAG, "CONN up id=%u interval=%u latency=%u timeout=%u", (unsigned) info.id, (unsigned) info.le.interval,
           info.le.latency, info.le.timeout);
  if (cur != nullptr)
    bt_conn_unref(cur);
  cur = bt_conn_ref(c);
  if (drop_ms)
    k_work_schedule(&drop_work, K_MSEC(drop_ms));
}

static void disconnected(bt_conn *c, uint8_t reason) {
  ESP_LOGI(TAG, "CONN down reason=0x%02x after %u ms", reason, (unsigned) (k_uptime_get_32() - conn_t0));
  k_work_cancel_delayable(&drop_work);
  if (cur == c) {
    bt_conn_unref(cur);
    cur = nullptr;
  }
}

static void recycled() {
  // a stopped connectable advertiser also frees its pending conn object; restart only after a real link
  if (had_conn) {
    had_conn = false;
    adv_pending = true;
  }
}

static void phy_updated(bt_conn *, bt_conn_le_phy_info *p) {
  ESP_LOGI(TAG, "PHY updated tx=%u rx=%u at %u ms", p->tx_phy, p->rx_phy, (unsigned) (k_uptime_get_32() - conn_t0));
}

static bool param_req(bt_conn *, bt_le_conn_param *p) {
  ESP_LOGI(TAG, "PARAMREQ min=%u max=%u", p->interval_min, p->interval_max);
  return true;
}

static void param_updated(bt_conn *, uint16_t interval, uint16_t latency, uint16_t timeout) {
  ESP_LOGI(TAG, "PARAM interval=%u (x1.25ms) at %u ms", interval, (unsigned) (k_uptime_get_32() - conn_t0));
}

void BlRef::setup() {
  static bt_conn_cb cbs = {};
  cbs.connected = connected;
  cbs.disconnected = disconnected;
  cbs.recycled = recycled;
  cbs.le_param_req = param_req;
  cbs.le_param_updated = param_updated;
  cbs.le_phy_updated = phy_updated;
  bt_conn_cb_register(&cbs);
  k_work_init_delayable(&drop_work, drop_fn);
  int err = bt_enable(nullptr);
  if (err) {
    ESP_LOGE(TAG, "bt_enable %d", err);
    this->mark_failed(LOG_STR("bt_enable failed"));
    return;
  }
  for (int i = 1; i < CONFIG_BT_ID_MAX; i++) {
    int id = bt_id_create(nullptr, nullptr);
    if (id < 0) {
      ESP_LOGE(TAG, "bt_id_create %d", id);
    }
  }
  bt_addr_le_t dummy;
  bt_addr_le_from_str("11:22:33:44:55:66", "public", &dummy);
  ESP_LOGI(TAG, "accept list add rc=%d", bt_le_filter_accept_list_add(&dummy));
  this->command("?");
  adv_pending = true;
}

void BlRef::loop() {
  if (adv_pending) {
    adv_pending = false;
    do_adv();
  }
}

void BlRef::command(const char *line) {
  switch (line[0]) {
    case 'R':
      refuse = true;
      stopped = false;
      break;
    case 'A':
      refuse = false;
      stopped = false;
      break;
    case 'S':
      stopped = true;
      break;
    case 'I':
      ident = static_cast<uint8_t>(strtoul(line + 1, nullptr, 10));
      break;
    case 'D':
      drop_ms = static_cast<uint32_t>(strtoul(line + 1, nullptr, 10));
      ESP_LOGI(TAG, "drop_ms=%u", (unsigned) drop_ms);
      return;
    case 'P': {
      // P1 / P2: peripheral-initiated LE Set PHY on the current link
      if (cur == nullptr) {
        ESP_LOGW(TAG, "PHY: no link");
        return;
      }
      bt_conn_le_phy_param pp{};
      pp.options = BT_CONN_LE_PHY_OPT_NONE;
      pp.pref_tx_phy = pp.pref_rx_phy = line[1] == '2' ? BT_GAP_LE_PHY_2M : BT_GAP_LE_PHY_1M;
      ESP_LOGI(TAG, "PHY request %c rc=%d", line[1], bt_conn_le_phy_update(cur, &pp));
      return;
    }
    case 'X':
      if (cur != nullptr) {
        const int rc = bt_conn_disconnect(cur, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        ESP_LOGI(TAG, "DISCONNECT rc=%d", rc);
      }
      return;
    case '?': {
      bt_addr_le_t addrs[CONFIG_BT_ID_MAX];
      size_t count = CONFIG_BT_ID_MAX;
      bt_id_get(addrs, &count);
      for (size_t i = 0; i < count; i++) {
        char a[BT_ADDR_LE_STR_LEN];
        bt_addr_le_to_str(&addrs[i], a, sizeof(a));
        ESP_LOGI(TAG, "ID %u %s", (unsigned) i, a);
      }
      if (cur != nullptr) {
        bt_conn_info ci{};
        bt_conn_get_info(cur, &ci);
        ESP_LOGI(TAG, "LINK phy tx=%u rx=%u", ci.le.phy->tx_phy, ci.le.phy->rx_phy);
      }
      ESP_LOGI(TAG, "STATUS id=%u refuse=%d stopped=%d drop_ms=%u conn=%d", (unsigned) ident, refuse ? 1 : 0,
               stopped ? 1 : 0, (unsigned) drop_ms, cur != nullptr ? 1 : 0);
      return;
    }
    default:
      ESP_LOGW(TAG, "unknown command %s", line);
      return;
  }
  ESP_LOGI(TAG, "CMD %s", line);
  adv_pending = true;
}

}  // namespace esphome::blref
// NOLINTEND
#endif
