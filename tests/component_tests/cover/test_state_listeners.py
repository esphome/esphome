"""Cover state listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import listener_blocks, listener_record


def test_state_listeners_triggers_first_then_setup_order(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    """The state triggers, then setup-time listeners in setup order: the copy, MQTT, then the copy whose
    setup_priority puts it after MQTT."""
    main_cpp = generate_main(component_config_path("state_listeners.yaml"))
    blocks = listener_blocks(main_cpp)

    record = listener_record(blocks, "door", "state_callback_")
    assert "FLASH | 4)" in record
    order = [
        record.index(entry)
        for entry in (
            "(&esphome__door__state_triggers)",
            "copy__door_copy__pstorage)",
            "(&mqtt::MQTTCoverComponent::on_cover_state)>",
            "copy__late_copy__pstorage)",
        )
    ]
    assert order == sorted(order)
    # The copy only runs its own MQTT companion
    copy = listener_record(blocks, "door_copy", "state_callback_")
    assert "FLASH | 1)" in copy
    assert "on_cover_state" in copy
    # internal: true can be undone before MQTT's setup(), so the companion still listens
    assert "on_cover_state" in listener_record(blocks, "hidden", "state_callback_")
    assert "add_on_state_callback" not in main_cpp
