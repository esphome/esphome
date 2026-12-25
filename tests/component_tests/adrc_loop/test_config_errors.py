"""Invalid ADRC loop configurations are rejected, and settings with little margin are warned about."""

from collections.abc import Callable
import logging
import math
import re

import pytest

from esphome.components.adrc_loop import control_loop as adrc_loop
import esphome.config_validation as cv
from esphome.const import CONF_DELAY, CONF_ID, CONF_SENSOR, CONF_UPDATE_INTERVAL
from esphome.core import ID

# One ADRC loop on sensor s1 and output o1 (update_interval 1 s by default); the cases add or replace keys.
ADRC = [
    "platform: adrc_loop",
    "sensor: s1",
    "setpoint: 1",
    "output_effect: raises",
    "failure_output: 0%",
    "output: o1",
    "gain: 0.1",
    "response_time: 60s",
]


def _without(lines: list[str], *keys: str) -> list[str]:
    return [line for line in lines if line.split(":")[0] not in keys]


CASES: dict[str, tuple[list[str], str]] = {
    "gain zero": (
        [*_without(ADRC, "gain"), "gain: 0"],
        "value must be higher than 0.0",
    ),
    "response_time missing": (
        _without(ADRC, "response_time"),
        "'response_time' is a required option",
    ),
    "observer_factor too small": (
        [*ADRC, "observer_factor: 1.5"],
        "value must be at least 2",
    ),
    "update_interval too long": (
        [*ADRC, "update_interval: 11s"],
        "'update_interval' must be at most 10.5s for this 'response_time'",
    ),
    "delay below half an interval": (
        [*ADRC, "delay: 400ms"],
        "'delay' must be at least half an 'update_interval'",
    ),
    "delay too many intervals": (
        [*_without(ADRC, "response_time"), "response_time: 20000s", "delay: 1001s"],
        "'delay' may be at most 1000 times 'update_interval'",
    ),
    "response_time too short for any interval": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 5ms",
            "observer_factor: 10",
            "update_interval: 1ms",
        ],
        "'response_time' must be at least 0.015s for this 'update_interval'",
    ),
    # The last column of the dead time table: at most 0.156 * 100 s, two intervals.
    "delay too long at the longest interval": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 100s",
            "observer_factor: 10",
            "update_interval: 7s",
            "delay: 21s",
        ],
        "'response_time' must be at least",
    ),
    "response_time too short for delay": (
        [*ADRC, "delay: 30s"],
        "'response_time' must be at least",
    ),
}

WARNINGS: dict[str, tuple[list[str], str]] = {
    "update_interval long": (
        [*ADRC, "update_interval: 7s"],
        "'update_interval' 7s is long for 'response_time' 60s",
    ),
    "update_interval very short": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 1h",
            "update_interval: 10ms",
        ],
        "'update_interval' 0.01s is very short for 'response_time' 3600s",
    ),
    "response_time short for delay": (
        [*ADRC, "delay: 16s"],
        "'response_time' 60s is short for 'delay' 16s",
    ),
    "sensor slow": (
        [*_without(ADRC, "sensor"), "sensor: s16"],
        "otherwise at most 15s or a longer 'response_time' is recommended",
    ),
    "sensor slow for the observer": (
        [
            *_without(ADRC, "sensor", "response_time"),
            "sensor: s16",
            "response_time: 100s",
            "observer_factor: 10",
        ],
        "otherwise at most 10s or a longer 'response_time' is recommended",
    ),
    # With update_interval * wo = 0.3 the limit of the delay is 50 s, not 66 s.
    "sensor slow with delay and a long update_interval": (
        [
            *_without(ADRC, "sensor", "response_time"),
            "sensor: s16",
            "response_time: 200s",
            "update_interval: 15s",
            "delay: 45s",
        ],
        "otherwise at most 15s or a longer 'response_time' is recommended",
    ),
    # 60 s of delay and half of 16 s are above 0.33 * 200 s = 66 s, although 16 s is far below 200 s / 4.
    "sensor slow with delay": (
        [
            *_without(ADRC, "sensor", "response_time"),
            "sensor: s16",
            "response_time: 200s",
            "delay: 60s",
        ],
        "otherwise at most 12s or a longer 'response_time' is recommended",
    ),
}


def test_valid_base(read_loop: Callable[[list[str]], bool]) -> None:
    """The loop the cases start from is valid, also with a delay."""
    assert read_loop([*ADRC, "delay: 5s"])


def test_two_intervals_of_delay_fit_at_the_longest_interval(
    read_loop: Callable[[list[str]], bool],
) -> None:
    assert read_loop(
        [
            *_without(ADRC, "response_time"),
            "response_time: 100s",
            "observer_factor: 10",
            "update_interval: 7s",
            "delay: 14s",
        ]
    )


def test_delay_is_rounded_half_up(
    read_loop: Callable[[list[str]], bool], caplog: pytest.LogCaptureFixture
) -> None:
    """1.5 update intervals are 2 slots of the dead time buffer (in float 0.15 / 0.1 is a little below 1.5)."""
    caplog.set_level(logging.INFO)
    assert read_loop([*ADRC, "update_interval: 100ms", "delay: 150ms"])
    assert "'delay' 0.15s is rounded to 2 update intervals (0.2s)" in caplog.text


def test_delay_in_nanoseconds(
    read_loop: Callable[[list[str]], bool], caplog: pytest.LogCaptureFixture
) -> None:
    """A delay given in ns is the same as in ms: none of it is dropped below a microsecond."""
    caplog.set_level(logging.INFO)
    assert read_loop(
        [
            *_without(ADRC, "response_time"),
            "response_time: 6000000000ns",
            "update_interval: 100000000ns",
            "delay: 150000000ns",
        ]
    )
    assert "'delay' 0.15s is rounded to 2 update intervals (0.2s)" in caplog.text


@pytest.mark.parametrize(("loop", "message"), CASES.values(), ids=CASES.keys())
def test_config_error(
    loop: list[str],
    message: str,
    read_loop: Callable[[list[str]], bool],
    capsys: pytest.CaptureFixture[str],
) -> None:
    assert not read_loop(loop)
    assert message in capsys.readouterr().out


@pytest.mark.parametrize(("loop", "message"), WARNINGS.values(), ids=WARNINGS.keys())
def test_config_warning(
    loop: list[str],
    message: str,
    read_loop: Callable[[list[str]], bool],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Settings that work, but with little margin, are accepted with a warning."""
    assert read_loop(loop)
    assert message in caplog.text


@pytest.mark.parametrize("sensor", ["s_fast", "s15", "s1", "s_action"])
def test_no_warning_about_the_sensor(
    sensor: str,
    read_loop: Callable[[list[str]], bool],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Fast enough, or no interval of its own: never (s1), or published by actions only (the default would be 60s)."""
    assert read_loop([*_without(ADRC, "sensor"), f"sensor: {sensor}"])
    assert "updates every" not in caplog.text


def test_no_warning_about_a_sensor_as_fast_as_the_loop(
    read_loop: Callable[[list[str]], bool], caplog: pytest.LogCaptureFixture
) -> None:
    """Close to the limit of the delay (50 s), the warning about response_time is enough."""
    assert read_loop(
        [
            *_without(ADRC, "sensor", "response_time"),
            "sensor: s15",
            "response_time: 200s",
            "update_interval: 15s",
            "delay: 45s",
        ]
    )
    assert "is short for 'delay' 45s" in caplog.text
    assert "updates every" not in caplog.text


def test_recommended_sensor_interval_is_accepted(
    caplog: pytest.LogCaptureFixture, monkeypatch: pytest.MonkeyPatch
) -> None:
    """2.007 * 1000 is a little above 2007 in float."""
    monkeypatch.setattr(adrc_loop.control_loop, "final_validate", lambda config: None)
    monkeypatch.setattr(adrc_loop.control_loop, "sensor_interval", lambda config: 2.007)
    adrc_loop._final_validate(
        {
            "update_interval": cv.positive_time_period_milliseconds("100ms"),
            "response_time": cv.positive_time_period("8028ms"),
            "observer_factor": 4.0,
        }
    )
    assert caplog.text == ""


def test_delay_limits_fall_with_a_longer_interval() -> None:
    for _, row in adrc_loop.MAX_DELAY_PER_RESPONSE:
        assert list(row) == sorted(row, reverse=True)


def test_interval_limit_is_the_one_tested_with_the_core() -> None:
    """The values of update_interval * wo in test_adrc.cpp (StableAtIntervalLimitWithGainTimesTwo)."""
    assert adrc_loop._interpolate(adrc_loop.MAX_H_WO, 2) == 0.68
    assert adrc_loop._interpolate(adrc_loop.MAX_H_WO, 4) == 0.7


# The same points as in test_adrc.cpp (StableAtDelayLimitWithGainTimesTwo), where the core must settle.
@pytest.mark.parametrize(
    ("factor", "h_wo", "slots"),
    [(2, 0.05, 15), (2, 0.3, 1), (4, 0.05, 26), (4, 0.3, 3), (4, 0.4, 1)]
    + [(10, 0.05, 56), (10, 0.3, 7), (10, 0.7, 2)],
)
def test_delay_limit_is_the_one_tested_with_the_core(
    factor: int, h_wo: float, slots: int
) -> None:
    """The largest delay in whole update intervals that the table allows."""
    limit = adrc_loop._delay_limit(factor, h_wo)
    assert math.floor(limit * factor / h_wo + 1e-9) == slots


# A value that an error or a warning suggests is itself valid: (loop, the key it is for, the text before the value).
# Times are whole milliseconds without an exponent, rounded down for an upper limit and up for a lower one.
SUGGESTED: dict[str, tuple[list[str], str, str]] = {
    "update_interval, observer_factor 10": (
        [
            *_without(ADRC, "response_time"),
            "observer_factor: 10",
            "response_time: 91.495s",
            "update_interval: 13.477s",
        ],
        "update_interval",
        "at most ",
    ),
    "response_time of 1000s or more": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 1000s",
            "update_interval: 60s",
            "delay: 600s",
        ],
        "response_time",
        "at least ",
    ),
    "response_time, observer_factor 7": (
        [*ADRC, "update_interval: 2s", "observer_factor: 7", "delay: 30s"],
        "response_time",
        "at least ",
    ),
    # 0.7 * 100 / 4 = 17.5s; in float 17.5 * 0.04 is a little above 0.7.
    "update_interval, smooth": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 100s",
            "update_interval: 20s",
        ],
        "update_interval",
        "at most ",
    ),
    # No interval is short enough: a longer response_time.
    "response_time for an interval of 1ms": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 5ms",
            "observer_factor: 10",
            "update_interval: 1ms",
        ],
        "response_time",
        "at least ",
    ),
}
RECOMMENDED: dict[str, tuple[list[str], str, str]] = {
    "update_interval": ([*ADRC, "update_interval: 7s"], "update_interval", "at most "),
    # 0.4 * 83 / 4 = 8.3s; in float 8.3 * 4 / 83 is a little above 0.4.
    "update_interval, smooth": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 83s",
            "update_interval: 10s",
        ],
        "update_interval",
        "at most ",
    ),
    "update_interval, very short": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 1h",
            "update_interval: 10ms",
        ],
        "update_interval",
        "at least ",
    ),
    "response_time": (
        [*ADRC, "observer_factor: 7", "delay: 13.477s"],
        "response_time",
        "at least ",
    ),
    # Even 1ms is long: a longer response_time is recommended, not the interval that is set.
    "response_time for an interval of 1ms": (
        [
            *_without(ADRC, "response_time"),
            "response_time: 8ms",
            "update_interval: 1ms",
        ],
        "response_time",
        "of at least ",
    ),
}
VALUE = r"([0-9.]+s)"


def _replace(loop: list[str], key: str, value: str) -> list[str]:
    return [*_without(loop, key), f"{key}: {value}"]


@pytest.mark.parametrize(
    ("loop", "key", "before"), SUGGESTED.values(), ids=SUGGESTED.keys()
)
def test_suggested_value_is_valid(
    loop: list[str],
    key: str,
    before: str,
    read_loop: Callable[[list[str]], bool],
    capsys: pytest.CaptureFixture[str],
) -> None:
    assert not read_loop(loop)
    match = re.search(re.escape(before) + VALUE, capsys.readouterr().out)
    assert match is not None
    assert read_loop(_replace(loop, key, match[1]))


@pytest.mark.parametrize(
    ("loop", "key", "before"), RECOMMENDED.values(), ids=RECOMMENDED.keys()
)
def test_recommended_value_ends_the_warning(
    loop: list[str],
    key: str,
    before: str,
    read_loop: Callable[[list[str]], bool],
    caplog: pytest.LogCaptureFixture,
) -> None:
    assert read_loop(loop)
    match = re.search(re.escape(before) + VALUE + " is recommended", caplog.text)
    assert match is not None
    caplog.clear()
    assert read_loop(_replace(loop, key, match[1]))
    assert "is recommended" not in caplog.text


# The same over a grid of smooth values, with the validator called directly (reading a configuration per case would
# take minutes). Each limit is compared in whole milliseconds, as its suggestion, so float error cannot make a
# suggestion fail its own check.
def _config(
    response: str, factor: float, interval: str, delay: str | None = None
) -> dict:
    config = {
        CONF_ID: ID("loop", is_manual=True),
        CONF_SENSOR: "s1",
        adrc_loop.CONF_RESPONSE_TIME: cv.positive_time_period(response),
        adrc_loop.CONF_OBSERVER_FACTOR: factor,
        CONF_UPDATE_INTERVAL: cv.positive_time_period_milliseconds(interval),
    }
    if delay is not None:
        config[CONF_DELAY] = cv.positive_time_period(delay)
    return config


def _suggestion(
    config: dict, key: str, before: str, warning: str, caplog: pytest.LogCaptureFixture
) -> tuple[str, bool] | None:
    """The value the error or the warning about key suggests and whether it was an error; None if there is neither."""
    caplog.clear()
    try:
        adrc_loop._validate_adrc(config)
    except cv.Invalid as error:
        match = re.search(re.escape(f"'{key}' must be {before}") + VALUE, str(error))
        assert match is not None, str(error)
        return match[1], True
    if warning not in caplog.text:
        return None
    match = re.search(re.escape(before) + VALUE + " is recommended", caplog.text)
    assert match is not None, caplog.text
    return match[1], False


def _passes(
    config: dict, error: bool, warning: str, caplog: pytest.LogCaptureFixture
) -> bool:
    """The suggestion for an error passes the check; the one for a warning also ends the warning."""
    caplog.clear()
    try:
        adrc_loop._validate_adrc(config)
    except cv.Invalid:
        return False
    return error or warning not in caplog.text


# What an interval error or warning suggests: the key and its value; below 1ms a longer response_time.
INTERVAL_SUGGESTION = re.compile(
    r"'(update_interval)' must be at most ([0-9.]+s)|'(response_time)' must be at least ([0-9.]+s)"
    r"|at most ([0-9.]+s) is recommended|'(response_time)' of at least ([0-9.]+s) is recommended"
)


def _interval_suggestion(
    config: dict, caplog: pytest.LogCaptureFixture
) -> tuple[str, str, bool] | None:
    """Key and value an interval error or warning suggests and whether it was an error; None if there is neither."""
    caplog.clear()
    try:
        adrc_loop._validate_adrc(config)
    except cv.Invalid as error:
        match = INTERVAL_SUGGESTION.search(str(error))
        assert match is not None, str(error)
        return (match[1] or match[3]), (match[2] or match[4]), True
    if "is long for" not in caplog.text:
        return None
    match = INTERVAL_SUGGESTION.search(caplog.text)
    assert match is not None and (match[5] or match[6]), caplog.text
    if match[5]:
        return CONF_UPDATE_INTERVAL, match[5], False
    return match[6], match[7], False


def test_interval_suggestions_on_a_grid(caplog: pytest.LogCaptureFixture) -> None:
    """For response_time 5ms..995ms and 1..600 s and observer_factor 2..10, intervals around both limits: every
    suggested value passes, every recommended one ends the warning (below 1ms of interval that is a longer
    response_time)."""
    responses = [f"{ms}ms" for ms in range(5, 1000, 5)] + [
        f"{s}s" for s in range(1, 601)
    ]
    failed = []
    for response in responses:
        response_s = cv.positive_time_period(response).total_microseconds / 1e6
        for factor in range(2, 11):
            intervals = {"1ms"}
            for limit in (
                adrc_loop._interpolate(adrc_loop.MAX_H_WO, factor),
                adrc_loop.WARN_H_WO,
            ):
                value = limit * response_s / factor
                for x in (math.floor(value), math.ceil(value), round(value, 1)):
                    if x > 0:
                        intervals.add(f"{x}s")
            for interval in intervals:
                config = _config(response, factor, interval)
                found = _interval_suggestion(config, caplog)
                if found is None:
                    continue
                key, value, error = found
                parse = (
                    cv.positive_time_period_milliseconds
                    if key == CONF_UPDATE_INTERVAL
                    else cv.positive_time_period
                )
                if not _passes(
                    {**config, key: parse(value)}, error, "is long for", caplog
                ):
                    failed.append((response, factor, interval, key, value))
    assert not failed, failed[:10]


def test_response_time_suggestions_on_a_grid(caplog: pytest.LogCaptureFixture) -> None:
    """For response_time 10..600 s, observer_factor 2..10 and delays of 10..30 % of it: every suggested response_time
    passes, every recommended one ends the warning."""
    failed = []
    for response in range(10, 601, 10):
        for factor in range(2, 11):
            for share in (0.1, 0.15, 0.2, 0.25, 0.3):
                delay = f"{round(share * response)}s"
                config = _config(f"{response}s", factor, f"{response * 10}ms", delay)
                found = _suggestion(
                    config,
                    adrc_loop.CONF_RESPONSE_TIME,
                    "at least ",
                    "is short for",
                    caplog,
                )
                if found is None:
                    continue
                value, error = found
                again = {
                    **config,
                    adrc_loop.CONF_RESPONSE_TIME: cv.positive_time_period(value),
                }
                if not _passes(again, error, "is short for", caplog):
                    failed.append((response, factor, delay, value))
    assert not failed, failed[:10]
