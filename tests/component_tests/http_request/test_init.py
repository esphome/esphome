"""Tests for the http_request watchdog timeout default."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import http_request
from esphome.config import read_config
from esphome.const import CONF_WATCHDOG_TIMEOUT
from esphome.core import CORE, TimePeriodMilliseconds

from ..helpers import get_define_value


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


@pytest.mark.parametrize(
    ("yaml_file", "expected"),
    [
        # BK72xx and LN882x cap a lambda timeout at the limit the config check enforces
        ("test_bk72xx_stock.yaml", str(http_request.LIBRETINY_MAX_TIMEOUT_MS)),
        ("test_ln882x_explicit.yaml", str(http_request.LIBRETINY_MAX_TIMEOUT_MS)),
        # RTL87xx has no 16-bit watchdog limit
        ("test_rtl87xx_short.yaml", None),
        ("test_esp32_stock.yaml", None),
    ],
)
def test_lambda_timeout_cap_define(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    yaml_file: str,
    expected: str | None,
) -> None:
    generate_main(component_config_path(yaml_file))
    assert get_define_value("USE_HTTP_REQUEST_MAX_TIMEOUT_MS") == expected
