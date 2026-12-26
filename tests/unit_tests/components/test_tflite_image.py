"""Tests for the tflite_image model checks."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_image
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

SCORES = TensorSpec((1, 3), "uint8")


def resolve(entry: dict, shape: tuple[int, ...]) -> dict:
    model_io = ModelIo(inputs=(TensorSpec(shape, "uint8"),), outputs=(SCORES,))
    with patch.object(tflite_image, "read_model_io", return_value=model_io):
        return tflite_image.resolve_image_config(entry, Path("model.tflite"))


def test_the_model_supplies_the_geometry_and_order() -> None:
    values = resolve({}, (1, 96, 64, 1))
    assert (values["input_width"], values["input_height"]) == (64, 96)
    assert values["input_order"] == "GRAY"


@pytest.mark.parametrize("shape", [(1, 96, 96, 4), (1, 96, 96, 2), (1, 0, 96, 3)])
def test_an_input_the_pipeline_cannot_fill_is_rejected(shape: tuple[int, ...]) -> None:
    with pytest.raises(cv.Invalid, match="one or three channels"):
        resolve({}, shape)


def test_a_colour_order_on_a_grayscale_model_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="GRAY goes with input_channels: 1"):
        resolve({"input_order": "BGR"}, (1, 96, 96, 1))


@pytest.mark.parametrize("kind", ["int32", "int16"])
def test_a_classifier_output_the_decoder_cannot_read_is_rejected(kind: str) -> None:
    model_io = ModelIo(
        inputs=(TensorSpec((1, 96, 96, 3), "uint8"),),
        outputs=(TensorSpec((1, 3), kind),),
    )
    with (
        patch.object(tflite_image, "final_validate_image", return_value=Path("m")),
        patch.object(tflite_image, "read_model_io", return_value=model_io),
        pytest.raises(cv.Invalid, match=f"output type '{kind}'"),
    ):
        tflite_image.FINAL_VALIDATE_SCHEMA({})


@pytest.mark.parametrize("shape", [(), (0,), (1, 0)])
def test_a_classifier_output_without_scores_is_rejected(
    shape: tuple[int, ...],
) -> None:
    model_io = ModelIo(
        inputs=(TensorSpec((1, 96, 96, 3), "uint8"),),
        outputs=(TensorSpec(shape, "float32"),),
    )
    with (
        patch.object(tflite_image, "final_validate_image", return_value=Path("m")),
        patch.object(tflite_image, "read_model_io", return_value=model_io),
        pytest.raises(cv.Invalid, match="non-empty score tensor"),
    ):
        tflite_image.FINAL_VALIDATE_SCHEMA({})


@pytest.mark.parametrize(
    ("kind", "scale", "zero_point", "expected"),
    [
        ("uint8", 1 / 255, 0, (0.0, 255.0)),
        ("int8", 1 / 255, -128, (0.0, 255.0)),
        ("uint8", 1 / 128, 128, (127.5, 127.5)),
        ("int8", 1 / 127.5, -1, (127.5, 127.5)),
        ("uint8", 1.0, 0, (0.0, 1.0)),
        ("int8", 1.0, -128, (0.0, 1.0)),
        ("int8", 0.0186, -14, (0.0, 1.0)),
        ("float32", 1.0, 0, (0.0, 1.0)),
    ],
)
def test_the_default_normalization_follows_the_quantization(
    kind: str, scale: float, zero_point: int, expected: tuple[float, float]
) -> None:
    tensor = TensorSpec((1, 96, 96, 3), kind, scale, zero_point)
    assert tflite_image._normalization({}, tensor) == expected


@pytest.mark.parametrize(
    ("entry", "expected"),
    [
        ({"normalize": False}, (0.0, 1.0)),
        ({"normalize": True}, (0.0, 255.0)),
        ({"mean": 127.5}, (127.5, 1.0)),
        ({"std": 58.0}, (0.0, 58.0)),
    ],
)
def test_the_yaml_normalization_overrides_the_model(
    entry: dict, expected: tuple[float, float]
) -> None:
    tensor = TensorSpec((1, 96, 96, 3), "uint8", 1 / 255, 0)
    assert tflite_image._normalization(entry, tensor) == expected


def test_normalize_with_mean_is_rejected() -> None:
    with pytest.raises(cv.Invalid, match="either normalize or mean and std"):
        resolve({"normalize": True, "mean": 1.0}, (1, 96, 96, 3))


@pytest.mark.parametrize(("kind", "expected"), [("float32", True), ("int8", False)])
def test_the_float_table_is_compiled_for_a_float_input(
    kind: str, expected: bool
) -> None:
    model_io = ModelIo(inputs=(TensorSpec((1, 96, 96, 3), kind),), outputs=(SCORES,))
    with (
        patch.object(tflite_image, "read_model_io", return_value=model_io),
        patch.object(tflite_image, "cg") as codegen,
    ):
        tflite_image.build_pipeline({"pipeline_id": "pipeline"}, Path("model.tflite"))
    defines = [call.args[0] for call in codegen.add_define.call_args_list]
    assert ("USE_TFLITE_IMAGE_FLOAT32" in defines) is expected
