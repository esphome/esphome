"""Tests for the tflite_micro_runtime core configuration and build defines."""

import asyncio
from contextlib import ExitStack
from pathlib import Path
from unittest.mock import AsyncMock, MagicMock, patch
import zlib

import pytest

from esphome import cpp_types as ct
from esphome.components import tflite_micro_runtime as tflm
from esphome.components.tflite_model_io.model_reader import ModelReadError
import esphome.config_validation as cv
from esphome.const import CONF_RAW_DATA_ID
from esphome.core import ID, EsphomeError
from esphome.types import ConfigType

MODEL_PATH = Path("/models/digit.tflite")
MODEL_BYTES = b"\x1c\x00\x00\x00"


def _model_id() -> ID:
    return ID("tflite_model", is_declaration=True, type=tflm.TFLiteMicroHelper)


def _model_entry() -> ConfigType:
    """A validated model entry, as any component built on the runtime stores it."""
    return {
        tflm.CONF_ID: _model_id(),
        "model": "model.tflite",
        CONF_RAW_DATA_ID: ID("model_data", is_declaration=True, type=ct.uint8),
    }


def _run_to_code(
    config: ConfigType,
    *,
    model_bytes: bytes = MODEL_BYTES,
    estimate: object | None = None,
    estimate_error: Exception | None = None,
    device_path: str | None = None,
) -> tuple[MagicMock, MagicMock, MagicMock]:
    """Run to_code() with the model and every emitter patched.

    Returns the mocked codegen module, the created variable and the estimate mock.
    """
    var = MagicMock()
    with ExitStack() as stack:
        stack.enter_context(
            patch.object(
                tflm, "resolve_model_source", return_value=(MODEL_PATH, model_bytes)
            )
        )
        stack.enter_context(
            patch.object(tflm, "emit_model_buffer", return_value=MagicMock())
        )
        stack.enter_context(
            patch.object(tflm, "device_model_path", return_value=device_path)
        )
        stack.enter_context(patch.object(tflm, "add_build_settings"))
        codegen = stack.enter_context(patch.object(tflm, "cg"))
        if estimate_error is not None:
            estimate_mock = stack.enter_context(
                patch.object(tflm, "estimate_tensor_arena", side_effect=estimate_error)
            )
        else:
            estimation = (
                estimate
                if estimate is not None
                else MagicMock(bytes=1234, peak_activation_bytes=1024, tensor_count=3)
            )
            estimate_mock = stack.enter_context(
                patch.object(tflm, "estimate_tensor_arena", return_value=estimation)
            )
        codegen.new_Pvariable.return_value = var
        codegen.register_component = AsyncMock()
        asyncio.run(tflm.to_code(config))
    return codegen, var, estimate_mock


def test_build_settings_cover_the_helper_and_every_model(setup_core: Path) -> None:
    with (
        patch.object(tflm, "resolve_model_source", return_value=(MODEL_PATH, b"")),
        patch.object(tflm, "validate_model_operators"),
        patch.object(tflm, "read_model_tensor_counts", return_value=(1, 1)),
    ):
        tflm.FINAL_VALIDATE_SCHEMA({})
    with (
        patch.object(tflm, "cg") as codegen,
        patch.object(tflm, "esp32") as esp32,
        patch.object(tflm, "add_model_operator_defines") as operators,
    ):
        tflm.add_build_settings()

    codegen.add_define.assert_called_once_with("USE_TFLITE_MICRO_HELPER")
    codegen.add_build_flag.assert_any_call("-DOPTIMIZED_KERNEL=esp_nn")
    assert [call.kwargs["name"] for call in esp32.add_idf_component.call_args_list] == [
        "espressif/esp-tflite-micro",
        "espressif/esp-nn",
    ]
    operators.assert_called_once_with([MODEL_PATH])


def test_final_validate_registers_the_model_path(setup_core: Path) -> None:
    """The operators of every entry come from the paths its final validation recorded."""
    with (
        patch.object(tflm, "resolve_model_source", return_value=(MODEL_PATH, b"")),
        patch.object(tflm, "validate_model_operators"),
        patch.object(tflm, "read_model_tensor_counts", return_value=(1, 1)),
    ):
        tflm.FINAL_VALIDATE_SCHEMA({})
        tflm.FINAL_VALIDATE_SCHEMA({})

    assert tflm._configured_model_paths() == [MODEL_PATH, MODEL_PATH]


def test_final_validate_checks_the_model_operators(setup_core: Path) -> None:
    with (
        patch.object(tflm, "resolve_model_source", return_value=(MODEL_PATH, b"")),
        patch.object(tflm, "validate_model_operators") as check,
        patch.object(tflm, "read_model_tensor_counts", return_value=(1, 1)),
    ):
        tflm.FINAL_VALIDATE_SCHEMA({})

    check.assert_called_once_with(MODEL_PATH)


def test_a_model_with_too_many_tensors_is_rejected(setup_core: Path) -> None:
    """A pipeline or decoder holds the tensors in fixed arrays."""
    with (
        patch.object(tflm, "resolve_model_source", return_value=(MODEL_PATH, b"")),
        patch.object(tflm, "validate_model_operators"),
        patch.object(tflm, "read_model_tensor_counts", return_value=(9, 1)),
        pytest.raises(cv.Invalid, match="at most 8"),
    ):
        tflm.FINAL_VALIDATE_SCHEMA({})


def test_to_code_gives_each_model_its_own_checksum(setup_core: Path) -> None:
    """MULTI_CONF: the checksum is per instance, not build-wide."""
    _, first, _ = _run_to_code({tflm.CONF_ID: _model_id()}, model_bytes=b"\x01")
    _, second, _ = _run_to_code({tflm.CONF_ID: _model_id()}, model_bytes=b"\x02\x03")

    assert first.set_model.call_args.args[1:] == (1, zlib.crc32(b"\x01") & 0xFFFFFFFF)
    assert second.set_model.call_args.args[1:] == (
        2,
        zlib.crc32(b"\x02\x03") & 0xFFFFFFFF,
    )


def test_to_code_passes_an_explicit_arena_size_through(setup_core: Path) -> None:
    """An explicit size is used as given; the model is not measured at all."""
    _, var, estimate = _run_to_code(
        {tflm.CONF_ID: _model_id(), tflm.CONF_TENSOR_ARENA_SIZE: 65536}
    )

    var.set_tensor_arena_size.assert_called_once_with(65536)
    estimate.assert_not_called()


def test_to_code_seeds_the_arena_from_the_estimate(setup_core: Path) -> None:
    """Without an explicit size the emitted value is the build-time estimate."""
    estimation = MagicMock(bytes=9876, peak_activation_bytes=4321, tensor_count=7)
    _, var, estimate = _run_to_code({tflm.CONF_ID: _model_id()}, estimate=estimation)

    estimate.assert_called_once_with(MODEL_PATH)
    var.set_tensor_arena_size.assert_called_once_with(9876)


def test_to_code_reports_an_unreadable_model_with_a_hint(setup_core: Path) -> None:
    """A model the estimate cannot size is a config error naming the way around it."""
    with pytest.raises(EsphomeError, match="tensor_arena_size"):
        _run_to_code(
            {tflm.CONF_ID: _model_id()},
            estimate_error=ModelReadError("tensor data has no size"),
        )


def test_to_code_only_enables_debug_when_asked(setup_core: Path) -> None:
    _, var, _ = _run_to_code({tflm.CONF_ID: _model_id(), tflm.CONF_DEBUG: True})
    var.set_debug.assert_called_once_with(True)

    _, plain, _ = _run_to_code({tflm.CONF_ID: _model_id()})
    plain.set_debug.assert_not_called()


def test_to_code_queues_the_result_callback(setup_core: Path) -> None:
    """A lambda may reference the kind's decoder, which is declared after this call."""
    on_result = [{"then": []}]
    with patch.object(tflm.CORE, "add_job") as add_job:
        _, var, _ = _run_to_code(
            {tflm.CONF_ID: _model_id(), tflm.CONF_ON_RESULT: on_result}
        )

    add_job.assert_called_once_with(
        tflm.automation.build_callback_automation,
        var,
        "add_on_result_callback",
        [],
        on_result[0],
    )


def test_to_code_stores_a_compressed_model_when_asked(setup_core: Path) -> None:
    """The size and checksum stay those of the model; the buffer holds the stream."""
    model = bytes(1000)
    codegen, var, _ = _run_to_code(
        {tflm.CONF_ID: _model_id(), tflm.CONF_COMPRESSED: True}, model_bytes=model
    )

    assert var.set_compressed_model.call_args.args[1:] == (
        len(zlib.compress(model, 9)),
        len(model),
        zlib.crc32(model) & 0xFFFFFFFF,
    )
    var.set_model.assert_not_called()
    codegen.add_define.assert_called_once_with("USE_TFLITE_MODEL_COMPRESSION")


def test_an_uncompressed_model_builds_without_the_decompressor(
    setup_core: Path,
) -> None:
    codegen, var, _ = _run_to_code({tflm.CONF_ID: _model_id()})

    var.set_compressed_model.assert_not_called()
    codegen.add_define.assert_not_called()


def test_to_code_stores_only_the_path_of_a_model_on_a_filesystem(
    setup_core: Path,
) -> None:
    """No buffer is embedded: the path, size and checksum identify the file."""
    model = bytes(1000)
    codegen, var, _ = _run_to_code(
        {tflm.CONF_ID: _model_id()},
        model_bytes=model,
        device_path="/sd/model.tflite",
    )

    var.set_model_file.assert_called_once_with(
        "/sd/model.tflite", len(model), zlib.crc32(model) & 0xFFFFFFFF
    )
    var.set_model.assert_not_called()
    var.set_compressed_model.assert_not_called()
    codegen.add_define.assert_called_once_with("USE_TFLITE_MODEL_FILESYSTEM")


def test_a_filesystem_model_cannot_be_compressed(setup_core: Path) -> None:
    config = {tflm.CONF_ID: _model_id(), tflm.CONF_COMPRESSED: True}
    with (
        patch.object(tflm, "device_model_path", return_value="/sd/model.tflite"),
        pytest.raises(cv.Invalid, match="filesystem"),
    ):
        tflm.final_validate(config)
