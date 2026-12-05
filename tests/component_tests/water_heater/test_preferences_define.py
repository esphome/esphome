"""Tests for when the water heater preference is compiled in (USE_WATER_HEATER_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_WATER_HEATER_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "water_heater:\n"
                "  - platform: template\n"
                "    id: x\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    restore_mode: NO_RESTORE\n"
            ),
            False,
            id="no_restore",
        ),
        pytest.param(
            (
                "water_heater:\n"
                "  - platform: template\n"
                "    id: x\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    restore_mode: RESTORE\n"
            ),
            True,
            id="restore",
        ),
        pytest.param(
            (
                "water_heater:\n"
                "  - platform: template\n"
                "    id: x\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    restore_mode: RESTORE_AND_CALL\n"
            ),
            True,
            id="restore_and_call",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """The template water heater emits the define only when it restores."""
    assert (DEFINE in generate_defines(body)) is expected
