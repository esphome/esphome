"""Tests for the tflite_text model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_text
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

TOKENS = TensorSpec((1, 16), "int32")


def validate(output: TensorSpec, position_output: bool = False) -> None:
    model_io = ModelIo(inputs=(TOKENS,), outputs=(output,))
    with patch.object(tflite_text, "read_model_io", return_value=model_io):
        tflite_text.validate_model_io(Path("text.tflite"), position_output)


def test_a_classifier_with_two_classes_is_accepted() -> None:
    validate(TensorSpec((1, 2), "float32"))


def test_a_single_logit_classifier_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="at least two classes"):
        validate(TensorSpec((1, 1), "float32"))


def test_a_position_output_has_two_entries() -> None:
    validate(TensorSpec((1, 2), "float32"), position_output=True)
