"""Each Wi-Fi state subscriber reserves one callback slot, so the lists are sized exactly."""

from collections.abc import Callable
from pathlib import Path

from esphome.core import CORE

from ..helpers import get_define_value


def test_every_subscriber_gets_a_slot(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    generate_main(component_config_path("listener_counts.yaml"))
    defines = {d.name for d in CORE.defines}
    # ssid, bssid, wifi_signal and the channel sensor follow connect state
    assert get_define_value("ESPHOME_WIFI_CONNECT_STATE_LISTENERS") == "4"
    # ip_address, dns_address and mDNS on ESP8266
    assert get_define_value("ESPHOME_WIFI_IP_STATE_LISTENERS") == "3"
    assert get_define_value("ESPHOME_WIFI_SCAN_RESULTS_LISTENERS") == "1"
    assert get_define_value("ESPHOME_WIFI_POWER_SAVE_LISTENERS") == "1"
    assert {
        "USE_WIFI_CONNECT_STATE_LISTENERS",
        "USE_WIFI_IP_STATE_LISTENERS",
        "USE_WIFI_SCAN_RESULTS_LISTENERS",
        "USE_WIFI_POWER_SAVE_LISTENERS",
    } <= defines
