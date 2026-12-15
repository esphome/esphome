"""Tests for the tflite_detection model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_detection
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv


def test_an_unreadable_model_is_a_config_error(tmp_path: Path) -> None:
    model = tmp_path / "broken.tflite"
    model.write_bytes(b"not a model")
    with pytest.raises(cv.Invalid):
        tflite_detection.validate_model_io(model)


def outputs(
    boxes: tuple[int, ...] = (1, 10, 4),
    count: tuple[int, ...] = (1,),
    types: tuple[str, ...] = ("float32",) * 4,
    classes: tuple[int, ...] = (1, 10),
    scores: tuple[int, ...] = (1, 10),
) -> ModelIo:
    return ModelIo(
        inputs=(TensorSpec((1, 96, 96, 3), "uint8"),),
        outputs=(
            TensorSpec(boxes, types[0]),
            TensorSpec(classes, types[1]),
            TensorSpec(scores, types[2]),
            TensorSpec(count, types[3]),
        ),
    )


def validate(model_io: ModelIo) -> None:
    with patch.object(tflite_detection, "read_model_io", return_value=model_io):
        tflite_detection.validate_model_io(Path("model.tflite"))


def test_a_standard_detection_model_is_accepted() -> None:
    validate(outputs())


@pytest.mark.parametrize("position", [0, 1, 2, 3])
def test_an_output_type_the_decoder_cannot_read_is_rejected(position: int) -> None:
    types = ["float32"] * 4
    types[position] = "int64"
    with pytest.raises(cv.Invalid, match=f"output type 'int64' for output {position}"):
        validate(outputs(types=tuple(types)))


@pytest.mark.parametrize("boxes", [(2, 10, 4), (1, 0, 4), (10, 4), (1, 10, 5)])
def test_a_boxes_tensor_other_than_one_batch_is_rejected(
    boxes: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="boxes tensor"):
        validate(outputs(boxes=boxes))


@pytest.mark.parametrize("count", [(0,), (), (1, 0)])
def test_an_empty_count_tensor_is_rejected(count: tuple[int, ...]) -> None:
    with pytest.raises(cv.Invalid, match="detection count tensor"):
        validate(outputs(count=count))


@pytest.mark.parametrize("shape", [(1, 9), (1, 11), (10,), (2, 10)])
def test_a_classes_tensor_that_does_not_match_the_boxes_is_rejected(
    shape: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="classes tensor"):
        validate(outputs(classes=shape))


@pytest.mark.parametrize("shape", [(1, 9), (1, 11), (10,), (2, 10)])
def test_a_scores_tensor_that_does_not_match_the_boxes_is_rejected(
    shape: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="scores tensor"):
        validate(outputs(scores=shape))


@pytest.mark.parametrize("count", [(2,), (1, 2)])
def test_a_count_tensor_with_several_values_is_rejected(
    count: tuple[int, ...],
) -> None:
    with pytest.raises(cv.Invalid, match="needs a single value"):
        validate(outputs(count=count))


def test_a_count_tensor_of_one_value_in_any_shape_is_accepted() -> None:
    validate(outputs(count=(1, 1)))
