"""Switch state listeners run from one generated dispatch function."""

from collections.abc import Callable
from pathlib import Path

from tests.component_tests.helpers import DISPATCH_BIT, extract_packed_value
from tests.testing_helpers import get_define_value

CONFIG = Path(__file__).parent / "config" / "state_dispatch.yaml"


def test_state_listeners_are_dispatch_blocks(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(CONFIG)
    text = " ".join(main_cpp.split())

    assert (
        "void esphome::switch_::switch_state_dispatch(switch_::Switch * esphome__entity, bool esphome__arg_state) {"
        in text
    )
    # The source switch runs its YAML automations, the copy and its MQTT companion
    assert "if (esphome__entity == ::sw_a) {" in text
    assert "::sw_copy->publish_state(esphome__arg_state);" in text
    assert "->on_switch_state(esphome__arg_state);" in text
    assert "if (esphome__entity == ::sw_plain) {" in text
    assert extract_packed_value(main_cpp, "sw_a") & DISPATCH_BIT
    assert "add_on_state_callback" not in main_cpp
    assert get_define_value("USE_SWITCH_STATE_DISPATCH") is not None
