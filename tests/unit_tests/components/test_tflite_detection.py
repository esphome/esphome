"""Tests for the tflite_detection model check."""

from pathlib import Path

import pytest

from esphome.components import tflite_detection
import esphome.config_validation as cv


def test_an_unreadable_model_is_a_config_error(tmp_path: Path) -> None:
    model = tmp_path / "broken.tflite"
    model.write_bytes(b"not a model")
    with pytest.raises(cv.Invalid):
        tflite_detection.validate_model_io(model)
