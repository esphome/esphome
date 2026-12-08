"""Tests for the tflite_segmentation model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_segmentation
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv


def validate(shape: tuple[int, ...]) -> int:
    model_io = ModelIo(inputs=(), outputs=(TensorSpec(shape, "uint8"),))
    with patch.object(tflite_segmentation, "read_model_io", return_value=model_io):
        return tflite_segmentation.validate_model_io(Path("mask.tflite"))


def test_a_mask_of_several_classes_gives_its_pixel_count() -> None:
    assert validate((1, 4, 8, 21)) == 32


@pytest.mark.parametrize("shape", [(1, 4, 8, 1), (1, 4, 8, 257), (1, 32)])
def test_a_mask_the_argmax_decoder_cannot_read_is_rejected(
    shape: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="2 to 256 classes"):
        validate(shape)
