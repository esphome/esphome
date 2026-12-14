"""Tests for the tflite_audio_engine configuration helpers."""

from pathlib import Path
import re

import pytest

from esphome.components import tflite_audio_engine
import esphome.config_validation as cv


def test_the_feature_count_matches_the_cpp_one() -> None:
    header = Path(tflite_audio_engine.__file__).parent / "audio_consumer.h"
    match = re.search(r"FEATURE_COUNT = (\d+);", header.read_text(encoding="utf-8"))

    assert match is not None
    assert int(match[1]) == tflite_audio_engine.FEATURE_COUNT


@pytest.mark.parametrize("core", [-1, 0])
def test_a_task_on_any_or_the_first_core_is_accepted(core: int) -> None:
    config = {"task_core": core}

    assert tflite_audio_engine.validate_task_core(config, "tflite_audio") == config


@pytest.mark.parametrize("duration", ["100ms", "2s"])
def test_a_ring_buffer_outside_the_range_is_rejected(duration: str) -> None:
    with pytest.raises(cv.Invalid):
        tflite_audio_engine.RING_BUFFER_DURATION_SCHEMA(duration)
