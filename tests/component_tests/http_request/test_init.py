"""Tests for the http_request watchdog timeout default."""

from collections.abc import Callable
from pathlib import Path
import re

import pytest

from esphome.components import http_request
from esphome.config import read_config
from esphome.const import CONF_WATCHDOG_TIMEOUT
from esphome.core import CORE, TimePeriodMilliseconds


@pytest.mark.parametrize(
    ("yaml_file", "expected_ms"),
    [
        # stock 4.5s timeout: 3 x 4.5s plus 1s margin
        ("test_esp32_stock.yaml", 14500),
        # 3 x 10s plus 1s margin
        ("test_esp32_default.yaml", 31000),
        # esp32.watchdog_timeout: 60s is wider than the derived value and wins
        ("test_esp32_platform_wider.yaml", 60000),
        # a CONFIG_ESP_TASK_WDT_TIMEOUT_S override is the watchdog the firmware gets
        ("test_esp32_sdkconfig_override.yaml", 30000),
        # explicit value is kept as is
        ("test_esp32_explicit.yaml", 20000),
        # LibreTiny: stock 4.5s timeout, 3 x 4.5s plus 1s margin, 15s for DNS and 10s for a stalled send
        ("test_bk72xx_stock.yaml", 39500),
        # LibreTiny: a short timeout still covers the DNS and send worst cases
        ("test_rtl87xx_short.yaml", 32000),
        ("test_ln882x_explicit.yaml", 30000),
        # BK72xx and LN882x: the longest timeout, 3 x 13178ms plus 26s fits in 65535ms
        ("test_bk72xx_max_timeout.yaml", 65534),
        ("test_ln882x_max_timeout.yaml", 65534),
    ],
)
def test_watchdog_timeout_default(
    component_config_path: Callable[[str], Path], yaml_file: str, expected_ms: int
) -> None:
    CORE.config_path = component_config_path(yaml_file)
    config = read_config({})
    assert config["http_request"][CONF_WATCHDOG_TIMEOUT] == TimePeriodMilliseconds(
        milliseconds=expected_ms
    )


@pytest.mark.parametrize(
    "yaml_file",
    [
        "test_esp8266.yaml",
        "test_rp2040.yaml",
        # esp32.watchdog_timeout: 0s disables the task watchdog
        "test_esp32_platform_disabled.yaml",
    ],
)
def test_other_platforms_leave_watchdog_unset(
    component_config_path: Callable[[str], Path], yaml_file: str
) -> None:
    CORE.config_path = component_config_path(yaml_file)
    config = read_config({})
    assert CONF_WATCHDOG_TIMEOUT not in config["http_request"]


def test_explicit_watchdog_rejected_when_platform_disabled(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
) -> None:
    CORE.config_path = component_config_path(
        "test_esp32_platform_disabled_explicit.yaml"
    )
    assert read_config({}) is None
    assert "Cannot be set when esp32.watchdog_timeout is 0s" in capsys.readouterr().out


@pytest.mark.parametrize(
    ("yaml_file", "message"),
    [
        ("test_bk72xx_explicit_too_long.yaml", "Must be at most 65535ms on bk72xx"),
        # the watchdog could not cover 3 x 30s plus 26s
        ("test_bk72xx_long_timeout.yaml", "Must be at most 13178ms on bk72xx"),
        ("test_ln882x_long_timeout.yaml", "Must be at most 13178ms on ln882x"),
        (
            "test_bk72xx_action_timeout_too_long.yaml",
            "Must be at most 13178ms on bk72xx",
        ),
    ],
)
def test_rejected_above_libretiny_watchdog_limit(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    yaml_file: str,
    message: str,
) -> None:
    CORE.config_path = component_config_path(yaml_file)
    assert read_config({}) is None
    assert message in capsys.readouterr().out


def test_lambda_timeout_cap_matches_config_limit() -> None:
    """The C++ cap on a lambda timeout uses the same numbers as the config check."""
    components = Path(http_request.__file__).parent.parent
    hal = (components / "libretiny" / "hal.h").read_text()
    source = (components / "http_request" / "http_request_arduino.cpp").read_text()
    wdt_max_ms = int(re.search(r"WDT_MAX_MS = (0x[0-9A-Fa-f]+|\d+);", hal)[1], 0)
    dns_ms = int(re.search(r"DNS_WORST_CASE_MS = (\d+);", source)[1])
    write_ms = int(re.search(r"WRITE_WORST_CASE_MS = (\d+);", source)[1])
    margin_ms, multiplier = map(
        int,
        re.search(
            r"MAX_TIMEOUT_MS =\s*\(libretiny::WDT_MAX_MS - (\d+) - DNS_WORST_CASE_MS"
            r" - WRITE_WORST_CASE_MS\) / (\d+);",
            source,
        ).groups(),
    )
    assert wdt_max_ms == http_request.LIBRETINY_WDT_MAX_MS
    assert dns_ms == http_request.LIBRETINY_DNS_WORST_CASE_MS
    assert write_ms == http_request.LIBRETINY_WRITE_WORST_CASE_MS
    assert margin_ms == http_request.WATCHDOG_TIMEOUT_MARGIN_MS
    assert multiplier == http_request.WATCHDOG_TIMEOUT_MULTIPLIER
    assert (wdt_max_ms - margin_ms - dns_ms - write_ms) // multiplier == (
        http_request.LIBRETINY_MAX_TIMEOUT_MS
    )
