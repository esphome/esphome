"""Tests for the ``network: enable_high_performance:`` lwip tier selection.

Ethernet drivers keep received frames in internal RAM, so an ethernet-only
build must keep lwip off the PSRAM tier even when PSRAM is guaranteed. An SPI
Ethernet chip also caps the window to what its receive buffer holds.
"""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.ethernet import SPI_ETHERNET_TYPES, SPI_RX_BUFFER_SIZES
from esphome.components.network import (
    TCP_MSS_DEFAULT,
    TCP_MSS_PSRAM,
    TCP_WND_ETHERNET,
    TCP_WND_OPTIMIZED,
    TCP_WND_PSRAM,
    _cap_tcp_window,
    limit_tcp_window_to_receive_buffer,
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
        # dual builds keep wifi's mailboxes, but the W5500 caps the window
        ("high_perf_wifi_ethernet_psram.yaml", 14360, 512, 512, True, 512),
        ("high_perf_ethernet_no_psram.yaml", 16384, 64, 32, None, None),
        # ethernet only with PSRAM guaranteed: the cell the guard exists for
        ("high_perf_ethernet_psram.yaml", 14400, 64, 32, None, None),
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
    # Request it the way sendspin does: the request sizes the wifi driver and also
    # lets lwip allocate from PSRAM, which the PSRAM tier needs.
    require_high_performance_networking()
    generate_main(component_config_path(fixture))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == window
    assert sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE") == tcp_mailbox
    assert sdkconfig_option("CONFIG_LWIP_TCPIP_RECVMBOX_SIZE") == tcpip_mailbox
    assert sdkconfig_option("CONFIG_LWIP_WND_SCALE") is window_scale
    # Wifi RX buffers really go to PSRAM, so the wifi tier is never downgraded
    assert sdkconfig_option("CONFIG_ESP_WIFI_DYNAMIC_RX_BUFFER_NUM") == wifi_rx_buffers


@pytest.mark.parametrize(
    ("fixture", "window", "tcp_mailbox", "window_scale", "ooseq_max"),
    [
        # Setting the lwip PSRAM option here would cost about 30KB of internal heap
        ("high_perf_wifi_ethernet_psram.yaml", 14400, 64, None, 12),
        # wifi: use_psram sets it anyway, so the PSRAM tier applies
        ("high_perf_wifi_ethernet_psram_use_psram.yaml", 14360, 512, True, None),
        # so does setting the option by hand under sdkconfig_options
        ("high_perf_wifi_ethernet_psram_sdkconfig.yaml", 14360, 512, True, None),
        # Wi-Fi only: the optimized tier, where ESP-IDF fell back to 5760 before
        ("high_perf_wifi_psram.yaml", 65534, 64, None, 12),
    ],
)
def test_config_key_alone_with_psram(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    window: int,
    tcp_mailbox: int,
    window_scale: bool | None,
    ooseq_max: int | None,
) -> None:
    """Without a component request, the PSRAM tier needs lwip to allocate from PSRAM."""
    generate_main(component_config_path(fixture))
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == window
    assert sdkconfig_option("CONFIG_LWIP_TCP_RECVMBOX_SIZE") == tcp_mailbox
    assert sdkconfig_option("CONFIG_LWIP_WND_SCALE") is window_scale
    assert sdkconfig_option("CONFIG_LWIP_TCP_OOSEQ_MAX_PBUFS") == ooseq_max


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


def test_every_spi_chip_has_a_receive_buffer_size() -> None:
    assert set(SPI_RX_BUFFER_SIZES) == SPI_ETHERNET_TYPES


@pytest.mark.parametrize(
    ("chip", "segments"),
    [("W5500", 10), ("DM9051", 8), ("CH390", 8), ("KSZ8851SNL", 8), ("ENC28J60", 4)],
)
def test_window_fits_spi_chip_receive_buffer(chip: str, segments: int) -> None:
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES[chip])
    assert _cap_tcp_window(TCP_WND_PSRAM, TCP_MSS_PSRAM) == segments * TCP_MSS_PSRAM
    assert (
        _cap_tcp_window(TCP_WND_OPTIMIZED, TCP_MSS_DEFAULT)
        == segments * TCP_MSS_DEFAULT
    )
    assert (
        _cap_tcp_window(TCP_WND_ETHERNET, TCP_MSS_DEFAULT) == segments * TCP_MSS_DEFAULT
    )


def test_smallest_receive_buffer_wins() -> None:
    assert _cap_tcp_window(TCP_WND_PSRAM, TCP_MSS_PSRAM) == TCP_WND_PSRAM
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES["ENC28J60"])
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES["W5500"])
    assert _cap_tcp_window(TCP_WND_PSRAM, TCP_MSS_PSRAM) == 4 * TCP_MSS_PSRAM
