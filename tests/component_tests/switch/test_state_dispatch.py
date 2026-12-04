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
    assert extract_packed_value(main_cpp, "sw_a") & DISPATCH_BIT
    # An internal switch's MQTT companion never sends, so it gets no block
    assert "if (esphome__entity == ::sw_internal)" not in text
    assert not extract_packed_value(main_cpp, "sw_internal") & DISPATCH_BIT
    # sw_a's block: its MQTT companion, the copy and its automations
    block = text[text.index("if (esphome__entity == ::sw_a) {") :]
    block = block[: block.index("return;")]
    assert "::mqtt_mqttswitchcomponent_id->on_switch_state();" in block
    assert "::sw_copy->on_source_state();" in block
    # The copy and sw_plain only run their own MQTT companions
    for switch in ("sw_copy", "sw_plain"):
        start = f"if (esphome__entity == ::{switch}) {{ "
        other = text[text.index(start) + len(start) :]
        assert (
            other[: other.index("return;")] == f"::{switch}_mqtt->on_switch_state(); "
        )
    # on_state, on_turn_on and on_turn_off each keep their own filter
    assert "esphome__lambdaaction_id__fn(esphome__arg_state);" in block
    assert "esphome__automation_id_2__fn(esphome__arg_state);" in block
    assert "esphome__automation_id_3__fn(esphome__arg_state);" in block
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
    assert "add_on_state_callback" not in main_cpp
    assert get_define_value("USE_SWITCH_STATE_DISPATCH") is not None


def test_only_switches_with_a_block_are_flagged(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(
        Path(__file__).parent / "config" / "state_dispatch_no_mqtt.yaml"
    )

    assert extract_packed_value(main_cpp, "sw_auto") & DISPATCH_BIT
    assert not extract_packed_value(main_cpp, "sw_none") & DISPATCH_BIT
    assert "if (esphome__entity == ::sw_none)" not in main_cpp


def test_plain_switches_have_no_dispatch(
    generate_main: Callable[[str | Path], str],
) -> None:
    main_cpp = generate_main(
        Path(__file__).parent / "config" / "restore_state_absent_esp32.yaml"
    )

    assert "switch_state_dispatch" not in main_cpp
    assert get_define_value("USE_SWITCH_STATE_DISPATCH") is None
