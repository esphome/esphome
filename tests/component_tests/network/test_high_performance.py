"""Tests for the ``network: enable_high_performance:`` lwip tier selection.

Ethernet drivers keep received frames in internal RAM, so an ethernet-only
build must keep lwip off the PSRAM tier even when PSRAM is guaranteed. An SPI
Ethernet chip also caps the window to what its receive buffer holds: the global
window on an ethernet-only build, its own connections' window next to wifi.
"""

from collections.abc import Callable
import logging
from pathlib import Path

import pytest

from esphome.components.esp32.const import KEY_ESP32, KEY_SRC_CMAKE
from esphome.components.ethernet import SPI_ETHERNET_TYPES, SPI_RX_BUFFER_SIZES
from esphome.components.network import (
    TCP_MSS_DEFAULT,
    TCP_WND_ETHERNET,
    TCP_WND_OPTIMIZED,
    TCP_WND_PSRAM,
    _cap_tcp_window,
    interface_tcp_window_limits,
    limit_tcp_window_to_receive_buffer,
    require_high_performance_networking,
    require_high_performance_wifi,
)
from esphome.core import CORE
from tests.component_tests.network import define_value, sdkconfig_option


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
        # dual builds with PSRAM keep wifi's window and mailboxes despite the W5500
        ("high_perf_wifi_ethernet_psram.yaml", False, 128000, 512, 512, True, 512),
        # without PSRAM too; the W5500 limits only its own connections (test_interface_tcp_window_limits)
        ("high_perf_wifi_ethernet_no_psram.yaml", False, 65534, 64, 64, None, 64),
        ("high_perf_ethernet_no_psram.yaml", False, 16384, 64, 32, None, None),
        # ethernet only with PSRAM guaranteed: the cell the guard exists for
        ("high_perf_ethernet_psram.yaml", False, 7200, 64, 32, None, None),
        # neither wifi nor ethernet (thread only) with PSRAM guaranteed: no wifi lets lwip use PSRAM
        ("high_perf_openthread_psram.yaml", False, 65534, 64, 64, None, None),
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


@pytest.mark.parametrize(
    ("fixture", "limits"),
    [
        # half the chip buffer, or all of it when the frames move to guaranteed PSRAM at boot
        (
            "high_perf_wifi_ethernet_psram.yaml",
            (5 * TCP_MSS_DEFAULT, 10 * TCP_MSS_DEFAULT),
        ),
        # lwip keeps only 4 out-of-order segments when PSRAM may be missing
        (
            "high_perf_wifi_ethernet_psram_optional.yaml",
            (5 * TCP_MSS_DEFAULT, 5 * TCP_MSS_DEFAULT),
        ),
        (
            "high_perf_wifi_ethernet_no_psram.yaml",
            (5 * TCP_MSS_DEFAULT, 5 * TCP_MSS_DEFAULT),
        ),
        # the global window is already capped
        ("high_perf_ethernet_no_psram.yaml", None),
        ("high_perf_wifi_psram.yaml", None),
    ],
)
def test_interface_tcp_window_limits(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    fixture: str,
    limits: tuple[int, int] | None,
) -> None:
    """Next to wifi the W5500 hooks lwIP to limit the window of its own connections."""
    generate_main(component_config_path(fixture))
    assert interface_tcp_window_limits() == limits
    hook_added = any(
        "ESP_IDF_LWIP_HOOK_FILENAME" in block
        for block in CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
    )
    assert hook_added is (limits is not None)


def test_interface_tcp_window_limit_defines(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The firmware gets both windows and picks one once it knows where the frames go."""
    generate_main(component_config_path("high_perf_wifi_ethernet_psram.yaml"))
    assert define_value("USE_ETHERNET_TCP_WINDOW_LIMIT") == str(5 * TCP_MSS_DEFAULT)
    assert define_value("USE_ETHERNET_TCP_WINDOW_LIMIT_PSRAM") == str(
        10 * TCP_MSS_DEFAULT
    )


def test_interface_tcp_window_limit_needs_native_esp_idf(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The PlatformIO build cannot add the lwIP hook, so it warns and keeps the full window."""
    generate_main(component_config_path("high_perf_wifi_ethernet_platformio.yaml"))
    assert define_value("USE_ETHERNET_TCP_WINDOW_LIMIT") is None
    assert not CORE.data[KEY_ESP32][KEY_SRC_CMAKE]
    assert "PlatformIO toolchain; fast senders may lose frames" in caplog.text
    assert sdkconfig_option("CONFIG_LWIP_TCP_WND_DEFAULT") == TCP_WND_OPTIMIZED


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
    ("chip", "segments", "psram_segments"),
    [
        ("W5500", 5, 10),
        ("DM9051", 4, 8),
        ("CH390", 4, 8),
        ("KSZ8851SNL", 4, 8),
        ("ENC28J60", 4, 4),
    ],
)
def test_window_fits_spi_chip_receive_buffer(
    chip: str, segments: int, psram_segments: int
) -> None:
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES[chip])
    assert _cap_tcp_window(TCP_WND_OPTIMIZED) == segments * TCP_MSS_DEFAULT
    assert _cap_tcp_window(TCP_WND_ETHERNET) == segments * TCP_MSS_DEFAULT
    assert _cap_tcp_window(TCP_WND_PSRAM, True) == psram_segments * TCP_MSS_DEFAULT


def test_smallest_receive_buffer_wins() -> None:
    assert _cap_tcp_window(TCP_WND_OPTIMIZED) == TCP_WND_OPTIMIZED
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES["ENC28J60"])
    limit_tcp_window_to_receive_buffer(SPI_RX_BUFFER_SIZES["W5500"])
    assert _cap_tcp_window(TCP_WND_OPTIMIZED) == 4 * TCP_MSS_DEFAULT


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
