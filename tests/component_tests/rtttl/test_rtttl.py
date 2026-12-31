"""Tests for the rtttl component."""

from collections.abc import Callable

import pytest

from esphome.components import rtttl
from esphome.const import CONF_PLATFORM
from esphome.core import CORE

CALLBACK_DEFINE = "USE_RTTTL_FINISHED_PLAYBACK_CALLBACK"
RTTTL_YAML = """
output:
  - platform: esp8266_pwm
    id: buzzer
    pin: GPIO4
rtttl:
  output: buzzer
"""


@pytest.mark.parametrize(
    ("trigger", "expected"),
    [("", False), ("  on_finished_playback:\n    - logger.log: done\n", True)],
    ids=["no_trigger", "trigger"],
)
def test_callback_is_compiled_only_for_the_trigger(
    generate_defines: Callable[[str], set[str]], trigger: str, expected: bool
) -> None:
    assert (CALLBACK_DEFINE in generate_defines(RTTTL_YAML + trigger)) is expected


def test_another_component_can_request_the_callback() -> None:
    rtttl.request_finished_playback_listener()
    assert CALLBACK_DEFINE in {define.name for define in CORE.defines}


def test_rp2040_pwm_is_accepted_without_warning(
    caplog: pytest.LogCaptureFixture,
) -> None:
    rtttl.validate_parent_output_config({CONF_PLATFORM: "rp2040_pwm"})
    assert not caplog.records
