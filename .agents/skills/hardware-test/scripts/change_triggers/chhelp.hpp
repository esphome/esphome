#pragma once
#include <cstring>
#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif
// Trigger counters (lambdas) and independent expectations from raw callbacks.
static uint32_t ch_cnt[32];
static uint32_t ch_exp[32];
enum {
  E_FON,
  E_FOFF,
  E_FDIR,
  E_FOSC,
  E_FSPD,
  E_FPRE,
  E_MON,
  E_MOFF,
  E_MST,
  E_BON,
  E_BOFF,
  E_BST,
  E_COPD,
  E_CCLD,
  E_COPG,
  E_CCLG,
  E_CIDL
};
static bool ch_ent(bool &last, bool now) {
  bool r = now && !last;
  last = now;
  return r;
}

static void ch_register_raw(esphome::fan::Fan *f, esphome::light::LightState *mono, esphome::light::LightState *bin,
                            esphome::cover::Cover *c) {
  f->add_on_state_callback([f]() {
    static bool st, osc;
    static int spd;
    static int dir;
    static const char *pre;
    if (f->state && !st)
      ch_exp[E_FON]++;
    if (!f->state && st)
      ch_exp[E_FOFF]++;
    st = f->state;
    if ((int) f->direction != dir)
      ch_exp[E_FDIR]++;
    dir = (int) f->direction;
    if (f->oscillating != osc)
      ch_exp[E_FOSC]++;
    osc = f->oscillating;
    if (f->speed != spd)
      ch_exp[E_FSPD]++;
    spd = f->speed;
    const char *p = f->get_preset_mode().c_str();
    if (strcmp(pre ? pre : "", p ? p : "") != 0)
      ch_exp[E_FPRE]++;
    pre = p;
  });
  mono->add_remote_values_callback([mono]() {
    static bool last;
    ch_exp[E_MST]++;
    if (ch_ent(last, mono->remote_values.is_on()))
      ch_exp[E_MON]++;
  });
  mono->add_target_state_reached_callback([mono]() {
    if (!mono->current_values.is_on())
      ch_exp[E_MOFF]++;
  });
  bin->add_remote_values_callback([bin]() {
    static bool last;
    ch_exp[E_BST]++;
    if (ch_ent(last, bin->remote_values.is_on()))
      ch_exp[E_BON]++;
  });
  bin->add_target_state_reached_callback([bin]() {
    if (!bin->current_values.is_on())
      ch_exp[E_BOFF]++;
  });
  c->add_on_state_callback([c]() {
    static bool a, b, d, e, g;
    if (ch_ent(a, c->position == esphome::cover::COVER_OPEN))
      ch_exp[E_COPD]++;
    if (ch_ent(b, c->position == esphome::cover::COVER_CLOSED))
      ch_exp[E_CCLD]++;
    if (ch_ent(d, c->current_operation == esphome::cover::COVER_OPERATION_OPENING))
      ch_exp[E_COPG]++;
    if (ch_ent(e, c->current_operation == esphome::cover::COVER_OPERATION_CLOSING))
      ch_exp[E_CCLG]++;
    if (ch_ent(g, c->current_operation == esphome::cover::COVER_OPERATION_IDLE))
      ch_exp[E_CIDL]++;
  });
}

static uint32_t ch_free_heap() {
#ifdef USE_ESP32
  return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
#else
  return ESP.getFreeHeap();
#endif
}

// Pairs: trigger counter index -> expectation index (speedA/B both vs E_FSPD, on1/on2 vs E_MON, off1/off2 vs E_MOFF)
static void ch_report() {
  static const int8_t MAP[][2] = {{0, E_FON},   {1, E_FOFF},  {2, E_FDIR},  {3, E_FOSC},  {4, E_FSPD},
                                  {5, E_FSPD},  {6, E_FPRE},  {7, E_MON},   {8, E_MON},   {9, E_MOFF},
                                  {10, E_MOFF}, {11, E_MST},  {12, E_BON},  {13, E_BOFF}, {14, E_BST},
                                  {15, E_COPD}, {16, E_CCLD}, {17, E_COPG}, {18, E_CCLG}, {19, E_CIDL}};
  char buf[20 * 22 + 1];  // 20 full-width "%u/%u " pairs
  size_t n = 0;
  int bad = 0;
  for (auto &m : MAP) {
    n += snprintf(buf + n, sizeof(buf) - n, "%u/%u ", (unsigned) ch_cnt[m[0]], (unsigned) ch_exp[m[1]]);
    if (ch_cnt[m[0]] != ch_exp[m[1]])
      bad++;
  }
  ESP_LOGI("trig", "REPORT %s", buf);
  ESP_LOGI("trig", "REPORT mismatches=%d republish=%u/%u/%u heap=%u uptime=%u", bad, (unsigned) ch_cnt[20],
           (unsigned) ch_cnt[21], (unsigned) ch_cnt[22], (unsigned) ch_free_heap(), (unsigned) (millis() / 1000));
}
