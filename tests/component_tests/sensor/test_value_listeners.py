"""Sensor value listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

from esphome.components import sensor
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from tests.component_tests.helpers import listener_blocks, listener_record


def _record(blocks: str, sensor: str) -> str:
    return listener_record(blocks, sensor, "callback_")


def test_value_and_raw_automations_are_flash_blocks(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("value_listeners.yaml"))
    blocks = listener_blocks(main_cpp)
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
