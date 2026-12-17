"""gen_nd.py NAME 66|32 VARIANT > NAME.yaml: duco hub on a virtual_uart multi-node box model (ducond.hpp).

VARIANT n1: node 1 only in the shape every release accepts (mode select, flow_level, time_remaining, no address).
m397: mode + time_remaining for nodes 1 (no address), 2, 3, 4, 5 (no mode) and 9 (absent) (esphome#23397).
m399: flow_level for node 1 (no address), 2 (10 s), 3 (25 s), flow_level_request for 2, 3, 4, 5, 9 (esphome#23399).
combo: m397 + m399 (both PRs merged). Every entity logs 'STATE id = value'.
"""

import sys

name, board, kind = sys.argv[1:4]
plat = {
    "66": "esp8266:\n  board: d1_mini\n",
    "32": "esp32:\n  board: pico32\n  framework:\n    type: esp-idf\n",
}[board]


def num(id_, extra="", interval="10s"):
    return (
        f"      - id: {id_}\n        name: {id_.replace('_', ' ').title()}\n{extra}"
        f"        update_interval: {interval}\n"
        f'        on_value:\n          - lambda: \'ESP_LOGI("st", "STATE {id_} = %.0f", x);\'\n'
    )


def sel(id_, extra=""):
    return (
        f"      - id: {id_}\n        name: {id_.replace('_', ' ').title()}\n{extra}        update_interval: 5s\n"
        f'        on_value:\n          - lambda: \'ESP_LOGI("st", "STATE {id_} = %s", x.c_str());\'\n'
    )


m397 = kind in ("m397", "combo")
m399 = kind in ("m399", "combo")
selects = """  - platform: duco
    id: mode
    name: Mode
    update_interval: 5s
    on_value:
      - lambda: 'ESP_LOGI("st", "STATE mode = %s", x.c_str());'
"""
if m397:
    selects += "  - platform: duco\n    mode:\n" + "".join(
        sel(f"mode_n{a}", f"        address: {a}\n") for a in (2, 3, 4, 5, 9)
    )
sensors = "  - platform: duco\n"
if m399:
    sensors += (
        "    flow_level:\n"
        + num("flow_level")
        + num("flow_n2", "        address: 2\n")
        + num("flow_n3", "        address: 3\n", "25s")
    )
    sensors += "    flow_level_request:\n" + "".join(
        num(f"freq_n{a}", f"        address: {a}\n") for a in (2, 3, 4, 5, 9)
    )
else:
    sensors += "    flow_level:\n" + num("flow_level").replace(
        "      - id", "      id"
    ).replace("\n        ", "\n      ")
if m397:
    sensors += (
        "    time_remaining:\n"
        + num("time_remaining")
        + "".join(num(f"time_n{a}", f"        address: {a}\n") for a in (2, 3, 4, 5, 9))
    )
else:
    sensors += "    time_remaining:\n" + num("time_remaining").replace(
        "      - id", "      id"
    ).replace("\n        ", "\n      ")

print(f"""substitutions:
  name: {name}
{plat}
esphome:
  name: ${{name}}
  includes:
    - ducond.hpp
  on_boot:
    - priority: -100
      then:
        - lambda: 'ducond::summary("BOOT");'

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

logger:
  level: VERBOSE
  initial_level: DEBUG
  logs:
    duco: VERBOSE
    duco.select: VERBOSE
    duco.sensor: VERBOSE
    api: DEBUG
    api.service: DEBUG
    api.connection: DEBUG
    scheduler: DEBUG
    component: DEBUG
    sensor: INFO
    select: INFO

api:
  reboot_timeout: 0s

virtual_uart:
  - id: duco_vu
    baud_rate: 57600
    on_tx:
      - lambda: ducond::feed(data);

duco:
  id: duco_hub
  uart_id: duco_vu

interval:
  - interval: 5ms
    then:
      - lambda: ducond::poll(id(duco_vu));
  - interval: 30s
    then:
      - lambda: 'ducond::summary("ALIVE");'

select:
{selects}
sensor:
{sensors}""")
