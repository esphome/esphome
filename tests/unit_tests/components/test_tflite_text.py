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


def ids(name: str, length: int = 16) -> TensorSpec:
    return TensorSpec((1, length), "int32", name=name)


def validate_inputs(inputs: tuple[TensorSpec, ...]) -> tuple[tuple[int, int, int], int]:
    model_io = ModelIo(inputs=inputs, outputs=(TensorSpec((1, 2), "float32"),))
    with patch.object(tflite_text, "read_model_io", return_value=model_io):
        return tflite_text.validate_model_io(Path("text.tflite"))


def test_a_single_input_is_the_token_ids_and_gives_the_length() -> None:
    assert validate_inputs((TOKENS,)) == ((0, -1, -1), 16)


@pytest.mark.parametrize(
    ("names", "roles"),
    [
        (("input_word_ids", "input_mask", "segment_ids"), (0, 1, 2)),
        (("input_mask", "input_word_ids", "segment_ids"), (1, 0, 2)),
        (("segment_ids", "input_mask", "input_word_ids"), (2, 1, 0)),
        (
            ("serving_default_input_ids:0", "serving_default_attention_mask:0"),
            (0, 1, -1),
        ),
        (("attention_mask", "input_ids"), (1, 0, -1)),
        (("", "", ""), (0, 1, 2)),
    ],
)
def test_the_input_roles_follow_the_tensor_names(
    names: tuple[str, ...], roles: tuple[int, int, int]
) -> None:
    assert validate_inputs(tuple(ids(name) for name in names)) == (roles, 16)


@pytest.mark.parametrize(
    "names",
    [
        ("input_word_ids", "mystery"),
        ("input_word_ids", "input_ids"),
        ("input_mask", "attention_mask"),
        ("input_mask", "segment_ids"),
    ],
)
def test_an_input_layout_the_names_cannot_settle_is_rejected(
    names: tuple[str, ...],
) -> None:
    with pytest.raises(cv.Invalid):
        validate_inputs(tuple(ids(name) for name in names))
