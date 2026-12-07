#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESPECTRE

#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "../espectre.h"

namespace esphome::espectre {

/// Publishes all diagnostic sensors together from the same runtime sample.
class DiagnosticsUpdater final : public PollingComponent {
 public:
  explicit DiagnosticsUpdater(ESPectreComponent *parent) : parent_(parent) {}
  void update() override;
  void dump_config() override;

  SUB_SENSORS((generator_rate, "Generator rate"),                //
              (traffic_tx_rate, "Traffic TX rate"),              //
              (traffic_rx_rate, "Traffic RX rate"),              //
              (csi_callback_rate, "CSI callback rate"),          //
              (csi_accepted_rate, "CSI accepted rate"),          //
              (csi_missing_slot_rate, "CSI missing slot rate"),  //
              (csi_excess_rate, "CSI excess rate"),              //
              (csi_occupancy, "CSI occupancy"))

 protected:
  ESPectreComponent *parent_;
};

}  // namespace esphome::espectre

#endif  // USE_ESPECTRE
