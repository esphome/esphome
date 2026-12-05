"""Binary sensor state listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import listener_blocks, listener_record


def _record(blocks: str, binary_sensor: str) -> str:
    return listener_record(blocks, binary_sensor, "state_callbacks_")


def test_state_listeners_main_time_first_then_setup_order(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """Automations, the counter and the feedback cover in the order built, then setup-time listeners in
    setup order: multi click, the copy, MQTT, then the copy whose setup_priority puts it after MQTT."""
    main_cpp = generate_main(component_config_path("state_listeners.yaml"))
    blocks = listener_blocks(main_cpp)

    record = _record(blocks, "bs_a")
    assert "FLASH | 10)" in record
    main_time = [
        record.index(entry)
        for entry in (
            "&esphome__automation_id__fn)",
            "&esphome__automation_id_2__fn)",
            "&esphome__lambdaaction_id_3__fn)",
            "&esphome__automation_id_4__fn)",
            "(&counter::CounterSensor::on_source_state), bool>",
            "(&feedback::FeedbackCover::on_open_endstop), bool>",
        )
    ]
    assert main_time == sorted(main_time)
    setup_time = [
        record.index(entry)
        for entry in (
            "(&binary_sensor::MultiClickBase::on_state), bool>",
            "copy__bs_copy__pstorage)",
            "&mqtt::MQTTBinarySensorComponent::on_binary_sensor_state), bool>",
            "copy__bs_late_copy__pstorage)",
        )
    ]
    assert max(main_time) < min(setup_time)
    assert setup_time == sorted(setup_time)
    # The feedback cover's obstacle sensor listens before its MQTT companion
    plain = _record(blocks, "bs_plain")
    assert plain.index("FeedbackCover::on_close_obstacle") < plain.index(
        "on_binary_sensor_state"
    )
    # The copy only runs its own MQTT companion
    assert "FLASH | 1)" in _record(blocks, "bs_copy")
    # internal: true can be undone before MQTT's setup(), so the companion still listens
    assert "on_binary_sensor_state" in _record(blocks, "bs_internal")
    assert "add_on_state_callback" not in main_cpp
