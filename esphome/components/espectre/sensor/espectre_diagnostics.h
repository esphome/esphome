#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESPECTRE

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "../espectre.h"

namespace esphome::espectre {

#define ESPECTRE_DIAGNOSTICS_SUB_SENSORS(SENSOR) \
  SENSOR(generator_rate, "Generator rate") \
  SENSOR(traffic_tx_rate, "Traffic TX rate") \
  SENSOR(traffic_rx_rate, "Traffic RX rate") \
  SENSOR(csi_callback_rate, "CSI callback rate") \
  SENSOR(csi_accepted_rate, "CSI accepted rate") \
  SENSOR(csi_missing_slot_rate, "CSI missing slot rate") \
  SENSOR(csi_excess_rate, "CSI excess rate") \
  SENSOR(csi_occupancy, "CSI occupancy")

/// Publishes all diagnostic sensors together from the same runtime sample.
class DiagnosticsUpdater final : public PollingComponent {
 public:
  explicit DiagnosticsUpdater(ESPectreComponent *parent) : parent_(parent) {}
  void update() override;
  void dump_config() override;

  SUB_SENSORS(ESPECTRE_DIAGNOSTICS_SUB_SENSORS)

 protected:
  ESPectreComponent *parent_;
};

}  // namespace esphome::espectre

#endif  // USE_ESPECTRE
