"""Operating hours are configured independently for each climate controller."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.daikin_madoka.sensor import CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA
import esphome.config_validation as cv
from esphome.const import PlatformFramework
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable


@pytest.mark.parametrize(
    ("options", "error"),
    [
        ({"request_operating_hours": True}, "Must contain at least one"),
        ({"hours_start_delay": "1s", "fan_hours": {"name": "Fan"}}, "requires"),
        (
            {
                "request_operating_hours": True,
                "hours_start_delay": "0ms",
                "indoor_hours": {"name": "Run"},
            },
            "at least",
        ),
        (
            {
                "request_operating_hours": True,
                "hours_start_delay": "301s",
                "power_hours": {"name": "Power"},
            },
            "at most",
        ),
    ],
)
def test_invalid_options(options: ConfigType, error: str) -> None:
    """Reject missing sensors and delays that would be ignored or outside the range."""
    with pytest.raises(cv.Invalid, match=error):
        CONFIG_SCHEMA(options)


def test_duplicate_entry(set_core_config: SetCoreConfigCallable) -> None:
    """Each climate controller owns one set of counter pointers and access timers."""
    entry = {"platform": "daikin_madoka", "daikin_madoka_id": "first"}
    set_core_config(
        PlatformFramework.ESP32_IDF, full_config={"sensor": [entry, dict(entry)]}
    )
    with pytest.raises(cv.Invalid, match="Only one daikin_madoka sensor entry"):
        FINAL_VALIDATE_SCHEMA(entry)


def test_access_is_per_controller(
    generate_main: Callable[[Path], str], tmp_path: Path
) -> None:
    """One controller requesting access must not enable writes on its neighbour."""
    path = tmp_path / "hours.yaml"
    path.write_text(
        """esphome:
  name: test
esp32:
  variant: esp32
  framework:
    type: esp-idf
esp32_ble:
  io_capability: display_yes_no
esp32_ble_tracker:
ble_client:
  - {id: first_client, mac_address: '01:23:45:AB:CD:EF'}
  - {id: second_client, mac_address: '11:23:45:AB:CD:EF'}
climate:
  - {platform: daikin_madoka, id: first, ble_client_id: first_client, name: First}
  - {platform: daikin_madoka, id: second, ble_client_id: second_client, name: Second}
sensor:
  - platform: daikin_madoka
    daikin_madoka_id: first
    fan_hours: {name: Fan}
  - platform: daikin_madoka
    daikin_madoka_id: second
    power_hours: {name: Power}
    request_operating_hours: true
    hours_start_delay: 5min
""",
        encoding="utf-8",
    )
    main = generate_main(path)
    assert "first->set_fan_hours_sensor(" in main
    assert "second->set_power_hours_sensor(" in main
    assert "first->enable_hour_request()" not in main
    assert "second->enable_hour_request()" in main
    assert "second->set_hours_start_delay(300000)" in main
