"""gen.py: write the block transfer bench configs next to this script, one YAML per build (file name = name:).

srv<blk>   C3 server node 0x20 with sdo_block_size <blk> (srvnb: no block transfer), rx/tx queues 64/32
srv<blk>q  the same with esp32_can's default queues
h2<blk>    srv<blk> plus a second local node 0x22 (heap per node)
srvstim    server plus node 0x21 that monitors a 0x30 heartbeat and counts the client's stimulus frames
cli<plan>  C3 raw-frame client running one plan of blkcli (clistim: main32 plus stimulus frames for srvstim,
           cliloop repeats 50 times)
psrv<blk>  Pico 2 W + MCP2515 server (wiring as ../pico.yaml)
"""

import pathlib

C3 = """esp32:
  variant: esp32c3
  board: esp32-c3-devkitc-02
  framework:
    type: esp-idf
logger:
  hardware_uart: UART0
  baud_rate: 460800
  level: DEBUG
  logs:
    canbus: INFO
canbus:
  - platform: esp32_can
    id: can_bus
    can_id: 0
    bit_rate: 250kbps
    tx_pin: GPIO5
    rx_pin: GPIO6
{queues}interval:
  - interval: 10s
    then:
      - lambda: |-
          auto s = id(can_bus).get_status();
          ESP_LOGI("st", "STAT up %u s | tec %u rec %u bus_off %d bus_err %u rx_missed %u rx_overrun %u | heap %u",
                   (unsigned) (millis() / 1000), s.tx_error_counter, s.rx_error_counter, s.bus_off,
                   (unsigned) s.bus_error_count, (unsigned) s.rx_missed_count, (unsigned) s.rx_overrun_count,
                   (unsigned) esp_get_free_heap_size());
"""
PICO = """rp2:
  board: rpipico2w
logger:
  level: DEBUG
  logs:
    canbus: INFO
spi:
  clk_pin: GPIO18
  mosi_pin: GPIO19
  miso_pin: GPIO16
canbus:
  - platform: mcp2515
    id: can_bus
    cs_pin: GPIO17
    data_rate: 2MHz
    clock: 8MHZ
    can_id: 0
    bit_rate: 250KBPS
interval:
  - interval: 10s
    then:
      - lambda: |-
          auto s = id(can_bus).get_status();
          ESP_LOGI("st", "STAT up %u s | tec %u rec %u bus_off %d rx_missed %u | heap %u",
                   (unsigned) (millis() / 1000), s.tx_error_counter, s.rx_error_counter, s.bus_off,
                   (unsigned) s.rx_missed_count, (unsigned) rp2040.getFreeHeap());
"""
Q64 = "    rx_queue_len: 64\n    tx_queue_len: 32\n"
Q128 = "    rx_queue_len: 128\n    tx_queue_len: 128\n"
NODE21 = """  - id: node21
    canbus_id: can_bus
    node_id: 0x21
    heartbeat_interval: 1s
    heartbeat_clients:
      - node_id: 0x30
        timeout: 500ms
    on_node_event:
      - lambda: |-
          ESP_LOGI("ev", "EV t=%u node=0x%02x event=%s", (unsigned) millis(), node_id,
                   LOG_STR_ARG(canopen::node_event_to_string(event)));
"""


def head(name: str, comp: str) -> str:
    return f"""esphome:
  name: {name}
external_components:
  - source:
      type: local
      path: components
    components: [{comp}]
"""


def server(blk: int | None, extra_node: str = "", listen: bool = False) -> str:
    b = f"\n    sdo_block_size: {blk}" if blk else ""
    srv = "blksrv:\n  canopen_id: node\n" + (
        "  listen_canopen_id: node21\n" if listen else ""
    )
    return f"""canopen:
  - id: node
    canbus_id: can_bus
    node_id: 0x20
    heartbeat_interval: 2s{b}
{extra_node}{srv}"""


def h2_node(blk: int | None) -> str:
    b = f"\n    sdo_block_size: {blk}" if blk else ""
    return f"  - id: node2\n    canbus_id: can_bus\n    node_id: 0x22\n    heartbeat_interval: 2s{b}\n"


out: dict[str, str] = {}
for blk in (127, 32, 2, None):
    tag = blk or "nb"
    out[f"srv{tag}"] = head(f"srv{tag}", "blksrv") + C3.format(queues=Q64) + server(blk)
    out[f"h2{tag}"] = (
        head(f"h2{tag}", "blksrv") + C3.format(queues=Q64) + server(blk, h2_node(blk))
    )
for blk in (127, 32):
    out[f"srv{blk}q"] = (
        head(f"srv{blk}q", "blksrv") + C3.format(queues="") + server(blk)
    )
out["srvstim"] = (
    head("srvstim", "blksrv") + C3.format(queues=Q64) + server(32, NODE21, listen=True)
)
for plan in (
    "main",
    "base",
    "pico",
    "loop",
    "quick",
    "picoul",
    "picodl",
    "main32",
    "pico2",
):
    out[f"cli{plan}"] = (
        head(f"cli{plan}", "blkcli")
        + C3.format(queues=Q128)
        + f"blkcli:\n  canbus_id: can_bus\n  plan: {plan}\n"
    )
out["clistim"] = (
    out["climain32"].replace("name: climain32", "name: clistim") + "  stim: true\n"
)
out["cliloop"] += "  repeat: 50\n"
for blk in (127, 32, 8, 4, 3, 2, 1):
    out[f"psrv{blk}"] = head(f"psrv{blk}", "blksrv") + PICO + server(blk)
here = pathlib.Path(__file__).resolve().parent
for n, y in out.items():
    (here / f"{n}.yaml").write_text(y, encoding="utf-8")
print(" ".join(out))
