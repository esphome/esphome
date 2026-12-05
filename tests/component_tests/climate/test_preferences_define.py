"""Tests for when the climate preference is compiled in (USE_CLIMATE_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_CLIMATE_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "climate:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    supported_modes: ['OFF', HEAT]\n"
                "    restore_mode: NO_RESTORE\n"
            ),
            False,
            id="template_no_restore",
        ),
        pytest.param(
            (
                "climate:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    supported_modes: ['OFF', HEAT]\n"
                "    restore_mode: RESTORE\n"
            ),
            True,
            id="template_restore",
        ),
        # thermostat restores from memory unless told to use the default preset
        pytest.param(
            (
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
            ),
            True,
            id="thermostat_default",
        ),
        pytest.param(
            (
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
                "    on_boot_restore_from: memory\n"
            ),
            True,
            id="thermostat_memory",
        ),
        pytest.param(
            (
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
                "    on_boot_restore_from: default_preset\n"
                "    default_preset: Home\n"
            ),
            False,
            id="thermostat_default_preset",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """Template and thermostat climates emit the define only when they restore."""
    assert (DEFINE in generate_defines(body)) is expected
