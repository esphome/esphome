"""Tests for the on_multi_click codegen."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import (
    function_body,
    listener_blocks,
    listener_record,
)


def test_multi_click_timing_tables(generate_main: Callable[[str | Path], str]) -> None:
    """Identical timings share one PROGMEM table; the default cooldown is not set."""
    main_cpp = generate_main(
        "tests/component_tests/binary_sensor/test_multi_click.yaml"
    )

    tables = re.findall(
        r"static constexpr binary_sensor::MultiClickTriggerEvent (\w+)\[\] PROGMEM",
        main_cpp,
    )
    assert len(tables) == 2
    single, long_press = tables
    callbacks = re.findall(
        r"FireCallback<(\w+), binary_sensor::MultiClickBase>\((\w+), (\w+), (\d+)\);",
        main_cpp,
    )
    assert [args for _, *args in callbacks] == [
        ["button_a", single, "2"],
        ["button_a", long_press, "1"],
        ["button_b", single, "2"],
    ]
    # Each callback calls its own function, which runs the actions directly
    for (function, *_), message in zip(
        callbacks, ("a single", "a long", "b single"), strict=True
    ):
        body = function_body(main_cpp, function)
        assert f'"{message}"' in body
        assert "->trigger(" not in body
    assert main_cpp.count("set_invalid_cooldown(") == 1
    assert "set_invalid_cooldown(500);" in main_cpp
    # Each callback listens in its own binary sensor's block, in config order
    blocks = listener_blocks(main_cpp)
    owners = {
        "button_a": ["multiclickbase_id", "multiclickbase_id_2"],
        "button_b": ["multiclickbase_id_3"],
    }
    for button, callbacks_of in owners.items():
        record = listener_record(blocks, button, "state_callbacks_")
        assert "(&binary_sensor::MultiClickBase::on_state), bool>" in record
        assert re.findall(r"esphome__binary_sensor_(\w+)__pstorage", record) == (
            callbacks_of
        )
