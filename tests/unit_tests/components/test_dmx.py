"""Configuration validation tests for DMX."""

from pathlib import Path
from unittest.mock import AsyncMock, patch

import pytest

from esphome import config
import esphome.codegen as cg
from esphome.components.dmx import number as dmx_number
from esphome.core import CORE


def _validate(
    tmp_path: Path, dmx: dict, board: str = "esp32dev", **extra: object
) -> config.Config:
    CORE.config_path = tmp_path / "test.yaml"
    return config.validate_config(
        {
            "esphome": {"name": "test-dmx"},
            "esp32": {"board": board, "framework": {"type": "esp-idf"}},
            "dmx": {"id": "dmx_bus", "uart_num": 1, "tx_pin": 17, "rx_pin": 16} | dmx,
            **extra,
        },
        {},
    )


@pytest.mark.parametrize(
    ("mode", "rdm", "valid"),
    [
        ("rx", None, True),
        ("rx", True, True),
        ("rx", False, True),
        ("tx", None, True),
        ("tx", False, True),
        ("tx", True, False),
    ],
)
def test_rdm_mode(tmp_path: Path, mode: str, rdm: bool | None, valid: bool) -> None:
    dmx = {"mode": mode}
    if rdm is not None:
        dmx["rdm"] = rdm
    result = _validate(tmp_path, dmx)
    if valid:
        assert not result.errors
    else:
        assert any(
            "RDM is only supported in RX mode" in str(err) for err in result.errors
        )


@pytest.mark.parametrize(("uart_num", "valid"), [(2, True), (3, False)])
def test_esp_dmx_uart_limit(tmp_path: Path, uart_num: int, valid: bool) -> None:
    result = _validate(tmp_path, {"uart_num": uart_num})
    assert bool(result.errors) is not valid


def test_chip_uart_limit(tmp_path: Path) -> None:
    result = _validate(
        tmp_path, {"uart_num": 2, "tx_pin": 21, "rx_pin": 20}, board="lolin_c3_mini"
    )
    assert any("not available on ESP32C3" in str(err) for err in result.errors)


def test_duplicate_channels_across_platforms(tmp_path: Path) -> None:
    result = _validate(
        tmp_path,
        {"mode": "tx"},
        light=[
            {
                "platform": "dmx",
                "name": "RGB",
                "dmx_id": "dmx_bus",
                "type": "rgb",
                "first_channel": 30,
            }
        ],
        output=[
            {"platform": "dmx", "id": "duplicate", "dmx_id": "dmx_bus", "channel": 31}
        ],
    )
    assert any(
        "DMX channel 31 is used more than once" in str(err) for err in result.errors
    )


@pytest.mark.asyncio
async def test_tx_number_initial_states_use_their_channels() -> None:
    numbers = AsyncMock()
    numbers.create.side_effect = [cg.MockObj("first"), cg.MockObj("last")]
    hub = cg.MockObj("hub", "->")
    config = {
        "dmx_id": "hub",
        "channels": [{"channel": 1}, {"channel": 512}],
    }

    with (
        patch.object(dmx_number.cg, "get_variable", AsyncMock(return_value=hub)),
        patch.object(dmx_number, "SubEntities", return_value=numbers),
    ):
        await dmx_number.to_code(config)
    CORE.flush_tasks()

    assert "::first->publish_state(esphome__arg_values[1]);" in CORE.cpp_global_section
    assert "::last->publish_state(esphome__arg_values[512]);" in CORE.cpp_global_section
    assert (
        "hub->set_tx_number_publisher(esphome__hub__tx_number_fn);"
        in CORE.cpp_main_section
    )
