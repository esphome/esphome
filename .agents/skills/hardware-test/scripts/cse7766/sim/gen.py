"""gen.py OUTDIR NAME...: write NAME.yaml sim configs for a D1 mini (ESP8266): cse7766 on UART0 RX (GPIO3) at
4800 8E1 fed by the host through the board's USB serial bridge, logger off serial, logs over the API. Every parsed
frame logs "FRAME V=<voltage>" (voltage on_raw_value) and a device counter, so the driver sees which frames parsed.
"""

from pathlib import Path
import sys


def config(name: str) -> str:
    return f"""esphome:
  name: {name}
esp8266:
  board: d1_mini
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  power_save_mode: none
api:
  reboot_timeout: 0s
ota:
  - platform: esphome
logger:
  baud_rate: 0
  level: DEBUG
  logs:
    sensor: INFO
    api: INFO
    api.connection: INFO
    api.service: INFO
    component: INFO
uart:
  rx_pin: GPIO3
  baud_rate: 4800
  parity: EVEN
globals:
  - {{id: n_frames, type: uint32_t, initial_value: '0'}}
interval:
  - interval: 5s
    then:
      - lambda: 'ESP_LOGI("cnt", "CNT frames=%u warn=%d", id(n_frames), (int) id(cse)->status_has_warning());'
sensor:
  - platform: cse7766
    id: cse
    voltage:
      name: voltage
      accuracy_decimals: 3
      on_raw_value:
        - lambda: |-
            id(n_frames)++;
            ESP_LOGI("frame", "FRAME V=%.3f", x);
    current:
      name: current
    power:
      name: power
    energy:
      name: energy
    power_factor:
      name: power_factor
"""


for n in sys.argv[2:]:
    (Path(sys.argv[1]) / f"{n}.yaml").write_text(config(n))
