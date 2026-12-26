"""Tests for the model checks of tflite_audio."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import tflite_audio
from esphome.components.tflite_model_io.model_reader import ModelIo, TensorSpec
import esphome.config_validation as cv
from esphome.const import PlatformFramework
from tests.component_tests.types import SetCoreConfigCallable

FIXTURE = Path(__file__).parents[2] / "components" / "tflite_audio" / "model.tflite"
STREAMING_INPUT = TensorSpec(shape=(1, 3, 40), type="int8")
PROBABILITY = TensorSpec(shape=(1, 1), type="uint8", scale=1 / 256)


def test_fixture_is_accepted() -> None:
    tflite_audio.validate_model_io(FIXTURE)


@pytest.mark.parametrize(
    ("inputs", "outputs", "message"),
    [
        ((TensorSpec((1, 40), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((1, 3, 32), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((2, 3, 40), "int8"),), (PROBABILITY,), "input int8"),
        ((TensorSpec((1, 3, 40), "float32"),), (PROBABILITY,), "input float32"),
        ((TensorSpec((1, 256, 40), "int8"),), (PROBABILITY,), "input int8"),
        ((STREAMING_INPUT,), (TensorSpec((1, 4, 1), "uint8"),), "output uint8"),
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


@pytest.mark.parametrize(
    "output",
    [
        TensorSpec((1, 1), "uint8"),
        TensorSpec((1, 1), "uint8", 1 / 256, -128),
        TensorSpec((1, 1), "int8", 1 / 256, 0),
        TensorSpec((1, 1), "int8", 1 / 128, -128),
    ],
)
def test_an_output_that_is_not_a_probability_is_rejected(
    monkeypatch: pytest.MonkeyPatch, output: TensorSpec
) -> None:
    monkeypatch.setattr(
        tflite_audio,
        "read_model_io",
        lambda path: ModelIo((STREAMING_INPUT,), (output,)),
    )
    with pytest.raises(cv.Invalid, match="a probability needs scale"):
        tflite_audio.validate_model_io(FIXTURE)


@pytest.mark.parametrize(
    ("output", "output_index"),
    [
        (TensorSpec((1, 1), "int8", 1 / 256, -128), 0),
        (TensorSpec((1, 4), "uint8", 1 / 256), 3),
        (TensorSpec((1, 4), "int8", 1 / 256, -128), 1),
    ],
)
def test_models_with_several_classes_are_accepted(
    monkeypatch: pytest.MonkeyPatch, output: TensorSpec, output_index: int
) -> None:
    monkeypatch.setattr(
        tflite_audio,
        "read_model_io",
        lambda path: ModelIo((TensorSpec((1, 255, 40), "int8"),), (output,)),
    )
    tflite_audio.validate_model_io(FIXTURE, output_index)


def test_the_class_must_be_one_the_model_outputs(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        tflite_audio,
        "read_model_io",
        lambda path: ModelIo(
            (STREAMING_INPUT,), (TensorSpec((1, 4), "uint8", 1 / 256),)
        ),
    )
    with pytest.raises(cv.Invalid, match="class 4"):
        tflite_audio.validate_model_io(FIXTURE, 4)


def test_an_interval_on_a_streaming_model_is_rejected(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(
        tflite_audio,
        "read_model_operators",
        lambda path: frozenset({"VAR_HANDLE", "FULLY_CONNECTED"}),
    )
    tflite_audio.validate_model_io(FIXTURE)
    with pytest.raises(cv.Invalid, match="streaming model"):
        tflite_audio.validate_model_io(FIXTURE, inference_interval=2)


def test_an_interval_on_a_model_without_state_is_accepted() -> None:
    tflite_audio.validate_model_io(FIXTURE, inference_interval=2)


@pytest.mark.parametrize(
    ("slices", "stateful", "interval", "warns"),
    [
        (3, False, None, True),
        (3, False, 2, False),
        (3, True, None, False),
        (1, False, None, False),
    ],
)
def test_a_model_without_state_and_interval_is_warned_about(
    monkeypatch: pytest.MonkeyPatch,
    caplog: pytest.LogCaptureFixture,
    slices: int,
    stateful: bool,
    interval: int | None,
    warns: bool,
) -> None:
    model_io = ModelIo((TensorSpec((1, slices, 40), "int8"),), (PROBABILITY,))
    operators = frozenset({"VAR_HANDLE"} if stateful else {"FULLY_CONNECTED"})
    monkeypatch.setattr(tflite_audio, "read_model_io", lambda path: model_io)
    monkeypatch.setattr(tflite_audio, "read_model_operators", lambda path: operators)

    tflite_audio.validate_model_io(FIXTURE, inference_interval=interval)

    assert ("separate blocks" in caplog.text) == warns


def test_unreadable_model_is_rejected(tmp_path: Path) -> None:
    model = tmp_path / "broken.tflite"
    model.write_bytes(b"not a model")
    with pytest.raises(cv.Invalid):
        tflite_audio.validate_model_io(model)


def test_manifest_supplies_the_tuning_values() -> None:
    manifest = {
        "version": 2,
        "wake_word": "Okay Nabu",
        "micro": {
            "probability_cutoff": 0.85,
            "sliding_window_size": 5,
            "feature_step_size": 10,
            "tensor_arena_size": 26080,
        },
    }
    assert tflite_audio.manifest_values(manifest) == {
        "wake_word": "Okay Nabu",
        "probability_cutoff": 0.85,
        "sliding_window_size": 5,
        "features_step_size": 10,
        "tensor_arena_size": 26080,
    }


def test_version_1_manifest_implies_step_and_arena() -> None:
    manifest = {
        "version": 1,
        "micro": {"probability_cutoff": 0.5, "sliding_window_average_size": 10},
    }
    assert tflite_audio.manifest_values(manifest) == {
        "probability_cutoff": 0.5,
        "sliding_window_size": 10,
        "features_step_size": 20,
        "tensor_arena_size": 45672,
    }


def test_manifest_of_another_kind_supplies_nothing() -> None:
    assert not tflite_audio.manifest_values({"model": "digit.tflite"})


def test_manifest_naming_a_wake_word_needs_its_micro_section() -> None:
    manifest = {"version": 2, "wake_word": "hey", "mirco": {}}
    with pytest.raises(cv.Invalid, match="Invalid model manifest.*micro"):
        tflite_audio.manifest_values(manifest)


def test_wake_word_manifest_without_its_micro_section_is_rejected() -> None:
    manifest = {"type": "micro", "version": 2, "mirco": {}}
    with pytest.raises(cv.Invalid, match="Invalid model manifest.*micro"):
        tflite_audio.manifest_values(manifest)


@pytest.mark.parametrize(
    "micro",
    [
        {"probability_cutoff": 1.5},
        {"sliding_window_size": 0},
        {"feature_step_size": 40},
        {"tensor_arena_size": 1},
        {"tensor_arena_size": 5000000},
        {"minimum_esphome_version": "2999.1.0"},
        "not a mapping",
    ],
)
def test_invalid_manifest_is_rejected(micro: object) -> None:
    with pytest.raises(cv.Invalid, match="Invalid model manifest"):
        tflite_audio.manifest_values({"version": 2, "micro": micro})


@pytest.mark.parametrize(
    ("manifest", "configured", "expected"),
    [
        (None, {}, 0.9),
        ({"micro": {"probability_cutoff": 0.7}}, {}, 0.7),
        ({"micro": {"probability_cutoff": 0.7}}, {"probability_cutoff": 0.6}, 0.6),
    ],
)
def test_the_entry_wins_over_the_manifest_and_the_default(
    monkeypatch: pytest.MonkeyPatch,
    manifest: dict | None,
    configured: dict,
    expected: float,
) -> None:
    monkeypatch.setattr(tflite_audio, "resolve_model_manifest", lambda _: manifest)
    assert tflite_audio.apply_manifest(configured)["probability_cutoff"] == expected


def _entry(**changes: object) -> dict:
    source = {"microphone": "mic", "bits_per_sample": 16, "channels": [0]}
    return {
        "microphone": source | {"gain_factor": 1, "id": object()},
        "features_step_size": 10,
        "task_core": -1,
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
        ("task_core", 1),
        ("ring_buffer_duration", cv.TimePeriod(milliseconds=500)),
    ],
)
def test_different_audio_needs_its_own_engine(option: str, value: object) -> None:
    changed = _entry()
    microphone_options = ("microphone", "channels", "gain_factor")
    (changed["microphone"] if option in microphone_options else changed)[option] = value
    assert tflite_audio.engine_key(changed) != tflite_audio.engine_key(_entry())


def test_the_default_ring_buffer_duration_shares_an_engine_with_leaving_it_out() -> (
    None
):
    explicit = _entry(ring_buffer_duration=cv.TimePeriod(milliseconds=120))
    assert tflite_audio.engine_key(explicit) == tflite_audio.engine_key(_entry())


def test_equivalent_ring_buffer_durations_share_an_engine() -> None:
    one_second = _entry(ring_buffer_duration=cv.TimePeriod(seconds=1))
    milliseconds = _entry(ring_buffer_duration=cv.TimePeriod(milliseconds=1000))
    assert tflite_audio.engine_key(one_second) == tflite_audio.engine_key(milliseconds)


def test_the_output_class_reaches_the_component(
    monkeypatch: pytest.MonkeyPatch,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    two_classes = ModelIo((STREAMING_INPUT,), (TensorSpec((1, 2), "uint8", 1 / 256),))
    monkeypatch.setattr(tflite_audio, "read_model_io", lambda path: two_classes)

    main_cpp = generate_main(component_config_path("output_index.yaml"))

    assert "set_output_index(1);" in main_cpp


def _stack_entries(*placements: bool | None) -> list[dict]:
    return [
        _entry(**({} if p is None else {"task_stack_in_psram": p})) for p in placements
    ]


@pytest.mark.parametrize(
    "placements", [(True, True), (False, False), (True, None), (None, None)]
)
def test_models_sharing_an_engine_may_agree_on_the_stack(
    set_core_config: SetCoreConfigCallable, placements: tuple
) -> None:
    entries = _stack_entries(*placements)
    set_core_config(PlatformFramework.ESP32_IDF, full_config={"tflite_audio": entries})
    assert tflite_audio._validate_shared_stack(entries[0]) is entries[0]


def test_models_sharing_an_engine_cannot_disagree_on_the_stack(
    set_core_config: SetCoreConfigCallable,
) -> None:
    entries = _stack_entries(True, False)
    set_core_config(PlatformFramework.ESP32_IDF, full_config={"tflite_audio": entries})
    with pytest.raises(cv.Invalid, match="task_stack_in_psram"):
        tflite_audio._validate_shared_stack(entries[1])


def test_models_on_different_engines_may_differ_on_the_stack(
    set_core_config: SetCoreConfigCallable,
) -> None:
    entries = [
        _entry(task_stack_in_psram=True, features_step_size=20),
        _entry(task_stack_in_psram=False),
    ]
    set_core_config(PlatformFramework.ESP32_IDF, full_config={"tflite_audio": entries})
    assert tflite_audio._validate_shared_stack(entries[1]) is entries[1]
