"""Tests for ``network: check:``, the traffic check behind the default-route arbitration."""

from collections.abc import Callable
from pathlib import Path

import pytest
from voluptuous import Invalid

from esphome.components.network import CHECK_SCHEMA, MAX_CHECK_TARGETS
from esphome.components.socket import KEY_SOCKET_CONSUMERS_UDP
from esphome.config import load_config
import esphome.config_validation as cv
from esphome.core import CORE

CHECK_DEFINES = {"USE_NETWORK_UPLINK_CHECK", "NETWORK_UPLINK_CHECK_TARGETS"}


def _defines() -> dict[str, str]:
    return {define.name: str(define.value) for define in CORE.defines}


def test_check_emits_targets_and_settings(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("check_wifi_modem.yaml"))

    defines = _defines()
    assert defines.keys() >= CHECK_DEFINES
    # Host byte order, one entry per target in declared order
    assert defines["NETWORK_UPLINK_CHECK_TARGETS"] == "0x01010101, 0x08080808"
    # Defaults: 30 s interval, 2 s timeout, 3 failures, 2 successes
    assert "set_uplink_check(30000, 2000, 3, 2);" in main_cpp
    # The lowest-ranked connected interface is never probed, so one socket fewer than listed
    assert CORE.data[KEY_SOCKET_CONSUMERS_UDP]["network_check_raw_icmp"] == 1


def test_no_check_emits_nothing(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("priority_wifi_modem.yaml"))

    assert not CHECK_DEFINES & _defines().keys()
    assert "set_uplink_check(" not in main_cpp
    assert "network_check_raw_icmp" not in CORE.data.get(KEY_SOCKET_CONSUMERS_UDP, {})


def test_schema_applies_defaults() -> None:
    config = CHECK_SCHEMA({"targets": "1.1.1.1"})

    assert [str(target) for target in config["targets"]] == ["1.1.1.1"]
    assert config["interval"].total_milliseconds == 30000
    assert config["timeout"].total_milliseconds == 2000
    assert config["failures"] == 3
    assert config["successes"] == 2


@pytest.mark.parametrize(
    ("interval", "timeout"),
    [
        pytest.param("1s", "500ms", id="lower_bounds"),
        pytest.param("5s", "2s", id="short_interval"),
        pytest.param("1d", "2s", id="upper_bound"),
    ],
)
def test_schema_accepts_settings_within_bounds(interval: str, timeout: str) -> None:
    config = CHECK_SCHEMA(
        {"targets": "1.1.1.1", "interval": interval, "timeout": timeout}
    )

    assert (
        config["interval"].total_milliseconds
        == cv.positive_time_period_milliseconds(interval).total_milliseconds
    )
    assert (
        config["timeout"].total_milliseconds
        == cv.positive_time_period_milliseconds(timeout).total_milliseconds
    )


@pytest.mark.parametrize(
    ("config", "message"),
    [
        pytest.param(
            {"targets": "1.1.1.1", "interval": "999ms", "timeout": "500ms"},
            "at least",
            id="interval_below_minimum",
        ),
        pytest.param(
            {"targets": "1.1.1.1", "interval": "86401s"},
            "at most",
            id="interval_above_maximum",
        ),
        # Would wrap as 32-bit milliseconds to a far shorter interval
        pytest.param(
            {"targets": "1.1.1.1", "interval": "50d", "timeout": "49d"},
            "at most",
            id="interval_beyond_32_bit_milliseconds",
        ),
        pytest.param(
            {"targets": "1.1.1.1", "interval": "5s", "timeout": "499ms"},
            "at least",
            id="timeout_below_minimum",
        ),
        pytest.param(
            {"targets": "one.one.one.one"},
            "not a valid IPv4 address",
            id="host_name",
        ),
        pytest.param({"targets": "2606:4700::1111"}, "IPv4", id="ipv6_target"),
        pytest.param({"targets": []}, "length", id="no_target"),
        pytest.param(
            {"targets": [f"192.0.2.{i}" for i in range(MAX_CHECK_TARGETS + 1)]},
            "length",
            id="too_many_targets",
        ),
        pytest.param(
            {"targets": "1.1.1.1", "interval": "5s", "timeout": "5s"},
            "'timeout' must be shorter than 'interval'",
            id="timeout_not_shorter",
        ),
        pytest.param(
            {"targets": "1.1.1.1", "failures": 0}, "at least", id="zero_failures"
        ),
        pytest.param(
            {"targets": "1.1.1.1", "successes": 256}, "at most", id="many_successes"
        ),
    ],
)
def test_schema_rejects(config: dict, message: str) -> None:
    with pytest.raises(Invalid, match=message):
        CHECK_SCHEMA(config)


@pytest.mark.parametrize(
    ("config_file", "message"),
    [
        pytest.param(
            "check_single_interface_rejected.yaml",
            "'check' needs at least two interfaces",
            id="single_interface",
        ),
        pytest.param(
            "check_ipv4_disabled_rejected.yaml",
            "'check' sends ICMP echo requests over IPv4",
            id="ipv4_disabled",
        ),
        pytest.param(
            "check_rp2040_rejected.yaml",
            "only available on",
            id="not_esp32",
        ),
    ],
)
def test_config_rejects(
    component_config_path: Callable[[str], Path],
    config_file: str,
    message: str,
) -> None:
    CORE.config_path = component_config_path(config_file)
    res = load_config({})
    assert any(message in str(err) for err in res.errors), res.errors
