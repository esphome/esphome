"""Tests for the tflite_forecast options and model check."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_forecast
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

INPUT = TensorSpec((1, 30), "float32")
OUTPUT = TensorSpec((1, 6), "float32")


def validate(inputs: tuple[TensorSpec, ...], outputs: tuple[TensorSpec, ...]) -> None:
    model_io = ModelIo(inputs=inputs, outputs=outputs)
    with patch.object(tflite_forecast, "read_model_io", return_value=model_io):
        tflite_forecast.validate_model_io(Path("forecast.tflite"))


def test_the_committed_model_is_accepted() -> None:
    fixture = Path(__file__).parents[2] / "components/tflite_forecast/model.tflite"
    tflite_forecast.validate_model_io(fixture)


@pytest.mark.parametrize(
    ("inputs", "outputs"),
    [
        ((), (OUTPUT,)),
        ((INPUT, INPUT), (OUTPUT,)),
        ((INPUT,), ()),
        ((INPUT,), (OUTPUT, OUTPUT)),
        ((TensorSpec((1, 29), "float32"),), (OUTPUT,)),
        ((TensorSpec((1, 30), "int8"),), (OUTPUT,)),
        ((INPUT,), (TensorSpec((1, 5), "float32"),)),
        ((INPUT,), (TensorSpec((6,), "float32"),)),
        ((INPUT,), (TensorSpec((1, 6), "int8"),)),
    ],
)
def test_a_model_with_other_tensors_is_rejected(
    inputs: tuple[TensorSpec, ...], outputs: tuple[TensorSpec, ...]
) -> None:
    with pytest.raises(cv.Invalid):
        validate(inputs, outputs)


def test_an_unreadable_model_is_rejected(tmp_path: Path) -> None:
    broken = tmp_path / "broken.tflite"
    broken.write_bytes(b"not a model")
    with pytest.raises(cv.Invalid):
        tflite_forecast.validate_model_io(broken)


def test_the_same_output_twice_is_rejected() -> None:
    output = {"hours": 1, "value": "change"}
    with pytest.raises(cv.Invalid, match="listed twice"):
        tflite_forecast._unique_outputs([output, dict(output)])


def test_a_temperature_and_a_change_of_one_horizon_are_two_outputs() -> None:
    outputs = [{"hours": 1, "value": "change"}, {"hours": 1, "value": "temperature"}]
    assert tflite_forecast._unique_outputs(outputs) == outputs


@pytest.mark.parametrize("hours", [0, 2, 49])
def test_an_hour_the_model_does_not_forecast_is_rejected(hours: int) -> None:
    with pytest.raises(cv.Invalid):
        tflite_forecast._OUTPUT_SCHEMA({"hours": hours, "name": "Forecast"})


def test_only_a_temperature_gets_the_temperature_device_class() -> None:
    temperature = tflite_forecast._OUTPUT_SCHEMA({"hours": 1, "name": "A"})
    change = tflite_forecast._OUTPUT_SCHEMA(
        {"hours": 1, "name": "B", "value": "change"}
    )
    assert temperature["device_class"] == "temperature"
    assert "device_class" not in change
