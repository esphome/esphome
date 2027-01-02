"""Tests for the click and double click trigger codegen."""

from collections.abc import Callable
from pathlib import Path
import re

from esphome.core import CORE
from tests.component_tests.helpers import listener_blocks, listener_record


def test_click_triggers(generate_main: Callable[[str | Path], str]) -> None:
    """Each trigger gets a detector and a callback with its timing in milliseconds, defaults 50 and 350."""
    main_cpp = generate_main("tests/component_tests/binary_sensor/test_click.yaml")

    kinds = dict(
        re.findall(
            r"new\((\w+)\) binary_sensor::(Click|DoubleClick)Detector\(\);", main_cpp
        )
    )
    calls = re.findall(r"if \(!\(::(\w+)->check\(state, (\d+), (\d+)\)\)\)", main_cpp)
    assert [(kinds[detector_id], *timing) for detector_id, *timing in calls] == [
        ("Click", "50", "350"),
        ("Click", "1000", "3000"),
        ("DoubleClick", "20", "400"),
    ]
    # Each automation's function is an entry of button_a's flash block, in config order
    record = listener_record(listener_blocks(main_cpp), "button_a", "state_callbacks_")
    assert "FLASH | 3)" in record
    assert re.findall(r"\(&(esphome__automation_id\w*)__fn\)", record) == [
        "esphome__automation_id",
        "esphome__automation_id_2",
        "esphome__automation_id_3",
    ]
    assert "add_on_state_callback" not in main_cpp
    # Only the automation with a delay keeps an Automation object
    assert re.findall(r"new\((\w+)\) Automation<>\(\);", main_cpp) == [
        "automation_id_2"
    ]
    assert "::automation_id_2->trigger();" in main_cpp
    assert "USE_BINARY_SENSOR_CLICK_TRIGGER" in {define.name for define in CORE.defines}
