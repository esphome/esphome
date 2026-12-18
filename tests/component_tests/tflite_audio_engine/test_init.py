"""Tests for the tflite_audio_engine configuration helpers."""

from pathlib import Path
import re

import pytest

from esphome.components import tflite_audio_engine
from esphome.components.esp32 import (
    KEY_VARIANT,
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32S3,
)
import esphome.config_validation as cv
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable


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


def _set_target(
    set_core_config: SetCoreConfigCallable, variant: str, sdkconfig: dict[str, str]
) -> None:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: variant},
        full_config={
            "esp32": {"framework": {"sdkconfig_options": sdkconfig}},
        },
    )


@pytest.mark.parametrize("variant", [VARIANT_ESP32, VARIANT_ESP32S3])
def test_the_second_core_is_accepted_on_a_dual_core_chip(
    set_core_config: SetCoreConfigCallable, variant: str
) -> None:
    _set_target(set_core_config, variant, {})
    config = {"task_core": 1}

    assert tflite_audio_engine.validate_task_core(config, "tflite_audio") == config


def test_the_second_core_is_rejected_on_a_single_core_chip(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_target(set_core_config, VARIANT_ESP32C3, {})

    with pytest.raises(cv.Invalid, match="task_core: 1"):
        tflite_audio_engine.validate_task_core({"task_core": 1}, "tflite_audio")


def test_the_second_core_is_rejected_when_freertos_is_single_core(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set_target(set_core_config, VARIANT_ESP32, {"CONFIG_FREERTOS_UNICORE": "y"})

    with pytest.raises(cv.Invalid, match="dual-core"):
        tflite_audio_engine.validate_task_core({"task_core": 1}, "tflite_audio")
