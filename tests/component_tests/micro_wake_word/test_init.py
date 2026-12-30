"""Tests for micro_wake_word local model validation."""

from contextlib import AbstractContextManager, nullcontext
import json
import logging
from pathlib import Path
from typing import Any

import pytest

from esphome.components.esp32 import KEY_VARIANT, VARIANT_ESP32C3, VARIANT_ESP32S3
from esphome.components.micro_wake_word import (
    CONF_MODELS,
    CONF_PLAYBACK_REJECTION,
    CONF_RING_BUFFER_DURATION,
    CONF_TASK_CORE,
    CONF_VAD,
    CONFIG_SCHEMA,
    LOCAL_SCHEMA,
    TYPE_LOCAL,
    _feature_step_size_validate,
    _playback_models,
    _validate_playback_models,
    _warn_playback_task_core,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_MICROPHONE,
    CONF_MODEL,
    CONF_PATH,
    CONF_TYPE,
    PlatformFramework,
)
from esphome.core import CORE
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
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    assert CONF_RING_BUFFER_DURATION not in CONFIG_SCHEMA({})


@pytest.mark.parametrize(
    ("duration", "expected_ms"),
    [("120ms", 120), ("400ms", 400), ("800ms", 800), ("1s", 1000)],
)
def test_ring_buffer_duration_is_configurable(
    duration: str, expected_ms: int, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    config = CONFIG_SCHEMA({CONF_RING_BUFFER_DURATION: duration})
    assert config[CONF_RING_BUFFER_DURATION].total_milliseconds == expected_ms


@pytest.mark.parametrize("duration", ["119ms", "1001ms", "0ms"])
def test_ring_buffer_duration_schema_rejects_out_of_range(
    duration: str, set_core_config: SetCoreConfigCallable
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({CONF_RING_BUFFER_DURATION: duration})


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


@pytest.mark.parametrize(
    ("vad_step_size", "expectation"),
    [
        pytest.param(10, nullcontext(), id="matching"),
        pytest.param(
            20,
            pytest.raises(cv.Invalid, match="different features step sizes"),
            id="different",
        ),
    ],
)
def test_vad_feature_step_size_must_match_wake_word_models(
    config_dir: Path, vad_step_size: int, expectation: AbstractContextManager
) -> None:
    """The VAD model shares the audio frontend, so its step size is validated too."""
    vad_manifest = {
        **MANIFEST,
        "wake_word": "vad",
        "micro": {**MANIFEST["micro"], "feature_step_size": vad_step_size},
    }
    (config_dir / "models" / "vad.json").write_text(json.dumps(vad_manifest))
    config = {
        CONF_MODELS: [
            {
                CONF_MODEL: {
                    CONF_TYPE: TYPE_LOCAL,
                    CONF_PATH: config_dir / "models" / "hey_jarvis.json",
                }
            }
        ],
        CONF_VAD: {
            CONF_MODEL: {
                CONF_TYPE: TYPE_LOCAL,
                CONF_PATH: config_dir / "models" / "vad.json",
            }
        },
    }

    with expectation:
        _feature_step_size_validate(config)


@pytest.mark.parametrize(
    ("models", "expected"),
    [
        pytest.param({CONF_MODEL: "stop"}, ["stop"], id="model"),
        pytest.param({CONF_MODELS: "stop"}, ["stop"], id="models-one"),
        pytest.param(
            {CONF_MODELS: ["stop", "okay_nabu"]}, ["stop", "okay_nabu"], id="models-two"
        ),
    ],
)
def test_playback_rejection_accepts_one_or_more_models(
    set_core_config: SetCoreConfigCallable,
    models: dict[str, Any],
    expected: list[str],
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    config = CONFIG_SCHEMA(
        {CONF_PLAYBACK_REJECTION: {CONF_MICROPHONE: "mic", **models}}
    )
    models_found = _playback_models(config[CONF_PLAYBACK_REJECTION])
    assert [model.id for model in models_found] == expected


@pytest.mark.parametrize(
    "models",
    [
        pytest.param({}, id="none"),
        pytest.param({CONF_MODELS: []}, id="empty"),
        pytest.param({CONF_MODEL: "stop", CONF_MODELS: ["okay_nabu"]}, id="both"),
    ],
)
def test_playback_rejection_needs_one_model_option(
    set_core_config: SetCoreConfigCallable, models: dict[str, Any]
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    with pytest.raises(cv.Invalid):
        CONFIG_SCHEMA({CONF_PLAYBACK_REJECTION: {CONF_MICROPHONE: "mic", **models}})


@pytest.mark.parametrize(
    ("wake_word", "rejection", "expectation"),
    [
        pytest.param("stop", {CONF_MODEL: "stop"}, nullcontext(), id="wake-word"),
        pytest.param(
            "stop",
            {CONF_MODELS: ["stop", "okay_nabu"]},
            nullcontext(),
            id="wake-words",
        ),
        pytest.param(
            "vad",
            {CONF_MODELS: ["okay_nabu", "stop"]},
            pytest.raises(cv.Invalid, match="requires a compiled-in wake word model"),
            id="vad",
        ),
        pytest.param(
            "stop",
            {CONF_MODELS: ["stop", "other"]},
            pytest.raises(cv.Invalid, match="requires a compiled-in wake word model"),
            id="not-compiled-in",
        ),
    ],
)
def test_playback_rejection_needs_a_wake_word_model(
    config_dir: Path,
    wake_word: str,
    rejection: dict[str, Any],
    expectation: AbstractContextManager,
) -> None:
    """A VAD model never fires a detection, so there is nothing to reject."""
    path = config_dir / "models" / "stop.json"
    path.write_text(json.dumps({**MANIFEST, "wake_word": wake_word}))
    config = {
        CONF_MODELS: [
            {
                CONF_ID: model_id,
                CONF_MODEL: {CONF_TYPE: TYPE_LOCAL, CONF_PATH: model_path},
            }
            for model_id, model_path in (
                ("okay_nabu", config_dir / "models" / "hey_jarvis.json"),
                ("stop", path),
            )
        ],
        CONF_PLAYBACK_REJECTION: rejection,
    }

    with expectation:
        _validate_playback_models(config)


@pytest.mark.parametrize(
    ("variant", "task_core", "sdkconfig", "warned"),
    [
        pytest.param(VARIANT_ESP32S3, -1, {}, True, id="any-core"),
        pytest.param(VARIANT_ESP32S3, 1, {}, True, id="core-1"),
        pytest.param(VARIANT_ESP32S3, 0, {}, False, id="core-0"),
        pytest.param(
            VARIANT_ESP32S3,
            -1,
            {"CONFIG_FREERTOS_UNICORE": "y"},
            False,
            id="unicore",
        ),
        pytest.param(VARIANT_ESP32C3, -1, {}, False, id="single-core"),
    ],
)
def test_playback_rejection_warns_off_core_0(
    set_core_config: SetCoreConfigCallable,
    caplog: pytest.LogCaptureFixture,
    variant: str,
    task_core: int,
    sdkconfig: dict[str, str],
    warned: bool,
) -> None:
    """The inference task drops reference audio on the core of the loopback task."""
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_VARIANT: variant},
        full_config={"esp32": {"framework": {"sdkconfig_options": sdkconfig}}},
    )
    config = {CONF_TASK_CORE: task_core, CONF_PLAYBACK_REJECTION: {}}

    with caplog.at_level(logging.WARNING):
        _warn_playback_task_core(config)

    assert ("set task_core: 0" in caplog.text) is warned
