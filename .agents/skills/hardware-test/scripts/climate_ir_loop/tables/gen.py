"""gen.py: write cir-common.yaml next to this file (10 sender/receiver climate pairs, the step script, injected frames)."""

import pathlib

PAIRS = [
    ("em", "emmeti", {}, 24),
    ("fj", "fujitsu_general", {}, 24),
    ("ht", "haier_tundra", {}, 24),
    ("is", "islandaire", {}, 72),
    ("pj", "panasonic_ir", {"model": "JKE"}, 24),
    ("pc", "panasonic_ir", {"model": "CKP"}, 24),
    ("tg", "toshiba", {"model": "GENERIC"}, 24),
    ("ts", "toshiba", {"model": "SEIYA"}, 24),
    ("tb", "toshiba", {"model": "RAS-B10N3KV2"}, 24),
    ("tr", "toshiba", {"model": "RAS-25J2KVSG-ND"}, 24),
]
MODES = ["HEAT_COOL", "COOL", "HEAT", "DRY", "FAN_ONLY", "AUTO", "OFF"]
FANS = [
    "AUTO",
    "LOW",
    "MEDIUM",
    "HIGH",
    "QUIET",
    "ON",
    "OFF",
    "MIDDLE",
    "FOCUS",
    "DIFFUSE",
]
STATE_LOG = (
    'ESP_LOGI("st", "%s mode=%s fan=%s cfan=%s t=%.1f sw=%s", x.get_name().c_str(), '
    "LOG_STR_ARG(climate::climate_mode_to_string(x.mode)), "
    'x.fan_mode.has_value() ? LOG_STR_ARG(climate::climate_fan_mode_to_string(*x.fan_mode)) : "none", '
    'x.has_custom_fan_mode() ? x.get_custom_fan_mode().c_str() : "none", x.target_temperature, '
    "LOG_STR_ARG(climate::climate_swing_mode_to_string(x.swing_mode)));"
)
out = []
w = out.append
w("climate:")
for p, plat, extra, _ in PAIRS:
    for role in ("tx", "rx"):
        w(f"  - platform: {plat}")
        w(f"    id: {p}_{role}")
        w(f"    name: {p.upper()} {role.upper()}")
        if role == "tx":
            w("    transmitter_id: irtx")
        else:
            w("    transmitter_id: irtx2")
            w("    receiver_id: irrx")
        for k, v in extra.items():
            w(f"    {k}: {v}")
        w("    on_state:")
        w(f"      - lambda: '{STATE_LOG}'")

steps = []
marks = []


def mark(text):
    marks.append(text)
    steps.append(
        f'      - lambda: \'ESP_LOGI("mark", "MARK {len(marks):03d} {text}");\''
    )


def ctl(cid, **kw):
    mark(cid + " " + ",".join(f"{k}={v}" for k, v in kw.items()))
    steps.append("      - climate.control:")
    steps.append(f"          id: {cid}")
    for k, v in kw.items():
        steps.append(
            f"          {k}: {v!r}" if isinstance(v, str) else f"          {k}: {v}"
        )
    steps.append("      - delay: 1500ms")


def inject(text, call):
    mark("inject " + text)
    steps.append(f"      - lambda: 'inj::{call};'")
    steps.append("      - delay: 1500ms")


# receivers start from a fixed state without sending anything
for p, _, _, t in PAIRS:
    steps.append(
        f"      - lambda: 'id({p}_rx).mode = climate::CLIMATE_MODE_OFF; id({p}_rx).fan_mode = climate::CLIMATE_FAN_AUTO;"
        f" id({p}_rx).swing_mode = climate::CLIMATE_SWING_OFF; id({p}_rx).target_temperature = {t};"
        f" id({p}_rx).publish_state();'"
    )
for p, plat, _, t in PAIRS:
    cid = f"{p}_tx"
    ctl(cid, mode="OFF", fan_mode="AUTO", swing_mode="OFF", target_temperature=t)
    for m in MODES:
        ctl(cid, mode=m)
    ctl(cid, mode="COOL")
    for f in FANS:
        ctl(cid, fan_mode=f)
    if plat == "panasonic_ir":
        for c in ("Minimum", "Maximum"):
            ctl(cid, custom_fan_mode=c)
        ctl(cid, fan_mode="LOW")
    for m in ("HEAT", "FAN_ONLY", "DRY"):
        ctl(cid, mode=m, fan_mode="HIGH")
    ctl(cid, mode="OFF")
# receive only and unknown codes
TOSH = [
    ("tosh cool speed2", 0x61),
    ("tosh cool speed4", 0xA1),
    ("tosh cool speed3", 0x81),
    ("tosh dry quiet", 0x22),
    ("tosh heat speed1", 0x43),
    ("tosh fan speed5", 0xC4),
    ("tosh mode5 speed2", 0x65),
    ("tosh mode6 fanE0", 0xE6),
    ("tosh auto auto", 0x00),
    ("tosh off speed4", 0xA7),
    ("tosh cool fanF0", 0xF1),
]
for text, mf in TOSH:
    inject(text, f"toshiba(id(irtx), 0x{mf:02X}, 24)")
ISL = [
    ("isl cool lowalt", 0x24, 0x03, 0x01),
    ("isl cool high", 0x24, 0x03, 0x04),
    ("isl heat lowalt+timer", 0x24, 0x01, 0x41),
    ("isl fan low", 0x24, 0x04, 0x02),
    ("isl cool fan07", 0x24, 0x03, 0x07),
    ("isl cool high", 0x24, 0x03, 0x04),
    ("isl mode02 rejected", 0x24, 0x02, 0x02),
    ("isl mode00 rejected", 0x24, 0x00, 0x01),
    ("isl off mode09", 0x20, 0x09, 0x01),
    ("isl heat auto", 0x24, 0x01, 0x00),
]
for text, pw, md, fan in ISL:
    inject(text, f"islandaire(id(irtx), 0x{pw:02X}, 0x{md:02X}, 70, 0x{fan:02X})")
mark("DONE")

w("script:")
w("  - id: run_all")
w("    then:")
out += steps
(pathlib.Path(__file__).parent / "cir-common.yaml").write_text("\n".join(out) + "\n")
print("steps", len(marks))
