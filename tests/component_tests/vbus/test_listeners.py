"""Generated code of the sensor and binary sensor listeners."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE

HUBS = """
esphome:
  name: vbus-listeners-codegen
host:
uart:
  - id: uart_a
    baud_rate: 9600
    port: /dev/null
  - id: uart_b
    baud_rate: 9600
    port: /dev/zero
vbus:
  - id: hub_a
    uart_id: uart_a
  - id: hub_b
    uart_id: uart_b
"""


# The address each controller sends from and the payload offset of its sensor error flags.
@pytest.mark.parametrize(
    ("model", "source", "errors_offset"),
    [
        ("deltasol_bs_plus", 0x4221, 11),
        ("deltasol_bs_2009", 0x427B, 20),
        ("deltasol_bs2", 0x4278, 10),
        ("deltasol_c", 0x4212, 10),
        ("deltasol_cs2", 0x1121, 18),
        ("deltasol_cs4", 0x1122, 20),
        ("deltasol_cs_plus", 0x2211, 20),
    ],
)
def test_model_filter_and_error_offset(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    model: str,
    source: int,
    errors_offset: int,
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        f"""{HUBS}
sensor:
  - platform: vbus
    vbus_id: hub_a
    id: values
    model: {model}
    temperature_1:
      name: Temperature
binary_sensor:
  - platform: vbus
    vbus_id: hub_a
    id: flags
    model: {model}
    sensor1_error:
      id: error_1
      name: Error
"""
    )
    code = generate_main(path)
    for listener in ("values", "flags"):
        assert f"{listener}->set_command({0x0100});" in code
        assert f"{listener}->set_source({source});" in code
        assert f"{listener}->set_dest({0x0010});" in code
    # sensor1_error is the lowest bit of the error flags
    assert "vbus::DeltaSolBSensor::Field const " in code
    assert f"{{error_1, {errors_offset}, 1}}" in code


def test_custom_filter_sets_only_configured_values(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    path = tmp_path / "test.yaml"
    path.write_text(
        f"""{HUBS}
sensor:
  - platform: vbus
    vbus_id: hub_a
    id: values
    model: custom
    source: 0x1234
    sensors:
      - name: Value
        lambda: return x[0];
"""
    )
    code = generate_main(path)
    assert f"values->set_source({0x1234});" in code
    assert "values->set_command(" not in code
    assert "values->set_dest(" not in code


def test_listener_slots_fit_the_largest_hub(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """Each listener joins its own hub, and every hub gets room for the largest hub's list."""
    hubs = {"a1": "hub_a", "a2": "hub_a", "a3": "hub_a", "b1": "hub_b"}
    path = tmp_path / "test.yaml"
    path.write_text(
        HUBS
        + "sensor:\n"
        + "".join(
            f"  - platform: vbus\n    vbus_id: {hub}\n    id: {listener}\n"
            f"    model: deltasol_c\n    temperature_1:\n      name: {listener}\n"
            for listener, hub in hubs.items()
        )
    )
    code = generate_main(path)
    for listener, hub in hubs.items():
        assert f"{hub}->register_listener({listener});" in code
    assert code.count("->register_listener(") == len(hubs)
    assert "VBUS_LISTENER_COUNT=3" in {str(define) for define in CORE.defines}


def test_selected_fields_live_in_flash_in_model_order(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """A sparse model stores only selected fields, even if YAML reverses their order."""
    path = tmp_path / "test.yaml"
    path.write_text(
        HUBS
        + """
sensor:
  - platform: vbus
    vbus_id: hub_a
    id: values
    model: deltasol_cs_plus
    pump_speed_1: {id: pump, name: Pump}
    temperature_5: {id: t5, name: Temperature}
  - platform: vbus
    vbus_id: hub_a
    id: empty
    model: deltasol_c
"""
    )
    code = generate_main(path)
    # A model with no entities still participates in filtering and logging.
    assert "hub_a->register_listener(empty);" in code
    marker = "vbus::DeltaSolSensor::Field const "
    assert code.count(marker) == 1
    table = code.split(marker, 1)[1].split(";", 1)[0]
    assert "[] PROGMEM = " in table
    assert table.count("{") == 3  # one array with exactly two entries
    t5 = "{t5, 36, vbus::SensorFormat::SENSOR_FORMAT_I16_TENTHS}"
    pump = "{pump, 8, vbus::SensorFormat::SENSOR_FORMAT_U8}"
    assert table.index(t5) < table.index(pump)
