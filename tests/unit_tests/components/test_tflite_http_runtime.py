"""Tests for the tflite_http_runtime options and model checks."""

from pathlib import Path
from unittest.mock import patch

import pytest

from esphome.components import tflite_http_runtime as thr
from esphome.components.tflite_micro_runtime import DOMAIN as RUNTIME_DOMAIN
import esphome.config_validation as cv
from esphome.const import CONF_FILE, CONF_MODEL, CONF_PATH, CONF_TYPE, CONF_URL
from esphome.core import CORE
import esphome.final_validate as fv

MODEL = (
    Path(__file__).parents[2] / "components" / "tflite_http_runtime" / "model.tflite"
)
URL = "https://example.com/model.tflite"


@pytest.fixture(autouse=True)
def _config_path(tmp_path: Path) -> None:
    CORE.config_path = tmp_path / "test.yaml"


def _final_validate(config: dict, full: dict | None = None, psram: bool = True) -> None:
    token = fv.full_config.set(full or {})
    try:
        with patch.object(thr.psram, "is_enabled", return_value=psram):
            thr._final_validate(config)
    finally:
        fv.full_config.reset(token)


def test_github_page_link_becomes_the_file() -> None:
    assert (
        thr._validate_model_url(
            "https://github.com/nliaudat/meternet/blob/main/models/reader_uint8.tflite"
        )
        == "https://raw.githubusercontent.com/nliaudat/meternet/main/models/reader_uint8.tflite"
    )


def test_other_urls_are_kept() -> None:
    url = "http://192.168.1.2/blob/model.tflite?v=2"
    assert thr._validate_model_url(url) == url


@pytest.mark.parametrize(
    "url",
    [
        "https://example.com/model.bin",
        "model.tflite",
        "ftp://example.com/model.tflite",
        "file:///tmp/model.tflite",
    ],
)
def test_url_must_be_a_model(url: str) -> None:
    with pytest.raises(cv.Invalid):
        thr._validate_model_url(url)


def test_build_reads_the_file_when_given() -> None:
    model = thr._build_model({CONF_URL: URL, CONF_FILE: "a.tflite"})[CONF_MODEL]
    assert model == {CONF_TYPE: "local", CONF_PATH: "a.tflite"}
    assert thr._build_model({CONF_URL: URL})[CONF_MODEL][CONF_URL] == URL


def test_needs_psram() -> None:
    with pytest.raises(cv.Invalid, match="PSRAM"):
        _final_validate({CONF_URL: URL, CONF_FILE: str(MODEL)}, psram=False)


def test_rejects_an_internal_arena() -> None:
    with pytest.raises(cv.Invalid, match="arena_location"):
        _final_validate(
            {CONF_URL: URL, CONF_FILE: str(MODEL)},
            {"tflite_memory_handler": {"arena_location": "internal"}},
        )


def test_model_is_recorded_for_the_operator_defines() -> None:
    _final_validate({CONF_URL: URL, CONF_FILE: str(MODEL)})
    assert CORE.data[RUNTIME_DOMAIN].paths == [MODEL]


def test_model_without_estimate_needs_an_arena_size() -> None:
    config = {CONF_URL: URL, CONF_FILE: str(MODEL)}
    with patch.object(thr, "estimate_tensor_arena", side_effect=ValueError("unknown")):
        with pytest.raises(cv.Invalid, match="tensor_arena_size"):
            _final_validate(config)
        _final_validate({**config, thr.CONF_TENSOR_ARENA_SIZE: 32768})


def test_arena_seed_covers_the_peak() -> None:
    assert (
        thr._arena_seed(MODEL) >= thr.estimate_tensor_arena(MODEL).peak_activation_bytes
    )


def test_on_error_cannot_wait() -> None:
    assert thr._validate_synchronous([{"logger.log": {}}]) == [{"logger.log": {}}]
    with pytest.raises(cv.Invalid, match="on_error"):
        thr._validate_synchronous([{"logger.log": {}}, {"delay": "1s"}])
