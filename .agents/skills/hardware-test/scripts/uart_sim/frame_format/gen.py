"""LengthFrameReader A/B harness (esphome#23337): writes frcases.h (scripted byte steps per component) and a
board config. gen.py NAME esp8266|esp32s3 > NAME.yaml ; frcases.h is written next to this script's cwd."""

import pathlib
import struct
import sys

name, plat = sys.argv[1], sys.argv[2]
UARTS = [
    "vu_bha",
    "vu_fda",
    "vu_ld51",
    "vu_pms",
    "vu_tuya",
]  # scripted; vu_cn is driven by the box model
BYTEWISE_MS = 20
SPLIT_MS = 40
END_MS = 400  # > read_frames' 250 ms idle gap, so each case ends with the idle flush


def inv_xor(bs):
    x = 0
    for b in bs:
        x ^= b
    return (~x) & 0xFF


# ---- seeed mr60 (bha2 and fda2 share the frame) ----
def mr60(typ, data, fid=0x0001, dlen=None, bad_hck=False, bad_dck=False):
    dlen = len(data) if dlen is None else dlen
    h = [0x01, fid >> 8, fid & 0xFF, dlen >> 8, dlen & 0xFF, typ >> 8, typ & 0xFF]
    hck = inv_xor(h) ^ (0x5A if bad_hck else 0)
    dck = inv_xor(data) ^ (0x5A if bad_dck else 0)
    return h + [hck] + list(data) + [dck]


def f32(v):
    return list(struct.pack("<f", v))


def u32(v):
    return list(struct.pack("<I", v))


def bha_good(m):  # PRINT_CLOUD: num_targets = m
    return mr60(0x0A04, u32(m))


def fda_good(m):  # RESULT_PARAMETERS: sensitivity = m in the DEBUG line
    return mr60(0x0E06, f32(2.5) + f32(0.3) + u32(m))


# ---- ld2451 ----
def ld51(targets, dlen=None, bad_footer=False):
    payload = [len(targets), 0]
    for ang, dist, spd, snr in targets:
        payload += [(ang + 0x80) & 0xFF, dist, 1, spd, snr]
    n = len(payload) if dlen is None else dlen
    foot = [0xF8, 0xF7, 0xF6, 0xF4] if bad_footer else [0xF8, 0xF7, 0xF6, 0xF5]
    return [0xF4, 0xF3, 0xF2, 0xF1, n & 0xFF, n >> 8] + payload + foot


def ld51_good(m):
    return ld51([(10, m & 0xFF, 5, 50)])


# ---- pmsx003 ----
def pms(m, plen=28, bad_ck=False):
    data = []
    for i in range(13):
        data += [((m + i) >> 8) & 0xFF, (m + i) & 0xFF]
    data = data[: plen - 2] + [0] * max(0, plen - 2 - len(data))
    f = [0x42, 0x4D, plen >> 8, plen & 0xFF] + data
    s = sum(f) & 0xFFFF
    if bad_ck:
        s ^= 0x0101
    return f + [s >> 8, s & 0xFF]


# ---- tuya ----
def tuya(cmd, payload, dlen=None, bad_ck=False):
    n = len(payload) if dlen is None else dlen
    f = [0x55, 0xAA, 0x03, cmd, n >> 8, n & 0xFF] + list(payload)
    s = sum(f) & 0xFF
    return f + [(s ^ 0x5A) if bad_ck else s]


def tuya_good(m):
    return tuya(0x07, [101, 2, 0, 4] + list(struct.pack(">I", m)))


COMP = {
    # name: (uart, good(m), known_at (length known), check_at (CheckFirstBytes or None), alt frames, extras)
    "bha": {
        "u": 0,
        "good": bha_good,
        "known": 5,
        "at": 8,
        "alt": [
            mr60(0x0A14, f32(14.5)),
            mr60(0x0A15, f32(72.5)),
            mr60(0x0A16, [1, 0, 0, 0] + f32(1.25)),
            mr60(0x0F09, [1, 0]),
        ],
        "badcheck": [
            mr60(0x0A04, u32(9), bad_hck=True),
            mr60(0x0B04, u32(9)),
        ],  # bad header checksum; unknown type
        "overlong": mr60(0x0A04, [7] * 120),  # 129 bytes > 128: warns
        "overlong_badcheck": mr60(
            0x0A04, [7] * 4, dlen=200, bad_hck=True
        ),  # fails the check first: no warning
        "overlong_hdr": mr60(0x0A04, [], dlen=300)[
            :8
        ],  # header only, valid check, length 309: warns
        "short": mr60(
            0x0F09, []
        ),  # empty payload, 9 bytes: a frame for bha2 (no FrameMinLength)
        "badck": mr60(0x0A04, u32(9), bad_dck=True),
        "maxlen": mr60(0x0A04, u32(77) + [0] * 115),  # 128 bytes exactly
    },
    "fda": {
        "u": 1,
        "good": fda_good,
        "known": 5,
        "at": 8,
        "alt": [
            mr60(0x0E02, [1]),
            mr60(0x0F09, [1]),
            mr60(0x0E04, [1]),
            mr60(0x0E02, [0]),
            mr60(0x0F09, [0]),
        ],
        "badcheck": [
            mr60(0x0E06, f32(2.5) + f32(0.3) + u32(9), bad_hck=True),
            mr60(0x0E07, [1]),
            mr60(0x0E06, [1, 2, 3, 4]),
        ],  # bad hck; unknown type; parameter reply shorter than 12
        "overlong": mr60(0x0E02, [1] * 40),  # 49 > 37: skipped, no warning configured
        "overlong_badcheck": mr60(0x0E02, [1], dlen=200, bad_hck=True),
        "overlong_hdr": mr60(0x0E02, [], dlen=300)[:8],
        "short": mr60(0x0F09, []),  # 9 bytes < FrameMinLength 10
        "badck": fda_good(9)[:-1] + [fda_good(9)[-1] ^ 0x5A],
        "maxlen": mr60(
            0x0E06, f32(2.5) + f32(0.3) + u32(78) + [0] * 16
        ),  # 37 bytes exactly
    },
    "ld51": {
        "u": 2,
        "good": ld51_good,
        "known": 6,
        "at": None,
        "alt": [
            ld51([(10, 40, 5, 50), (-20, 60, 7, 40), (30, 80, 9, 30)]),
            ld51([]),
            [0xF4, 0xF3, 0xF2, 0xF1, 0, 0, 0xF8, 0xF7, 0xF6, 0xF5],
        ],
        "badcheck": [],
        "overlong": ld51([(1, 30 + i, 2, 3) for i in range(6)]),  # 6 targets: warns
        "overlong_badcheck": None,
        "overlong_hdr": [0xF4, 0xF3, 0xF2, 0xF1, 0x00, 0x02],  # 512 byte payload: warns
        "short": None,
        "badck": ld51([(10, 9, 5, 50)], bad_footer=True),
        "maxlen": ld51([(1, 70 + i, 2, 3) for i in range(5)]),
    },
    "pms": {
        "u": 3,
        "good": pms,
        "known": 4,
        "at": None,
        "alt": [pms(400, plen=20)],
        "badcheck": [],
        "overlong": pms(9, plen=40),  # 44 > 40: warns
        "overlong_badcheck": None,
        "overlong_hdr": [0x42, 0x4D, 0x01, 0x00],
        "short": [
            0x42,
            0x4D,
            0x00,
            0x00,
        ],  # 4 byte frame: the handler rejects the payload length
        "badck": pms(9, bad_ck=True),
        "maxlen": pms(
            500, plen=36
        ),  # 40 bytes, wrong length for PMSX003: handler warns
    },
    "tuya": {
        "u": 4,
        "good": tuya_good,
        "known": 6,
        "at": None,
        "alt": [tuya(0x07, [101, 2, 0, 4, 0, 0, 3, 0xE8, 102, 1, 0, 1, 1])],
        "badcheck": [],
        "overlong": tuya(
            0x07, [101, 2, 0, 4, 0, 0, 0, 9] + [0] * 250
        ),  # 257 > 255: warns
        "overlong_badcheck": None,
        "overlong_hdr": [0x55, 0xAA, 0x03, 0x07, 0x02, 0x00],
        "short": tuya(0x07, []),
        "badck": tuya_good(9)[:-1] + [tuya_good(9)[-1] ^ 0x5A],
        "maxlen": tuya(
            0x07, [101, 2, 0, 4, 0, 0, 1, 0xF4] + [0] * 240
        ),  # 255 bytes exactly
    },
}

GARBAGE = [0x11, 0x22, 0x33, 0x44, 0x99, 0x77, 0x66, 0x13]
steps = []  # (uart, case or -1, bytes, wait)
cases = []
expect = []  # (case, markers expected to publish)


def case(comp, label, chunks, markers=()):
    c = COMP[comp]
    cases.append(f"{comp} {label}")
    ci = len(cases) - 1
    for i, (b, w) in enumerate(chunks):
        steps.append((c["u"], ci if i == 0 else -1, b, w))
    # last step ends the case
    u, cc, b, _ = steps[-1]
    steps[-1] = (u, cc, b, END_MS)
    expect.append((cases[-1], list(markers)))


def one(b):
    return [(b, SPLIT_MS)]


def bytewise(b):
    return [([x], BYTEWISE_MS) for x in b]


for comp, c in COMP.items():
    g = c["good"]
    k_at, at = c["known"], c["at"]
    case(comp, "good", one(g(1)), [1])
    for i, a in enumerate(c["alt"]):
        case(comp, f"type{i}", one(a))
    case(comp, "bytewise", bytewise(g(3)), [3])
    L = len(g(0))
    for k in range(1, L):
        f = g(100 + k)
        case(comp, f"split@{k}", [(f[:k], SPLIT_MS), (f[k:], SPLIT_MS)], [100 + k])
    # at the length field and, when a check reaches further, through the bytes up to the check
    f = g(40)
    case(
        comp,
        f"lenbyte@{k_at} then bytewise",
        [(f[:k_at], SPLIT_MS)] + bytewise(f[k_at:]),
        [40],
    )
    if at:
        f = g(41)
        case(
            comp,
            f"split@{k_at}+@{at}",
            [(f[:k_at], SPLIT_MS), (f[k_at:at], SPLIT_MS), (f[at:], SPLIT_MS)],
            [41],
        )
        f = g(42)
        case(
            comp,
            f"split@{at - 1}+@{at}",
            [(f[: at - 1], SPLIT_MS), (f[at - 1 : at], SPLIT_MS), (f[at:], SPLIT_MS)],
            [42],
        )
    case(comp, "garbage+frame", one(GARBAGE + g(5)), [5])
    case(comp, "garbage then frame", [(GARBAGE, SPLIT_MS), (g(6), SPLIT_MS)], [6])
    hdr0 = g(0)[0]
    case(
        comp,
        "lone first byte in garbage",
        one(GARBAGE[:3] + [hdr0] + GARBAGE[3:] + g(7)),
        [7],
    )
    case(comp, "first byte right before frame", one([hdr0] + g(8)), [8])
    case(comp, "first byte right before frame, bytewise", bytewise([hdr0] + g(9)), [9])
    for i, bad in enumerate(c["badcheck"]):
        case(comp, f"check fails{i} + frame", one(bad + g(20 + i)), [20 + i])
        case(
            comp,
            f"check fails{i} + frame, bytewise",
            bytewise(bad + g(25 + i)),
            [25 + i],
        )
        case(
            comp,
            f"check fails{i} split@{k_at}",
            [(bad[:k_at], SPLIT_MS), (bad[k_at:] + g(30 + i), SPLIT_MS)],
            [30 + i],
        )
    case(comp, "overlong + frame", one(c["overlong"] + g(10)), [10])
    case(comp, "overlong header + frame", one(c["overlong_hdr"] + g(11)), [11])
    case(
        comp,
        "overlong header bytewise + frame",
        bytewise(c["overlong_hdr"]) + one(g(12)),
        [12],
    )
    if c["overlong_badcheck"]:
        case(
            comp,
            "overlong with failing check + frame",
            one(c["overlong_badcheck"] + g(13)),
            [13],
        )
        case(
            comp,
            "overlong with failing check, bytewise",
            bytewise(c["overlong_badcheck"][:9]) + one(g(14)),
            [14],
        )
    if c["short"]:
        case(comp, "short length + frame", one(c["short"] + g(15)), [15])
    case(comp, "bad checksum + frame", one(c["badck"] + g(16)), [16])
    case(comp, "bad checksum alone", one(c["badck"]))
    case(comp, "two frames in one read", one(g(17) + g(18)), [17, 18])
    case(comp, "max length", one(c["maxlen"]))
    case(
        comp,
        "partial then idle then frame",
        [(g(19)[: k_at + 1], 400), (g(50), SPLIT_MS)],
        [50],
    )
    case(comp, "cut frame then frame", one(g(51)[:-3] + g(52)), [52])

# ---- frcases.h ----
blob = []
rows = []
for u, ci, b, w in steps:
    rows.append(f"{{{u}, {ci if ci >= 0 else 0xFFFF}, {len(blob)}, {len(b)}, {w}}}")
    blob += b
with pathlib.Path("frcases.h").open("w", encoding="utf-8") as fh:
    fh.write(
        '#pragma once\n#include <cstdint>\n#include "esphome/core/hal.h"\nnamespace frc {\n'
    )
    fh.write(
        f"static const uint8_t BLOB[{len(blob)}] PROGMEM = {{"
        + ",".join(str(x) for x in blob)
        + "};\n"
    )
    fh.write(
        "struct S { uint8_t u; uint16_t c; uint16_t off; uint16_t len; uint16_t wait; };\n"
    )
    fh.write(
        f"static const S STEPS[{len(rows)}] PROGMEM = {{\n  "
        + ",\n  ".join(rows)
        + "};\n"
    )
    names = "".join(c + "\\0" for c in cases)
    offs, o = [], 0
    for c in cases:
        offs.append(o)
        o += len(c) + 1
    fh.write(f'static const char CASENAMES[] PROGMEM = "{names}";\n')
    fh.write(
        f"static const uint16_t CASEOFF[{len(cases)}] PROGMEM = {{"
        + ",".join(map(str, offs))
        + "};\n"
    )
    fh.write(f"static constexpr size_t NCASES = {len(cases)};\n")
    fh.write("}  // namespace frc\n")
with pathlib.Path("expect.txt").open("w", encoding="utf-8") as fh:
    for c, m in expect:
        fh.write(f"{c}\t{','.join(map(str, m))}\n")
print(f"{len(cases)} cases, {len(steps)} steps, {len(blob)} bytes", file=sys.stderr)

# ---- config ----
plat_block = (
    "esp8266:\n  board: d1_mini\n"
    if plat == "esp8266"
    else "esp32:\n  variant: esp32s3\n  board: esp32-s3-devkitc-1\n  flash_size: 16MB\n  framework:\n    type: esp-idf\n"
)
log_uart = (
    "  baud_rate: 460800\n"
    if plat == "esp8266"
    else "  hardware_uart: USB_SERIAL_JTAG\n"
)
print(f"""esphome:
  name: {name}
  includes:
    - frcases.h
    - frsim.hpp

{plat_block}
logger:
  level: VERBOSE
{log_uart}  logs:
    scheduler: INFO
    component: INFO
    virtual_uart: DEBUG
    uart: DEBUG
    sensor: VERBOSE

virtual_uart:
  - id: vu_bha
    baud_rate: 115200
    rx_buffer_size: 512
  - id: vu_fda
    baud_rate: 115200
    rx_buffer_size: 512
  - id: vu_ld51
    baud_rate: 115200
    rx_buffer_size: 512
  - id: vu_pms
    baud_rate: 9600
    rx_buffer_size: 512
  - id: vu_tuya
    baud_rate: 9600
    rx_buffer_size: 512
    on_tx:
      - lambda: fr::tuya_tx(data);
  - id: vu_cn
    baud_rate: 2400
    parity: EVEN
    rx_buffer_size: 512
    on_tx:
      - lambda: fr::cn_tx(data);

seeed_mr60bha2:
  id: bha
  uart_id: vu_bha

seeed_mr60fda2:
  id: fda
  uart_id: vu_fda

ld2451:
  id: radar
  uart_id: vu_ld51

tuya:
  id: tuya_hub
  uart_id: vu_tuya

mitsubishi_cn105:
  id: ac
  uart_id: vu_cn
  update_interval: 3s
  telemetry_request_min_interval: 3s

climate:
  - platform: mitsubishi_cn105
    mitsubishi_cn105_id: ac
    name: "cn AC"

binary_sensor:
  - platform: seeed_mr60bha2
    has_target:
      name: "bha has target"
  - platform: seeed_mr60fda2
    people_exist:
      name: "fda people"
    fall_detected:
      name: "fda fall"

select:
  - platform: seeed_mr60fda2
    install_height:
      name: "fda install height"
    height_threshold:
      name: "fda height threshold"
    sensitivity:
      name: "fda sensitivity"

sensor:
  - platform: seeed_mr60bha2
    breath_rate:
      name: "bha breath"
    heart_rate:
      name: "bha heart"
    distance:
      name: "bha distance"
    num_targets:
      name: "bha targets"
  - platform: ld2451
    ld2451_id: radar
    target_count:
      name: "ld51 count"
    target_1:
      angle:
        name: "ld51 t1 angle"
      distance:
        name: "ld51 t1 distance"
      speed:
        name: "ld51 t1 speed"
    target_3:
      distance:
        name: "ld51 t3 distance"
  - platform: pmsx003
    uart_id: vu_pms
    type: PMSX003
    update_interval: 0s
    pm_1_0_std:
      name: "pms pm1 std"
    pm_2_5:
      name: "pms pm25"
  - platform: tuya
    tuya_id: tuya_hub
    sensor_datapoint: 101
    name: "tuya dp101"
  - platform: tuya
    tuya_id: tuya_hub
    sensor_datapoint: 102
    name: "tuya dp102"

interval:
  - interval: 5ms
    then:
      - lambda: |-
          fr::tick({{id(vu_bha), id(vu_fda), id(vu_ld51), id(vu_pms), id(vu_tuya)}}, id(vu_cn));
""")
