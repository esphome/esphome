"""Sensor value listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

import esphome.codegen as cg
from esphome.components import sensor
from esphome.core import CORE, ID
from esphome.cpp_generator import MockObj

CONFIG = Path(__file__).parent / "config" / "value_listeners.yaml"


def _record(blocks: str, sensor: str) -> str:
    """The entries of ``sensor``'s record."""
    marker = f"__{sensor}__pstorage))->callback_"
    start = blocks.index(marker)
    end = blocks.find("->callback_", start + len(marker))
    return blocks[start : len(blocks) if end < 0 else end]


def test_value_and_raw_automations_are_flash_blocks_in_dev_order(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(CONFIG)
    text = " ".join(main_cpp.split())

    blocks = text[text.index("ESPHOME_FLASH_CONSTINIT static const struct {") :]
    blocks = blocks[: blocks.index("esphome::callback_blocks_install(")]
    # No filters, so on_raw_value shares the value callbacks: on_value, on_raw_value, the copy, then MQTT
    record = _record(blocks, "s_auto")
    assert "{(esphome::CallbackBlockHeader::FLASH | 4)}" in record
    entries = record.split("{(&esphome::callback_")[1:]
    assert [entry.split("<")[0] for entry in entries] == [
        "function_thunk",
        "function_thunk",
        "method_thunk",
        "method_thunk",
    ]
    # The copy publishes the value it is given, through the shared method thunk
    assert "(&sensor::Sensor::publish_state), float>" in entries[2]
    assert "(&mqtt::MQTTSensorComponent::on_sensor_state), float>" in entries[3]
    assert "on_sensor_state" in _record(blocks, "s_copy")
    # internal: true can be undone before MQTT's setup(), so the companion still listens
    assert "on_sensor_state" in _record(blocks, "s_plain")
    assert "add_on_state_callback" not in main_cpp
    assert "add_on_raw_state_callback" not in main_cpp


def test_follow_sensor_uses_the_block_for_a_sensor_source() -> None:
    """A sensor source gets the follower in its listener block, through the shared method thunk."""
    CORE.config = {}
    src = cg.new_Pvariable(ID("src", is_declaration=True, type=sensor.Sensor))
    dst = cg.new_Pvariable(ID("dst", is_declaration=True, type=sensor.Sensor))
    sensor.follow_sensor(dst, src)
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_main_section.split())
    assert "callback_method_thunk<(&sensor::Sensor::publish_state), float>" in text
    assert "add_on_state_callback" not in text


def test_number_sensor_follows_through_the_number_callback(
    generate_main: Callable[[str | Path], str],
) -> None:
    """A number source is not a sensor, so follow_sensor() still registers through add_on_state_callback()."""
    text = " ".join(
        generate_main(
            Path(__file__).parent / "config" / "value_listeners_number.yaml"
        ).split()
    )
    assert (
        "n_source->add_on_state_callback([](float x) -> void { ::s_from_number->publish_state(x); });"
        in text
    )
    assert "callback_blocks_install" not in text


def test_follow_sensor_unknown_source_uses_the_callback() -> None:
    """A source whose type is not known keeps dev's add_on_state_callback() path."""
    sensor.follow_sensor(MockObj("dst", "->"), MockObj("src", "->"))
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_main_section.split())
    assert (
        "src->add_on_state_callback([](float x) -> void { ::dst->publish_state(x); });"
        in text
    )
    assert "callback_blocks_install" not in text


@pytest.mark.parametrize(
    "kwargs",
    [{}, {"call": MockObj("x")(), "method": (MockObj("o"), MockObj("C"), "m")}],
)
def test_register_value_listener_needs_call_or_method(kwargs: dict[str, Any]) -> None:
    with pytest.raises(ValueError, match="takes one of call and method"):
        sensor.register_value_listener(MockObj("s"), **kwargs)
