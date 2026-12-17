"""Write the ld2451 simulator config: gen.py NAME PLATFORM(esp8266|esp32s3) > NAME.yaml"""

import sys

name, plat = sys.argv[1], sys.argv[2]
FIELDS = [("angle", "a"), ("distance", "d"), ("speed", "s"), ("snr", "n")]
out = []
w = out.append
w(f"""esphome:
  name: {name}
  includes:
    - ld2451sim.hpp
  on_boot:
    - priority: -100
      then:
        - lambda: |-
            sim::ctx.count = id(cnt);""")
for i in range(5):
    for fi, (_, k) in enumerate(FIELDS):
        w(f"            sim::ctx.s[{i}][{fi}] = id(t{i + 1}{k});")
if plat == "esp8266":
    w("""
esp8266:
  board: nodemcuv2
""")
else:
    w("""
esp32:
  variant: esp32s3
  board: esp32-s3-devkitc-1
  flash_size: 16MB
  framework:
    type: esp-idf
""")
w(
    """wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

api:
  reboot_timeout: 0s

ota:
  - platform: esphome

logger:
  level: VERBOSE
  initial_level: DEBUG"""
    + ("\n  hardware_uart: USB_SERIAL_JTAG" if plat != "esp8266" else "")
    + """
  logs:
    ld2451: VERBOSE
  on_message:
    - level: VERBOSE
      then:
        - lambda: sim::on_log(level, tag, message);

virtual_uart:
  - id: vu
    baud_rate: 115200
    rx_buffer_size: 512

ld2451:
  id: radar
  uart_id: vu

interval:
  - interval: 20ms
    then:
      - lambda: |-
          if (millis() > 15000) sim::runner(id(vu)).tick();

sensor:
  - platform: ld2451
    ld2451_id: radar
    target_count:
      id: cnt
      name: Target Count
      on_value:
        - lambda: sim::on_pub(-1, 0);"""
)
for i in range(5):
    w(f"    target_{i + 1}:")
    for fi, (key, k) in enumerate(FIELDS):
        w(f"""      {key}:
        id: t{i + 1}{k}
        name: T{i + 1} {key}
        on_value:
          - lambda: sim::on_pub({i}, {fi});""")
print("\n".join(out))
