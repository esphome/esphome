"""An LVGL binary sensor publishes its initial state once the listener blocks are installed."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import listener_blocks, listener_record


def test_initial_state_published_after_listeners_installed(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("binary_sensor_initial_state.yaml"))
    # The on_state automation is in the flash block, which must be installed before the publish
    record = listener_record(
        listener_blocks(main_cpp), "checked_sensor", "state_callbacks_"
    )
    assert "callback_function_thunk<bool>" in record
    install = main_cpp.index("esphome::callback_blocks_install(")
    # The event handler publishes too; the startup read is the one after the install
    assert main_cpp[install:].count("checked_sensor->publish_state(") == 1
    # Not publish_initial_state(), which would publish again a state an earlier automation already set
    assert "checked_sensor->publish_initial_state(" not in main_cpp
