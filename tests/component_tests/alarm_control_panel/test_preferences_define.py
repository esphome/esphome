"""Tests for when the alarm control panel preference is compiled in (USE_ALARM_CONTROL_PANEL_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_ALARM_CONTROL_PANEL_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "alarm_control_panel:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    codes: ['1234']\n"
                "    restore_mode: ALWAYS_DISARMED\n"
            ),
            False,
            id="always_disarmed",
        ),
        pytest.param(
            (
                "alarm_control_panel:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    codes: ['1234']\n"
                "    restore_mode: RESTORE_DEFAULT_DISARMED\n"
            ),
            True,
            id="restore_default_disarmed",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """The template panel emits the define only for RESTORE_DEFAULT_DISARMED."""
    assert (DEFINE in generate_defines(body)) is expected
