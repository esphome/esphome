"""Tests for the ``network: enable_high_performance:`` lwip tier selection.

Ethernet drivers keep received frames in internal RAM, so an ethernet-only
build must keep lwip off the PSRAM tier even when PSRAM is guaranteed.
"""

from collections.abc import Callable
import logging
from pathlib import Path

import pytest

from esphome.components.network import (
    require_high_performance_networking,
    require_high_performance_wifi,
)
from tests.component_tests.network import sdkconfig_option


@pytest.mark.parametrize(
    (
        "fixture",
        "component_request",
        "window",
        "tcp_mailbox",
        "tcpip_mailbox",
        "window_scale",
        "wifi_rx_buffers",
    ),
    [
        # the config key alone
        ("high_perf_wifi_psram.yaml", False, 128000, 512, 512, True, 512),
        ("high_perf_wifi_no_psram.yaml", False, 65534, 64, 64, None, 64),
        # dual builds keep wifi's sizes; the ethernet component moves frames to PSRAM
        ("high_perf_wifi_ethernet_psram.yaml", False, 128000, 512, 512, True, 512),
        ("high_perf_ethernet_no_psram.yaml", False, 16384, 64, 32, None, None),
        # ethernet only with PSRAM guaranteed: the cell the guard exists for
        ("high_perf_ethernet_psram.yaml", False, 16384, 64, 32, None, None),
        # a component request alone, as sendspin makes it
        ("high_perf_wifi_psram_request.yaml", True, 128000, 512, 512, True, 512),
        # `false` with nothing requesting it changes nothing
        ("high_perf_wifi_off.yaml", False, None, None, None, None, None),
        # `false` overrides a component's lwip request; its WiFi request stays
        ("high_perf_wifi_off.yaml", True, None, None, None, None, 512),
    ],
)
def test_lwip_tier(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    component_request: bool,
    window: int | None,
    tcp_mailbox: int | None,
    tcpip_mailbox: int | None,
    window_scale: bool | None,
    wifi_rx_buffers: int | None,
) -> None:
    if component_request:
        require_high_performance_networking()
    generate_main(component_config_path(fixture))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == window
    assert sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE") == tcp_mailbox
    assert sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE") == tcpip_mailbox
    assert sdkconfig_option("CONFIG_LWIP_WND_SCALE") is window_scale
    # Wifi RX buffers really go to PSRAM, so the wifi tier is never downgraded
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") == wifi_rx_buffers
    # the wifi tier lets lwip allocate from PSRAM, which the 128000 window needs
    assert sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP") is (
        True if wifi_rx_buffers else None
    )


def test_wifi_only_request_leaves_lwip_alone(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A WiFi-only request sizes the driver buffers but not the TCP windows."""
    require_high_performance_wifi()
    generate_main(component_config_path("high_perf_wifi_only.yaml"))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") is None
    assert sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE") == 64
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") == 64


@pytest.mark.parametrize(
    ("fixture", "cache_32kb"),
    [
        ("high_perf_wifi_psram.yaml", True),
        ("high_perf_ethernet_psram.yaml", True),
        # The bigger cache takes internal RAM, which is scarce without PSRAM
        ("high_perf_s3_no_psram.yaml", None),
        ("high_perf_esp32_psram.yaml", None),
        # `false` in the network configuration also turns this off
        ("high_perf_wifi_off.yaml", None),
        # A size set by the user wins
        ("high_perf_s3_cache_16kb.yaml", None),
    ],
)
def test_s3_instruction_cache(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
    fixture: str,
    cache_32kb: bool | None,
) -> None:
    require_high_performance_networking()
    with caplog.at_level(logging.INFO):
        generate_main(component_config_path(fixture))
    assert sdkconfig_option("CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB") is cache_32kb
    assert ("32KB instruction cache" in caplog.text) is bool(cache_32kb)
