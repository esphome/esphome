"""Switch state listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import listener_blocks, listener_record


def _record(blocks: str, switch: str) -> str:
    return listener_record(blocks, switch, "state_callback_")


def test_state_listeners_are_one_block_per_switch(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """sw_a's block holds its three automations, its copy and its MQTT companion."""
    main_cpp = generate_main(component_config_path("state_listeners.yaml"))
    blocks = listener_blocks(main_cpp)

    record = _record(blocks, "sw_a")
    assert "FLASH | 5)" in record
    for entry in (
        "&esphome__lambdaaction_id__fn)",
        "&esphome__automation_id_2__fn)",
        "&esphome__automation_id_3__fn)",
    ):
        assert entry in record
    assert (
        "copy::CopySwitch::on_source_state), bool>), "
        "static_cast<copy::CopySwitch *>(reinterpret_cast<copy::CopySwitch *>("
        "copy__sw_copy__pstorage))" in record
    )
    assert "&mqtt::MQTTSwitchComponent::on_switch_state), bool>" in record
    # The copy and sw_plain only run their own MQTT companions
    for name in ("sw_copy", "sw_plain"):
        assert "FLASH | 1)" in _record(blocks, name)
    # internal: true can be undone before MQTT's setup(), so the companion still listens
    assert "on_switch_state" in _record(blocks, "sw_internal")
    assert "add_on_state_callback" not in main_cpp


def test_only_switches_with_listeners_get_a_block(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    blocks = listener_blocks(
        generate_main(component_config_path("state_listeners_no_mqtt.yaml"))
    )

    assert "__sw_none__pstorage" not in blocks
    # The on_turn_on automation and the binary sensor follower through the shared method thunk
    record = _record(blocks, "sw_auto")
    assert "static_cast<esphome::callback_function_t<bool>>((&esphome__" in record
    assert (
        "callback_method_thunk<binary_sensor::BinarySensor, (&binary_sensor::BinarySensor::publish_state), bool>"
        in record
    )
