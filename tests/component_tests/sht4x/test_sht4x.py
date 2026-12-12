"""The SHT4x measurement command, heater interval and heater command are worked out in codegen."""

from __future__ import annotations

from collections.abc import Callable
import math
from pathlib import Path
import re
import struct

# id: (precision, heater power, heater time, heater max duty), as in test_sht4x.yaml
CASES = {
    "sht_default": ("High", "High", "Long", 0.0),
    "sht_high_long": ("Med", "High", "Long", 0.02),
    "sht_high_short": ("Low", "High", "Short", 0.03),
    "sht_med_long": ("High", "Med", "Long", 0.007),
    "sht_med_short": ("High", "Med", "Short", 0.05),
    "sht_low_long": ("High", "Low", "Long", 0.013),
    "sht_low_short": ("High", "Low", "Short", 0.001),
    "sht_duty_zero": ("High", "Low", "Short", 0.0),
}


def _f32(value: float) -> float:
    """Round to the nearest C float, as float arithmetic on the device does."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _reference(
    precision: str, power: str, time: str, duty: float
) -> tuple[int, int, int | None]:
    """Heater interval, measurement command and heater command as the C++ code worked them out before.

    None for the heater command means it was never set because the heater stays off.
    """
    measure = {"High": 0xFD, "Med": 0xF6, "Low": 0xE0}[precision]
    heater_time = {"Long": 1100, "Short": 110}[time]
    duty_cycle = _f32(duty)
    if not (math.isfinite(duty_cycle) and duty_cycle > 0.0):
        return 0, measure, None
    # uint16 / float is a float division, then truncated to uint32
    interval = int(_f32(heater_time / duty_cycle))
    long_ = heater_time == 1100
    if power == "High":
        command = 0x39 if long_ else 0x32
    elif power == "Med":
        command = 0x2F if long_ else 0x24
    else:
        command = 0x1E if long_ else 0x15
    return interval, measure, command


def test_sht4x_heater(generate_main: Callable[[str | Path], str]) -> None:
    main_cpp = generate_main("tests/component_tests/sht4x/test_sht4x.yaml")
    for id_, case in CASES.items():
        match = re.search(rf"new\({id_}\) sht4x::SHT4XComponent\(([^)]*)\)", main_cpp)
        assert match, id_
        interval, measure, command = (
            int(arg.strip(), 0) for arg in match.group(1).split(",")
        )
        ref_interval, ref_measure, ref_command = _reference(*case)
        assert (interval, measure) == (ref_interval, ref_measure), id_
        # The heater command is only used when the heater is on
        assert command == (0 if ref_command is None else ref_command), id_
