"""gen.py OUTDIR: write the Denon loopback configs dn32p/dn32d (ESP32 GPIO27) and dn66p/dn66d (D1 mini GPIO12).

p = PR build (transmit_denon, dump denon, on_denon, binary sensor), d = dev build (Pronto and raw frames only).
Serial log only, no Wi-Fi. The on_boot sequence logs `MARK <case>` before every press and `DONE` at the end.
"""

import pathlib
import sys
import textwrap

CASES = [  # (label, address, command, presses)
    ("a2c121", 2, 121, 25),
    ("a4c129", 4, 129, 25),
    ("a2c241", 2, 241, 5),
    ("a0c0", 0, 0, 5),
    ("a31c255", 31, 255, 5),
    ("a0c255", 0, 255, 5),
    ("a31c0", 31, 0, 5),
]


def pronto(addr: int, cmd: int) -> str:
    """Pronto code built from the published Denon format, independent of the PR's encoder."""
    words = [0x0000, 0x006D, 0x0000, 0x0020]
    for frame in (addr | cmd << 5, (addr | cmd << 5) ^ 0x7FE0):
        for i in range(15):
            words += [0x000A, 0x0046 if frame >> i & 1 else 0x001E]
        words += [0x000A, 0x0679]
    return " ".join(f"{w:04X}" for w in words)


def step(label: str, action: str, n: int, pause: str = "500ms") -> str:
    return textwrap.indent(
        f"""    - repeat:
        count: {n}
        then:
          - script.execute: prep
          - lambda: 'ESP_LOGI("mark", "MARK {label}");'
{action}
          - delay: {pause}
""",
        "  ",
    )


def tx(action: str, fields: str, rep: str = "") -> str:
    """One transmit action; rep sends it twice with that wait_time."""
    s = f"          - remote_transmitter.transmit_{action}:\n{fields}"
    if rep:
        s += f"              repeat:\n                times: 2\n                wait_time: {rep}\n"
    return s


def tx_denon(a: int, c: int, rep: str = "") -> str:
    return tx("denon", f"              address: {a}\n              command: {c}\n", rep)


def tx_pronto(a: int, c: int, rep: str = "") -> str:
    return tx("pronto", f'              data: "{pronto(a, c)}"\n', rep)


def raw_code(addr: int, cmd: int) -> list[int]:
    """The PR's frame pair as raw timings: no gap after the second stop mark."""
    out: list[int] = []
    for n, frame in enumerate((addr | cmd << 5, (addr | cmd << 5) ^ 0x7FE0)):
        for i in range(15):
            out += [263, -(1841 if frame >> i & 1 else 789)]
        out += [263] + ([-43572] if n == 0 else [])
    return out


def tx_raw(a: int, c: int, rep: str) -> str:
    return tx(
        "raw",
        f"              carrier_frequency: 38kHz\n              code: {raw_code(a, c)}\n",
        rep,
    )


def build(board: str, pr: bool) -> str:
    esp32 = board == "32"
    pin = "GPIO27" if esp32 else "GPIO12"
    out = [
        "esphome:\n  name: ${name}\n  on_boot:\n    priority: -100\n    then:\n      - delay: 4s\n"
    ]
    if pr:
        for label, a, c, n in CASES:
            out.append(step(f"denon {label}", tx_denon(a, c), n))
        out.append(step("rep10 a2c121", tx_denon(2, 121, "10ms"), 5, "700ms"))
        out.append(step("rep60 a2c121", tx_denon(2, 121, "60ms"), 5, "700ms"))
    for a, c in ((2, 121), (4, 129), (2, 241), (0, 0), (0, 255)):
        out.append(step(f"pronto a{a}c{c}", tx_pronto(a, c), 5))
    out.append(step("prrep10 a2c121", tx_pronto(2, 121, "10ms"), 5, "700ms"))
    out.append(step("prrep60 a2c121", tx_pronto(2, 121, "60ms"), 5, "700ms"))
    out.append(step("rawrep10 a2c121", tx_raw(2, 121, "10ms"), 5, "700ms"))
    if not pr:  # the PR's exact timings for the all-zero frames, to compare the rc_switch dumper on dev
        for a, c in ((0, 0), (0, 255)):
            out.append(step(f"raw a{a}c{c}", tx_raw(a, c, ""), 5))
    out.append('      - lambda: \'ESP_LOGI("mark", "DONE");\'\n')
    if esp32:
        out.append(
            "esp32:\n  board: esp32dev\n  framework:\n    type: esp-idf\nlogger:\n  baud_rate: 921600\n"
        )
    else:
        out.append("esp8266:\n  board: d1_mini\nlogger:\n  baud_rate: 460800\n")
    out.append("  level: DEBUG\n")
    out.append(
        "script:\n  - id: prep\n    then:\n      - lambda: '"
        + ("" if esp32 else "pinMode(12, OUTPUT);")
        + "'\n"
    )
    out.append(
        f"remote_transmitter:\n  id: irtx\n  pin:\n    number: {pin}\n    allow_other_uses: true\n"
        "  carrier_duty_percent: 100%\n"
    )
    rx = ["remote_receiver:\n"]
    trig = ""
    if pr:
        trig = '  on_denon:\n    - lambda: \'ESP_LOGI("trig", "TRIG denon %u %u", x.address, x.command);\'\n'
    # raw timings of every frame, logged by a trigger so they show even when a protocol matched
    onraw = (
        '  on_raw:\n    - lambda: |-\n        std::string s;\n        for (auto v : x) s += to_string(v) + ",";\n'
        '        ESP_LOGI("rawt", "RAWT n=%u %s", (unsigned) x.size(), s.c_str());\n'
    )
    sym = (
        "  rmt_symbols: 64\n  receive_symbols: 64\n"
        if esp32
        else "  buffer_size: 3kb\n"
    )
    if esp32 and pr:
        rx.append(
            f"- id: rxden\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: [denon]\n{sym}{trig}"
        )
        rx.append(
            f"- id: rxraw\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: [raw]\n{sym}"
        )
        rx.append(
            f"- id: rxall\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: all\n{sym}"
        )
        main_rx = "rxden"
    elif esp32:
        rx.append(
            f"- id: rxraw\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: [raw]\n{sym}"
        )
        rx.append(
            f"- id: rxall\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: all\n{sym}"
        )
        main_rx = "rxall"
    if esp32:
        # one buffer per frame pair: 50 ms idle needs a 2 us tick on the classic ESP32
        rx.append(
            f"- id: rxgap\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: []\n"
            "  idle: 50ms\n  clock_resolution: 500000\n  rmt_symbols: 128\n  receive_symbols: 128\n"
            + onraw.replace("RAWT", "GAPT").replace('"rawt"', '"gapt"')
        )
    else:
        rx.append(
            f"- id: rxall\n  pin:\n    number: {pin}\n    allow_other_uses: true\n  dump: all\n{sym}{trig}{onraw}"
        )
        main_rx = "rxall"
    out += rx
    if pr:
        out.append(
            "binary_sensor:\n  - platform: remote_receiver\n    name: denon 2 121\n"
            f"    receiver_id: {main_rx}\n    denon:\n      address: 2\n      command: 121\n"
            '    on_press:\n      - lambda: \'ESP_LOGI("bs", "BS on");\'\n'
            '    on_release:\n      - lambda: \'ESP_LOGI("bs", "BS off");\'\n'
        )
    return "".join(out)


def main() -> None:
    out = pathlib.Path(sys.argv[1])
    for board in ("32", "66"):
        for pr in (True, False):
            name = f"dn{board}{'p' if pr else 'd'}"
            (out / f"{name}.yaml").write_text(
                f"substitutions:\n  name: {name}\n" + build(board, pr), encoding="utf-8"
            )


if __name__ == "__main__":
    main()
