"""Switch state listeners are constant blocks in flash that setup() installs."""

from collections.abc import Callable
from pathlib import Path
from typing import Any

import pytest

from esphome.components import switch
from esphome.cpp_generator import MockObj

CONFIG_DIR = Path(__file__).parent / "config"


def _blocks(main_cpp: str) -> str:
    text = " ".join(main_cpp.split())
    if "esphome__listener_blocks PROGMEM" not in text:
        return ""
    start = text.index("ESPHOME_FLASH_CONSTINIT static const struct {")
    return text[start : text.index("esphome::callback_blocks_install(", start)]


def _record(blocks: str, switch: str) -> str:
    """The entries of ``switch``'s record."""
    marker = f"__{switch}__pstorage))->state_callback_"
    start = blocks.index(marker)
    end = blocks.find("->state_callback_", start + len(marker))
    return blocks[start : len(blocks) if end < 0 else end]


def test_state_listeners_in_dev_order(
    generate_main: Callable[[str | Path], str],
) -> None:
    """Automations in the order built, then setup-time listeners in setup order: the copy, MQTT, then the
    copy whose setup_priority puts it after MQTT."""
    main_cpp = generate_main(CONFIG_DIR / "state_listeners.yaml")
    blocks = _blocks(main_cpp)

    record = _record(blocks, "sw_a")
    assert "FLASH | 6)" in record
    order = [
        record.index(entry)
        for entry in (
            "&esphome__lambdaaction_id__fn)",
            "&esphome__automation_id_2__fn)",
            "&esphome__automation_id_3__fn)",
            "copy::CopySwitch::on_source_state), bool>), "
            "reinterpret_cast<copy::CopySwitch *>(copy__sw_copy__pstorage)",
            "&mqtt::MQTTSwitchComponent::on_switch_state), bool>",
            "(copy__sw_late_copy__pstorage)",
        )
    ]
    assert order == sorted(order)
    # The copy and sw_plain only run their own MQTT companions
    for name in ("sw_copy", "sw_plain"):
        assert "FLASH | 1)" in _record(blocks, name)
    # internal: true can be undone before MQTT's setup(), so the companion still listens
    assert "on_switch_state" in _record(blocks, "sw_internal")
    assert "add_on_state_callback" not in main_cpp


def test_turn_on_and_off_keep_their_filter(
    generate_main: Callable[[str | Path], str],
) -> None:
    text = " ".join(generate_main(CONFIG_DIR / "state_listeners.yaml").split())
    on_fn = text[
        text.index(
            "esphome__automation_id_2__fn(const std::remove_cvref_t<bool> & state) {"
        ) :
    ]
    off_fn = text[
        text.index(
            "esphome__automation_id_3__fn(const std::remove_cvref_t<bool> & state) {"
        ) :
    ]
    assert on_fn.split("}")[0].count("if (!(state)) return;") == 1
    assert off_fn.split("}")[0].count("if (!(!state)) return;") == 1


def test_only_switches_with_listeners_get_a_block(
    generate_main: Callable[[str | Path], str],
) -> None:
    blocks = _blocks(generate_main(CONFIG_DIR / "state_listeners_no_mqtt.yaml"))

    assert "__sw_none__pstorage" not in blocks
    # The on_turn_on automation, then the binary sensor follower through the shared method thunk
    record = _record(blocks, "sw_auto")
    assert record.index("reinterpret_cast<void *>((&esphome__") < record.index(
        "callback_method_thunk<(&binary_sensor::BinarySensor::publish_state), bool>"
    )


def test_plain_switches_have_no_blocks(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(CONFIG_DIR / "restore_state_absent_esp32.yaml")

    assert "callback_blocks_install" not in main_cpp


@pytest.mark.parametrize(
    "kwargs",
    [{}, {"call": MockObj("x")(), "method": (MockObj("o"), MockObj("C"), "m")}],
)
def test_register_state_listener_needs_call_or_method(kwargs: dict[str, Any]) -> None:
    with pytest.raises(ValueError, match="takes one of call and method"):
        switch.register_state_listener(MockObj("sw"), **kwargs)
