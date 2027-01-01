"""Tests for the model_io flatbuffer reads and arena estimate rules."""

from pathlib import Path
import struct

import pytest

from esphome.components.tflite_model_io import model_reader
from esphome.components.tflite_model_io.model_reader import (
    TENSOR_TYPE_NAMES,
    ModelReadError,
    _peak_activation_bytes,
    _subgraphs,
    _Tensor,
    _tensor_spec,
)


def test_a_subgraph_without_operators_is_an_error() -> None:
    """An empty operator list leaves nothing live, so the estimate would be too small."""
    tensors = [_Tensor(10, True)]

    with pytest.raises(ModelReadError, match="no operators"):
        _peak_activation_bytes(tensors, [], [0], [0])


def test_a_subgraph_output_stays_live_until_the_end() -> None:
    """Two branches that only meet at the outputs must both count at the last op."""
    tensors = [_Tensor(10, True), _Tensor(20, True)]
    operators = [([], [0]), ([], [1])]

    assert _peak_activation_bytes(tensors, operators, [], [0, 1]) == 30


def test_a_subgraph_input_is_live_from_the_start() -> None:
    """An input read by the second operator is still live at the first one."""
    tensors = [_Tensor(10, True), _Tensor(20, True)]
    operators = [([], [0]), ([0], [1])]

    assert _peak_activation_bytes(tensors, operators, [0], [1]) == 30


def test_an_operator_may_read_and_write_the_same_tensor() -> None:
    """One tensor used as both the input and the output is live for a single step."""
    tensors = [_Tensor(10, True)]
    operators = [([0], [0])]

    assert _peak_activation_bytes(tensors, operators, [0], [0]) == 10


class _Model:
    """The two reads _subgraphs() makes, without a model file."""

    path = "model.tflite"

    def __init__(self, subgraphs: list[int]) -> None:
        self._subgraphs = subgraphs

    def root(self) -> int:
        return 0

    def table_vector(self, table: int, field_id: int) -> list[int]:
        return self._subgraphs


def test_the_inputs_and_outputs_come_from_the_main_subgraph(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A streaming model keeps its state initialization in a second subgraph."""
    read: list[int] = []
    monkeypatch.setattr(model_reader, "_load", lambda path: _Model([10, 20]))
    monkeypatch.setattr(
        model_reader,
        "_tensor_specs",
        lambda buffer, subgraph, field_id: read.append(subgraph) or (),
    )

    model_reader.read_model_io("model.tflite")

    assert read == [10, 10]


def test_the_arena_of_several_subgraphs_is_not_estimated(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """An estimate of the main subgraph alone would be too small."""
    monkeypatch.setattr(model_reader, "_load", lambda path: _Model([10, 20]))

    with pytest.raises(ModelReadError, match="2 subgraphs"):
        model_reader.estimate_tensor_arena("model.tflite")


def test_a_model_without_a_subgraph_is_an_error() -> None:
    with pytest.raises(ModelReadError, match="no subgraph"):
        _subgraphs(_Model([]))


def test_the_type_names_cover_every_tflite_tensor_type() -> None:
    """A model with float16 or uint32 tensors must still be described."""
    expected = {
        0: "float32",
        1: "float16",
        2: "int32",
        3: "uint8",
        4: "int64",
        5: "string",
        6: "bool",
        7: "int16",
        8: "complex64",
        9: "int8",
        10: "float64",
        11: "complex128",
        12: "uint64",
        13: "resource",
        14: "variant",
        15: "uint32",
        16: "uint16",
        17: "int4",
        18: "bfloat16",
    }

    assert expected == TENSOR_TYPE_NAMES


def test_the_tensors_are_counted_without_reading_them(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A tensor `read_model_io()` refuses still counts."""

    class _Counted(_Model):
        def i32_vector(self, table: int, field_id: int) -> list[int]:
            return [0, 1] if field_id == model_reader._SUBGRAPH_INPUTS else [2]

    monkeypatch.setattr(model_reader, "_load", lambda path: _Counted([10]))
    monkeypatch.setattr(
        model_reader,
        "_tensor_specs",
        lambda *args: pytest.fail("the tensors must not be read"),
    )

    assert model_reader.read_model_tensor_counts("model.tflite") == (2, 1)


# A table at offset 8 whose only field (id 0) points at a two-byte string, invalid UTF-8.
# vtable: size 6, table size 8, field 0 at +4; table: soffset 8, then the string offset.
_ONE_FIELD_TABLE = bytes(
    [6, 0, 8, 0, 4, 0, 0, 0, 8, 0, 0, 0, 4, 0, 0, 0, 2, 0, 0, 0, 0xFF, 0xFE]
)


def test_an_unreadable_file_is_a_model_error(tmp_path: Path) -> None:
    with pytest.raises(ModelReadError, match="missing.tflite"):
        model_reader.read_model_operators(tmp_path / "missing.tflite")


def test_a_file_without_the_tfl3_identifier_is_rejected(tmp_path: Path) -> None:
    path = tmp_path / "model.tflite"
    path.write_bytes(b"\x10\x00\x00\x00NOPE" + bytes(8))
    with pytest.raises(ModelReadError, match="TFL3 identifier"):
        model_reader.read_model_io(path)


def test_a_read_past_the_end_is_reported_as_truncated() -> None:
    buffer = model_reader._FlatBuffer(bytes(4), Path("model.tflite"))
    with pytest.raises(ModelReadError, match="truncated or corrupt"):
        buffer.u32(2)


def test_a_vector_longer_than_the_file_is_reported_as_truncated() -> None:
    buffer = model_reader._FlatBuffer(_ONE_FIELD_TABLE, Path("model.tflite"))
    # The field's target holds the count 2, but only two bytes follow it.
    with pytest.raises(ModelReadError, match="truncated or corrupt"):
        buffer.i32_vector(8, 0)


def test_a_string_that_is_not_utf8_is_rejected() -> None:
    buffer = model_reader._FlatBuffer(_ONE_FIELD_TABLE, Path("model.tflite"))
    with pytest.raises(ModelReadError, match="not valid UTF-8"):
        buffer.string_field(8, 0)


def test_a_label_that_is_not_utf8_is_still_read() -> None:
    """A tensor name is only descriptive, so it must not make the model unreadable."""
    buffer = model_reader._FlatBuffer(_ONE_FIELD_TABLE, Path("model.tflite"))
    assert chr(0xFFFD) in buffer.string_field(8, 0, errors="replace")


def test_a_field_past_the_vtable_is_absent() -> None:
    buffer = model_reader._FlatBuffer(_ONE_FIELD_TABLE, Path("model.tflite"))
    assert buffer.string_field(8, 1) is None


def test_a_variable_tensor_is_live_for_the_whole_run() -> None:
    """State kept between invocations is not free between its first and last use."""
    tensors = [_Tensor(10, True), _Tensor(20, True, variable=True), _Tensor(5, True)]
    operators = [([], [0]), ([0], [2])]

    assert _peak_activation_bytes(tensors, operators, [], [2]) == 35


class _OneTensor:
    """A flatbuffer whose only tensor is a variable float32 one in buffer 0."""

    path = "model.tflite"

    def table_vector(self, subgraph: int, field_id: int) -> list[int]:
        return [0]

    def u32_field(self, table: int, field_id: int) -> int:
        return 0

    def i8_field(self, table: int, field_id: int) -> int:
        return 1 if field_id == model_reader._TENSOR_IS_VARIABLE else 0

    def i32_vector(self, table: int, field_id: int) -> list[int]:
        return [5]


def test_a_variable_tensor_with_initial_values_still_takes_arena_space() -> None:
    """Its buffer holds data, but TFLM allocates it in the arena all the same."""
    (tensor,) = model_reader._read_tensors(_OneTensor(), 0, [True])

    assert (tensor.in_arena, tensor.variable, tensor.size) == (True, True, 20)


class _Untyped:
    """A flatbuffer whose only tensor is an int8 one without quantization."""

    path = "model.tflite"

    def i8_field(self, table: int, field_id: int) -> int | None:
        return 9

    def field(self, table: int, field_id: int) -> None:
        return None

    def string_field(self, table: int, field_id: int, errors: str) -> str:
        assert (field_id, errors) == (model_reader._TENSOR_NAME, "replace")
        return "input_ids"

    def i32_vector(self, table: int, field_id: int) -> list[int]:
        return [1]


def test_a_quantized_type_without_quantization_is_reported(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Scale 1 and zero point 0 are assumed, and the model author should hear of it."""
    spec = _tensor_spec(_Untyped(), 0)

    assert (spec.type, spec.scale, spec.zero_point) == ("int8", 1.0, 0)
    assert spec.name == "input_ids"
    assert "no quantization parameters" in caplog.text


def test_a_long_vector_is_read_with_eight_bytes_per_element() -> None:
    """The schema declares zero_point as [long]."""
    vtable = struct.pack("<HHH2x", 6, 8, 4)
    table = struct.pack("<iI", len(vtable), 4)
    vector = struct.pack("<Iqq", 2, -5, 1 << 40)
    buffer = model_reader._FlatBuffer(vtable + table + vector, Path("model.tflite"))

    assert buffer.i64_vector(len(vtable), 0) == [-5, 1 << 40]
