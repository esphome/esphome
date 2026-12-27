// SDO client for coc.yaml: segmented upload of 0x2020 (check bytes), download of 0x2021, then read it back.
#pragma once
#include "esphome/core/log.h"
#include "esphome/components/canopen/canopen.h"
namespace coc {
using namespace esphome;
using namespace esphome::canopen;
static CANopenComponent *hub;
static uint8_t rbuf[64], wbuf[64];
static uint32_t ok_r, bad_r, ok_w, bad_w, ok_rb, bad_rb, n, start_fail;
static bool pending;
static void done_rb(void *, const SDOReply &rep) {
  pending = false;
  if (rep.ok() && rep.len == 64 && memcmp(rep.data, wbuf, 64) == 0)
    ok_rb++;
  else {
    bad_rb++;
    ESP_LOGW("coc", "readback bad: res=%d abort=%08x len=%u", (int) rep.result, (unsigned) rep.abort_code,
             (unsigned) rep.len);
  }
}
static void done_w(void *, const SDOReply &rep) {
  if (rep.ok()) {
    ok_w++;
    pending = hub->read_sdo_data(0x20, 0x2021, 0, rbuf, 64, done_rb, nullptr);
    start_fail += !pending;
  } else {
    bad_w++;
    pending = false;
    ESP_LOGW("coc", "write bad: res=%d abort=%08x", (int) rep.result, (unsigned) rep.abort_code);
  }
}
static void done_r(void *, const SDOReply &rep) {
  bool good = rep.ok() && rep.len == 64;
  for (int i = 0; good && i < 64; i++)
    good = rep.data[i] == (uint8_t) (i * 7 + 3);
  if (good)
    ok_r++;
  else {
    bad_r++;
    ESP_LOGW("coc", "read bad: res=%d abort=%08x len=%u", (int) rep.result, (unsigned) rep.abort_code,
             (unsigned) rep.len);
  }
  n++;
  for (int i = 0; i < 64; i++)
    wbuf[i] = (uint8_t) (n * 13 + i);
  pending = hub->write_sdo_data(0x20, 0x2021, 0, wbuf, 64, done_w, nullptr);
  start_fail += !pending;
}
static void tick() {
  if (hub == nullptr)
    return;
  if (pending)
    return;
  pending = hub->read_sdo_data(0x20, 0x2020, 0, rbuf, 64, done_r, nullptr);
  start_fail += !pending;
}
static void report() {
  ESP_LOGI("coc", "SDO read64 ok=%u bad=%u write64 ok=%u bad=%u readback ok=%u bad=%u start_fail=%u", (unsigned) ok_r,
           (unsigned) bad_r, (unsigned) ok_w, (unsigned) bad_w, (unsigned) ok_rb, (unsigned) bad_rb,
           (unsigned) start_fail);
}
}  // namespace coc
