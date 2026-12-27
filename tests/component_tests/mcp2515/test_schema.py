"""MCP2515 configuration schema."""

from esphome.components.mcp2515 import canbus as mcp2515

BASE_OPTIONS = {"can_id": 1, "cs_pin": 5}


def test_interrupt_pin_is_optional() -> None:
    """Without the INT output the controller is polled, as before."""
    assert "interrupt_pin" not in mcp2515.CONFIG_SCHEMA(BASE_OPTIONS)


def test_interrupt_pin_is_an_input() -> None:
    """The INT output is read as an internal input pin."""
    config = mcp2515.CONFIG_SCHEMA({**BASE_OPTIONS, "interrupt_pin": 4})
    assert config["interrupt_pin"]["number"] == 4
    assert config["interrupt_pin"]["mode"]["input"] is True
