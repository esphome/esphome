"""steps.py: the step list for the Fujitsu loopback run. Each step is a climate call on a TX entity or an inject."""

from fujitsu_ref import CMD_TURN_OFF, encode_state, encode_util

MODES = ["cool", "heat", "dry", "fan_only", "heat_cool"]
FANS = ["auto", "low", "medium", "high", "quiet"]
SWINGS = ["off", "vertical", "horizontal", "both"]


def tx_steps(ent: str, model: str) -> list[dict]:
    s = []

    def c(
        t: float,
        mode: str = "cool",
        fan: str = "auto",
        swing: str = "off",
        tag: str = "",
    ) -> None:
        s.append(
            {
                "kind": "climate",
                "ent": ent,
                "model": model,
                "mode": mode,
                "t": t,
                "fan": fan,
                "swing": swing,
                "tag": tag,
            }
        )

    stepv = 0.5 if model == "arrew4e" else 1.0
    n = int(round((30 - 16) / stepv))
    for i in range(n + 1):
        c(16 + i * stepv, tag="sweep")
    for t in (18, 22, 24.5 if model == "arrew4e" else 24, 30):
        for m in MODES:
            c(t, mode=m, tag="mode")
    for f in FANS:
        c(22, fan=f, tag="fan")
    for w in SWINGS:
        c(22, swing=w, tag="swing")
    for t in (22.5, 22.3, 23.7, 24.25, 15, 31):
        c(t, tag="frac")
    s.append(
        {"kind": "climate", "ent": ent, "model": model, "mode": "off", "tag": "off"}
    )
    c(22, mode="heat", fan="low", swing="vertical", tag="on-after-off")
    c(23, mode="heat", fan="low", swing="vertical", tag="stay-on")
    return s


def inj(b: list[int], tag: str) -> dict:
    return {"kind": "inject", "bytes": b, "tag": tag}


def rx_steps() -> list[dict]:
    s = []
    for model in ("arrah2e", "arrew4e"):
        stepv = 0.5 if model == "arrew4e" else 1.0
        for i in range(int(round(14 / stepv)) + 1):
            t = 16 + i * stepv
            m, f, w = MODES[i % 5], FANS[i % 5], SWINGS[i % 4]
            s.append(
                inj(
                    encode_state(model, t, m, f, w, i == 0, unknown_bit=True),
                    f"{model} {t:g} {m} {f} {w}",
                )
            )
        s.append(inj(encode_util(CMD_TURN_OFF), f"{model} util off"))
    # ARREW4E handset captures from the PR body
    s.append(
        inj(
            [
                0x14,
                0x63,
                0x00,
                0x10,
                0x10,
                0xFE,
                0x09,
                0x31,
                0x81,
                0,
                0,
                0,
                0,
                0,
                0x20,
                0x2E,
            ],
            "handset power-on auto 24",
        )
    )
    s.append(
        inj(
            [
                0x14,
                0x63,
                0x00,
                0x10,
                0x10,
                0xFE,
                0x09,
                0x31,
                0x84,
                0,
                0,
                0,
                0,
                0,
                0x20,
                0x2B,
            ],
            "handset settings 24.5",
        )
    )
    # Fahrenheit flag set: 86 F (field 42) gives 30.0; 29.0 means the flag was ignored (a known gap in analyze.py)
    s.append(
        inj(
            encode_state(
                "arrew4e",
                86,
                "cool",
                "auto",
                "off",
                False,
                unknown_bit=True,
                fahrenheit=True,
            ),
            "arrew4e 86F fahrenheit flag",
        )
    )
    # ARRAH2E quarter-degree field the IRremote encoder can produce (22.5 -> field 26)
    s.append(
        inj(
            encode_state("arrah2e", 22.5, "cool", "auto", "off", False),
            "arrah2e field 26 (22.5)",
        )
    )
    s.append(
        inj(
            encode_state("arrah2e", 22, "cool", "auto", "off", False),
            "arrah2e 22 again",
        )
    )
    return s
