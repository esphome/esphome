"""Tests for the tflite_text vocabulary."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_text
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv

SPECIAL = b"[PAD]\n[UNK]\n[CLS]\n[SEP]\n"


def load(tmp_path: Path, data: bytes) -> list[bytes]:
    path = tmp_path / "vocab.txt"
    path.write_bytes(data)
    return tflite_text.load_vocabulary(path)


@pytest.mark.parametrize("newline", (b"\n", b"\r\n"))
def test_tokens_are_read_in_id_order(tmp_path: Path, newline: bytes) -> None:
    data = (SPECIAL + "caf\u00e9\n##s\n".encode()).replace(b"\n", newline)

    assert load(tmp_path, data)[4:] == ["caf\u00e9".encode(), b"##s"]


@pytest.mark.parametrize(
    ("data", "message"),
    (
        (b"", "1 to 65536 tokens"),
        (SPECIAL + b"a\n\nb\n", "Line 6"),
        (SPECIAL + b"a\na\n", "Line 6"),
        (b"[PAD]\n[UNK]\n", r"lacks \[CLS\], \[SEP\]"),
        (SPECIAL + b"\xff\n", "Cannot read"),
    ),
)
def test_a_bad_vocabulary_is_rejected(
    tmp_path: Path, data: bytes, message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        load(tmp_path, data)


def validate_output(output_type: str, position_output: bool = False) -> None:
    model_io = ModelIo(
        inputs=(TensorSpec((1, 16), "int32"),),
        outputs=(TensorSpec((1, 2), output_type),),
    )
    with patch.object(tflite_text, "read_model_io", return_value=model_io):
        tflite_text.validate_model_io(Path("text.tflite"), position_output)


@pytest.mark.parametrize(
    ("output_type", "position_output"),
    (
        ("float32", False),
        ("uint8", False),
        ("int8", False),
        ("int32", True),
        ("float32", True),
    ),
)
def test_a_readable_output_type_is_accepted(
    output_type: str, position_output: bool
) -> None:
    validate_output(output_type, position_output)


@pytest.mark.parametrize(
    ("output_type", "position_output"),
    (("int64", False), ("int16", True), ("bool", False), ("int32", False)),
)
def test_an_unreadable_output_type_is_rejected(
    output_type: str, position_output: bool
) -> None:
    with pytest.raises(cv.Invalid, match=f"declares a {output_type} output"):
        validate_output(output_type, position_output)


def test_a_single_logit_is_rejected() -> None:
    model_io = ModelIo(
        inputs=(TensorSpec((1, 16), "int32"),),
        outputs=(TensorSpec((1, 1), "float32"),),
    )
    with (
        patch.object(tflite_text, "read_model_io", return_value=model_io),
        pytest.raises(cv.Invalid, match="at least 2"),
    ):
        tflite_text.validate_model_io(Path("text.tflite"))


def test_the_vocabulary_is_read_once(tmp_path: Path) -> None:
    path = tmp_path / "vocab.txt"
    path.write_bytes(b"[PAD]\n[UNK]\n[CLS]\n[SEP]\n")
    config = {tflite_text.CONF_VOCABULARY: path, tflite_text.CONF_LOWERCASE: True}

    tflite_text._validate_vocabulary(config)
    path.unlink()

    assert tflite_text._vocabulary(path) == [b"[PAD]", b"[UNK]", b"[CLS]", b"[SEP]"]


def validate_inputs(*names: str, length: int = 16, tokenizer: bool = False) -> None:
    model_io = ModelIo(
        inputs=tuple(TensorSpec((1, length), "int32", name=name) for name in names),
        outputs=(TensorSpec((1, 2), "float32"),),
    )
    with patch.object(tflite_text, "read_model_io", return_value=model_io):
        tflite_text.validate_model_io(Path("text.tflite"), tokenizer=tokenizer)


@pytest.mark.parametrize(
    "names",
    (
        ("", "", ""),
        ("serving_default_input_1:0", "input_2", "input_3"),
        ("input_ids", "attention_mask", "token_type_ids"),
        ("input_word_ids", "input_mask", "input_type_ids"),
        ("input_ids", "input_mask", "segment_ids"),
    ),
)
def test_inputs_in_the_expected_order_are_accepted(names: tuple[str, ...]) -> None:
    validate_inputs(*names)


@pytest.mark.parametrize(
    "names",
    (
        ("serving_default_attention_mask:0", "serving_default_input_ids:0"),
        ("input_ids", "token_type_ids", "attention_mask"),
    ),
)
def test_inputs_named_in_another_order_are_rejected(names: tuple[str, ...]) -> None:
    with pytest.raises(cv.Invalid, match="in that order"):
        validate_inputs(*names)


def test_a_tokenizer_needs_room_for_a_word_piece() -> None:
    validate_inputs("", length=2)
    validate_inputs("", length=3, tokenizer=True)
    with pytest.raises(cv.Invalid, match="room for"):
        validate_inputs("", length=2, tokenizer=True)


@pytest.mark.parametrize(
    ("lowercase", "warned"),
    ((True, "1 tokens of the vocabulary can never match"), (False, "")),
)
def test_a_cased_token_is_reported_when_lowercasing(
    tmp_path: Path, caplog: pytest.LogCaptureFixture, lowercase: bool, warned: str
) -> None:
    path = tmp_path / "vocab.txt"
    path.write_bytes(b"[PAD]\n[UNK]\n[CLS]\n[SEP]\n[MASK]\nParis\n##ing\n!\n")

    tflite_text._validate_vocabulary(
        {tflite_text.CONF_VOCABULARY: path, tflite_text.CONF_LOWERCASE: lowercase}
    )

    assert (warned in caplog.text) if warned else not caplog.text


@pytest.mark.parametrize(
    ("token", "never"),
    (
        (b"don't", True),
        (b"##.x", True),
        (b"a\x7f", True),
        (b"a b", True),
        (b"!", False),
        (b"##.", False),
        (b"##ing", False),
        (b"[unused0]", False),
    ),
)
def test_a_token_the_tokenizer_would_split_never_matches(
    token: bytes, never: bool
) -> None:
    assert tflite_text._never_matches(token, False) is never
