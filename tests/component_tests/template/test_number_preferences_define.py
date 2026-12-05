"""Tests for when the template number preference is compiled in (USE_TEMPLATE_NUMBER_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_TEMPLATE_NUMBER_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            (
                "number:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    min_value: 0\n"
                "    max_value: 10\n"
                "    step: 1\n"
                "    restore_value: false\n"
            ),
            False,
            id="no_restore_value",
        ),
        pytest.param(
            (
                "number:\n"
                "  - platform: template\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    min_value: 0\n"
                "    max_value: 10\n"
                "    step: 1\n"
                "    restore_value: true\n"
            ),
            True,
            id="restore_value",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """The template number emits the define only with restore_value."""
    assert (DEFINE in generate_defines(body)) is expected
