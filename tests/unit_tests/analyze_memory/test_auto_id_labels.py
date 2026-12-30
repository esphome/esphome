"""Tests for labelling generated ids with their place in the YAML."""

from esphome import codegen as cg
from esphome.analyze_memory.cli import _format_pstorage_name, _truncate_name
from esphome.analyze_memory.helpers import describe_auto_ids
from esphome.components import switch  # noqa: F401  registers switch.turn_on
from esphome.core import ID


def _id(name: str, type_name: str, *, manual: bool = False) -> ID:
    return ID(
        name,
        is_declaration=True,
        type=cg.esphome_ns.class_(type_name),
        is_manual=manual,
    )


def test_describe_auto_ids() -> None:
    config = {
        "cover": [
            {
                "id": _id("gate", "Cover", manual=True),
                "open_action": {
                    "automation_id": _id("automation_id", "Automation"),
                    "then": [
                        {
                            "switch.turn_on": {"id": "relay"},
                            "type_id": _id("applyaction_id", "ApplyAction"),
                        },
                        {
                            "if": {
                                "then": [
                                    {
                                        "delay": 200,
                                        "type_id": _id("delayaction_id", "DelayAction"),
                                    }
                                ]
                            },
                            "type_id": _id("ifaction_id", "IfAction"),
                        },
                    ],
                },
            }
        ],
        "logger": {"id": _id("logger_logger_id", "Logger"), "baud_rate": 0},
        # remote_receiver binary sensors carry a type_id but are not actions
        "binary_sensor": [
            {
                "platform": "remote_receiver",
                "type_id": _id("rawbinarysensor_id", "RawBinarySensor"),
            }
        ],
    }
    assert describe_auto_ids(config) == {
        "automation_id": "Automation in gate.open_action",
        "applyaction_id": "ApplyAction switch.turn_on in gate.open_action.then[0]",
        "ifaction_id": "IfAction if in gate.open_action.then[1]",
        "delayaction_id": "DelayAction delay in gate.open_action.then[1].if.then[0]",
        "logger_logger_id": "Logger in logger",
        "rawbinarysensor_id": "RawBinarySensor in binary_sensor[0]",
    }


def test_format_pstorage_name_uses_label() -> None:
    labels = {"delayaction_id_3": "DelayAction delay in gate.open_action.then[2]"}
    assert (
        _format_pstorage_name("esphome__delayaction_id_3__pstorage", labels)
        == "storage for delayaction_id_3: DelayAction delay in gate.open_action.then[2]"
    )
    # Without a label, and outside analyze-memory (CI extract), the id is kept
    assert (
        _format_pstorage_name("esphome__delayaction_id_4__pstorage", labels)
        == "storage for delayaction_id_4"
    )
    assert (
        _format_pstorage_name("esphome__delayaction_id_3__pstorage")
        == "storage for delayaction_id_3"
    )


def test_truncate_name_keeps_the_ends_of_storage_lines() -> None:
    name = "storage for delayaction_id_3: DelayAction delay in gate.on_release[0].then[1].if.then[1]"
    short = _truncate_name(name, 55)
    assert len(short) == 55
    assert short.startswith("storage for delayaction_id_3")
    assert short.endswith("if.then[1]")
    # Other names keep their start, as before
    assert _truncate_name("x" * 60, 55) == "x" * 52 + "..."
    assert _truncate_name("short", 55) == "short"


def test_describe_auto_ids_starts_at_a_user_set_trigger_id() -> None:
    """A block named by trigger_id or automation_id is an anchor too; a reference is not."""
    config = {
        "esphome": {
            "on_boot": [
                {
                    "trigger_id": _id("boot_trigger", "StartupTrigger", manual=True),
                    "automation_id": _id("automation_id", "Automation"),
                    "then": [
                        {
                            "delay": 1000,
                            "type_id": _id("delayaction_id", "DelayAction"),
                        },
                        {
                            "switch.turn_on": {
                                "id": ID("relay", is_declaration=False, is_manual=True)
                            },
                            "type_id": _id("applyaction_id", "ApplyAction"),
                        },
                    ],
                }
            ]
        }
    }
    labels = describe_auto_ids(config)
    assert labels["delayaction_id"] == "DelayAction delay in boot_trigger.then[0]"
    assert (
        labels["applyaction_id"] == "ApplyAction switch.turn_on in boot_trigger.then[1]"
    )
