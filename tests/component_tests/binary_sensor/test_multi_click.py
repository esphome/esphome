"""Tests for the on_multi_click codegen."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import function_body


def test_multi_click_tracker(generate_main: Callable[[str | Path], str]) -> None:
    """One tracker per sensor; identical timings share one PROGMEM table."""
    main_cpp = generate_main(
        "tests/component_tests/binary_sensor/test_multi_click.yaml"
    )

    timings = re.findall(
        r"static constexpr binary_sensor::MultiClickTriggerEvent (\w+)\[\] PROGMEM",
        main_cpp,
    )
    assert len(timings) == 2
    single, long_press = timings
    trackers = re.findall(
        r"binary_sensor::MultiClickTracker\((\w+), (\w+), (\w+), (\d+)\);", main_cpp
    )
    assert [(sensor, count) for sensor, _, _, count in trackers] == [
        ("button_a", "2"),
        ("button_b", "1"),
    ]
    for _, _, states, count in trackers:
        assert f"static binary_sensor::MultiClickState {states}[{count}];" in main_cpp

    entries = []
    for _, table, _, _ in trackers:
        match = re.search(
            rf"binary_sensor::MultiClickAutomation {table}\[\] PROGMEM = (.*?)\}};",
            main_cpp,
            re.DOTALL,
        )
        assert match is not None, table
        entries += re.findall(
            r"\.timing = (\w+),\s*\.fire = (\w+),\s*\.invalid_cooldown = (\d+),"
            r"\s*\.timing_count = (\d+),",
            match.group(1),
        )
    assert [(t, c, n) for t, _, c, n in entries] == [
        (single, "1000", "2"),
        (long_press, "500", "1"),
        (single, "1000", "2"),
    ]
    # Each entry calls its own function, which runs the actions directly
    for (_, function, _, _), message in zip(
        entries, ("a single", "a long", "b single"), strict=True
    ):
        body = function_body(main_cpp, function)
        assert f'"{message}"' in body
        assert "->trigger(" not in body
