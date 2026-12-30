"""Tests for the model manifests and options of tflite_wake_word."""

import json
import logging
from pathlib import Path
from typing import Any

import pytest

from esphome.components import tflite_wake_word
from esphome.components.tflite_wake_word import (
    CONF_RING_BUFFER_DURATION,
    CONFIG_SCHEMA,
    LOCAL_SCHEMA,
    MODEL_SCHEMA,
    VAD_MODEL_SCHEMA,
    _convert_manifest_v1_to_v2,
    _download_http_models,
    _load_model_data,
    _validate_manifest_version,
)
import esphome.config_validation as cv
from esphome.const import PlatformFramework
from esphome.core import CORE
from esphome.schema_extractors import SCHEMA_EXTRACT
from tests.component_tests.types import SetCoreConfigCallable

MANIFEST: dict[str, Any] = {
    "type": "micro",
    "model": "hey_jarvis.tflite",
    "author": "someone",
    "version": 2,
    "wake_word": "hey jarvis",
    "trained_languages": ["en"],
    "micro": {
        "feature_step_size": 10,
        "tensor_arena_size": 30000,
        "probability_cutoff": 0.97,
        "sliding_window_size": 5,
        "minimum_esphome_version": "2024.7.0",
    },
}


def test_ring_buffer_duration_is_absent_by_default(
    config_dir: Path, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    assert CONF_RING_BUFFER_DURATION not in CONFIG_SCHEMA(
        {"models": [_local_model(config_dir)]}
    )


@pytest.mark.parametrize(
    ("duration", "expected_ms"),
    [("120ms", 120), ("400ms", 400), ("800ms", 800), ("1s", 1000)],
)
def test_ring_buffer_duration_is_configurable(
    duration: str,
    expected_ms: int,
    config_dir: Path,
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    config = CONFIG_SCHEMA(
        {"models": [_local_model(config_dir)], CONF_RING_BUFFER_DURATION: duration}
    )
    assert config[CONF_RING_BUFFER_DURATION].total_milliseconds == expected_ms


@pytest.mark.parametrize("duration", ["119ms", "1001ms", "0ms"])
def test_ring_buffer_duration_schema_rejects_out_of_range(
    duration: str, config_dir: Path, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA(
            {"models": [_local_model(config_dir)], CONF_RING_BUFFER_DURATION: duration}
        )


def _registered_files() -> list[Path]:
    """Files components registered for bundling this run."""
    data = CORE.data.get("bundle")
    return list(data.extra_files) if data else []


@pytest.fixture
def config_dir(tmp_path: Path) -> Path:
    """A config dir holding a manifest and its model file."""
    (tmp_path / "models").mkdir()
    (tmp_path / "models" / "hey_jarvis.tflite").write_bytes(b"fake model")
    (tmp_path / "models" / "hey_jarvis.json").write_text(json.dumps(MANIFEST))
    CORE.config_path = tmp_path / "test.yaml"
    return tmp_path


def _local_model(config_dir: Path) -> str:
    """A wake word model that validates without a download."""
    return str(config_dir / "models" / "hey_jarvis.json")


def test_model_source_and_vad_validators_expose_their_schemas() -> None:
    """The language schema dumper reads these, so editors can complete their options."""
    assert (
        tflite_wake_word.MODEL_SOURCE_SCHEMA(SCHEMA_EXTRACT)
        is tflite_wake_word._TYPED_SOURCE_SCHEMA
    )
    assert tflite_wake_word._maybe_empty_vad_schema(SCHEMA_EXTRACT) is VAD_MODEL_SCHEMA


def test_a_voice_activity_model_is_rejected_as_a_wake_word(
    config_dir: Path, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    (config_dir / "models" / "hey_jarvis.json").write_text(
        json.dumps({**MANIFEST, "wake_word": "vad"})
    )

    with pytest.raises(cv.Invalid, match="goes under vad"):
        CONFIG_SCHEMA({"models": [_local_model(config_dir)]})


def test_local_schema_registers_model_file(config_dir: Path) -> None:
    """The model file named by the manifest is registered so bundles include it."""
    LOCAL_SCHEMA({"path": "models/hey_jarvis.json"})

    assert _registered_files() == [config_dir / "models" / "hey_jarvis.tflite"]


def test_local_schema_registers_model_file_in_subdirectory(config_dir: Path) -> None:
    """The model reference is resolved relative to the manifest, not the config dir."""
    nested = config_dir / "models" / "nested"
    nested.mkdir()
    (nested / "model.tflite").write_bytes(b"fake model")
    (config_dir / "models" / "nested.json").write_text(
        json.dumps({**MANIFEST, "model": "nested/model.tflite"})
    )

    LOCAL_SCHEMA({"path": "models/nested.json"})

    assert _registered_files() == [nested / "model.tflite"]


def test_local_schema_leaves_config_untouched(config_dir: Path) -> None:
    """Registration is a side effect; the model file is not a config key."""
    config = LOCAL_SCHEMA({"path": "models/hey_jarvis.json"})

    assert config == {"path": config_dir / "models" / "hey_jarvis.json"}


def test_local_schema_missing_model_file_still_validates(config_dir: Path) -> None:
    """A model file that does not exist is registered, not rejected.

    Raising here would be swallowed by the shorthand validator, which would then
    report a confusing error about a missing file in a git repository.
    """
    (config_dir / "models" / "hey_jarvis.tflite").unlink()

    LOCAL_SCHEMA({"path": "models/hey_jarvis.json"})

    assert _registered_files() == [config_dir / "models" / "hey_jarvis.tflite"]


@pytest.mark.parametrize(
    "contents",
    [
        pytest.param("{not valid json", id="malformed"),
        pytest.param(json.dumps({"type": "micro"}), id="no_model_key"),
        pytest.param(json.dumps(["a", "list"]), id="not_an_object"),
        pytest.param(json.dumps({"model": 42}), id="model_not_a_string"),
    ],
)
def test_local_schema_bad_manifest_does_not_raise(
    config_dir: Path, contents: str, caplog: pytest.LogCaptureFixture
) -> None:
    """Manifest problems are left to later stages, which report them better.

    The skipped registration is logged so a bundle built without the model file can
    be diagnosed.
    """
    (config_dir / "models" / "hey_jarvis.json").write_text(contents)

    with caplog.at_level(logging.DEBUG):
        LOCAL_SCHEMA({"path": "models/hey_jarvis.json"})

    assert _registered_files() == []
    assert "Not registering a model file" in caplog.text


def test_task_core_and_arena_options_are_those_of_micro_wake_word(
    config_dir: Path,
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    config = CONFIG_SCHEMA({"models": [_local_model(config_dir)]})
    assert config["task_core"] == -1
    assert config["prefer_internal_ram"] is False
    assert config["stop_after_detection"] is True


@pytest.mark.parametrize("option", ["model", "probability_cutoff"])
def test_options_that_moved_under_models_are_rejected(
    option: str, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid, match="moved to be a list element"):
        CONFIG_SCHEMA({option: "okay_nabu"})


def test_version_1_manifest_is_converted_to_version_2() -> None:
    v1 = {
        "type": "micro",
        "wake_word": "okay nabu",
        "author": "someone",
        "website": "https://example.com",
        "model": "okay_nabu.tflite",
        "version": 1,
        "micro": {"probability_cutoff": 0.9, "sliding_window_average_size": 5},
    }
    _validate_manifest_version(v1)
    v2 = _convert_manifest_v1_to_v2(v1)

    assert v2["version"] == 2
    assert v2["trained_languages"] == ["en"]
    assert v2["micro"] == {
        "probability_cutoff": 0.9,
        "sliding_window_size": 5,
        "tensor_arena_size": 45672,
        "feature_step_size": 20,
    }


@pytest.mark.parametrize(
    ("manifest", "message"),
    [
        ({"version": 3}, "Invalid manifest version"),
        ({}, "missing 'version'"),
        ({"version": 2, "type": "micro"}, "Invalid manifest file"),
    ],
)
def test_invalid_manifests_are_rejected(manifest: dict, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        _validate_manifest_version(manifest)


@pytest.mark.parametrize(
    ("key", "value"),
    [
        ("sliding_window_size", 0),
        ("feature_step_size", 0),
        ("tensor_arena_size", -1),
        ("probability_cutoff", 1.5),
    ],
)
def test_manifest_values_that_break_detection_are_rejected(
    key: str, value: object
) -> None:
    manifest = {**MANIFEST, "micro": {**MANIFEST["micro"], key: value}}
    with pytest.raises(cv.Invalid):
        _validate_manifest_version(manifest)


def test_a_wake_word_model_needs_its_manifest() -> None:
    with pytest.raises(cv.Invalid, match="model"):
        MODEL_SCHEMA({"id": "word"})


def test_a_sliding_window_of_zero_is_rejected() -> None:
    with pytest.raises(cv.Invalid):
        MODEL_SCHEMA({"model": "okay_nabu", "sliding_window_size": 0})


@pytest.mark.parametrize("contents", ["{not valid json", json.dumps(["a", "list"])])
def test_a_malformed_local_manifest_is_a_validation_error(
    tmp_path: Path, contents: str
) -> None:
    manifest = tmp_path / "manifest.json"
    manifest.write_text(contents)
    with pytest.raises(cv.Invalid):
        _load_model_data(manifest)


def test_a_manifest_cannot_download_outside_its_folder(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    cache = tmp_path / "cache"
    cache.mkdir()
    (cache / "manifest.json").write_text(
        json.dumps({**MANIFEST, "model": "../escape.tflite"})
    )
    monkeypatch.setattr(
        "esphome.components.tflite_wake_word._compute_local_file_path",
        lambda config: cache,
    )
    downloads: list[object] = []
    monkeypatch.setattr(
        "esphome.components.tflite_wake_word.external_files.download_content_many",
        lambda files, description: downloads.extend(files),
    )
    config = {
        "models": [{"model": {"type": "http", "url": "https://example.com/m.json"}}]
    }
    with pytest.raises(cv.MultipleInvalid, match="outside its folder"):
        _download_http_models(config)
    assert not [f for f in downloads if "escape" in str(f)]


def test_at_least_one_wake_word_model_is_required() -> None:
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({"models": []})


def test_the_voice_activity_model_declares_no_id_for_actions_to_use() -> None:
    assert "id" not in VAD_MODEL_SCHEMA({})


def test_the_manifest_values_are_the_normalised_ones() -> None:
    manifest = _validate_manifest_version(
        {**MANIFEST, "micro": {**MANIFEST["micro"], "probability_cutoff": "90%"}}
    )
    assert manifest["micro"]["probability_cutoff"] == pytest.approx(0.9)


def test_the_inference_interval_reaches_the_model_check(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    checked: list[tuple[Path, int, int | None]] = []
    monkeypatch.setattr(
        tflite_wake_word, "_runtime_config", lambda _: {"model": {"path": "m.tflite"}}
    )
    monkeypatch.setattr(
        tflite_wake_word, "validate_model_io", lambda *args: checked.append(args)
    )
    monkeypatch.setattr(tflite_wake_word, "runtime_final_validate", lambda _: None)

    tflite_wake_word._models_validate({"models": [{"inference_interval": 2}]})

    assert checked == [(Path("m.tflite"), 0, 2)]


@pytest.mark.parametrize(
    ("value", "message"),
    [
        ("models/hey_jarvs.json", "hey_jarvs.json"),
        ("hey_jarvs.json", "hey_jarvs.json"),
        ("bitbucket://owner/repo/model.json", "Unknown git domain"),
    ],
)
def test_a_wrong_model_shorthand_reports_why(
    config_dir: Path, value: str, message: str
) -> None:
    with pytest.raises(cv.Invalid, match=message):
        tflite_wake_word.MODEL_SOURCE_SCHEMA(value)
