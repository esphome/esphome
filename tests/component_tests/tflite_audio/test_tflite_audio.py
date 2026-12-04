"""Tests for the model checks of tflite_audio."""

from pathlib import Path

import pytest

from esphome.components import tflite_audio
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

FIXTURE = Path(__file__).parents[2] / "components" / "tflite_audio" / "model.tflite"
STREAMING_INPUT = TensorSpec(shape=(1, 3, 40), type="int8")
PROBABILITY = TensorSpec(shape=(1, 1), type="uint8")


def test_fixture_is_accepted() -> None:
    tflite_audio.validate_model_io(FIXTURE)


@pytest.mark.parametrize(
    ("inputs", "outputs", "message"),
    [
        ((TensorSpec((1, 40), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((1, 3, 32), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((2, 3, 40), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((1, 3, 40), "float32"),), (PROBABILITY,), "input float32"),
        ((STREAMING_INPUT,), (TensorSpec((1, 4), "uint8"),), "output uint8"),
        ((STREAMING_INPUT,), (TensorSpec((1, 1), "float32"),), "output float32"),
        ((STREAMING_INPUT, STREAMING_INPUT), (PROBABILITY,), "2 inputs"),
        ((STREAMING_INPUT,), (PROBABILITY, PROBABILITY), "2 outputs"),
    ],
)
def test_unsupported_models_are_rejected(
    monkeypatch: pytest.MonkeyPatch,
    inputs: tuple[TensorSpec, ...],
    outputs: tuple[TensorSpec, ...],
    message: str,
) -> None:
    monkeypatch.setattr(
        tflite_audio, "read_model_io", lambda path: ModelIo(inputs, outputs)
    )
    with pytest.raises(cv.Invalid, match=message):
        tflite_audio.validate_model_io(FIXTURE)


def test_unreadable_model_is_rejected(tmp_path: Path) -> None:
    model = tmp_path / "broken.tflite"
    model.write_bytes(b"not a model")
    with pytest.raises(cv.Invalid):
        tflite_audio.validate_model_io(model)


def _entry(**changes: object) -> dict:
    source = {"microphone": "mic", "bits_per_sample": 16, "channels": [0]}
    return {
        "microphone": source | {"gain_factor": 1, "id": object()},
        "features_step_size": 10,
    } | changes


def test_models_on_one_microphone_share_an_engine() -> None:
    """Each entry declares a source id of its own, which does not split them."""
    first = _entry(probability_cutoff=0.5)
    second = _entry(probability_cutoff=0.9)
    assert tflite_audio.engine_key(first) == tflite_audio.engine_key(second)


@pytest.mark.parametrize(
    ("option", "value"),
    [
        ("microphone", "other"),
        ("channels", [1]),
        ("gain_factor", 4),
        ("features_step_size", 20),
    ],
)
def test_different_audio_needs_its_own_engine(option: str, value: object) -> None:
    changed = _entry()
    (changed if option == "features_step_size" else changed["microphone"])[option] = (
        value
    )
    assert tflite_audio.engine_key(changed) != tflite_audio.engine_key(_entry())
