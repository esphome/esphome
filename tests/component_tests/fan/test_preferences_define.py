"""Tests for when the fan preference is compiled in (USE_FAN_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_FAN_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        # restore_state_() creates the preference for every mode, NO_RESTORE included
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "fan:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: NO_RESTORE\n"
            ),
            True,
            id="no_restore",
        ),
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "fan:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: ALWAYS_OFF\n"
            ),
            True,
            id="always_off",
        ),
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "fan:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: RESTORE_DEFAULT_ON\n"
            ),
            True,
            id="restore_default_on",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """A platform that calls restore_state_() emits the define for every restore mode."""
    assert (DEFINE in generate_defines(body)) is expected
