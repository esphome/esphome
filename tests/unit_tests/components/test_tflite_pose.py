"""Tests for the tflite_pose model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_pose
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv


def validate(shape: tuple[int, ...], kind: str = "float32") -> int:
    model_io = ModelIo(inputs=(), outputs=(TensorSpec(shape, kind),))
    with patch.object(tflite_pose, "read_model_io", return_value=model_io):
        return tflite_pose.validate_model_io(Path("pose.tflite"))


@pytest.mark.parametrize("kind", ["float32", "uint8", "int8", "int32"])
def test_a_keypoint_type_the_decoder_reads_gives_its_count(kind: str) -> None:
    assert validate((1, 1, 17, 3), kind) == 17


@pytest.mark.parametrize("kind", ["float16", "int16", "int64"])
def test_a_keypoint_type_the_decoder_cannot_read_is_rejected(kind: str) -> None:
    with pytest.raises(cv.Invalid, match=f"keypoint type '{kind}'"):
        validate((1, 1, 17, 3), kind)


@pytest.mark.parametrize("shape", [(1, 17, 3), (1, 1, 17, 2), (1, 1, 0, 3)])
def test_a_keypoint_tensor_of_another_shape_is_rejected(
    shape: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="keypoint tensor"):
        validate(shape)
