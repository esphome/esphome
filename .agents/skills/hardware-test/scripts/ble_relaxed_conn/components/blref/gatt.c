// Static GATT table: medium (12 services x 3 characteristics) or large (29 x 4, BLREF_LARGE), each with a 2901.
#include "esphome/core/defines.h"
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>

static ssize_t blref_rd(struct bt_conn *c, const struct bt_gatt_attr *a, void *buf, uint16_t len, uint16_t off) {
  static const uint8_t v[2] = {0x51, 0x8};
  return bt_gatt_attr_read(c, a, buf, len, off, v, sizeof(v));
}

// clang-format off
#define CHR(u) \
  BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_16(u), BT_GATT_CHRC_READ, BT_GATT_PERM_READ, blref_rd, NULL, NULL), \
      BT_GATT_CUD("blref characteristic", BT_GATT_PERM_READ)
#ifdef BLREF_LARGE
#define SVC(n) \
  BT_GATT_SERVICE_DEFINE(blref_s##n, BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_16(0xB000 + (n) * 16)), \
                         CHR(0xB001 + (n) * 16), CHR(0xB002 + (n) * 16), CHR(0xB003 + (n) * 16), \
                         CHR(0xB004 + (n) * 16));
SVC(0) SVC(1) SVC(2) SVC(3) SVC(4) SVC(5) SVC(6) SVC(7) SVC(8) SVC(9) SVC(10) SVC(11) SVC(12) SVC(13) SVC(14)
SVC(15) SVC(16) SVC(17) SVC(18) SVC(19) SVC(20) SVC(21) SVC(22) SVC(23) SVC(24) SVC(25) SVC(26) SVC(27) SVC(28)
#else
#define SVC(n) \
  BT_GATT_SERVICE_DEFINE(blref_s##n, BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_16(0xB000 + (n) * 16)), \
                         CHR(0xB001 + (n) * 16), CHR(0xB002 + (n) * 16), CHR(0xB003 + (n) * 16));
SVC(0) SVC(1) SVC(2) SVC(3) SVC(4) SVC(5) SVC(6) SVC(7) SVC(8) SVC(9) SVC(10) SVC(11)
#endif
    // clang-format on
