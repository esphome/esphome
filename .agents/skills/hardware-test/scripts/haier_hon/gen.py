"""gen.py NAME PLATFORM FEATURES...: write NAME.yaml for the hOn simulator bench.

PLATFORM: esp32 (ESP-IDF, esp32dev), esp8266 (nodemcuv2) or esp32c3. The haier UART is on GPIO1/GPIO3 (the USB
bridge; GPIO21/GPIO20 on esp32c3), logger on baud_rate 0, logs over the API.
FEATURES: eco (ECO in supported_presets), maxdown (climate.haier.set_vertical_airflow MAX_DOWN button),
diag (hvac_action + alarm_active + active_alarms_text), filt (filters on the diag entities), alarmbin (alarm_active
only), hvac (hvac_action only), nobig (no Big Data sensors).
"""

import pathlib
import sys

name, plat, *feat = sys.argv[1:]
if bad := set(feat) - {"eco", "maxdown", "diag", "filt", "alarmbin", "hvac", "nobig"}:
    raise SystemExit(f"unknown features: {' '.join(sorted(bad))}")
if "filt" in feat and "diag" not in feat:
    raise SystemExit("filt only applies with diag")
presets = ["AWAY", "BOOST"] + (["ECO"] if "eco" in feat else []) + ["SLEEP"]
P = {
    "esp32": "esp32:\n  board: esp32dev\n  framework:\n    type: esp-idf\n",
    "esp8266": "esp8266:\n  board: nodemcuv2\n  restore_from_flash: true\n",  # RTC preferences survive an erase
    "esp32c3": "esp32:\n  board: esp32-c3-devkitm-1\n  framework:\n    type: esp-idf\n",
}[plat]
TX, RX = ("GPIO21", "GPIO20") if plat == "esp32c3" else ("GPIO1", "GPIO3")
heap = (
    '          #ifdef USE_ESP8266\n          ESP_LOGI("heap", "HEAP free=%u max=%u", ESP.getFreeHeap(), ESP.getMaxFreeBlockSize());\n'
    '          #else\n          ESP_LOGI("heap", "HEAP free=%u max=%u", (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL),'
    " (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));\n          #endif\n"
)
y = f"""esphome:
  name: {name}
{P}
logger:
  baud_rate: 0
  level: DEBUG
wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
api:
  reboot_timeout: 0s
ota:
  - platform: esphome
uart:
  id: ac_port
  tx_pin: {TX}
  rx_pin: {RX}
  baud_rate: 9600
climate:
  - platform: haier
    id: haier_ac
    protocol: hOn
    name: Haier AC
    uart_id: ac_port
    control_method: SET_GROUP_PARAMETERS
{"    hvac_action: true" + chr(10) if ("diag" in feat or "hvac" in feat) else ""}    supported_presets: [{", ".join(presets)}]
    visual:
      min_temperature: 16
      max_temperature: 30
      temperature_step: 1
interval:
  - interval: 5s
    then:
      - lambda: |-
{heap}select:
  - platform: haier
    haier_id: haier_ac
    vertical_airflow:
      name: Vertical airflow
button:
  - platform: template
    name: Method group
    on_press:
      - lambda: 'id(haier_ac).set_control_method(haier::HonControlMethod::SET_GROUP_PARAMETERS); ESP_LOGI("t", "METHOD group");'
  - platform: template
    name: Method single
    on_press:
      - lambda: 'id(haier_ac).set_control_method(haier::HonControlMethod::SET_SINGLE_PARAMETER); ESP_LOGI("t", "METHOD single");'
  - platform: template
    name: Lambda max down
    on_press:
      - lambda: 'id(haier_ac).set_vertical_airflow(haier::hon_protocol::VerticalSwingMode::MAX_DOWN);'
  - platform: template
    name: Action down
    on_press:
      - climate.haier.set_vertical_airflow:
          id: haier_ac
          vertical_airflow: DOWN
"""
if "maxdown" in feat:
    y += """  - platform: template
    name: Action max down
    on_press:
      - climate.haier.set_vertical_airflow:
          id: haier_ac
          vertical_airflow: MAX_DOWN
"""
if "nobig" not in feat:
    y += """sensor:
  - platform: haier
    haier_id: haier_ac
    indoor_coil_temperature:
      name: Indoor coil
    compressor_frequency:
      name: Compressor frequency
"""
filt = "diag" in feat and "filt" in feat
if "alarmbin" in feat or "diag" in feat:
    y += "binary_sensor:\n  - platform: haier\n    haier_id: haier_ac\n    alarm_active:\n      name: Alarm active\n"
    if filt:
        y += "      filters:\n        - invert:\n        - delayed_on: 2s\n"
if "diag" in feat:
    y += "text_sensor:\n  - platform: haier\n    haier_id: haier_ac\n    active_alarms_text:\n      name: Active alarms\n"
    if filt:
        y += "      filters:\n        - throttle: 10s\n"
pathlib.Path(f"{name}.yaml").write_text(y, encoding="utf-8")
