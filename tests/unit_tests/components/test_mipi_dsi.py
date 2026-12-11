"""Display capabilities and consumer-requested accelerator code generation."""

from unittest.mock import AsyncMock, MagicMock, patch

import pytest

from esphome.components import mipi_dsi
from esphome.core import CORE, ID


@pytest.mark.parametrize(
    "readback, transform", [(True, True), (True, False), (False, False)]
)
def test_capabilities_are_idempotent(readback: bool, transform: bool) -> None:
    for identity in (ID("panel"), ID("panel")):
        mipi_dsi.register_display_capabilities(
            identity, readback=readback, transform=transform
        )
    data = mipi_dsi.get_data()
    assert data.framebuffer_readback_ids == ([ID("panel")] if readback else [])
    assert data.rgb565_transform_ids == ([ID("panel")] if transform else [])
    assert data.requested_transform_ids == []


def test_unnamed_displays_remain_distinct_until_id_resolution() -> None:
    first, second = ID(None), ID(None)
    for identity in (first, second, first):
        mipi_dsi.register_display_capabilities(identity, readback=True, transform=True)
    first.id, second.id = "first", "second"
    assert mipi_dsi.get_data().rgb565_transform_ids == [ID("first"), ID("second")]
    assert mipi_dsi.get_data().framebuffer_readback_ids == [ID("first"), ID("second")]


@pytest.mark.asyncio
async def test_only_a_consumer_request_enables_the_selected_instance() -> None:
    panel, other = ID("panel"), ID("other")
    mipi_dsi.register_display_capabilities(panel, readback=True, transform=True)
    mipi_dsi.register_display_capabilities(other, readback=True, transform=True)
    var = MagicMock()
    with (
        patch.object(
            mipi_dsi.cg, "get_variable", AsyncMock(return_value=var)
        ) as get_var,
        patch.object(mipi_dsi.cg, "add_define") as define,
        patch.object(mipi_dsi.cg, "add") as add,
    ):
        assert mipi_dsi.get_data().requested_transform_ids == []
        define.assert_not_called()
        await mipi_dsi.request_rgb565_transform(panel)
        await mipi_dsi.request_rgb565_transform(ID("panel"))
    get_var.assert_awaited_once_with(panel)
    define.assert_called_once_with("USE_MIPI_DSI_RGB565_OWNED_TRANSFORM")
    var.set_rgb565_transform_enabled.assert_called_once_with()
    add.assert_called_once_with(var.set_rgb565_transform_enabled.return_value)
    assert mipi_dsi.get_data().requested_transform_ids == [panel]


def test_capabilities_are_reset_with_core() -> None:
    mipi_dsi.register_display_capabilities(ID("panel"), readback=True, transform=True)
    CORE.reset()
    assert mipi_dsi.get_data() == mipi_dsi.MipiDsiData()
