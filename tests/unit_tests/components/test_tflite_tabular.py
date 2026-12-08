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
