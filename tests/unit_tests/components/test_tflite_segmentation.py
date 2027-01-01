"""Tests for the tflite_segmentation model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_segmentation
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv


def validate(shape: tuple[int, ...], kind: str = "uint8") -> int:
    model_io = ModelIo(inputs=(), outputs=(TensorSpec(shape, kind),))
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


@pytest.mark.parametrize("kind", ["float32", "uint8", "int8", "int32"])
def test_a_mask_type_the_decoder_reads_is_accepted(kind: str) -> None:
    assert validate((1, 4, 8, 21), kind) == 32


@pytest.mark.parametrize("kind", ["int16", "float16", "int64"])
def test_a_mask_type_the_decoder_cannot_read_is_rejected(kind: str) -> None:
    with pytest.raises(cv.Invalid, match=f"mask type '{kind}'"):
        validate((1, 4, 8, 21), kind)
