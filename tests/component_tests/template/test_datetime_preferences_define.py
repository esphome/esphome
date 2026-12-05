"""Tests for when the template date preference is compiled in (USE_TEMPLATE_DATE_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_TEMPLATE_DATE_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "datetime:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    type: date\n"
                "    optimistic: true\n"
                "    restore_value: false\n"
            ),
            False,
            id="date_no_restore_value",
        ),
        pytest.param(
            (
                "datetime:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    type: date\n"
                "    optimistic: true\n"
                "    restore_value: true\n"
            ),
            True,
            id="date_restore_value",
        ),
        # each type has its own define
        pytest.param(
            (
                "datetime:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    type: time\n"
                "    optimistic: true\n"
                "    restore_value: true\n"
            ),
            False,
            id="time_restore_value",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """The template date emits its define only with restore_value."""
    assert (DEFINE in generate_defines(body)) is expected
