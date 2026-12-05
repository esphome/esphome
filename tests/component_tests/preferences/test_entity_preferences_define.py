"""Tests for when an entity's preference is compiled in (USE_<ENTITY>_PREFERENCES)."""

from collections.abc import Callable

from _pytest.mark import ParameterSet
import pytest

TEMPLATE = "  - platform: template\n    id: x\n    name: x\n"
OPTIMISTIC_TEMPLATE = TEMPLATE + "    optimistic: true\n"
BINARY = (
    "output:\n"
    "  - platform: template\n"
    "    id: o\n"
    "    type: binary\n"
    "    write_action: []\n"
    "{domain}:\n"
    "  - platform: binary\n"
    "    name: x\n"
    "    output: o\n"
)

# Entity YAML ending where the restore_mode line goes
ENTITIES = {
    "alarm_control_panel": f"alarm_control_panel:\n{TEMPLATE}    codes: ['1234']\n",
    "climate": f"climate:\n{OPTIMISTIC_TEMPLATE}    supported_modes: ['OFF', HEAT]\n",
    "cover": f"cover:\n{OPTIMISTIC_TEMPLATE}",
    "fan": BINARY.format(domain="fan"),
    "light": BINARY.format(domain="light"),
    "valve": f"valve:\n{OPTIMISTIC_TEMPLATE}",
    "water_heater": f"water_heater:\n{OPTIMISTIC_TEMPLATE}",
}

NUMBER = (
    f"number:\n{OPTIMISTIC_TEMPLATE}    min_value: 0\n    max_value: 10\n    step: 1\n"
)
DATE = f"datetime:\n{OPTIMISTIC_TEMPLATE}    type: date\n"
TIME = f"datetime:\n{OPTIMISTIC_TEMPLATE}    type: time\n"
COUNTER = "sensor:\n  - platform: counter\n    name: x\n"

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


def option(
    name: str, entity: str, line: str, expected: bool, case_id: str | None = None
) -> ParameterSet:
    """One case of USE_<name>_PREFERENCES for the entity YAML with one more option line."""
    return pytest.param(
        f"USE_{name}_PREFERENCES",
        f"{entity}    {line}\n",
        expected,
        id=case_id or f"{name.lower()}-{line.replace(': ', '_')}",
    )


def restore_mode(entity: str, mode: str, expected: bool) -> ParameterSet:
    """One case of the entity's template config with the given restore_mode."""
    return option(
        entity.upper(),
        ENTITIES[entity],
        f"restore_mode: {mode}",
        expected,
        f"{entity}-{mode.lower()}",
    )


@pytest.mark.parametrize(
    ("define", "body", "expected"),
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
        option("TEMPLATE_NUMBER", NUMBER, "restore_value: false", False),
        option("TEMPLATE_NUMBER", NUMBER, "restore_value: true", True),
        option("TEMPLATE_DATE", DATE, "restore_value: false", False),
        option("TEMPLATE_DATE", DATE, "restore_value: true", True),
        # each datetime type has its own define
        option(
            "TEMPLATE_DATE",
            TIME,
            "restore_value: true",
            False,
            "template_date-type_time",
        ),
        option("COUNTER", COUNTER, "restore: false", False),
        option("COUNTER", COUNTER, "restore: true", True),
        # copy never restores (preferences=False)
        pytest.param(
            "USE_COVER_PREFERENCES",
            f"{ENTITIES['cover']}    restore_mode: NO_RESTORE\n"
            "  - platform: copy\n"
            "    source_id: x\n"
            "    name: y\n",
            False,
            id="cover-copy",
        ),
        # time_based always restores
        pytest.param(
            "USE_COVER_PREFERENCES",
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
        pytest.param(
            "USE_CLIMATE_PREFERENCES", THERMOSTAT, True, id="climate-thermostat_default"
        ),
        pytest.param(
            "USE_CLIMATE_PREFERENCES",
            f"{THERMOSTAT}    on_boot_restore_from: memory\n",
            True,
            id="climate-thermostat_memory",
        ),
        pytest.param(
            "USE_CLIMATE_PREFERENCES",
            f"{THERMOSTAT}    on_boot_restore_from: default_preset\n"
            "    default_preset: Home\n",
            False,
            id="climate-thermostat_default_preset",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]],
    define: str,
    body: str,
    expected: bool,
) -> None:
    """Platforms emit the define only for the configs that restore."""
    assert (define in generate_defines(body)) is expected
