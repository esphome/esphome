"""Sensor value listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

import esphome.codegen as cg
from esphome.components import number, sensor
from esphome.core import CORE, ID
from tests.component_tests.helpers import listener_blocks, listener_record


def _record(blocks: str, sensor: str) -> str:
    return listener_record(blocks, sensor, "callback_")


def test_value_and_raw_automations_are_flash_blocks_in_dev_order(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("value_listeners.yaml"))
    blocks = listener_blocks(main_cpp)
    # No filters, so on_raw_value shares the value callbacks: the automations and the copy, then MQTT,
    # which registered in its setup()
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


def test_follow_sensor_number_source_uses_the_callback() -> None:
    """A number source is not a sensor, so it keeps registering through add_on_state_callback()."""
    src = cg.new_Pvariable(ID("src", is_declaration=True, type=number.Number))
    dst = cg.new_Pvariable(ID("dst", is_declaration=True, type=sensor.Sensor))
    sensor.follow_sensor(dst, src)
    CORE.flush_tasks()
    text = " ".join(CORE.cpp_main_section.split())
    assert "src->add_on_state_callback(" in text
    assert "callback_blocks_install" not in text


def test_source_sensor_block_holds_its_followers(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The derivative and the analog threshold listen in their own source's block, and nowhere else."""
    blocks = listener_blocks(
        generate_main(component_config_path("value_listeners.yaml"))
    )
    deriv = _record(blocks, "src_deriv")
    assert "(&derivative::DerivativeSensor<1000>::on_source_state), float>" in deriv
    assert "derivative__deriv__pstorage" in deriv
    thresh = _record(blocks, "src_thresh")
    assert (
        "(&analog_threshold::AnalogThresholdBinarySensor::on_sensor_state), float>"
        in thresh
    )
    assert "analog_threshold__thresh__pstorage" in thresh
    on_threshold = "AnalogThresholdBinarySensor::on_sensor_state"
    assert blocks.count("on_source_state") == blocks.count(on_threshold) == 1
    # src_other only feeds its MQTT companion
    assert "FLASH | 1)" in _record(blocks, "src_other")
