"""gen.py OUTDIR: write KeeLoq / Jarolift loopback configs (esphome#20928, leading carrier burst).

kq32<v>.yaml: M5Stack Atom Lite, GPIO25 shared by the transmitter and three receivers (default tolerance with
dump keeloq, 40% tolerance, dump all). kq66<v>.yaml: HUZZAH ESP8266, GPIO13 one-pin loopback, one receiver with
dump all. <v> is p (PR tree) or d (dev tree); the files are the same, the name differs. Serial log only, no Wi-Fi.
The on_boot sequence logs `MARK <case>` before every frame and `DONE` at the end; every on_keeloq trigger logs
`TRIG <rx> enc=.. addr=.. cmd=.. vlow repeat suffix/bits`. ana.py counts them per case.

Frames are built here from the HCS301 datasheet timing (TE 380 us, 12 preamble pulses, 10 TE header, 66 bits PWM,
LSB first) and the Jarolift form (TE 400 us, 13 preamble pulses, 3880 us header, 64-bit word + 8 group bits),
not with the component's encoder (except the transmit_keeloq cases).
"""

import pathlib
import sys

HCS = {"enc": 0x12345678, "addr": 0x0ABCDEF, "cmd": 0x2}
JL = {
    "enc": 0xF94A09F2,
    "addr": 0x1234500,
    "cmd": 0x8,
    "group": 0x0F,
}  # PR unit test vector
GAP = -16000


def pwm(bits: list[int], te: int) -> list[int]:
    out: list[int] = []
    for b in bits:
        out += [te, -2 * te] if b else [2 * te, -te]
    return out


def lsb(v: int, n: int) -> list[int]:
    return [(v >> i) & 1 for i in range(n)]


def hcs(
    first_mark: int = 380,
    lead: int = 0,
    lead_space: int = 380,
    joined: int = 0,
    drop_pre: int = 0,
    tdef: bool = False,
) -> list[int]:
    """HCS301 frame. lead: separate burst mark before the preamble; joined: burst added to the first preamble mark.
    tdef: the Jarolift word and 8 group bits at HCS timing (168 items, long enough for the burst check)."""
    te = 380
    t: list[int] = [lead, -lead_space] if lead else []
    for i in range(12 - drop_pre):
        t += [(first_mark if i == 0 else te) + (joined if i == 0 else 0), -te]
    t[-1] = -10 * te
    bits = (
        lsb(HCS["enc"], 32) + lsb(HCS["cmd"] << 28 | HCS["addr"], 32) + [0, 1]
    )  # vlow 0, repeat 1
    if tdef:
        bits = (
            lsb(JL["enc"], 32)
            + lsb(JL["cmd"] << 28 | JL["addr"], 32)
            + lsb(JL["group"], 8)
        )
    t += pwm(bits, te)
    t[-1] = GAP
    return t


def jarolift(
    lead: int = 0,
    joined: int = 0,
    lead_space: int = 380,
    drop_pre: int = 0,
    cut_bits: int = 0,
    keep: int = 0,
) -> list[int]:
    """Jarolift frame, 400/800 us PWM. joined=1150 is the PR's emulator frame (burst joined to 13 preamble marks);
    lead=X is a separate X us burst, a 380 us space, then 12 preamble marks."""
    te = 400
    n_pre = (12 if lead else 13) - drop_pre
    t: list[int] = [lead, -lead_space] if lead else []
    for i in range(n_pre):
        t += [te + (joined if i == 0 else 0), -380]
    t[-1] = -3880
    word = JL["cmd"] << 60 | JL["addr"] << 32 | JL["enc"]
    bits = lsb(word, 64) + lsb(JL["group"], 8)
    if cut_bits:
        bits = bits[:cut_bits]
    t += pwm(bits, te)
    if keep:
        t = t[:keep]
        if t[-1] > 0:
            t.append(GAP)
    t[-1] = GAP
    return t


# (label, kind, payload, count). kind raw: payload = timings; kq: transmit_keeloq kwargs.
CASES = [
    ("hcs_plain", "raw", hcs(), 25),
    (
        "kq_tx",
        "kq",
        {"address": "0x0ABCDEF", "code": "0x12345678", "command": "0x2"},
        25,
    ),
    (
        "kq_tx_group",
        "kq",
        {
            "address": "0x1234500",
            "code": "0xF94A09F2",
            "command": "0x8",
            "group": "0x0F",
        },
        20,
    ),
    ("jl_j1150", "raw", jarolift(joined=1150), 25),
    ("jl_s520", "raw", jarolift(lead=520), 20),
    ("jl_s640", "raw", jarolift(lead=640), 20),
    ("jl_s760", "raw", jarolift(lead=760), 20),
    ("jl_s1550", "raw", jarolift(lead=1550), 25),
    ("jl_s4000", "raw", jarolift(lead=4000), 20),
    ("jl_s8000", "raw", jarolift(lead=8000), 20),
    ("hcs_s1550", "raw", hcs(lead=1550), 20),
    ("hcs_j1150", "raw", hcs(joined=1150), 20),
    ("jl_short156", "raw", jarolift(joined=1150, keep=156), 20),
    ("jl_cut60", "raw", jarolift(lead=1550, cut_bits=60), 20),
    ("jl_nopre", "raw", jarolift(joined=1150, drop_pre=1), 20),
    ("hcs_lead450", "raw", hcs(first_mark=450), 20),
    ("hcs_lead500", "raw", hcs(first_mark=500), 20),
    ("tdef380", "raw", hcs(tdef=True), 20),
    ("tdef380_lead500", "raw", hcs(tdef=True, first_mark=500), 25),
    ("hcs_lead550", "raw", hcs(first_mark=550), 20),
]

OTHERS = [
    ("nec", "remote_transmitter.transmit_nec: {address: 0x1234, command: 0x78}"),
    ("samsung", "remote_transmitter.transmit_samsung: {data: 0xE0E040BF}"),
    ("sony", "remote_transmitter.transmit_sony: {data: 0xA90, nbits: 12}"),
    ("lg", "remote_transmitter.transmit_lg: {data: 0x20DF10EF, nbits: 32}"),
    ("jvc", "remote_transmitter.transmit_jvc: {data: 0xC5E8}"),
    (
        "panasonic",
        "remote_transmitter.transmit_panasonic: {address: 0x4004, command: 0x0100BCBD}",
    ),
    ("rc5", "remote_transmitter.transmit_rc5: {address: 0x1C, command: 0x05}"),
    ("rc6", "remote_transmitter.transmit_rc6: {address: 0x00, command: 0x0C}"),
    ("coolix", "remote_transmitter.transmit_coolix: {first: 0xB23FE4}"),
    ("pioneer", "remote_transmitter.transmit_pioneer: {rc_code_1: 0xA556}"),
    (
        "samsung36",
        "remote_transmitter.transmit_samsung36: {address: 0x0400, command: 0x000E00FF}",
    ),
    ("magiquest", "remote_transmitter.transmit_magiquest: {wand_id: 0x01234567}"),
    (
        "rcswitch",
        "remote_transmitter.transmit_rc_switch_raw: {code: '001010011001111101011011', protocol: 1}",
    ),
    (
        "rcswitch2",
        "remote_transmitter.transmit_rc_switch_raw: {code: '001010011001111101011011', protocol: 2}",
    ),
    (
        "nexa",
        "remote_transmitter.transmit_nexa: {device: 0x1E2D3C4, group: 0, state: 1, channel: 2, level: 0}",
    ),
    (
        "dooya",
        "remote_transmitter.transmit_dooya: {id: 0x123456, channel: 1, button: 1, check: 1}",
    ),
    (
        "aok",
        "remote_transmitter.transmit_aok: {remote_id: 0x123456, channels: 0x0001, command: 0x0B}",
    ),
    (
        "raw",
        "remote_transmitter.transmit_raw: {code: [3000, -1000, 700, -2900, 1500, -400, 2200, -1700]}",
    ),
]
OTHER_ROUNDS = 20


def action_for(kind: str, payload) -> str:
    if kind == "raw":
        return f"- remote_transmitter.transmit_raw:\n    code: {payload}"
    return "- remote_transmitter.transmit_keeloq:\n" + "\n".join(
        f"    {k}: {v}" for k, v in payload.items()
    )


def trig(rx: str) -> str:
    return (
        '  on_keeloq:\n    - lambda: |-\n        ESP_LOGI("trig", "TRIG '
        + rx
        + ' enc=%08" PRIx32 " addr=%07" PRIx32\n'
        '                 " cmd=%x vlow=%d rep=%d suffix=%x/%u", x.encrypted, x.address, x.command, x.vlow,'
        " x.repeat, x.suffix, x.suffix_bits);\n"
    )


def build(board: str) -> str:
    esp32 = board == "32"
    pin = 25 if esp32 else 13
    out = [
        "esphome:\n  name: ${name}\n  on_boot:\n    priority: -100\n    then:\n      - delay: 4s\n"
    ]
    for label, kind, payload, n in CASES:
        seq = "\n".join(
            ["            " + x for x in action_for(kind, payload).splitlines()]
        )
        out.append(
            f"      - repeat:\n          count: {n}\n          then:\n            - script.execute: prep\n"
            f'            - lambda: \'ESP_LOGI("mark", "MARK {label}");\'\n{seq}\n'
            f"            - delay: 700ms\n"
        )
    others = "".join(
        f'            - script.execute: prep\n            - lambda: \'ESP_LOGI("mark", "MARK o_{p}");\'\n'
        f"            - {a}\n            - delay: 500ms\n"
        for p, a in OTHERS
    )
    out.append(
        f"      - repeat:\n          count: {OTHER_ROUNDS}\n          then:\n{others}"
    )
    out.append('      - lambda: \'ESP_LOGI("mark", "DONE");\'\n')
    if esp32:
        out.append(
            "esp32:\n  board: m5stack-atom\n  framework:\n    type: esp-idf\nlogger:\n  baud_rate: 115200\n"
        )
    else:
        out.append("esp8266:\n  board: huzzah\nlogger:\n  baud_rate: 460800\n")
    out.append("  level: DEBUG\n")
    out.append(
        "script:\n  - id: prep\n    then:\n      - lambda: '"
        + ("" if esp32 else f"pinMode({pin}, OUTPUT);")
        + "'\n"
    )
    out.append(
        f"remote_transmitter:\n  id: rftx\n  pin:\n    number: GPIO{pin}\n    allow_other_uses: true\n"
        "  carrier_duty_percent: 100%\n" + ("  rmt_symbols: 64\n" if esp32 else "")
    )
    p = f"  pin:\n    number: GPIO{pin}\n    allow_other_uses: true\n"
    if esp32:
        sym = "  rmt_symbols: 128\n  receive_symbols: 128\n"
        out.append("remote_receiver:\n")
        out.append(f"- id: rxkq\n{p}  dump: [keeloq]\n{sym}{trig('kq')}")
        out.append(
            f"- id: rxwide\n{p}  dump: []\n  tolerance: 40%\n{sym}{trig('wide')}"
        )
        out.append(f"- id: rxall\n{p}  dump: all\n{sym}{trig('all')}")
    else:
        out.append(
            f"remote_receiver:\n- id: rxall\n{p}  dump: all\n  buffer_size: 2kb\n{trig('all')}"
        )
    return "".join(out)


def main() -> None:
    out = pathlib.Path(sys.argv[1])
    for board in ("32", "66"):
        text = build(board)
        for v in ("p", "d"):
            (out / f"kq{board}{v}.yaml").write_text(
                f"substitutions:\n  name: kq{board}{v}\n" + text, encoding="utf-8"
            )
    frames = [
        f"{label} n={len(payload)} x{n}: {payload}\n"
        if kind == "raw"
        else f"{label} transmit_keeloq {payload} x{n}\n"
        for label, kind, payload, n in CASES
    ]
    (out / "frames.txt").write_text("".join(frames), encoding="utf-8")


if __name__ == "__main__":
    main()
