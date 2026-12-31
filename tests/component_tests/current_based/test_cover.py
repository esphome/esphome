"""Code generation tests for the current_based cover."""

from collections.abc import Callable

import pytest

from esphome.core import CORE

CONFIG = """
sensor:
  - platform: template
    id: motor_current

cover:
  - platform: current_based
    id: cover_id
    open_sensor: motor_current
    open_moving_current_threshold: 0.5
    open_duration: 10s
    open_action:
      - cover.stop: cover_id
      - logger.log: Open
    close_sensor: motor_current
    close_moving_current_threshold: 0.5
    close_duration: 10s
    close_action:
      - cover.stop: cover_id
      - logger.log: Close
    stop_action:
      - cover.stop: cover_id
      - logger.log: Stop
"""


def test_actions_are_stoppable(generate_defines: Callable[[str], set[str]]) -> None:
    """All three actions are built so that the cover can stop them while they run."""
    generate_defines(CONFIG)
    generated = CORE.cpp_global_section + CORE.cpp_main_section
    assert generated.count("trigger_target_stoppable<") == 3


@pytest.mark.parametrize(
    ("options", "expected"),
    [
        ("", False),
        ("    open_end_margin: 300ms\n", True),
    ],
)
def test_open_end_margin_define(
    generate_defines: Callable[[str], set[str]], options: str, expected: bool
) -> None:
    """The code of the early stop is only built for a cover with a margin."""
    defines = generate_defines(CONFIG + options)
    assert ("USE_CURRENT_BASED_OPEN_END_MARGIN" in defines) is expected
