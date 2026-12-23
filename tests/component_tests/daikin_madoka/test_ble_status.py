"""BLE status callback wiring for Daikin Madoka climate controllers."""

from esphome.__main__ import generate_cpp_contents
from esphome.config import validate_config
from esphome.core import CORE
from tests.component_tests.helpers import get_define_value


def test_shutdown_callback_without_polling() -> None:
    """Stack shutdown must reach Madoka even when no poll will run."""
    cfg = validate_config(
        {
            "esphome": {"name": "test-madoka"},
            "esp32": {"board": "esp32dev", "framework": {"type": "esp-idf"}},
            "esp32_ble": {"id": "radio", "io_capability": "display_yes_no"},
            "esp32_ble_tracker": {},
            "ble_client": [{"id": "controller", "mac_address": "00:00:00:00:00:01"}],
            "climate": [
                {
                    "platform": "daikin_madoka",
                    "id": "madoka",
                    "name": "Madoka",
                    "ble_client_id": "controller",
                    "update_interval": "never",
                }
            ],
        },
        {},
    )
    assert not cfg.errors
    CORE.config = cfg
    generate_cpp_contents(cfg)
    # One handler for the tracker, one for Madoka. A callback without a slot is dropped.
    assert get_define_value("ESPHOME_ESP32_BLE_BLE_STATUS_EVENT_HANDLER_COUNT") == "2"
    assert (
        "auto *h = madoka; radio->add_ble_status_event_callback("
        in CORE.cpp_main_section
    )
