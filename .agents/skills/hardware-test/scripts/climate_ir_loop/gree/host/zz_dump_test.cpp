// Host A/B dump of the gree component (esphome#23500): every transmit_state() output and every model's receive of
// it, whole and split at 30 ms spaces. Copy into tests/components/gree/, run
// `GREE_DUMP=out.txt script/cpp_unit_test.py gree` in each tree, compare the dumps, then delete the copy. A tree whose
// set_ifeel_interval() takes another unit changes the ZZ_SET_IFEEL default below.
#include <gtest/gtest.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "esphome/components/gree/gree.h"
#include "esphome/components/remote_base/remote_base.h"

#ifndef ZZ_SET_IFEEL
#define ZZ_SET_IFEEL(d, s) (d).set_ifeel_interval(s)
#endif

namespace esphome::gree::zzdump {
using remote_base::RawTimings;

class Tx final : public remote_base::RemoteTransmitterBase {
 public:
  Tx() : RemoteTransmitterBase(nullptr) {}
  std::vector<RawTimings> sent;
  std::vector<uint32_t> freq;

 protected:
  void send_internal(uint32_t, uint32_t) override {
    this->sent.push_back(this->temp_.get_data());
    this->freq.push_back(this->temp_.get_carrier_frequency());
  }
};

static const Model MODELS[] = {GREE_GENERIC,
                               GREE_YAN,
                               GREE_YAA,
                               GREE_YAC,
                               GREE_YAC1FB9,
                               GREE_YB1FA,
                               GREE_YX1FF,
                               GREE_YAG,
                               GREE_YAW1F
#ifdef USE_GREE_YAA1FB8
                               ,
                               GREE_YAA1FB8
#endif
};
static const climate::ClimateMode MODES[] = {climate::CLIMATE_MODE_OFF,      climate::CLIMATE_MODE_COOL,
                                             climate::CLIMATE_MODE_HEAT,     climate::CLIMATE_MODE_DRY,
                                             climate::CLIMATE_MODE_FAN_ONLY, climate::CLIMATE_MODE_HEAT_COOL};
static const climate::ClimateFanMode FANS[] = {climate::CLIMATE_FAN_AUTO,   climate::CLIMATE_FAN_QUIET,
                                               climate::CLIMATE_FAN_LOW,    climate::CLIMATE_FAN_MEDIUM,
                                               climate::CLIMATE_FAN_MIDDLE, climate::CLIMATE_FAN_HIGH};
static const climate::ClimateSwingMode SWINGS[] = {climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_VERTICAL,
                                                   climate::CLIMATE_SWING_HORIZONTAL, climate::CLIMATE_SWING_BOTH};
static const uint8_t FEATS[] = {0x0, 0x2, 0xF, 0x9, 0x4};

static void put_raw(FILE *f, const RawTimings &r) {
  for (auto v : r)
    fprintf(f, " %d", (int) v);
}

static std::string rx_state(Model m, const RawTimings &raw, bool split) {
  GreeClimate d;
  Tx t;
  d.set_transmitter(&t);
  d.set_model(m);
  d.mode = climate::CLIMATE_MODE_OFF;
  d.target_temperature = 20;
  d.fan_mode = climate::CLIMATE_FAN_AUTO;
  d.swing_mode = climate::CLIMATE_SWING_OFF;
  d.preset = climate::CLIMATE_PRESET_NONE;
  std::string acc;
  std::vector<RawTimings> pieces;
  if (split) {
    // what a short receiver idle captures: cut at spaces of 30 ms or more
    RawTimings cur;
    for (auto v : raw) {
      if (v <= -30000) {
        cur.push_back(-30000);
        pieces.push_back(cur);
        cur.clear();
      } else {
        cur.push_back(v);
      }
    }
    if (!cur.empty())
      pieces.push_back(cur);
  } else {
    pieces.push_back(raw);
  }
  for (auto &p : pieces) {
    if (!p.empty() && p.back() == 0)
      p.back() = -30000;
    remote_base::RemoteReceiverListener *l = &d;
    bool ok = l->on_receive(remote_base::RemoteReceiveData(p, 25, remote_base::TOLERANCE_MODE_PERCENTAGE));
    acc += ok ? "1" : "0";
  }
  char b[160];
  uint8_t fb = 0;
  for (int i = 0; i < 4; i++)
    fb |= d.get_feature_state(static_cast<GreeFeature>(i)) << i;
  snprintf(b, sizeof(b), "%s m%d t%.2f f%d s%d p%d x%x tx%u", acc.c_str(), (int) d.mode, d.target_temperature,
           (int) d.fan_mode.value_or(climate::CLIMATE_FAN_ON), (int) d.swing_mode,
           (int) d.preset.value_or(climate::CLIMATE_PRESET_NONE), fb, (unsigned) t.sent.size());
  return b;
}

static void one(FILE *f, Model m, climate::ClimateMode mode, int temp, climate::ClimateFanMode fan,
                climate::ClimateSwingMode sw, climate::ClimatePreset pr, uint8_t feats, int ifeel_s, float room) {
  GreeClimate d;
  Tx t;
  d.set_transmitter(&t);
  d.set_model(m);
#ifdef USE_GREE_IFEEL
  ZZ_SET_IFEEL(d, ifeel_s);
#endif
  d.current_temperature = room;
  // state first: set_feature_state() transmits, and a NaN target there is undefined behaviour in the cast
  d.mode = mode;
  d.target_temperature = temp;
  d.fan_mode = fan;
  d.swing_mode = sw;
  d.preset = pr;
  for (int i = 0; i < 4; i++)
    d.set_feature_state(static_cast<GreeFeature>(i), (feats & (1 << i)) != 0);
  t.sent.clear();
  t.freq.clear();
  d.make_call().perform();
  fprintf(f, "TX m%d mode%d t%d f%d s%d p%d x%x if%d r%g n%u", (int) m, (int) mode, temp, (int) fan, (int) sw, (int) pr,
          feats, ifeel_s, room, (unsigned) t.sent.size());
  if (t.sent.empty()) {
    fprintf(f, "\n");
    return;
  }
  fprintf(f, " hz%u :", (unsigned) t.freq.back());
  put_raw(f, t.sent.back());
  fprintf(f, "\n");
  if (ifeel_s != 0)
    return;
  for (auto rm : MODELS) {
    fprintf(f, "RX m%d <- %s | %s\n", (int) rm, rx_state(rm, t.sent.back(), false).c_str(),
            rx_state(rm, t.sent.back(), true).c_str());
  }
}

TEST(ZZDump, All) {
  const char *path = getenv("GREE_DUMP");
  if (path == nullptr)
    GTEST_SKIP();
  FILE *f = fopen(path, "w");
  if (f == nullptr) {
    GTEST_FAIL() << "cannot open " << path;
  }
  for (auto m : MODELS) {
    for (auto mode : MODES) {
      for (int temp : {15, 16, 23, 30, 31}) {
        for (auto fan : FANS) {
          for (auto sw : SWINGS) {
            for (auto pr : {climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_SLEEP}) {
              for (auto x : FEATS) {
                one(f, m, mode, temp, fan, sw, pr, x, 0, NAN);
              }
            }
          }
        }
      }
    }
  }
#if defined(USE_GREE_YAA1FB8) && defined(USE_GREE_IFEEL)
  for (auto mode : MODES) {
    for (auto fan : FANS) {
      for (float room : {NAN, -5.0f, 0.4f, 1.0f, 18.6f, 21.5f, 50.0f, 50.6f, 80.0f, INFINITY, -INFINITY}) {
        one(f, GREE_YAA1FB8, mode, 26, fan, climate::CLIMATE_SWING_VERTICAL, climate::CLIMATE_PRESET_NONE, 0x4, 30,
            room);
      }
    }
  }
#endif
  fclose(f);
}
}  // namespace esphome::gree::zzdump
