"""Tests for when the cover preference is compiled in (USE_COVER_PREFERENCES)."""

from collections.abc import Callable

import pytest

DEFINE = "USE_COVER_PREFERENCES"


@pytest.mark.parametrize(
    ("body", "expected"),
    [
        # template restores unless restore_mode is NO_RESTORE
        pytest.param(
            (
                "cover:\n"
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
                "cover:\n"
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
                "cover:\n"
                "  - platform: template\n"
                "    id: x\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    restore_mode: RESTORE_AND_CALL\n"
            ),
            True,
            id="restore_and_call",
        ),
        # copy never restores (preferences=False)
        pytest.param(
            (
                "cover:\n"
                "  - platform: template\n"
                "    id: x\n"
                "    name: x\n"
                "    optimistic: true\n"
                "    restore_mode: NO_RESTORE\n"
                "  - platform: copy\n"
                "    source_id: x\n"
                "    name: y\n"
            ),
            False,
            id="copy",
        ),
        # time_based always restores (the default)
        pytest.param(
            (
                "cover:\n"
                "  - platform: time_based\n"
                "    name: x\n"
                "    open_action: []\n"
                "    open_duration: 1s\n"
                "    close_action: []\n"
                "    close_duration: 1s\n"
                "    stop_action: []\n"
            ),
            True,
            id="time_based",
        ),
    ],
)
def test_preference_compiled_in_only_when_used(
    generate_defines: Callable[[str], set[str]], body: str, expected: bool
) -> None:
    """Platforms that restore emit the define; NO_RESTORE and copy do not."""
    assert (DEFINE in generate_defines(body)) is expected
