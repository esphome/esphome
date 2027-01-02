"""Tests for the code generation of axp2101."""

from collections.abc import Callable
from pathlib import Path

from ..hub_function_helpers import (
    check_binary_decodes,
    check_publishers_set,
    check_text_decodes,
)

STATUS1 = 0
STATUS2 = 1

# Key: (register, field bits, field values that read as on), in publish order
BINARY_SENSORS = {
    "battery_present": (STATUS1, 0x08, frozenset({1})),
    "vbus_connected": (STATUS1, 0x20, frozenset({1})),
    "charging": (STATUS2, 0x60, frozenset({1})),
}

TEXT_SENSORS = {
    "charge_status": (
        STATUS2,
        0x07,
        (
            "Trickle Charge",
            "Pre-Charge",
            "Constant Current",
            "Constant Voltage",
            "Charge Done",
            "Not Charging",
            "Unknown",
            "Unknown",
        ),
    ),
}


def test_status_decodes(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("axp2101.yaml"))
    check_binary_decodes(main_cpp, "pmu_a", binary_sensors=BINARY_SENSORS)
    check_text_decodes(
        main_cpp,
        "pmu_a",
        table="axp2101::AXP2101ChargeStrings",
        text_sensors=TEXT_SENSORS,
    )


def test_only_configured_entities(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("axp2101.yaml"))
    check_publishers_set(main_cpp, ["pmu_a"], ["pmu_b"])
    assert "pmu_a->set_battery_level_sensor(sens_level);" in main_cpp
    assert "set_battery_voltage_sensor" not in main_cpp
