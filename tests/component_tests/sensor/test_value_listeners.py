"""Sensor value listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path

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
    assert "{esphome::CallbackBlockHeader::FLASH | 4u}" in record
    entries = record.split("{&esphome::callback_")[1:]
    assert [entry.split("<")[0] for entry in entries] == [
        "function_thunk",
        "function_thunk",
        "function_thunk",
        "method_thunk",
    ]
    assert "&mqtt::MQTTSensorComponent::on_sensor_state, float>" in entries[3]
    # The copy publishes the value it is given
    assert "::s_copy->publish_state(esphome__arg_state);" in text
    assert "on_sensor_state" in _record(blocks, "s_copy")
    assert "add_on_state_callback" not in main_cpp
    assert "add_on_raw_state_callback" not in main_cpp
