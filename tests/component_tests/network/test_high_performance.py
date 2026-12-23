"""Tests for the ``network: enable_high_performance:`` lwip tier selection.

Ethernet drivers keep received frames in internal RAM, so an ethernet-only
build must keep lwip off the PSRAM tier even when PSRAM is guaranteed.
"""

from collections.abc import Callable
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
        "window",
        "tcp_mailbox",
        "tcpip_mailbox",
        "window_scale",
        "wifi_rx_buffers",
    ),
    [
        ("high_perf_wifi_psram.yaml", 512000, 512, 512, True, 512),
        ("high_perf_wifi_no_psram.yaml", 65534, 64, 64, None, 64),
        # dual builds keep wifi's sizes; the ethernet component moves frames to PSRAM
        ("high_perf_wifi_ethernet_psram.yaml", 512000, 512, 512, True, 512),
        ("high_perf_ethernet_no_psram.yaml", 16384, 64, 32, None, None),
        # ethernet only with PSRAM guaranteed: the cell the guard exists for
        ("high_perf_ethernet_psram.yaml", 16384, 64, 32, None, None),
    ],
)
def test_lwip_tier(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    window: int,
    tcp_mailbox: int,
    tcpip_mailbox: int,
    window_scale: bool | None,
    wifi_rx_buffers: int | None,
) -> None:
    generate_main(component_config_path(fixture))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == window
    assert sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE") == tcp_mailbox
    assert sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE") == tcpip_mailbox
    assert sdkconfig_option("CONFIG_LWIP_WND_SCALE") is window_scale
    # Wifi RX buffers really go to PSRAM, so the wifi tier is never downgraded
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") == wifi_rx_buffers
    # the PSRAM tier only takes effect when lwip may allocate from PSRAM
    if window_scale:
        assert sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP") is True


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


def test_config_key_off_keeps_wifi_defaults(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """With no component request, ``enable_high_performance: false`` changes nothing."""
    generate_main(component_config_path("high_perf_wifi_off.yaml"))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") is None
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") is None
    assert sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP") is None


def test_component_request_with_config_key_unset(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A component request alone, as sendspin makes it, gets the same PSRAM tier."""
    require_high_performance_networking()
    generate_main(component_config_path("high_perf_wifi_psram_request.yaml"))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == 512000
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") == 512
    assert sdkconfig_option("CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP") is True
