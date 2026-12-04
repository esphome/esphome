"""Sensor value listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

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


def _blocks(text: str) -> str:
    """The generated listener blocks of ``text``."""
    blocks = text[text.index("ESPHOME_FLASH_CONSTINIT static const struct {") :]
    return blocks[: blocks.index("esphome::callback_blocks_install(")]


def test_value_and_raw_automations_are_flash_blocks(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(CONFIG)
    text = " ".join(main_cpp.split())

    blocks = _blocks(text)
    # No filters, so on_raw_value shares the value callbacks with on_value, the copy and MQTT
    record = _record(blocks, "s_auto")
    assert "{(esphome::CallbackBlockHeader::FLASH | 4)}" in record
    assert record.count("callback_function_thunk<float>") == 2
    # The copy publishes the value it is given, through the shared method thunk
    assert "(&sensor::Sensor::publish_state), float>" in record
    assert "(&mqtt::MQTTSensorComponent::on_sensor_state), float>" in record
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
    assert (
        "callback_method_thunk<sensor::Sensor, (&sensor::Sensor::publish_state), float>"
        in text
    )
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
    """A source whose type is not known registers through add_on_state_callback()."""
    sensor.follow_sensor(MockObj("dst", "->"), MockObj("src", "->"))
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_main_section.split())
    assert (
        "src->add_on_state_callback([](float x) -> void { ::dst->publish_state(x); });"
        in text
    )
    assert "callback_blocks_install" not in text


def test_source_sensor_block_holds_its_followers(
    generate_main: Callable[[str | Path], str],
) -> None:
    """The derivative and the analog threshold listen in their own source's block, and nowhere else."""
    text = " ".join(
        generate_main(
            Path(__file__).parent / "config" / "source_listeners.yaml"
        ).split()
    )
    blocks = _blocks(text)
    deriv = _record(blocks, "src_deriv")
    assert "(&derivative::DerivativeSensor<1000>::on_source_state), float>" in deriv
    assert "derivative__deriv__pstorage" in deriv
    thresh = _record(blocks, "src_thresh")
    assert (
        "(&analog_threshold::AnalogThresholdBinarySensor::on_sensor_state), float>"
        in thresh
    )
    assert "analog_threshold__thresh__pstorage" in thresh
    assert blocks.count("on_source_state") == blocks.count("on_sensor_state") == 1
    assert "__src_other__" not in blocks
