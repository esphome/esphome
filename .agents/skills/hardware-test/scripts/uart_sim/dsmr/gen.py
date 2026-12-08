"""Write the DSMR test configs: gen.py OUTDIR. Names: dm<board><kind><tree>, board 32 (PICO-D4, ESP-IDF) or 66
(NodeMCU), kind a (DSMR 5, CRC on, 115200 8N1, max_telegram_length 900), b (CRC off, 9600 7E1, request pin and a 3 s
request interval), c (Luxembourg AES-GCM, 115200), tree p (PR) or d (dev base).

The meter is the host: it writes to the board's USB serial bridge, which drives UART0 RX (GPIO3); the P1 out copy goes
out on UART0 TX (GPIO1) back to the same bridge. The logger is off serial (baud_rate 0), logs go over the API.
ESP32: input on its own UART (rx GPIO3), P1 out on a second UART (tx GPIO1). ESP8266: one hardware UART0 bus (tx GPIO1,
rx GPIO3) used for both, since UART0 is the only hardware UART with an RX pin there.
"""

from pathlib import Path
import sys

KINDS = {
    "a": {
        "baud": 115200,
        "fmt": "",
        "crc": "true",
        "extra": "  max_telegram_length: 900\n",
    },
    "b": {
        "baud": 9600,
        "fmt": "    data_bits: 7\n    parity: EVEN\n",
        "crc": "false",
        "extra": "  request_pin: {req}\n  request_interval: 3s\n",
    },
    "c": {
        "baud": 115200,
        "fmt": "",
        "crc": "true",
        "extra": "  decryption_key: 00112233445566778899AABBCCDDEEFF\n",
    },
}
BOARDS = {
    "32": {
        "platform": "esp32:\n  board: pico32\n  framework:\n    type: esp-idf\n",
        "req": "GPIO21",
        "stack": "return uxTaskGetStackHighWaterMark(nullptr);",
        "heap": "return heap_caps_get_free_size(MALLOC_CAP_INTERNAL);",
        "minheap": "return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);",
        "block": "return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);",
    },
    "66": {
        "platform": "esp8266:\n  board: nodemcuv2\n",
        "req": "GPIO5",
        "stack": "return ESP.getFreeContStack();",
        "heap": "return ESP.getFreeHeap();",
        "block": "return ESP.getMaxFreeBlockSize();",
    },
}


def uart(board: str, k: dict) -> tuple[str, str]:
    if board == "32":
        u = (
            f"uart:\n  - id: p1_in\n    baud_rate: {k['baud']}\n    rx_pin: GPIO3\n    rx_buffer_size: 1700\n{k['fmt']}"
            f"  - id: p1_out\n    baud_rate: {k['baud']}\n    tx_pin: GPIO1\n    tx_buffer_size: 1700\n{k['fmt']}"
        )
        return u, "p1_out"
    u = (
        f"uart:\n  - id: p1_in\n    baud_rate: {k['baud']}\n    tx_pin: GPIO1\n    rx_pin: GPIO3\n"
        f"    rx_buffer_size: 1700\n{k['fmt']}"
    )
    return u, "p1_in"


def config(board: str, kind: str, tree: str) -> str:
    b, k = BOARDS[board], KINDS[kind]
    name = f"dm{board}{kind}{tree}"
    u, out = uart(board, k)
    sensors = [
        "energy_delivered_tariff1",
        "energy_delivered_tariff2",
        "energy_returned_tariff1",
        "power_delivered",
        "voltage_l1",
        "gas_delivered",
    ]
    sensors += {
        "a": ["current_l1", "water_delivered"],
        "b": ["energy_returned_tariff2"],
        "c": ["energy_delivered_lux"],
    }[kind]
    texts = ["identification", "p1_version"] + {
        "a": ["timestamp", "message_long"],
        "b": ["gas_delivered_text"],
        "c": ["timestamp"],
    }[kind]
    s = "\n".join(
        f"    {x}:\n      name: {x}\n      accuracy_decimals: 3" for x in sensors
    )
    t = "\n".join(f"    {x}:\n      name: {x}" for x in texts)
    # ESP8266 has no heap low-water mark, so heap_min is left out there
    minheap = (
        f"  - platform: template\n    name: heap_min\n    update_interval: 10s\n    lambda: {b['minheap']}\n"
        if "minheap" in b
        else ""
    )
    return f"""esphome:
  name: {name}
{b["platform"]}wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  power_save_mode: none
api:
  reboot_timeout: 0s
ota:
  - platform: esphome
safe_mode:
logger:
  baud_rate: 0
  level: VERBOSE
  logs:
    api: DEBUG
    api.connection: DEBUG
    api.service: DEBUG
    wifi: DEBUG
    scheduler: DEBUG
    sensor: INFO
    text_sensor: INFO
    component: DEBUG
    esp8266: DEBUG
    esp32: DEBUG
    mdns: DEBUG
    ota: DEBUG
    safe_mode: DEBUG
    uart: DEBUG
    uart.idf: DEBUG
    uart.arduino_esp8266: DEBUG
    app: DEBUG
    preferences: DEBUG
    esp-idf: DEBUG
{u}dsmr:
  uart_id: p1_in
  crc_check: {k["crc"]}
{k["extra"].format(req=b["req"])}sensor:
  - platform: dsmr
{s}
  - platform: template
    name: heap_free
    update_interval: 10s
    lambda: {b["heap"]}
{minheap}  - platform: template
    name: heap_block
    update_interval: 10s
    lambda: {b["block"]}
  - platform: template
    name: loop_stack_free
    update_interval: 10s
    lambda: {b["stack"]}
text_sensor:
  - platform: dsmr
    telegram:
      name: telegram
      on_value:
        then:
          - lambda: |-
              id({out}).write_str(x.c_str());
              const size_t n = x.size();
              ESP_LOGI("tg", "TG len=%u tail=%02X%02X%02X%02X%02X%02X", (unsigned) n,
                       n > 5 ? (uint8_t) x[n - 6] : 0, n > 4 ? (uint8_t) x[n - 5] : 0, n > 3 ? (uint8_t) x[n - 4] : 0,
                       n > 2 ? (uint8_t) x[n - 3] : 0, n > 1 ? (uint8_t) x[n - 2] : 0, n > 0 ? (uint8_t) x[n - 1] : 0);
{t}
"""


def main() -> None:
    out = Path(sys.argv[1])
    for board in BOARDS:
        for kind in KINDS:
            for tree in "pd":
                (out / f"dm{board}{kind}{tree}.yaml").write_text(
                    config(board, kind, tree)
                )


if __name__ == "__main__":
    main()
