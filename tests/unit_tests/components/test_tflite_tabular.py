"""Tests for the tflite_tabular model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_tabular
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

FEATURES = TensorSpec((1, 4), "float32")


def validate(output: TensorSpec) -> None:
    model_io = ModelIo(inputs=(FEATURES,), outputs=(output,))
    with patch.object(tflite_tabular, "read_model_io", return_value=model_io):
        tflite_tabular.validate_model_io(Path("table.tflite"))


@pytest.mark.parametrize(
    "output",
    [
        TensorSpec((1, 1), "int32"),
        TensorSpec((1, 1), "float32"),
        TensorSpec((1, 3), "int8"),
    ],
)
def test_an_output_the_decoder_reads_is_accepted(output: TensorSpec) -> None:
    validate(output)


@pytest.mark.parametrize(
    "output",
    [TensorSpec((1, 1), "int16"), TensorSpec((1, 3), "int32")],
)
def test_an_output_the_decoder_cannot_read_is_rejected(output: TensorSpec) -> None:
    with pytest.raises(cv.Invalid, match=f"output type '{output.type}'"):
        validate(output)


GOOD_OUTPUT = TensorSpec((1, 3), "float32")


def validate_io(
    inputs: tuple[TensorSpec, ...], outputs: tuple[TensorSpec, ...]
) -> None:
    model_io = ModelIo(inputs=inputs, outputs=outputs)
    with patch.object(tflite_tabular, "read_model_io", return_value=model_io):
        tflite_tabular.validate_model_io(Path("table.tflite"))


@pytest.mark.parametrize(
    ("inputs", "outputs", "message"),
    [
        pytest.param((), (GOOD_OUTPUT,), "0 input tensors", id="no-input"),
        pytest.param(
            (FEATURES, FEATURES), (GOOD_OUTPUT,), "2 input tensors", id="two-inputs"
        ),
        pytest.param((FEATURES,), (), "0 output tensors", id="no-output"),
        pytest.param(
            (FEATURES,),
            (GOOD_OUTPUT, GOOD_OUTPUT),
            "2 output tensors",
            id="two-outputs",
        ),
        pytest.param(
            (TensorSpec((1, 4), "int8"),), (GOOD_OUTPUT,), "needs a", id="int8-input"
        ),
        pytest.param(
            (TensorSpec((1, 4), "float16"),), (GOOD_OUTPUT,), "needs a", id="f16-input"
        ),
        pytest.param(
            (TensorSpec((4,), "float32"),), (GOOD_OUTPUT,), "needs a", id="rank-1-input"
        ),
        pytest.param(
            (TensorSpec((1, 2, 2), "float32"),),
            (GOOD_OUTPUT,),
            "needs a",
            id="rank-3-input",
        ),
        pytest.param(
            (TensorSpec((2, 4), "float32"),),
            (GOOD_OUTPUT,),
            "needs a",
            id="input-batch-2",
        ),
        pytest.param(
            (TensorSpec((0, 4), "float32"),),
            (GOOD_OUTPUT,),
            "needs a",
            id="input-batch-0",
        ),
        pytest.param(
            (TensorSpec((1, 0), "float32"),),
            (GOOD_OUTPUT,),
            "needs a",
            id="input-width-0",
        ),
        pytest.param(
            (TensorSpec((1, -1), "float32"),),
            (GOOD_OUTPUT,),
            "needs a",
            id="input-width-neg",
        ),
        pytest.param(
            (FEATURES,),
            (TensorSpec((3,), "float32"),),
            "needs \\[1, classes\\]",
            id="rank-1-output",
        ),
        pytest.param(
            (FEATURES,),
            (TensorSpec((1, 1, 3), "float32"),),
            "needs \\[1, classes\\]",
            id="rank-3-output",
        ),
        pytest.param(
            (FEATURES,),
            (TensorSpec((2, 3), "float32"),),
            "needs \\[1, classes\\]",
            id="output-batch-2",
        ),
        pytest.param(
            (FEATURES,),
            (TensorSpec((1, 0), "float32"),),
            "needs \\[1, classes\\]",
            id="output-width-0",
        ),
        pytest.param(
            (FEATURES,),
            (TensorSpec((1, -1), "float32"),),
            "needs \\[1, classes\\]",
            id="output-width-neg",
        ),
    ],
)
def test_a_model_the_pipeline_cannot_fill_is_rejected(
    inputs: tuple[TensorSpec, ...], outputs: tuple[TensorSpec, ...], message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        validate_io(inputs, outputs)
