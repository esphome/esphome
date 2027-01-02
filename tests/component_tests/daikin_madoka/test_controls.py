"""Test the Madoka controls configuration."""

import pytest

from esphome.__main__ import generate_cpp_contents
from esphome.config import validate_config
from esphome.core import CORE

BASE = {"name": "Madoka", "ble_client_id": "controller"}


@pytest.mark.parametrize(
    ("domain", "key"),
    [
        ("number", "screen_brightness"),
        ("text_sensor", "command_status"),
        ("button", "dismiss_filter"),
        ("button", "reset_filter"),
        ("select", "cooling_speed"),
        ("climate", "sync_fan_speeds"),
        ("", ""),
    ],
)
def test_controls(domain: str, key: str) -> None:
    """Each control platform works without separate sensors or automatic synchronization."""
    climate_opts = {"sync_fan_speeds": True} if domain == "climate" else {}
    options = (
        {domain: [{"platform": "daikin_madoka", key: {"name": "My control"}}]}
        if domain and not climate_opts
        else {}
    )
    cfg = validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble_tracker": {},
            "esp32_ble": {"io_capability": "display_yes_no"},
            "ble_client": [{"id": "controller", "mac_address": "00:00:00:00:00:01"}],
            "climate": [{"platform": "daikin_madoka", **BASE, **climate_opts}],
            **options,
        },
        {},
    )
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    defines = {define.name for define in CORE.defines}
    assert ("USE_DAIKIN_MADOKA_CONTROLS" in defines) == bool(domain)
    assert ("->enable_fan_sync();" in CORE.cpp_main_section) == (domain == "climate")
    assert ("->enable_filter_readback();" in CORE.cpp_main_section) == (
        key == "dismiss_filter"
    )
