"""Tests for when the light preference is compiled in (USE_LIGHT_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_LIGHT_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "light:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: ALWAYS_OFF\n"
            ),
            False,
            id="always_off",
        ),
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "light:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: ALWAYS_ON\n"
            ),
            False,
            id="always_on",
        ),
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "light:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: RESTORE_DEFAULT_OFF\n"
            ),
            True,
            id="restore_default_off",
        ),
        pytest.param(
            (
                "output:\n"
                "  - platform: template\n"
                "    id: o\n"
                "    type: binary\n"
                "    write_action: []\n"
                "light:\n"
                "  - platform: binary\n"
                "    name: x\n"
                "    output: o\n"
                "    restore_mode: RESTORE_AND_ON\n"
            ),
            True,
            id="restore_and_on",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """Lights emit the define only for the modes that save their state."""
    assert (DEFINE in generate_defines(body)) is expected
