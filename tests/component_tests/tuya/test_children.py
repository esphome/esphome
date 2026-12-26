"""Tests for the generated registration and dump of the Tuya child entities."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import is_registered, registered_components


def test_children_register_before_setup_and_dump_from_hub(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Children register in the generated setup code, after their datapoint setters and the hub's automations."""
    main_cpp = generate_main(component_config_path("children.yaml"))

    def at(text: str) -> int:
        assert text in main_cpp, text
        return main_cpp.index(text)

    hub_listener = max(
        at("tuya_hub->register_update_trigger(1,"),
        at("tuya_hub->register_update_trigger(2,"),
    )
    for var, setter in (
        ("tuya_sensor", "set_sensor_id(1)"),
        ("tuya_select", "set_select_id(42,"),
        ("tuya_binary_sensor", "set_sensor_id(5)"),
        ("tuya_text_sensor", "set_sensor_id(6)"),
        ("tuya_switch", "set_switch_id(7)"),
        ("tuya_water_heater", "set_current_temperature_id(9)"),
    ):
        register = at(f"{var}->register_listeners();")
        assert hub_listener < register
        assert at(f"{var}->{setter}") < register
        assert not is_registered(main_cpp, var)
        assert f"::{var}->dump_child_config();" in main_cpp
    assert "tuya_hub->set_dump_publisher(esphome__tuya_hub__dump_fn);" in main_cpp
    # The fan restores its state, so it stays a component
    assert "tuya_fan" in registered_components(main_cpp)
