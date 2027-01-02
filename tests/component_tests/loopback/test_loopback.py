"""Tests for the loopback speaker's merge and microphone rate validation."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.config import read_config
from esphome.core import CORE


def test_merged_loopback_registers_with_target(
    generate_main: Callable[[Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """A merged loopback is added to the microphone of its target."""
    source = generate_main(component_config_path("merge_valid.yaml"))
    assert "echo->set_decimation(3);" in source
    assert "echo->add_merged(m1);" in source


@pytest.mark.parametrize(
    ("config_file", "message"),
    [
        ("merge_into_merged.yaml", "merge_into must name a loopback with a microphone"),
        (
            "merge_too_many.yaml",
            "At most 3 loopback speakers can merge into the same microphone",
        ),
        ("merge_shared_output.yaml", "need different output_speaker"),
        ("merge_shared_through_resampler.yaml", "need different output_speaker"),
        ("merge_shared_through_loopback.yaml", "need different output_speaker"),
        ("merge_shared_through_router.yaml", "need different output_speaker"),
        ("merge_other_rate.yaml", "needs the same sample_rate"),
        ("merge_task_stack_in_psram.yaml", "A merged loopback has no task of its own"),
        ("mic_rate_not_divisor.yaml", "must divide the playback rate 48000 evenly"),
    ],
)
def test_loopback_rejected(
    component_config_path: Callable[[str], Path],
    capsys: pytest.CaptureFixture[str],
    config_file: str,
    message: str,
) -> None:
    """Invalid loopback configurations are refused with a clear message."""
    CORE.config_path = component_config_path(config_file)
    assert read_config({}) is None
    assert message in capsys.readouterr().out
