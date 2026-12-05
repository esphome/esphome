"""Tests for when an entity's preference is compiled in (USE_<ENTITY>_PREFERENCES)."""

from collections.abc import Callable

import pytest
from _pytest.mark import ParameterSet

BINARY_OUTPUT = (
    "output:\n"
    "  - platform: template\n"
    "    id: o\n"
    "    type: binary\n"
    "    write_action: []\n"
)

# Entity YAML ending where the restore_mode line goes
ENTITIES = {
    "alarm_control_panel": (
        "alarm_control_panel:\n"
        "  - platform: template\n"
        "    name: x\n"
        "    codes: ['1234']\n"
    ),
    "climate": (
        "climate:\n"
        "  - platform: template\n"
        "    name: x\n"
        "    optimistic: true\n"
        "    supported_modes: ['OFF', HEAT]\n"
    ),
    "cover": (
        "cover:\n"
        "  - platform: template\n"
        "    id: x\n"
        "    name: x\n"
        "    optimistic: true\n"
    ),
    "fan": (
        BINARY_OUTPUT + "fan:\n  - platform: binary\n    name: x\n    output: o\n"
    ),
    "light": (
        BINARY_OUTPUT + "light:\n  - platform: binary\n    name: x\n    output: o\n"
    ),
    "valve": (
        "valve:\n"
        "  - platform: template\n"
        "    id: x\n"
        "    name: x\n"
        "    optimistic: true\n"
    ),
    "water_heater": (
        "water_heater:\n"
        "  - platform: template\n"
        "    id: x\n"
        "    name: x\n"
        "    optimistic: true\n"
    ),
}

THERMOSTAT = (
    "sensor:\n"
    "  - platform: template\n"
    "    id: s\n"
    "    lambda: return 21;\n"
    "climate:\n"
    "  - platform: thermostat\n"
    "    name: t\n"
    "    sensor: s\n"
    "    idle_action: []\n"
    "    heat_action: []\n"
    "    min_idle_time: 30s\n"
    "    min_heating_off_time: 300s\n"
    "    min_heating_run_time: 300s\n"
    "    preset:\n"
    "      - name: Home\n"
    "        default_target_temperature_low: 18\n"
)


def restore_mode(entity: str, mode: str, expected: bool) -> ParameterSet:
    """One case of the entity's template config with the given restore_mode."""
    return pytest.param(
        entity,
        f"{ENTITIES[entity]}    restore_mode: {mode}\n",
        expected,
        id=f"{entity}-{mode.lower()}",
    )


@pytest.mark.parametrize(
    ("entity", "body", "expected"),
    [
        restore_mode("alarm_control_panel", "ALWAYS_DISARMED", False),
        restore_mode("alarm_control_panel", "RESTORE_DEFAULT_DISARMED", True),
        restore_mode("climate", "NO_RESTORE", False),
        restore_mode("climate", "RESTORE", True),
        restore_mode("cover", "NO_RESTORE", False),
        restore_mode("cover", "RESTORE", True),
        restore_mode("cover", "RESTORE_AND_CALL", True),
        # restore_state_() creates the fan preference for every mode, NO_RESTORE included
        restore_mode("fan", "NO_RESTORE", True),
        restore_mode("fan", "ALWAYS_OFF", True),
        restore_mode("fan", "RESTORE_DEFAULT_ON", True),
        restore_mode("light", "ALWAYS_OFF", False),
        restore_mode("light", "ALWAYS_ON", False),
        restore_mode("light", "RESTORE_DEFAULT_OFF", True),
        restore_mode("light", "RESTORE_AND_ON", True),
        restore_mode("valve", "NO_RESTORE", False),
        restore_mode("valve", "RESTORE", True),
        restore_mode("valve", "RESTORE_AND_CALL", True),
        restore_mode("water_heater", "NO_RESTORE", False),
        restore_mode("water_heater", "RESTORE", True),
        restore_mode("water_heater", "RESTORE_AND_CALL", True),
        # copy never restores (preferences=False)
        pytest.param(
            "cover",
            f"{ENTITIES['cover']}    restore_mode: NO_RESTORE\n"
            "  - platform: copy\n"
            "    source_id: x\n"
            "    name: y\n",
            False,
            id="cover-copy",
        ),
        # time_based always restores
        pytest.param(
            "cover",
            "cover:\n"
            "  - platform: time_based\n"
            "    name: x\n"
            "    open_action: []\n"
            "    open_duration: 1s\n"
            "    close_action: []\n"
            "    close_duration: 1s\n"
            "    stop_action: []\n",
            True,
            id="cover-time_based",
        ),
        # thermostat restores from memory unless told to use the default preset
        pytest.param("climate", THERMOSTAT, True, id="climate-thermostat_default"),
        pytest.param(
            "climate",
            f"{THERMOSTAT}    on_boot_restore_from: memory\n",
            True,
            id="climate-thermostat_memory",
        ),
        pytest.param(
            "climate",
            f"{THERMOSTAT}    on_boot_restore_from: default_preset\n"
            "    default_preset: Home\n",
            False,
            id="climate-thermostat_default_preset",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]],
    entity: str,
    body: str,
    expected: bool,
) -> None:
    """Platforms emit the define only for the configs that restore."""
    define = f"USE_{entity.upper()}_PREFERENCES"
    assert (define in generate_defines(body)) is expected
