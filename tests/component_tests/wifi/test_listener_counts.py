"""Each Wi-Fi state subscriber reserves one callback slot, so the lists are sized exactly."""

from collections.abc import Callable
from pathlib import Path
from types import ModuleType

import pytest

from esphome.components import wifi
from esphome.core import CORE

from ..helpers import get_define_value


def test_every_subscriber_gets_a_slot(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("listener_counts.yaml"))
    defines = {d.name for d in CORE.defines}
    # ssid, bssid, wifi_signal and the channel sensor follow connect state
    assert get_define_value("ESPHOME_WIFI_CONNECT_STATE_LISTENERS") == "4"
    # ip_address and dns_address; mDNS on ESP8266 follows the netif callback instead
    assert get_define_value("ESPHOME_WIFI_IP_STATE_LISTENERS") == "2"
    assert get_define_value("ESPHOME_WIFI_SCAN_RESULTS_LISTENERS") == "1"
    assert get_define_value("ESPHOME_WIFI_POWER_SAVE_LISTENERS") == "1"
    assert {
        "USE_WIFI_CONNECT_STATE_LISTENERS",
        "USE_WIFI_IP_STATE_LISTENERS",
        "USE_WIFI_SCAN_RESULTS_LISTENERS",
        "USE_WIFI_POWER_SAVE_LISTENERS",
    } <= defines
    # The first scan starts before wifi_info registers, so code generation asks for full scans;
    # wifi_info publishes from the callback, so nothing keeps the results after connecting
    assert "set_full_scan_results(true)" in main_cpp
    assert "set_keep_scan_results" not in main_cpp


@pytest.mark.parametrize(
    ("module", "old", "define"),
    [
        (wifi, "request_wifi_ip_state_listener", "ESPHOME_WIFI_IP_STATE_LISTENERS"),
        (
            wifi,
            "request_wifi_scan_results_listener",
            "ESPHOME_WIFI_SCAN_RESULTS_LISTENERS",
        ),
        (
            wifi,
            "request_wifi_connect_state_listener",
            "ESPHOME_WIFI_CONNECT_STATE_LISTENERS",
        ),
        (wifi, "request_wifi_power_save_listener", "ESPHOME_WIFI_POWER_SAVE_LISTENERS"),
    ],
)
def test_deprecated_prefixed_names_still_reserve_a_slot(
    module: ModuleType, old: str, define: str, caplog: pytest.LogCaptureFixture
) -> None:
    getattr(module, old)()
    CORE.flush_tasks()
    assert get_define_value(define) == "1"
    assert f"{old}() is deprecated" in caplog.text
