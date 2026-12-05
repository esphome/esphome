"""Tests for when the counter preference is compiled in (USE_COUNTER_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_COUNTER_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        pytest.param(
            ("sensor:\n  - platform: counter\n    name: x\n    restore: false\n"),
            False,
            id="no_restore",
        ),
        pytest.param(
            ("sensor:\n  - platform: counter\n    name: x\n    restore: true\n"),
            True,
            id="restore",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """The counter emits the define only with restore."""
    assert (DEFINE in generate_defines(body)) is expected
