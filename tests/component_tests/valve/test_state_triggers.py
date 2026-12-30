"""Tests for the valve on_open and on_closed triggers."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import static_function_body


def test_state_triggers_run_on_entering_their_state(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("state_triggers.yaml"))

    assert main_cpp.count("tap->add_on_state_callback(") == 1
    assert "tap->add_on_state_callback(esphome__tap__on_state_callback);" in main_cpp
    body = static_function_body(main_cpp, "esphome__tap__on_state_callback")
    for check in ("::tap->is_fully_open()", "::tap->is_fully_closed()"):
        match = re.search(rf"bool tap_now(\w*) = {re.escape(check)};", body)
        assert match is not None, check
        n = match.group(1)
        assert f"static bool tap_last{n};" in body
        assert (
            f"if (((tap_last{n} == tap_now{n}) && (tap_now{n} && (!tap_was{n}))))"
            in body
        )
    assert body.index("is_fully_open") < body.index("is_fully_closed")
    assert "drain->add_on_state_callback(" not in main_cpp
