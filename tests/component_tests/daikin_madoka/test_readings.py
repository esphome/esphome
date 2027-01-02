"""Test the Madoka readings configuration."""

import pytest

from esphome.__main__ import generate_cpp_contents
from esphome.config import validate_config
from esphome.core import CORE

BASE = {"name": "Madoka", "ble_client_id": "controller"}


@pytest.mark.parametrize(
    ("domain", "key"),
    [
        ("sensor", "display_contrast"),
        ("text_sensor", "last_fault"),
        ("binary_sensor", "error"),
        ("", ""),
    ],
)
def test_readings(domain: str, key: str) -> None:
    """Each platform works on its own and leaves a climate-only build unchanged."""
    climate_opts = {}
    options = (
        {domain: [{"platform": "daikin_madoka", key: {"name": "Reading"}}]}
        if domain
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
    assert ("USE_DAIKIN_MADOKA_READINGS" in defines) == bool(domain)
    if domain:
        assert f"->set_{key}_{domain}(" in CORE.cpp_main_section


def test_readings_belong_to_the_selected_controller() -> None:
    """A second room on the same ESP32 can use climate alone."""
    cfg = validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble_tracker": {},
            "esp32_ble": {"io_capability": "display_yes_no"},
            "ble_client": [
                {"id": "controller", "mac_address": "00:00:00:00:00:01"},
                {"id": "other", "mac_address": "00:00:00:00:00:02"},
            ],
            "climate": [
                {"platform": "daikin_madoka", "id": "first_room", **BASE},
                {
                    "platform": "daikin_madoka",
                    "id": "second_room",
                    "name": "Second Madoka",
                    "ble_client_id": "other",
                },
            ],
            "sensor": [
                {
                    "platform": "daikin_madoka",
                    "daikin_madoka_id": "second_room",
                    "room_temperature": {"name": "Temperature"},
                }
            ],
        },
        {},
    )
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    assert "second_room->set_room_temperature_sensor(" in CORE.cpp_main_section
    assert "second_room->enable_readings()" in CORE.cpp_main_section
    assert "first_room->enable_readings()" not in CORE.cpp_main_section
