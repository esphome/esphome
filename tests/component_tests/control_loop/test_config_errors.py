"""Invalid control_loop configurations are rejected with a message that names the problem, risky ones warned about."""

from pathlib import Path
import re

import pytest

from esphome.components import control_loop
from esphome.components.pid_loop import control_loop as pid_loop
from esphome.config import Config, read_config
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_SENSOR, CONF_UPDATE_INTERVAL
from esphome.core import CORE, ID
import esphome.final_validate as fv

HEADER = """\
esphome:
  name: control-loop-config-test
host:
output:
  - {platform: template, id: o1, type: float, write_action: []}
  - {platform: template, id: o2, type: float, write_action: []}
sensor:
  - {platform: template, id: s1, lambda: "return 1.0;"}
  - {platform: template, id: s30, lambda: "return 1.0;", update_interval: 30s}
  - {platform: template, id: s_never, lambda: "return 1.0;", update_interval: never}
  - {platform: template, id: s_action}
"""

# One PID loop on sensor s1 and output o1; the cases add or replace keys.
PID = [
    "platform: pid_loop",
    "sensor: s1",
    "setpoint: 1",
    "output_effect: raises",
    "failure_output: 0%",
    "output: o1",
    "kp: 1",
]


def _without(lines: list[str], *keys: str) -> list[str]:
    return [line for line in lines if line.split(":")[0] not in keys]


CASES: dict[str, tuple[list[list[str]], str]] = {
    # Hub
    "output missing": ([_without(PID, "output")], "'output' is a required option"),
    "failure_output missing": (
        [_without(PID, "failure_output")],
        "'failure_output' is a required option",
    ),
    "failure_output off": (
        [[*_without(PID, "failure_output"), "failure_output: off"]],
        "Expected a percentage such as 0% or 100%, or 'hold'",
    ),
    # YAML reads on/off as booleans; they must not pass as 100% and 0%.
    "min_output off": (
        [[*PID, "min_output: off"]],
        "Expected a percentage such as 0% or 100%",
    ),
    "max_output on": (
        [[*PID, "max_output: on"]],
        "Expected a percentage such as 0% or 100%",
    ),
    "initial_output on": (
        [[*PID, "initial_output: on"]],
        "Expected a percentage such as 0% or 100%",
    ),
    "output_effect unknown": (
        [[*_without(PID, "output_effect"), "output_effect: up"]],
        "Unknown value 'up'",
    ),
    "limits reversed": (
        [[*PID, "min_output: 80%", "max_output: 20%"]],
        "'min_output' must be less than 'max_output'",
    ),
    "limits equal": (
        [[*PID, "min_output: 50%", "max_output: 50%"]],
        "'min_output' must be less than 'max_output'",
    ),
    "negative output limit": (
        [[*PID, "min_output: -20%"]],
        "value must be at least 0",
    ),
    "setpoint infinite": (
        [[*_without(PID, "setpoint"), "setpoint: inf"]],
        "Expected a finite number, got inf",
    ),
    "update_interval never": (
        [[*PID, "update_interval: never"]],
        "Unknown value 'never'",
    ),
    "update_interval too long": (
        [[*PID, "update_interval: 2147483648ms"]],
        "Interval must be at most 2147483647ms (about 24.8 days)",
    ),
    "update_interval as the never value": (
        [[*PID, "update_interval: 4294967295ms"]],
        "Interval must be at most 2147483647ms (about 24.8 days)",
    ),
    "sensor_timeout too long": (
        [[*PID, "sensor_timeout: 25d"]],
        "Timeout must be at most 2147483647ms (about 24.8 days)",
    ),
    "two loops on one output": (
        [PID, [*PID, "id: loop2"]],
        "'o1' is also the 'output' of control_loop",
    ),
    # PID
    "ki and ti": ([[*PID, "ki: 0.1", "ti: 10s"]], "Use either 'ki' or 'ti', not both"),
    "kd and td": ([[*PID, "kd: 0.1", "td: 10s"]], "Use either 'kd' or 'td', not both"),
    "negative gain": (
        [[*_without(PID, "kp"), "kp: -1"]],
        "must be at least 0",
    ),
    "all gains zero": (
        [[*_without(PID, "kp"), "kp: 0"]],
        "At least one of the gains must be greater than 0",
    ),
    "ti without kp": (
        [[*_without(PID, "kp"), "kp: 0", "ti: 10s"]],
        "'ti' and 'td' are relative to 'kp' and need kp > 0",
    ),
    "ki from ti too large": (
        [[*_without(PID, "kp"), "kp: 1000000", "ti: 0.5s", "update_interval: 100ms"]],
        "ki = kp / ti and kd = kp * td must be at most 1e+06",
    ),
    "kd without kp and filter": (
        [[*_without(PID, "kp"), "kp: 0", "ki: 0.1", "kd: 1"]],
        "A derivative without a proportional part needs 'derivative_filter'",
    ),
    "update_interval too long for ti": (
        [[*PID, "update_interval: 10s", "ti: 20s"]],
        "'update_interval' must be at most 5s",
    ),
    "update_interval too long for ki": (
        [[*_without(PID, "kp"), "kp: 0.05", "ki: 0.5"]],
        "or 'kp: 0' with 'ki' for a purely integral controller",
    ),
    "derivative_filter without a derivative": (
        [[*PID, "derivative_filter: 5s"]],
        "'derivative_filter' needs 'kd' or 'td' greater than 0",
    ),
    "derivative_filter with td 0": (
        [[*PID, "td: 0s", "derivative_filter: 5s"]],
        "'derivative_filter' needs 'kd' or 'td' greater than 0",
    ),
    "ti shorter than four intervals of 1ms": (
        [[*PID, "update_interval: 1ms", "ti: 3ms"]],
        "The integral time ti = kp / ki (0.003s) must be at least 4ms",
    ),
    # Times in ns are not cut to whole microseconds (kp 1: ki = 1 / ti stays below the gain limit).
    "ti in ns too short": (
        [[*PID, "ti: 1500ns"]],
        "The integral time ti = kp / ki (1.5e-06s) must be at least 4ms",
    ),
    "sensor_timeout not whole milliseconds": (
        [[*PID, "sensor_timeout: 1500000ns"]],
        "Maximum precision is milliseconds",
    ),
    "update_interval not whole milliseconds": (
        [[*PID, "update_interval: 1500us"]],
        "Maximum precision is milliseconds",
    ),
}


def _read(tmp_path: Path, loops: list[list[str]]) -> bool:
    """Writes the configuration with these loops and reads it; True if it is valid."""
    return _config(tmp_path, loops) is not None


def _config(tmp_path: Path, loops: list[list[str]]) -> dict | None:
    """Writes the configuration with these loops and reads it; the validated configuration, or None."""
    text = HEADER + "control_loop:\n"
    for loop in loops:
        text += "".join(
            f"{'  - ' if i == 0 else '    '}{line}\n" for i, line in enumerate(loop)
        )
    path = tmp_path / "control_loop.yaml"
    path.write_text(text, encoding="utf-8")
    CORE.reset()  # a test may read more than once
    CORE.config_path = path
    return read_config({})


def test_valid_base(tmp_path: Path) -> None:
    """The loop the cases start from is valid, so each error comes from the change a case makes."""
    assert _read(tmp_path, [PID, [*_without(PID, "output"), "output: o2"]])


def test_update_interval_of_a_quarter_of_ti_is_valid(tmp_path: Path) -> None:
    """Exactly a quarter of ti passes; in float kp / ki is a little below 11 s here."""
    assert _read(
        tmp_path,
        [[*_without(PID, "kp"), "kp: 0.1", "ti: 11s", "update_interval: 2.75s"]],
    )


@pytest.mark.parametrize(("loops", "message"), CASES.values(), ids=CASES.keys())
def test_config_error(
    loops: list[list[str]],
    message: str,
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    assert not _read(tmp_path, loops)
    assert message in capsys.readouterr().out


@pytest.mark.parametrize(
    ("ti", "interval"), [("20s", "10s"), ("3.3333s", "1s"), ("4001ms", "1.5s")]
)
def test_suggested_update_interval_is_valid(
    ti: str, interval: str, tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """The update_interval the error suggests is whole milliseconds, rounded down, and passes the check."""
    loop = [*PID, f"ti: {ti}", f"update_interval: {interval}"]
    assert not _read(tmp_path, [loop])
    match = re.search(r"must be at most ([0-9.]+s) ", capsys.readouterr().out)
    assert match is not None
    assert _read(
        tmp_path, [[*_without(loop, "update_interval"), f"update_interval: {match[1]}"]]
    )


def test_update_interval_limit_on_a_grid() -> None:
    """For ti 1..600 s and some kp, with the validator called directly: a quarter of ti in whole milliseconds passes,
    one millisecond more is rejected with a suggestion that passes."""
    failed = []
    for kp in (0.01, 0.1, 0.3, 1.0, 3.0, 10.0):
        for ti in range(1, 601):
            for interval_ms, valid in ((ti * 250, True), (ti * 250 + 1, False)):
                config = {
                    pid_loop.CONF_KP: kp,
                    pid_loop.CONF_TI: cv.positive_time_period(f"{ti}s"),
                    CONF_UPDATE_INTERVAL: cv.positive_time_period_milliseconds(
                        f"{interval_ms}ms"
                    ),
                }
                try:
                    pid_loop._validate_pid(config)
                except cv.Invalid as error:
                    match = re.search(r"must be at most ([0-9.]+s) ", str(error))
                    config[CONF_UPDATE_INTERVAL] = cv.positive_time_period_milliseconds(
                        match[1]
                    )
                    try:
                        pid_loop._validate_pid(config)
                    except cv.Invalid:
                        failed.append((kp, ti, interval_ms, match[1]))
                    if valid:
                        failed.append((kp, ti, interval_ms, "rejected"))
                else:
                    if not valid:
                        failed.append((kp, ti, interval_ms, "accepted"))
    assert not failed, failed[:10]


def _loop(tmp_path: Path, *lines: str) -> dict:
    """The validated configuration of one PID loop with these lines added."""
    config = _config(tmp_path, [[*PID, *lines]])
    assert config is not None
    return config["control_loop"][0]


def test_times_in_nanoseconds(tmp_path: Path) -> None:
    """A time given in ns means the same as in s: none of it is dropped below a microsecond."""
    in_s = _loop(tmp_path, "ti: 10s", "td: 30s", "derivative_filter: 2s")
    in_ns = _loop(
        tmp_path,
        "ti: 10000000000ns",
        "td: 30000000000ns",
        "derivative_filter: 2000000000ns",
        "sensor_timeout: 5000000000ns",
        "update_interval: 2000000000ns",
    )
    assert pid_loop.gains(in_ns) == pytest.approx(pid_loop.gains(in_s))
    assert pid_loop.gains(in_ns)[2] == pytest.approx(30.0)
    assert pid_loop.seconds(in_ns["derivative_filter"]) == pytest.approx(2.0)
    assert in_ns["sensor_timeout"].total_milliseconds == 5000
    assert in_ns[CONF_UPDATE_INTERVAL].total_milliseconds == 2000


def _on_sensor(sensor: str, *lines: str) -> list[str]:
    return [*_without(PID, "sensor"), f"sensor: {sensor}", *lines]


@pytest.mark.parametrize(
    ("loop", "message"),
    [
        # s1 has the default interval of 60s.
        (_on_sensor("s1", "sensor_timeout: 60s"), "'sensor_timeout' 60s is not longer"),
        (_on_sensor("s30", "sensor_timeout: 1s"), "'sensor_timeout' 1s is not longer"),
        (_on_sensor("s1", "ti: 59s"), "less often than the integral time ti = 59s"),
        (_on_sensor("s1", "ki: 0.2"), "less often than the integral time ti = 5s"),
    ],
)
def test_warning_about_the_sensor_interval(
    loop: list[str], message: str, tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    assert _read(tmp_path, [loop])
    assert message in caplog.text


@pytest.mark.parametrize(
    "loop",
    [
        _on_sensor("s1", "sensor_timeout: 61s", "ti: 60s"),
        # kp / (kp / 60) is below 60 in float.
        [*_without(_on_sensor("s1", "ti: 60s"), "kp"), "kp: 0.022"],
        _on_sensor("s1"),
        # Without an interval of its own nothing is known; the default of a template sensor that actions publish is 60s.
        _on_sensor("s_never", "sensor_timeout: 1s", "ti: 5s"),
        _on_sensor("s_action", "sensor_timeout: 1s", "ti: 5s"),
    ],
)
def test_no_warning_about_the_sensor_interval(
    loop: list[str], tmp_path: Path, caplog: pytest.LogCaptureFixture
) -> None:
    assert _read(tmp_path, [loop])
    assert "control_loop (" not in caplog.text


def test_interval_of_a_chip_with_several_sensors() -> None:
    """The interval is in the platform's entry, one level above the sensor."""
    full = Config()
    full["sensor"] = [
        {
            CONF_UPDATE_INTERVAL: cv.positive_time_period_milliseconds("60s"),
            "temperature": {CONF_ID: ID("t1")},
        },
        {"temperature": {CONF_ID: ID("t2")}},
    ]
    for i in range(2):
        full.declare_ids.append(
            (ID(f"t{i + 1}"), ["sensor", i, "temperature", CONF_ID])
        )
    token = fv.full_config.set(full)
    try:
        assert control_loop.sensor_interval({CONF_SENSOR: ID("t1")}) == 60.0
        assert control_loop.sensor_interval({CONF_SENSOR: ID("t2")}) is None
    finally:
        fv.full_config.reset(token)
